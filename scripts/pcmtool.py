#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Strumenti audio per le prove di cattura.

  pcmtool.py tone OUT.wav [--freq 440] [--secs 4] [--amp 0.1]
      Genera un tono sinusoidale WAV 48 kHz stereo int16 (con rampe di 50 ms).

  pcmtool.py analyze IN.f32 [--rate 16000] [--expect-freq 440]
      Analizza PCM grezzo float32le mono: durata, livello, frequenza dominante,
      percentuale di campioni esattamente a zero. Esce con 1 se la verifica fallisce.

  pw-record --raw ... --format f32 - | pcmtool.py gate OUT.wav [--secs 30]
      Attende audio sopra soglia sul flusso in ingresso, poi salva SECS secondi
      in WAV 16 kHz mono int16.

  pcmtool.py join OUT.wav PARTE [PARTE ...]
      Concatena WAV 16 kHz mono int16; una PARTE "zeros:SECS" inserisce SECS secondi
      di silenzio digitale (zeri esatti), "noise:SECS[:DBFS]" rumore bianco (predefinito
      -50 dBFS RMS, come un microfono in una stanza silenziosa).
      Es.: join x.wav a.wav zeros:300 a.wav noise:90 a.wav
"""
import argparse
import sys
import wave

import numpy as np


def cmd_tone(a):
    rate = 48000
    t = np.arange(int(a.secs * rate)) / rate
    x = a.amp * np.sin(2 * np.pi * a.freq * t)
    ramp = int(0.05 * rate)
    env = np.ones_like(x)
    env[:ramp] = np.linspace(0, 1, ramp)
    env[-ramp:] = np.linspace(1, 0, ramp)
    pcm = (x * env * 32767).astype("<i2")
    stereo = np.repeat(pcm[:, None], 2, axis=1)
    with wave.open(a.out, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(stereo.tobytes())
    print(f"tono: {a.freq} Hz, {a.secs} s, ampiezza {a.amp} -> {a.out}")
    return 0


def cmd_gate(a):
    """Legge float32le mono da stdin; attende il segnale, poi salva SECS secondi in WAV int16."""
    win = a.rate // 10  # 100 ms
    need = int(a.secs * a.rate)
    thr = 10 ** (a.threshold / 20)
    src = sys.stdin.buffer
    waited = 0
    pre = []  # ultimi 300 ms, per non tagliare l'attacco
    out = []
    got = 0
    started = False
    print(f"in attesa di audio sopra {a.threshold} dBFS (max {a.max_wait} s)...", file=sys.stderr, flush=True)
    while got < need:
        buf = src.read(win * 4)
        if not buf:
            break
        x = np.frombuffer(buf[: len(buf) // 4 * 4], dtype="<f4")
        if not started:
            waited += len(x)
            pre = (pre + [x])[-3:]
            if np.sqrt(np.mean(x.astype(np.float64) ** 2)) > thr:
                started = True
                print(f"audio rilevato dopo {waited / a.rate:.1f} s, registro {a.secs} s", file=sys.stderr, flush=True)
                out.extend(pre)
                got = sum(len(p) for p in pre)
            elif waited > a.max_wait * a.rate:
                print("ERRORE: nessun audio entro il tempo massimo", file=sys.stderr)
                return 1
            continue
        out.append(x)
        got += len(x)
    if not started:
        print("ERRORE: flusso terminato senza audio", file=sys.stderr)
        return 1
    y = np.concatenate(out)[:need]
    pcm = (np.clip(y, -1, 1) * 32767).astype("<i2")
    with wave.open(a.out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(a.rate)
        w.writeframes(pcm.tobytes())
    print(f"salvato {len(y) / a.rate:.1f} s in {a.out}", file=sys.stderr)
    return 0


def dbfs(v):
    return 20 * np.log10(max(v, 1e-12))


def cmd_analyze(a):
    raw = open(a.inp, "rb").read()
    if raw[:4] in (b"RIFF", b".snd"):
        kind = "WAV" if raw[:4] == b"RIFF" else "Sun AU (pw-record senza --raw?)"
        print(f"ERRORE: il file ha un'intestazione {kind}, atteso PCM grezzo")
        return 1
    x = np.frombuffer(raw[: len(raw) // 4 * 4], dtype="<f4")
    n = len(x)
    if n == 0:
        print("ERRORE: nessun campione catturato")
        return 1
    dur = n / a.rate
    peak = float(np.max(np.abs(x)))
    rms = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
    zeros = float(np.mean(x == 0.0)) * 100

    # finestre da 100 ms: individua il tratto attivo
    win = a.rate // 10
    nw = n // win
    lv = np.sqrt(np.mean(x[: nw * win].reshape(nw, win).astype(np.float64) ** 2, axis=1))
    active = lv > 10 ** (-50 / 20)
    print(f"campioni: {n}  durata: {dur:.2f} s  (rate dichiarato {a.rate} Hz)")
    print(f"picco: {peak:.4f} ({dbfs(peak):.1f} dBFS)  RMS: {dbfs(rms):.1f} dBFS")
    print(f"campioni esattamente a zero: {zeros:.1f}%")
    print(f"finestre attive (>-50 dBFS): {int(active.sum())}/{nw} da 100 ms")
    line = "".join("#" if v else "." for v in active)
    print(f"attività: {line}")

    ok = True
    if not active.any():
        print("ERRORE: nessun segnale sopra -50 dBFS")
        return 1
    seg = x[: nw * win].reshape(nw, win)[active].ravel().astype(np.float64)
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
    freqs = np.fft.rfftfreq(len(seg), 1 / a.rate)
    f0 = float(freqs[np.argmax(spec)])
    first = int(np.argmax(active))
    last = nw - 1 - int(np.argmax(active[::-1]))
    print(f"tratto attivo: {first/10:.1f}–{(last+1)/10:.1f} s  frequenza dominante: {f0:.1f} Hz")
    if a.expect_freq:
        if abs(f0 - a.expect_freq) > 5:
            print(f"ERRORE: attesi {a.expect_freq} Hz")
            ok = False
        else:
            print(f"OK: frequenza attesa {a.expect_freq} Hz ritrovata")
    if peak >= 0.999:
        print("ATTENZIONE: possibile clipping")
    return 0 if ok else 1


def cmd_join(a):
    rate = 16000
    parts = []
    for item in a.parts:
        if item.startswith("zeros:"):
            parts.append(np.zeros(int(float(item[6:]) * rate), dtype="<i2"))
            continue
        if item.startswith("noise:"):
            secs, _, db = item[6:].partition(":")
            rms = 32767 * 10 ** (float(db or -50) / 20)
            rng = np.random.default_rng(0)
            noise = rng.normal(0, rms, int(float(secs) * rate))
            parts.append(np.clip(np.round(noise), -32768, 32767).astype("<i2"))
            continue
        with wave.open(item, "rb") as w:
            if (w.getframerate(), w.getnchannels(), w.getsampwidth()) != (rate, 1, 2):
                print(f"{item}: serve WAV 16 kHz mono int16", file=sys.stderr)
                return 1
            parts.append(np.frombuffer(w.readframes(w.getnframes()), dtype="<i2"))
    out = np.concatenate(parts)
    with wave.open(a.out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(out.tobytes())
    print(f"join: {len(a.parts)} parti, {len(out) / rate:.2f} s -> {a.out}")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(dest="cmd", required=True)
    t = sp.add_parser("tone")
    t.add_argument("out")
    t.add_argument("--freq", type=float, default=440.0)
    t.add_argument("--secs", type=float, default=4.0)
    t.add_argument("--amp", type=float, default=0.1)
    z = sp.add_parser("analyze")
    z.add_argument("inp")
    z.add_argument("--rate", type=int, default=16000)
    z.add_argument("--expect-freq", type=float, default=None)
    g = sp.add_parser("gate")
    g.add_argument("out")
    g.add_argument("--secs", type=float, default=30.0)
    g.add_argument("--rate", type=int, default=16000)
    g.add_argument("--threshold", type=float, default=-45.0)
    g.add_argument("--max-wait", type=float, default=300.0)
    j = sp.add_parser("join")
    j.add_argument("out")
    j.add_argument("parts", nargs="+")
    a = p.parse_args()
    return {"tone": cmd_tone, "analyze": cmd_analyze, "gate": cmd_gate, "join": cmd_join}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
