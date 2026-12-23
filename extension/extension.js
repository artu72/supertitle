// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Sottotitoli in tempo reale: interruttore nelle impostazioni rapide e riquadro dei sottotitoli.
// Il motore è il servizio utente supertitled (D-Bus io.github.artu72.Supertitle).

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

// Avviso a schermo (OSD) e, per il lettore di schermo, annuncio (l'OSD non viene letto).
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
            partial: text => this._box.setPartial(text),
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
        // Configurazione del motore cambiata dalle preferenze.
        this._settings.connectObject('changed::engine-generation',
            () => this._engine.restart(), this);
        this._toggle.connect('clicked', () => this.toggle());
        this._onState(this._engine.state);
        // Accesi l'ultima volta (prima del blocco dello schermo o del logout): si riaccendono.
        if (this._settings.get_boolean('enabled'))
            this._engine.setWanted(true);
    }

    /** Accende o spegne (interruttore o scorciatoia); restituisce la nuova scelta. */
    toggle() {
        this._engine.setWanted(!this._engine.wanted);
        this._onState(this._engine.state);
        return this._engine.wanted;
    }

    // Estensione installata senza il servizio (es. da extensions.gnome.org): come installarlo.
    // Notifica non transitoria: resta nell'elenco finché l'utente non la chiude.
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
        // L'interruttore mostra la scelta dell'utente; il sottotitolo lo stato reale.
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
    // Preferenze già aperte: in primo piano (un secondo openPreferences() fa registrare a GNOME
    // l'errore "Already showing a prefs dialog", da una promessa che non si può intercettare).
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
        // Sopra tutte le finestre e i menu; visibile anche con finestre a schermo intero.
        Main.layoutManager.addTopChrome(this._box, {trackFullscreen: false});

        const applyLook = () => this._box.setAppearance(
            this._settings.get_int('font-size'), this._settings.get_double('background-opacity'));
        applyLook();
        // "Testo grande" nelle impostazioni di accessibilità: stesso numero di righe, più alte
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
                // vuoto = "riporta in basso al centro" dalle preferenze
                if (this._settings.get_value('box-geometry').n_children() === 0)
                    this._box.resetGeometry();
            }, this);

        this._indicator = new CaptionsIndicator(this._box, this._settings);
        Main.panel.statusArea.quickSettings.addExternalIndicator(this._indicator);

        // Scorciatoie (modificabili nelle preferenze); valgono anche sopra le app a schermo intero.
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
        this._indicator.destroy();
        this._indicator = null;
        this._settings.disconnectObject(this);
        this._settings = null;
        this._interface.disconnectObject(this);
        this._interface = null;
        if (this._scaleIdleId) {
            GLib.source_remove(this._scaleIdleId);
            this._scaleIdleId = 0;
        }
        this._box.destroy();
        this._box = null;
    }
}
