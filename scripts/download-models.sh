#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Downloads the speech models (two GGUF files, about 1.4 GB) from Hugging Face at pinned
# revisions and verifies their SHA-256. Files already present with the right checksum are kept.
#   supertitle-download-models [DIR]
# Default DIR: ~/.local/share/supertitle/models (where supertitled looks for them).
# Run from a source checkout (scripts/download-models.sh), the default is models/ in the
# checkout; scripts/install-models.sh then copies them to the user data directory.
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
if [[ -n ${1:-} ]]; then
    dest=$1
elif [[ -f $here/../CMakeLists.txt && -d $here/../src/core ]]; then
    dest=$here/../models
else
    dest=${XDG_DATA_HOME:-$HOME/.local/share}/supertitle/models
fi
[[ $dest == -* ]] && { echo "usage: $(basename "$0") [DIR]" >&2; exit 2; }
command -v curl >/dev/null || { echo "curl is required" >&2; exit 1; }
mkdir -p "$dest"
echo "models directory: $dest"
while read -r repo rev file sum; do
    out=$dest/$file
    if [[ -f $out ]] && echo "$sum  $out" | sha256sum -c --status -; then
        echo "$out: already present, checksum OK"
        continue
    fi
    echo "downloading $file ($repo @ ${rev:0:12})"
    curl -fL --retry 3 -o "$out.part" "https://huggingface.co/$repo/resolve/$rev/$file"
    # verify before renaming: a wrong file must never take the name supertitled loads
    if ! echo "$sum  $out.part" | sha256sum -c --status -; then
        rm -f "$out.part"
        echo "$file: checksum mismatch, download discarded" >&2
        exit 1
    fi
    mv "$out.part" "$out"
    echo "$out: checksum OK"
done <<'LIST'
nvidia/nemotron-3.5-asr-streaming-0.6b ea30d66debe3740a08b573244286791d423d6b3e nemotron-3.5-asr-streaming-0.6b.q8_0.gguf 3fc991d3badad7277c11030a7519832cddaf2057aafed6d4b25147e953a070b1
nvidia/parakeet-tdt-0.6b-v3 541d1f99c6b0c3cd0b11a95167540bb8edefd82b parakeet-tdt-0.6b-v3.q8_0.gguf e3880d0aaaaf2c308ea2c35016b2b895c423eb3fda924c1b463d1c19b7f4d32e
LIST
