// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Preferenze: aspetto del riquadro (GSettings) e motore (~/.config/supertitle/engine.conf).

import Adw from 'gi://Adw';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk';

import {ExtensionPreferences, gettext as _} from 'resource:///org/gnome/Shell/Extensions/js/extensions/prefs.js';

import * as EngineConf from './engineconf.js';

// Lingue di Nemotron che anche Parakeet (correzione, 25 lingue europee) riconosce.
// Provate: automatica, italiano, inglese.
const LANGUAGES = [
    ['bg-BG', 'Български'], ['cs-CZ', 'Čeština'], ['da-DK', 'Dansk'], ['de-DE', 'Deutsch'],
    ['el-GR', 'Ελληνικά'], ['en-US', 'English (US)'], ['en-GB', 'English (UK)'], ['es-ES', 'Español'],
    ['et-EE', 'Eesti'], ['fi-FI', 'Suomi'], ['fr-FR', 'Français'], ['hr-HR', 'Hrvatski'],
    ['hu-HU', 'Magyar'], ['it-IT', 'Italiano'], ['lt-LT', 'Lietuvių'], ['lv-LV', 'Latviešu'],
    ['mt-MT', 'Malti'], ['nl-NL', 'Nederlands'], ['pl-PL', 'Polski'], ['pt-PT', 'Português'],
    ['ro-RO', 'Română'], ['ru-RU', 'Русский'], ['sk-SK', 'Slovenčina'], ['sl-SI', 'Slovenščina'],
    ['sv-SE', 'Svenska'], ['uk-UA', 'Українська'],
];

// Funzione e non costante: gettext funziona solo dopo il caricamento dell'estensione.
function choices() {
    return {
        language: [['auto', _('Automatic (detects the language)')], ...LANGUAGES],
        device: [['vulkan:0', _('GPU (Vulkan)')], ['cpu', _('CPU')]],
        latency: [['80', _('80 ms')], ['160', _('160 ms (recommended)')], ['320', _('320 ms')],
            ['560', _('560 ms')], ['1120', _('1120 ms')]],
        refineMode: [['parakeet', _('Parakeet (recommended)')], ['1120', _('Nemotron at 1.12 s')],
            ['none', _('None')]],
        refineDevice: [['cpu', _('CPU (recommended)')], ['vulkan:0', _('GPU (Vulkan)')]],
        source: [['system', _('System audio')], ['microphone', _('Microphone')]],
    };
}

export default class SupertitlePreferences extends ExtensionPreferences {
    fillPreferencesWindow(window) {
        const settings = this.getSettings();
        window._settings = settings; // resta vivo quanto la finestra

        const page = new Adw.PreferencesPage({
            title: _('Captions'),
            icon_name: 'media-view-subtitles-symbolic',
        });
        window.add(page);

        // ---- riquadro
        const look = new Adw.PreferencesGroup({
            title: _('Caption Box'),
            description: _('Drag the box to move it; drag its bottom right corner to resize it.'),
        });
        page.add(look);

        const font = new Adw.SpinRow({
            title: _('Text Size'),
            subtitle: _('Points'),
            adjustment: new Gtk.Adjustment({lower: 8, upper: 72, step_increment: 1, page_increment: 4}),
        });
        settings.bind('font-size', font, 'value', Gio.SettingsBindFlags.DEFAULT);
        look.add(font);

        const opacity = new Adw.SpinRow({
            title: _('Background Opacity'),
            subtitle: _('Percent'),
            adjustment: new Gtk.Adjustment({lower: 0, upper: 100, step_increment: 5, page_increment: 10}),
        });
        opacity.value = Math.round(settings.get_double('background-opacity') * 100);
        opacity.connect('notify::value', () =>
            settings.set_double('background-opacity', opacity.value / 100));
        look.add(opacity);

        const reset = new Adw.ButtonRow({title: _('Move the Box Back to the Bottom Center')});
        reset.connect('activated', () =>
            settings.set_value('box-geometry', new GLib.Variant('ai', [])));
        look.add(reset);

        // ---- motore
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
            const choices = [...allChoices[name]];
            // valore scritto a mano in engine.conf (es. vulkan:1): lo si mostra così com'è
            if (!choices.some(([v]) => v === conf[name]))
                choices.push([conf[name], conf[name]]);
            const row = new Adw.ComboRow({
                title,
                subtitle: subtitle ?? '',
                model: Gtk.StringList.new(choices.map(([, label]) => label)),
                selected: choices.findIndex(([v]) => v === conf[name]),
            });
            row.connect('notify::selected', () => {
                conf[name] = choices[row.selected][0];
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

        // ---- trascrizioni (scritte da supertitled; anche questa scelta riavvia i sottotitoli)
        const transcripts = new Adw.PreferencesGroup({title: _('Transcripts')});
        page.add(transcripts);
        const dir = EngineConf.transcriptDir(conf);
        const home = GLib.get_home_dir();
        const dirLabel = dir.startsWith(`${home}/`) ? `~${dir.slice(home.length)}` : dir;
        const save = new Adw.SwitchRow({
            title: _('Save Transcripts'),
            subtitle: _('One .srt file (with times) and one .txt file per session, in %s').format(dirLabel),
            active: conf.transcripts === 'true',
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

        // ---- informazioni
        const about = new Adw.PreferencesGroup({title: _('About')});
        page.add(about);
        about.add(new Adw.ActionRow({
            title: _('Works Offline'),
            subtitle: _('Audio never leaves the computer: the supertitled service has no network access.'),
        }));
        about.add(new Adw.ActionRow({
            title: _('Models'),
            // eslint-disable-next-line max-len
            subtitle: _('Nemotron 3.5 ASR Streaming 0.6B (NVIDIA, OpenMDW-1.1); Parakeet TDT 0.6B v3 (NVIDIA, CC-BY-4.0). Engine: NeMo-Speech.cpp (Apache-2.0).'),
        }));
        // avviso legale richiesto dal NOTICE (GPL-3.0, sezione 7(b)): non rimuovere
        about.add(new Adw.ActionRow({
            title: 'Supertitle © 2026 Andrea Mastellone',
            subtitle: _('Free software under the GNU General Public License, version 3 or later, with no warranty. Copies and modified versions must keep the author attribution.'),
        }));
    }
}
