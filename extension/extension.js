// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Live captions: a toggle in Quick Settings and the captions box.
// The engine is the supertitled user service (D-Bus io.github.artu72.Supertitle).

import Atk from 'gi://Atk';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as MessageTray from 'resource:///org/gnome/shell/ui/messageTray.js';
import * as QuickSettings from 'resource:///org/gnome/shell/ui/quickSettings.js';
import {Extension, gettext as _} from 'resource:///org/gnome/shell/extensions/extension.js';

import {CaptionsBox} from './captions.js';
import {EngineClient, State} from './engine.js';

const ICON = 'media-view-subtitles-symbolic';
const INSTALL_URL = 'https://github.com/artu72/supertitle#install-from-copr-fedora-45';

// On-screen display and, for the screen reader, an announcement (the OSD is not read).
function announce(text) {
    Main.osdWindowManager.showAll(Gio.ThemedIcon.new(ICON), text, null, null);
    Main.layoutManager.uiGroup.get_accessible()?.emit('notification', text, Atk.Live.POLITE);
}

const CaptionsToggle = GObject.registerClass(
class CaptionsToggle extends QuickSettings.QuickToggle {
    _init() {
        super._init({
            title: _('Captions'),
            iconName: ICON,
            toggleMode: false,
        });
    }
});

const CaptionsIndicator = GObject.registerClass(
class CaptionsIndicator extends QuickSettings.SystemIndicator {
    _init(box, settings) {
        super._init();
        this._box = box;
        this._settings = settings;
        this._indicator = this._addIndicator();
        this._indicator.icon_name = ICON;
        this._indicator.visible = false;

        this._toggle = new CaptionsToggle();
        this.quickSettingsItems.push(this._toggle);

        this._engine = new EngineClient({
            state: state => this._onState(state),
            partial: (confirmed, tentative) => this._box.setPartial(confirmed, tentative),
            line: text => this._box.addLine(text),
            failed: message => {
                Main.notifyError(_('Captions stopped'), _(message));
            },
            missing: () => this._notifyMissingService(),
            wanted: wanted => {
                if (this._settings.get_boolean('enabled') !== wanted)
                    this._settings.set_boolean('enabled', wanted);
            },
        });
        // Engine configuration changed in the preferences.
        this._settings.connectObject('changed::engine-generation',
            () => this._engine.restart(), this);
        this._toggle.connect('clicked', () => this.toggle());
        this._onState(this._engine.state);
        // Captions were on before the screen was locked or the user logged out: turn them on again.
        if (this._settings.get_boolean('enabled'))
            this._engine.setWanted(true);
    }

    /** Turns captions on or off (toggle or shortcut); returns the new choice. */
    toggle() {
        this._engine.setWanted(!this._engine.wanted);
        this._onState(this._engine.state);
        return this._engine.wanted;
    }

    // Extension installed without the service (e.g. from extensions.gnome.org): how to install it.
    // Not transient: it stays in the list until the user dismisses it.
    _notifyMissingService() {
        this._missingNotification?.destroy();
        const source = MessageTray.getSystemSource();
        const notification = new MessageTray.Notification({
            source,
            title: _('Captions need the Supertitle service'),
            body: _('The speech engine is a separate package. On Fedora: sudo dnf copr enable artu72/supertitle, then sudo dnf install supertitle and run supertitle-download-models.'),
        });
        notification.addAction(_('Installation Instructions'), () =>
            Gio.AppInfo.launch_default_for_uri(INSTALL_URL, global.create_app_launch_context(0, -1)));
        notification.connect('destroy', () => {
            if (this._missingNotification === notification)
                this._missingNotification = null;
        });
        this._missingNotification = notification;
        source.addNotification(notification);
    }

    _onState(state) {
        const wanted = this._engine.wanted;
        // The toggle shows the user's choice; its subtitle shows the actual state.
        this._toggle.checked = wanted;
        this._toggle.subtitle = state === State.STARTING && wanted ? _('Starting…') : null;
        this._indicator.visible = state === State.ON;
        this._box.setState(wanted ? state : State.OFF);
    }

    destroy() {
        this._settings.disconnectObject(this);
        this._missingNotification?.destroy();
        this._engine.destroy();
        this._engine = null;
        this.quickSettingsItems.forEach(item => item.destroy());
        super.destroy();
    }
});

export default class SupertitleExtension extends Extension {
    // Preferences already open: raise them (a second openPreferences() makes GNOME log
    // "Already showing a prefs dialog" from a promise that cannot be caught).
    _showPreferences() {
        const win = global.get_window_actors().map(a => a.meta_window).find(w =>
            w.get_wm_class() === 'org.gnome.Shell.Extensions' && w.get_title() === this.metadata.name);
        if (win)
            Main.activateWindow(win);
        else
            this.openPreferences();
    }

    enable() {
        this._settings = this.getSettings();
        this._scaleIdleId = 0;
        this._box = new CaptionsBox();
        // Above all windows and menus; visible over fullscreen windows too.
        Main.layoutManager.addTopChrome(this._box, {trackFullscreen: false});

        const applyLook = () => this._box.setAppearance(
            this._settings.get_int('font-size'), this._settings.get_double('background-opacity'));
        applyLook();
        // "Large Text" in the accessibility settings: same number of lines, taller
        this._interface = new Gio.Settings({schema_id: 'org.gnome.desktop.interface'});
        this._interface.connectObject('changed::text-scaling-factor', () => {
            if (this._scaleIdleId)
                return;
            this._scaleIdleId = GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
                this._scaleIdleId = 0;
                applyLook();
                return GLib.SOURCE_REMOVE;
            });
        }, this);
        this._box.restoreGeometry(this._settings.get_value('box-geometry').deepUnpack());
        this._box.connect('settings-requested', () => this._showPreferences());
        this._box.connect('geometry-changed', () => this._settings.set_value('box-geometry',
            new GLib.Variant('ai', this._box.getGeometry())));
        this._settings.connectObject(
            'changed::font-size', applyLook,
            'changed::background-opacity', applyLook,
            'changed::box-geometry', () => {
                // empty = "move back to bottom center" from the preferences
                if (this._settings.get_value('box-geometry').n_children() === 0)
                    this._box.resetGeometry();
            }, this);

        this._indicator = new CaptionsIndicator(this._box, this._settings);
        Main.panel.statusArea.quickSettings.addExternalIndicator(this._indicator);

        // Shortcuts (editable in the preferences); they also work over fullscreen apps.
        const modes = Shell.ActionMode.NORMAL | Shell.ActionMode.OVERVIEW;
        Main.wm.addKeybinding('toggle-shortcut', this._settings, Meta.KeyBindingFlags.NONE, modes, () => {
            const on = this._indicator.toggle();
            announce(on ? _('Captions On') : _('Captions Off'));
        });
        Main.wm.addKeybinding('move-shortcut', this._settings, Meta.KeyBindingFlags.NONE, modes, () => {
            if (!this._box.beginKeyboardMode())
                announce(_('Turn captions on to move the box'));
        });
    }

    disable() {
        Main.wm.removeKeybinding('toggle-shortcut');
        Main.wm.removeKeybinding('move-shortcut');
        if (this._scaleIdleId) {
            GLib.source_remove(this._scaleIdleId);
            this._scaleIdleId = 0;
        }
        this._indicator.destroy();
        this._indicator = null;
        // Before the settings: a drag in progress ends by saving the geometry.
        this._box.destroy();
        this._box = null;
        this._settings.disconnectObject(this);
        this._settings = null;
        this._interface.disconnectObject(this);
        this._interface = null;
    }
}
