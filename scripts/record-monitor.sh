#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Registra dal monitor dell'uscita predefinita: attende che arrivi audio,
# poi salva SECS secondi in WAV 16 kHz mono int16.
# Uso: scripts/record-monitor.sh OUT.wav [SECS=30] [MAX_WAIT=300]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?uso: $0 OUT.wav [SECS] [MAX_WAIT]}"
secs="${2:-30}"
max_wait="${3:-300}"
mkdir -p "$(dirname "$out")"

echo "uscita predefinita: $(pactl get-default-sink)" >&2
# Quando pcmtool termina, pw-record riceve SIGPIPE e si chiude: niente pipefail,
# l'esito è quello di pcmtool.
set +o pipefail
pw-record --raw -P '{ stream.capture.sink = true, node.name = "supertitle-rec" }' \
    --rate 16000 --channels 1 --format f32 - 2>/dev/null \
  | python3 "$here/pcmtool.py" gate "$out" --secs "$secs" --max-wait "$max_wait"
