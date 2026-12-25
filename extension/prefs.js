// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Preferences: look of the box (GSettings) and engine (~/.config/supertitle/engine.conf).

import Adw from 'gi://Adw';
import Gdk from 'gi://Gdk';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk';

import {ExtensionPreferences, gettext as _} from 'resource:///org/gnome/Shell/Extensions/js/extensions/prefs.js';

import * as EngineConf from './engineconf.js';

// Nemotron languages that Parakeet (correction, 25 European languages) also knows.
// Tested: automatic, Italian, English.
const LANGUAGES = [
    ['bg-BG', 'Български'], ['cs-CZ', 'Čeština'], ['da-DK', 'Dansk'], ['de-DE', 'Deutsch'],
    ['el-GR', 'Ελληνικά'], ['en-US', 'English (US)'], ['en-GB', 'English (UK)'], ['es-ES', 'Español'],
    ['et-EE', 'Eesti'], ['fi-FI', 'Suomi'], ['fr-FR', 'Français'], ['hr-HR', 'Hrvatski'],
    ['hu-HU', 'Magyar'], ['it-IT', 'Italiano'], ['lt-LT', 'Lietuvių'], ['lv-LV', 'Latviešu'],
    ['mt-MT', 'Malti'], ['nl-NL', 'Nederlands'], ['pl-PL', 'Polski'], ['pt-PT', 'Português'],
    ['ro-RO', 'Română'], ['ru-RU', 'Русский'], ['sk-SK', 'Slovenčina'], ['sl-SI', 'Slovenščina'],
    ['sv-SE', 'Svenska'], ['uk-UA', 'Українська'],
];

// A function, not a constant: gettext works only after the extension is loaded.
function choices() {
    return {
        language: [['auto', _('Automatic (detects the language)')], ...LANGUAGES],
        device: [['vulkan:0', _('GPU (Vulkan)')], ['cpu', _('CPU')]],
        latency: [['80', _('80 ms')], ['160', _('160 ms (recommended)')], ['320', _('320 ms')],
            ['560', _('560 ms')], ['1120', _('1120 ms')]],
        refineMode: [['parakeet', _('Parakeet (recommended)')], ['1120', _('Nemotron at 1.12 s')],
            ['none', _('None')]],
        refineDevice: [['cpu', _('CPU (recommended)')], ['vulkan:0', _('GPU (Vulkan)')]],
        source: [['system', _('System audio')], ['microphone', _('Microphone')],
            ['both', _('System and microphone')]],
    };
}

// Row with a number field. Not Adw.SpinRow: in libadwaita 1.10 the screen reader does not see
// it (missing from the AT-SPI tree); a Gtk.SpinButton next to the title works.
function spinRow(title, subtitle, adjustment) {
    const spin = new Gtk.SpinButton({adjustment, valign: Gtk.Align.CENTER});
    spin.update_property([Gtk.AccessibleProperty.LABEL], [title]);
    const row = new Adw.ActionRow({title, subtitle, activatable_widget: spin});
    row.add_suffix(spin);
    return [row, spin];
}

// Row with a shortcut (GSettings key of type as): activating it opens a small dialog that
// records the new combination. A modifier is required (Ctrl, Alt, Super…): keys without one
// stay with the dialog (Tab, Enter, Esc).
function shortcutRow(window, settings, key, title) {
    const label = new Gtk.ShortcutLabel({disabled_text: _('Disabled'), valign: Gtk.Align.CENTER});
    const row = new Adw.ActionRow({title, activatable: true});
    row.add_suffix(label);
    const update = () => {
        const accel = settings.get_strv(key)[0] ?? '';
        label.accelerator = accel;
        let text = _('Disabled');
        if (accel) {
            const [ok, keyval, mods] = Gtk.accelerator_parse(accel);
            if (ok)
                text = Gtk.accelerator_get_label(keyval, mods);
        }
        // for the screen reader (the graphical label is not read)
        row.update_property([Gtk.AccessibleProperty.DESCRIPTION], [text]);
    };
    settings.connect(`changed::${key}`, update);
    update();
    row.connect('activated', () => {
        const dialog = new Adw.AlertDialog({
            heading: _('Set Shortcut'),
            body: _('Press the new key combination for “%s”, with Ctrl, Alt or Super.').format(title),
        });
        dialog.add_response('cancel', _('Cancel'));
        dialog.add_response('disable', _('Disable'));
        dialog.add_response('default', _('Default'));
        dialog.connect('response', (_d, response) => {
            if (response === 'disable')
                settings.set_strv(key, []);
            else if (response === 'default')
                settings.reset(key);
        });
        const keys = new Gtk.EventControllerKey({propagation_phase: Gtk.PropagationPhase.CAPTURE});
        keys.connect('key-pressed', (_c, keyval, keycode, state) => {
            const mods = state & Gtk.accelerator_get_default_mod_mask();
            const lower = Gdk.keyval_to_lower(keyval);
            // Shift alone is not enough: Shift+L would take every capital L
            if (!(mods & ~Gdk.ModifierType.SHIFT_MASK) || !Gtk.accelerator_valid(lower, mods))
                return Gdk.EVENT_PROPAGATE;
            settings.set_strv(key, [Gtk.accelerator_name_with_keycode(null, lower, keycode, mods)]);
            dialog.close();
            return Gdk.EVENT_STOP;
        });
        dialog.add_controller(keys);
        dialog.present(window);
    });
    return row;
}

export default class SupertitlePreferences extends ExtensionPreferences {
    fillPreferencesWindow(window) {
        const settings = this.getSettings();
        window._settings = settings; // lives as long as the window

        const page = new Adw.PreferencesPage({
            title: _('Captions'),
            icon_name: 'media-view-subtitles-symbolic',
        });
        window.add(page);

        // ---- box
        const look = new Adw.PreferencesGroup({
            title: _('Caption Box'),
            description: _('Drag the box to move it; drag its bottom right corner to resize it. From the keyboard, use the shortcut below.'),
        });
        page.add(look);

        const [fontRow, font] = spinRow(_('Text Size'), _('Points'),
            new Gtk.Adjustment({lower: 8, upper: 72, step_increment: 1, page_increment: 4}));
        settings.bind('font-size', font, 'value', Gio.SettingsBindFlags.DEFAULT);
        look.add(fontRow);

        const [opacityRow, opacity] = spinRow(_('Background Opacity'), _('Percent'),
            new Gtk.Adjustment({lower: 0, upper: 100, step_increment: 5, page_increment: 10}));
        opacity.value = Math.round(settings.get_double('background-opacity') * 100);
        opacity.connect('notify::value', () =>
            settings.set_double('background-opacity', opacity.value / 100));
        look.add(opacityRow);

        const reset = new Adw.ButtonRow({title: _('Move the Box Back to the Bottom Center')});
        reset.connect('activated', () =>
            settings.set_value('box-geometry', new GLib.Variant('ai', [])));
        look.add(reset);

        // ---- keyboard
        const keyboard = new Adw.PreferencesGroup({
            title: _('Keyboard Shortcuts'),
            description: _('After the move shortcut: arrow keys move the box, Shift+arrow keys resize it, Enter confirms, Esc cancels.'),
        });
        page.add(keyboard);
        keyboard.add(shortcutRow(window, settings, 'toggle-shortcut', _('Turn Captions On or Off')));
        keyboard.add(shortcutRow(window, settings, 'move-shortcut', _('Move or Resize the Box')));

        // ---- engine
        const engine = new Adw.PreferencesGroup({
            title: _('Recognition'),
            description: _('If captions are on, changes restart them right away.'),
        });
        page.add(engine);

        const conf = EngineConf.load();
        const rows = {};
        const changed = () => {
            try {
                EngineConf.save(conf);
            } catch (e) {
                window.add_toast(new Adw.Toast({title: _('Could not save: %s').format(e.message)}));
                return;
            }
            rows.refineDevice.sensitive = conf.refineMode === 'parakeet';
            settings.set_uint('engine-generation', settings.get_uint('engine-generation') + 1);
        };
        const allChoices = choices();
        const combo = (name, title, subtitle) => {
            const options = [...allChoices[name]];
            // value written by hand in engine.conf (e.g. vulkan:1): show it as it is
            if (!options.some(([v]) => v === conf[name]))
                options.push([conf[name], conf[name]]);
            const row = new Adw.ComboRow({
                title,
                subtitle: subtitle ?? '',
                model: Gtk.StringList.new(options.map(([, label]) => label)),
                selected: options.findIndex(([v]) => v === conf[name]),
            });
            row.connect('notify::selected', () => {
                conf[name] = options[row.selected][0];
                changed();
            });
            engine.add(row);
            rows[name] = row;
        };
        combo('source', _('Audio Source'));
        combo('language', _('Language'),
            _('Automatic follows language changes (the first sentence after a change comes with the correction)'));
        combo('device', _('Immediate Text'), _('Device for streaming Nemotron'));
        combo('latency', _('Immediate Text Latency'), _('Lower is faster but less accurate'));
        combo('refineMode', _('Correction'), _('Second pass that corrects the text after about 1.5 s'));
        combo('refineDevice', _('Correction Device'), _('Parakeet only'));
        rows.refineDevice.sensitive = conf.refineMode === 'parakeet';

        // ---- transcripts (written by supertitled; this choice also restarts the captions)
        const transcripts = new Adw.PreferencesGroup({title: _('Transcripts')});
        page.add(transcripts);
        const dir = EngineConf.transcriptDir(conf);
        const home = GLib.get_home_dir();
        const dirLabel = dir.startsWith(`${home}/`) ? `~${dir.slice(home.length)}` : dir;
        const save = new Adw.SwitchRow({
            title: _('Save Transcripts'),
            subtitle: _('One .srt file (with times) and one .txt file per session, in %s').format(dirLabel),
            active: EngineConf.isTrue(conf.transcripts),
        });
        save.connect('notify::active', () => {
            conf.transcripts = save.active ? 'true' : 'false';
            changed();
        });
        transcripts.add(save);
        const openDir = new Adw.ButtonRow({title: _('Open the Transcripts Folder')});
        openDir.connect('activated', () => {
            try {
                GLib.mkdir_with_parents(dir, 0o755);
                Gio.AppInfo.launch_default_for_uri(Gio.File.new_for_path(dir).get_uri(), null);
            } catch (e) {
                window.add_toast(new Adw.Toast({title: e.message}));
            }
        });
        transcripts.add(openDir);

        // ---- about
        const about = new Adw.PreferencesGroup({title: _('About')});
        page.add(about);
        about.add(new Adw.ActionRow({
            title: _('Works Offline'),
            subtitle: _('Audio never leaves the computer: the supertitled service has no network access.'),
        }));
        about.add(new Adw.ActionRow({
            title: _('Models'),
            subtitle: _('Nemotron 3.5 ASR Streaming 0.6B (NVIDIA, OpenMDW-1.1); Parakeet TDT 0.6B v3 (NVIDIA, CC-BY-4.0). Engine: NeMo-Speech.cpp (Apache-2.0).'),
        }));
        // legal notice required by NOTICE (GPL-3.0, section 7(b)): do not remove
        about.add(new Adw.ActionRow({
            title: 'Supertitle © 2026 Andrea Mastellone',
            subtitle: _('Free software under the GNU General Public License, version 3 or later, with no warranty. Copies and modified versions must keep the author attribution.'),
        }));
    }
}
