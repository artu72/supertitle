#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Prova end-to-end: riproduce WAV sull'uscita predefinita con pw-play mentre la catena
# dal vivo (pw-record dal monitor -> lc-stream) trascrive, poi misura il ritardo per
# parola rispetto ai tempi di riferimento (scripts/latency.py).
#
#   scripts/e2e-latency.sh WAV RIF.json CARTELLA [opzioni lc-stream...]
#
# Attenzione: il file si sente dall'uscita audio, e altro audio in riproduzione si
# mescola alla cattura.
set -euo pipefail
cd "$(dirname "$0")/.."
[[ $# -ge 3 ]] || { sed -n '2,9p' "$0"; exit 2; }
wav=$1 ref=$2 out=$3
shift 3
bin=${LC_BIN:-build-lc-cpu/lc-stream}
for x in "$@"; do [[ $x == vulkan* ]] && bin=${LC_BIN:-build-lc-vulkan/lc-stream}; done
mkdir -p "$out"
rm -f "$out/ev.jsonl"

pw-record --raw -P '{ stream.capture.sink = true, node.name = "supertitle-e2e" }' \
    --rate 16000 --channels 1 --format f32 - 2>/dev/null |
    "$bin" - --jsonl "$out/ev.jsonl" "$@" > "$out/out.txt" 2> "$out/err.txt" &
pipeline=$!

# attende che lc-stream sia pronto (evento start nel registro)
for _ in $(seq 100); do
    grep -q '"start"' "$out/ev.jsonl" 2>/dev/null && break
    sleep 0.2
done
stop() { pkill -INT -f 'node.name = "supertitle-e2e"' || true; wait "$pipeline" || true; }
grep -q '"start"' "$out/ev.jsonl" || { echo "lc-stream non è partito"; stop; cat "$out/err.txt"; exit 1; }
sleep 1

play_epoch=$(date +%s.%N)
pw-play "$wav"
sleep 4

stop
echo "riproduzione iniziata a $play_epoch"
tail -n 3 "$out/err.txt"
python3 scripts/latency.py "$out/ev.jsonl" "$ref" --play-epoch "$play_epoch"
