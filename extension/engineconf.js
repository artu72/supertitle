// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Lettura e scrittura di ~/.config/supertitle/engine.conf (letto da supertitled a ogni avvio).
// Solo GLib: usabile dalle preferenze e dalle prove con gjs.

import GLib from 'gi://GLib';

/** Valori predefiniti di supertitled. */
export const DEFAULTS = Object.freeze({
    language: 'it-IT',
    device: 'vulkan:0',
    latency: '160',
    refineMode: 'parakeet',
    refineDevice: 'cpu',
    source: 'system',
    transcripts: 'false',
    transcriptDir: '', // vuota = <documenti>/Supertitle
});

const KEYS = {
    language: ['engine', 'language'],
    device: ['engine', 'device'],
    latency: ['engine', 'latency'],
    refineMode: ['refine', 'mode'],
    refineDevice: ['refine', 'device'],
    source: ['capture', 'source'],
    transcripts: ['transcript', 'save'],
    transcriptDir: ['transcript', 'dir'],
};

function hasKey(kf, group, key) {
    try {
        return kf.has_key(group, key);
    } catch {
        return false; // gruppo assente
    }
}

/** Cartella delle trascrizioni, come la sceglie supertitled. */
export function transcriptDir(conf) {
    if (conf.transcriptDir)
        return conf.transcriptDir;
    const docs = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOCUMENTS);
    return GLib.build_filenamev([docs ?? GLib.get_home_dir(), 'Supertitle']);
}

export function defaultPath() {
    return GLib.build_filenamev([GLib.get_user_config_dir(), 'supertitle', 'engine.conf']);
}

function readKeyFile(file) {
    const kf = new GLib.KeyFile();
    try {
        kf.load_from_file(file, GLib.KeyFileFlags.KEEP_COMMENTS);
    } catch (e) {
        if (!e.matches(GLib.FileError, GLib.FileError.NOENT))
            console.warn(`supertitle: ${file}: ${e.message}`);
    }
    return kf;
}

export function load(file = defaultPath()) {
    const kf = readKeyFile(file);
    const conf = {...DEFAULTS};
    for (const [name, [group, key]] of Object.entries(KEYS)) {
        try {
            conf[name] = kf.get_string(group, key).trim();
        } catch {
            // chiave assente: valore predefinito
        }
    }
    return conf;
}

/** Scrive le chiavi note, conservando le altre e i commenti. */
export function save(conf, file = defaultPath()) {
    const kf = readKeyFile(file);
    for (const [name, [group, key]] of Object.entries(KEYS)) {
        if (conf[name] === undefined)
            continue;
        // valore vuoto (es. cartella predefinita): non si aggiunge una chiave vuota al file
        if (conf[name] === '' && !hasKey(kf, group, key))
            continue;
        kf.set_string(group, key, String(conf[name]));
    }
    GLib.mkdir_with_parents(GLib.path_get_dirname(file), 0o755);
    kf.save_to_file(file);
}
