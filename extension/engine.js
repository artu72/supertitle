// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Client D-Bus del servizio supertitled (io.github.artu72.Supertitle).
//
// Tiene allineato lo stato voluto dall'utente (wanted) con quello del servizio:
// se il servizio si ferma da solo (errore di cattura, crash e riavvio da systemd)
// mentre i sottotitoli devono essere accesi, richiama Start (al massimo
// MAX_RETRIES volte in RETRY_WINDOW_S secondi, poi si arrende e lo segnala).

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {gettext as _} from 'resource:///org/gnome/shell/extensions/extension.js';

// Messaggi d'errore di supertitled (inglesi), segnati per l'estrazione in po/; l'estensione
// li traduce al momento di mostrarli, con _(messaggio).
const N_ = s => s;
N_('audio capture (pw-record) stopped');
N_('speech models not found: run supertitle-download-models');

const BUS_NAME = 'io.github.artu72.Supertitle';
const OBJECT_PATH = '/io/github/artu72/Supertitle';
const UPDATED_ERROR = 'io.github.artu72.Supertitle1.Error.Updated';
// Nessun programma fornisce il nome: il servizio non è installato (solo l'estensione).
const UNKNOWN_ERROR = 'org.freedesktop.DBus.Error.ServiceUnknown';

const IFACE_XML = `
<node>
  <interface name="io.github.artu72.Supertitle1">
    <method name="Start"/>
    <method name="Stop"/>
    <property name="Running" type="b" access="read"/>
    <signal name="Partial"><arg name="text" type="s"/></signal>
    <signal name="Line"><arg name="text" type="s"/></signal>
    <signal name="Error"><arg name="message" type="s"/></signal>
  </interface>
</node>`;

const EngineProxy = Gio.DBusProxy.makeProxyWrapper(IFACE_XML);

const RETRY_DELAY_S = 2;
const MAX_RETRIES = 3;
const RETRY_WINDOW_S = 60;
const START_TIMEOUT_MS = 60000; // il primo avvio Vulkan compila gli shader
// Dopo uno Start riuscito il proxy può non aver ancora visto il servizio appena
// attivato (proprietario del nome, proprietà): per questo tempo non è un guasto.
const START_GRACE_S = 3;

export const State = Object.freeze({
    OFF: 'off',
    STARTING: 'starting',
    ON: 'on',
});

export class EngineClient {
    /**
     * @param {object} callbacks
     * @param {(state: string) => void} callbacks.state - stato cambiato
     * @param {(text: string) => void} [callbacks.partial] - riga provvisoria
     * @param {(text: string) => void} [callbacks.line] - riga definitiva
     * @param {(message: string) => void} callbacks.failed - sottotitoli fermati per un errore
     * @param {() => void} callbacks.missing - sottotitoli fermati: servizio non installato
     * @param {(wanted: boolean) => void} [callbacks.wanted] - scelta accesi/spenti cambiata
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
        this._updateRetried = false;
        this._cancellable = new Gio.Cancellable();
        this._proxy = null;
        this._propIds = []; // GObject connect()
        this._dbusIds = []; // connectSignal()
        this._ready = this._init();
    }

    get state() {
        return this._state;
    }

    get wanted() {
        return this._wanted;
    }

    async _init() {
        try {
            this._proxy = await new Promise((resolve, reject) => {
                // Niente avvio del servizio solo per leggere le proprietà.
                new EngineProxy(Gio.DBus.session, BUS_NAME, OBJECT_PATH, (proxy, error) => {
                    if (error)
                        reject(error);
                    else
                        resolve(proxy);
                }, this._cancellable, Gio.DBusProxyFlags.DO_NOT_AUTO_START_AT_CONSTRUCTION);
            });
        } catch (e) {
            if (!e.matches?.(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                console.error(`supertitle: proxy D-Bus non creato: ${e.message}`);
            return;
        }
        const p = this._proxy;
        this._propIds.push(p.connect('g-properties-changed', () => this._sync()));
        this._propIds.push(p.connect('notify::g-name-owner', () => this._sync()));
        this._dbusIds.push(p.connectSignal('Partial', (_p, _s, [text]) => this._cb.partial?.(text)));
        this._dbusIds.push(p.connectSignal('Line', (_p, _s, [text]) => this._cb.line?.(text)));
        this._dbusIds.push(p.connectSignal('Error', (_p, _s, [message]) => {
            this._lastError = message;
            console.warn(`supertitle: errore del servizio: ${message}`);
        }));
        // Servizio già in cattura (es. estensione ricaricata): lo si adotta.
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
        // Servizio appena comparso: le proprietà arrivano subito dopo (GetAll del proxy).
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
        console.warn(`supertitle: servizio fermo, nuovo avvio tra ${RETRY_DELAY_S} s`);
        this._retryId = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, RETRY_DELAY_S, () => {
            this._retryId = 0;
            if (this._wanted && !this._running())
                this._start();
            return GLib.SOURCE_REMOVE;
        });
    }

    /** Aspetta (al massimo 5 s) che il servizio lasci il bus. */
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
        if (!this._proxy || this._starting)
            return;
        this._starting = true;
        this._setState(State.STARTING);
        try {
            // Start attiva il servizio se non è in esecuzione (D-Bus → systemd).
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
            const remote = Gio.DBusError.is_remote_error(e) ? Gio.DBusError.get_remote_error(e) : '';
            if (remote === UPDATED_ERROR && !this._updateRetried) {
                // servizio aggiornato su disco: esce; appena sparisce dal bus, Start avvia il nuovo.
                // Nel frattempo resta "in avvio": l'uscita non va presa per un arresto imprevisto.
                this._updateRetried = true;
                this._starting = true;
                this._setState(State.STARTING);
                await this._waitForExit();
                this._starting = false;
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
        this._updateRetried = false;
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
        // Servizio assente: niente da fermare (e non lo si avvia per fermarlo).
        if (!this._proxy?.g_name_owner) {
            this._sync();
            return;
        }
        this._stopping = true;
        try {
            await this._proxy.StopAsync();
        } catch (e) {
            console.warn(`supertitle: Stop fallito: ${e.message}`);
        }
        this._stopping = false;
        this._sync();
    }

    /** Accende o spegne i sottotitoli (scelta dell'utente). */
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

    /** Configurazione del motore cambiata: se acceso, Stop e di nuovo Start. */
    async restart() {
        await this._ready;
        if (!this._wanted || !this._proxy?.g_name_owner || this._restarting)
            return;
        this._restarting = true;
        this._sync();
        try {
            await this._proxy.StopAsync();
        } catch (e) {
            console.warn(`supertitle: Stop fallito: ${e.message}`);
        }
        this._retries = [];
        this._lastError = '';
        const start = this._wanted ? this._start() : null;
        this._restarting = false;
        await start;
        this._sync();
    }

    /** Alla disattivazione dell'estensione: ferma la cattura se accesa. */
    destroy() {
        this._clearGrace();
        if (this._retryId) {
            GLib.source_remove(this._retryId);
            this._retryId = 0;
        }
        // Attesa interrotta: lo Start in sospeso non riprende più.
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
