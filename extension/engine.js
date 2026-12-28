// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// D-Bus client of the supertitled service (io.github.artu72.Supertitle).
//
// Keeps the state the user wants (wanted) in line with the service: if the service
// stops on its own (capture error, crash and restart by systemd) while captions
// should be on, it calls Start again (at most MAX_RETRIES times in RETRY_WINDOW_S
// seconds, then it gives up and reports it).

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {gettext as _} from 'resource:///org/gnome/shell/extensions/extension.js';

// Error messages sent by supertitled (in English), marked for extraction into po/;
// the extension translates them when it shows them, with _(message).
const N_ = s => s;
N_('audio capture (pw-record) stopped');
N_('echo cancellation (PipeWire) stopped');
N_('echo cancellation not available (PipeWire echo-cancel module)');
N_('speech models not found: run supertitle-download-models');

const BUS_NAME = 'io.github.artu72.Supertitle';
const OBJECT_PATH = '/io/github/artu72/Supertitle';
const UPDATED_ERROR = 'io.github.artu72.Supertitle1.Error.Updated';
// No program provides the name: the service is not installed (only the extension is).
const UNKNOWN_ERROR = 'org.freedesktop.DBus.Error.ServiceUnknown';
// The service left the bus without answering, e.g. it was exiting when idle as Start arrived.
const NO_REPLY_ERROR = 'org.freedesktop.DBus.Error.NoReply';

const IFACE_XML = `
<node>
  <interface name="io.github.artu72.Supertitle1">
    <method name="Start"/>
    <method name="Stop"/>
    <property name="Running" type="b" access="read"/>
    <signal name="Partial"><arg name="text" type="s"/></signal>
    <signal name="PartialSplit"><arg name="confirmed" type="s"/><arg name="tentative" type="s"/></signal>
    <signal name="Line"><arg name="text" type="s"/></signal>
    <signal name="Error"><arg name="message" type="s"/></signal>
  </interface>
</node>`;

const EngineProxy = Gio.DBusProxy.makeProxyWrapper(IFACE_XML);

const RETRY_DELAY_S = 2;
const MAX_RETRIES = 3;
const RETRY_WINDOW_S = 60;
const START_TIMEOUT_MS = 60000; // the first Vulkan start compiles the shaders
// After a successful Start the proxy may not have seen the newly activated service yet
// (name owner, properties): during this time that is not a failure.
const START_GRACE_S = 3;

export const State = Object.freeze({
    OFF: 'off',
    STARTING: 'starting',
    ON: 'on',
});

export class EngineClient {
    /**
     * @param {object} callbacks
     * @param {(state: string) => void} callbacks.state - state changed
     * @param {(confirmed: string, tentative: string) => void} [callbacks.partial] - provisional
     *   line: a final part and a part that may still change (together, the whole line)
     * @param {(text: string) => void} [callbacks.line] - final line
     * @param {(message: string) => void} callbacks.failed - captions stopped by an error
     * @param {() => void} callbacks.missing - captions stopped: service not installed
     * @param {(wanted: boolean) => void} [callbacks.wanted] - on/off choice changed
     */
    constructor(callbacks) {
        this._cb = callbacks;
        this._wanted = false;
        this._state = State.OFF;
        this._starting = false;
        this._stopping = false;
        this._restarting = false;
        this._retries = [];
        this._retryId = 0;
        this._graceId = 0;
        this._waitId = 0;
        this._lastError = '';
        this._startRetried = false;
        this._splitText = null; // whole text of the last PartialSplit
        this._cancellable = new Gio.Cancellable();
        this._proxy = null;
        this._propIds = []; // GObject connect()
        this._dbusIds = []; // connectSignal()
        this._ready = this._createProxy();
    }

    get state() {
        return this._state;
    }

    get wanted() {
        return this._wanted;
    }

    async _createProxy() {
        try {
            this._proxy = await new Promise((resolve, reject) => {
                // Do not start the service just to read its properties.
                new EngineProxy(Gio.DBus.session, BUS_NAME, OBJECT_PATH, (proxy, error) => {
                    if (error)
                        reject(error);
                    else
                        resolve(proxy);
                }, this._cancellable, Gio.DBusProxyFlags.DO_NOT_AUTO_START_AT_CONSTRUCTION);
            });
        } catch (e) {
            if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                console.error(`supertitle: D-Bus proxy not created: ${e.message}`);
            return;
        }
        const p = this._proxy;
        this._propIds.push(p.connect('g-properties-changed', () => this._sync()));
        this._propIds.push(p.connect('notify::g-name-owner', () => this._sync()));
        this._dbusIds.push(p.connectSignal('PartialSplit', (_p, _s, [confirmed, tentative]) => {
            this._splitText = confirmed + tentative;
            this._cb.partial?.(confirmed, tentative);
        }));
        // A service that sends PartialSplit sends it first, with the same text: then Partial
        // adds nothing. From an older service only Partial arrives: all of it may change.
        this._dbusIds.push(p.connectSignal('Partial', (_p, _s, [text]) => {
            if (text !== this._splitText)
                this._cb.partial?.('', text);
        }));
        this._dbusIds.push(p.connectSignal('Line', (_p, _s, [text]) => this._cb.line?.(text)));
        this._dbusIds.push(p.connectSignal('Error', (_p, _s, [message]) => {
            this._lastError = message;
            console.warn(`supertitle: service error: ${message}`);
        }));
        // Service already capturing (e.g. extension reloaded): adopt it.
        if (this._running() && !this._wanted) {
            this._wanted = true;
            this._cb.wanted?.(true);
        }
        this._sync();
    }

    _running() {
        return !!this._proxy?.g_name_owner && this._proxy.Running === true;
    }

    _setState(state) {
        if (this._state === state)
            return;
        this._state = state;
        this._cb.state(state);
    }

    _sync() {
        if (!this._proxy)
            return;
        // Service just appeared: its properties arrive right after (the proxy's GetAll).
        if (this._proxy.g_name_owner && this._proxy.get_cached_property('Running') === null) {
            if (this._wanted || this._starting)
                this._setState(State.STARTING);
            return;
        }
        const running = this._running();
        if (this._starting || this._restarting)
            this._setState(State.STARTING);
        else if (running)
            this._setState(State.ON);
        else if (this._wanted && this._graceId)
            this._setState(State.STARTING);
        else if (this._wanted && !this._stopping)
            this._scheduleRetry();
        else
            this._setState(State.OFF);
    }

    _scheduleRetry() {
        if (this._retryId)
            return;
        const now = GLib.get_monotonic_time() / 1e6;
        this._retries = this._retries.filter(t => now - t < RETRY_WINDOW_S);
        if (this._retries.length >= MAX_RETRIES) {
            this._fail(this._lastError || _('the service stopped repeatedly'));
            return;
        }
        this._retries.push(now);
        this._setState(State.STARTING);
        console.warn(`supertitle: service stopped, starting again in ${RETRY_DELAY_S} s`);
        this._retryId = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, RETRY_DELAY_S, () => {
            this._retryId = 0;
            if (this._wanted && !this._running())
                this._start();
            return GLib.SOURCE_REMOVE;
        });
    }

    /** Waits (at most 5 s) for the service to leave the bus. */
    _waitForExit() {
        return new Promise(resolve => {
            let ticks = 0;
            this._waitId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 100, () => {
                if (this._proxy?.g_name_owner && ++ticks < 50)
                    return GLib.SOURCE_CONTINUE;
                this._waitId = 0;
                resolve();
                return GLib.SOURCE_REMOVE;
            });
        });
    }

    _giveUp() {
        this._startRetried = false;
        this._wanted = false;
        this._cb.wanted?.(false);
        this._setState(State.OFF);
    }

    _fail(message) {
        this._giveUp();
        this._cb.failed(message);
    }

    async _start() {
        await this._ready;
        if (!this._proxy || this._starting || !this._wanted)
            return;
        this._starting = true;
        this._setState(State.STARTING);
        try {
            // Start activates the service if it is not running (D-Bus → systemd).
            await new Promise((resolve, reject) => {
                this._proxy.call('Start', null, Gio.DBusCallFlags.NONE, START_TIMEOUT_MS,
                    this._cancellable, (proxy, res) => {
                        try {
                            resolve(proxy.call_finish(res));
                        } catch (e) {
                            reject(e);
                        }
                    });
            });
        } catch (e) {
            this._starting = false;
            if (e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                return;
            // Turned off meanwhile: no retry and no error to report.
            if (!this._wanted) {
                this._startRetried = false;
                this._sync();
                return;
            }
            const remote = Gio.DBusError.is_remote_error(e) ? Gio.DBusError.get_remote_error(e) : '';
            if ((remote === UPDATED_ERROR || remote === NO_REPLY_ERROR) && !this._startRetried) {
                // Service updated on disk (it exits) or gone without answering: once it has left
                // the bus, Start runs a new one, once. Meanwhile stay "starting": the exit is not an
                // unexpected stop.
                this._startRetried = true;
                this._starting = true;
                this._setState(State.STARTING);
                await this._waitForExit();
                this._starting = false;
                if (!this._wanted) {
                    this._startRetried = false;
                    this._sync();
                    return;
                }
                return this._start();
            }
            if (remote === UNKNOWN_ERROR) {
                this._giveUp();
                this._cb.missing();
                return;
            }
            if (remote)
                Gio.DBusError.strip_remote_error(e);
            this._fail(e.message);
            return;
        }
        this._starting = false;
        this._startRetried = false;
        // Turned off while Start was pending (activation, wait after an update):
        // _stop() found no service to stop, so stop it now.
        if (!this._wanted) {
            await this._stop();
            return;
        }
        this._clearGrace();
        this._graceId = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, START_GRACE_S, () => {
            this._graceId = 0;
            this._sync();
            return GLib.SOURCE_REMOVE;
        });
        this._sync();
    }

    _clearGrace() {
        if (this._graceId) {
            GLib.source_remove(this._graceId);
            this._graceId = 0;
        }
    }

    async _stop() {
        await this._ready;
        this._clearGrace();
        if (this._retryId) {
            GLib.source_remove(this._retryId);
            this._retryId = 0;
        }
        // No service: nothing to stop (and do not start it just to stop it).
        if (!this._proxy?.g_name_owner) {
            this._sync();
            return;
        }
        this._stopping = true;
        try {
            await this._proxy.StopAsync();
        } catch (e) {
            console.warn(`supertitle: Stop failed: ${e.message}`);
        }
        this._stopping = false;
        this._sync();
    }

    /** Turns captions on or off (the user's choice). */
    setWanted(wanted) {
        if (wanted === this._wanted)
            return;
        this._wanted = wanted;
        this._cb.wanted?.(wanted);
        this._retries = [];
        this._lastError = '';
        if (wanted)
            this._start();
        else
            this._stop();
    }

    /** Engine configuration changed: if on, Stop and Start again. */
    async restart() {
        await this._ready;
        if (!this._wanted || !this._proxy?.g_name_owner || this._restarting)
            return;
        this._restarting = true;
        this._sync();
        try {
            await this._proxy.StopAsync();
        } catch (e) {
            console.warn(`supertitle: Stop failed: ${e.message}`);
        }
        this._retries = [];
        this._lastError = '';
        const start = this._wanted ? this._start() : null;
        this._restarting = false;
        await start;
        this._sync();
    }

    /** When the extension is disabled: stops capturing if on. */
    destroy() {
        this._clearGrace();
        if (this._retryId) {
            GLib.source_remove(this._retryId);
            this._retryId = 0;
        }
        // Wait cancelled: the pending Start does not resume.
        if (this._waitId) {
            GLib.source_remove(this._waitId);
            this._waitId = 0;
        }
        const p = this._proxy;
        if (p?.g_name_owner && (this._wanted || this._starting))
            p.call('Stop', null, Gio.DBusCallFlags.NO_AUTO_START, -1, null, null);
        this._cancellable.cancel();
        if (p) {
            this._propIds.splice(0).forEach(id => p.disconnect(id));
            this._dbusIds.splice(0).forEach(id => p.disconnectSignal(id));
        }
        this._proxy = null;
    }
}
