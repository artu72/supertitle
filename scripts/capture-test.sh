#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Passo 1: verifica della cattura del monitor dell'uscita predefinita.
# Registra 10 s (float32le grezzo, 16 kHz mono, su stdout come farà il prototipo),
# riproduce un tono di prova a basso volume e controlla che sia stato catturato.
# Uso: scripts/capture-test.sh [cartella_output]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="${1:-$(mktemp -d)}"
mkdir -p "$out"
freq=440

sink="$(pactl get-default-sink)"
echo "uscita predefinita: $sink"
before="$(pactl list sinks | awk -v s="$sink" '$1=="Name:"{f=($2==s)} f&&/^\s*(Sample Specification|Volume|Mute):/' )"

python3 "$here/pcmtool.py" tone "$out/tone.wav" --freq "$freq" --secs 4 --amp 0.1

# stream.capture.sink=true: si collega al monitor dell'uscita predefinita e la segue.
# --raw è indispensabile: senza, su stdout pw-record scrive un flusso Sun AU
# (intestazione .snd, float32 big-endian).
timeout 10 pw-record \
    --raw -P '{ stream.capture.sink = true, node.name = "supertitle-test" }' \
    --rate 16000 --channels 1 --format f32 - > "$out/capture.f32" &
rec=$!

sleep 2
echo "--- collegamenti durante la registrazione:"
pw-link -l | grep -A2 -i "supertitle-test" || echo "(nessun collegamento trovato)"
pw-play --volume 0.5 "$out/tone.wav"
wait "$rec" || true   # timeout esce con 124

after="$(pactl list sinks | awk -v s="$sink" '$1=="Name:"{f=($2==s)} f&&/^\s*(Sample Specification|Volume|Mute):/' )"
echo "--- stato dell'uscita prima/dopo:"
echo "$before"
if [[ "$before" == "$after" ]]; then
    echo "OK: formato, volume e mute dell'uscita invariati"
else
    echo "ATTENZIONE: stato dell'uscita cambiato:"; echo "$after"
fi

echo "--- analisi ($out/capture.f32):"
python3 "$here/pcmtool.py" analyze "$out/capture.f32" --rate 16000 --expect-freq "$freq"
