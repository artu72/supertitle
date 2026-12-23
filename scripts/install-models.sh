#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Copia i modelli da models/ alla cartella dati del servizio e ne verifica lo SHA-256.
# Su btrfs la copia è un reflink (istantanea, nessuno spazio in più).
#   scripts/install-models.sh [CARTELLA]   (default ~/.local/share/supertitle/models)
set -euo pipefail
cd "$(dirname "$0")/.."
dest=${1:-${XDG_DATA_HOME:-$HOME/.local/share}/supertitle/models}
mkdir -p "$dest"
while read -r sum file; do
    [[ -f models/$file ]] || { echo "missing models/$file: run scripts/download-models.sh first"; exit 1; }
    cp --reflink=auto "models/$file" "$dest/$file"
    echo "$sum  $dest/$file" | sha256sum -c -
done <<'LIST'
3fc991d3badad7277c11030a7519832cddaf2057aafed6d4b25147e953a070b1 nemotron-3.5-asr-streaming-0.6b.q8_0.gguf
e3880d0aaaaf2c308ea2c35016b2b895c423eb3fda924c1b463d1c19b7f4d32e parakeet-tdt-0.6b-v3.q8_0.gguf
LIST
