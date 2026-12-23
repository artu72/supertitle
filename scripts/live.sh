#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Sottotitoli dal vivo dell'audio di sistema (monitor dell'uscita predefinita).
# Uso: scripts/live.sh [opzioni di lc-stream]
#   es. scripts/live.sh -d vulkan:0
#       scripts/live.sh -d cpu --latency 560 --jsonl /tmp/eventi.jsonl
# La build (build-lc-cpu o build-lc-vulkan) è scelta in base a --device;
# LC_BIN=percorso la forza. Ctrl-C per uscire.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
dev=cpu
args=("$@")
for ((i = 0; i < ${#args[@]}; i++)); do
    case "${args[i]}" in
        -d|--device) dev="${args[i+1]:-cpu}" ;;
    esac
done
case "$dev" in
    vulkan*|gpu*) bin="$root/build-lc-vulkan/lc-stream" ;;
    *)            bin="$root/build-lc-cpu/lc-stream" ;;
esac
bin="${LC_BIN:-$bin}"
[[ -x "$bin" ]] || { echo "manca $bin: compilare prima (vedi README.md)" >&2; exit 1; }

cd "$root"
echo "[live] uscita predefinita: $(pactl get-default-sink)" >&2
pw-record --raw -P '{ stream.capture.sink = true, node.name = "supertitle" }' \
    --rate 16000 --channels 1 --format f32 - 2>/dev/null \
  | "$bin" - "$@"
