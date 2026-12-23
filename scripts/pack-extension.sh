#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Zip dell'estensione per extensions.gnome.org: build-ego/supertitle@artu72.github.io.shell-extension.zip
# Contiene solo i file che servono all'estensione: sorgenti JS, foglio di stile, metadata, licenza,
# schema GSettings (compilato dalla shell all'installazione) e traduzioni compilate (.mo);
# niente .po né script.
#   scripts/pack-extension.sh
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
out=$repo/build-ego
uuid=supertitle@artu72.github.io
mkdir -p "$out"
cd "$repo/extension"
gnome-extensions pack --force --out-dir="$out" \
    --extra-source=captions.js --extra-source=engine.js --extra-source=engineconf.js \
    --extra-source=../COPYING --extra-source=../NOTICE \
    --schema=schemas/org.gnome.shell.extensions.supertitle.gschema.xml \
    --podir=../po --gettext-domain=supertitle \
    .
unzip -l "$out/$uuid.shell-extension.zip"
