#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Audio di prova con trascrizione di riferimento da FLEURS (google/fleurs, CC-BY-4.0).

  curl -fsSL URL/test.tar.gz | fleurs.py fetch DIR [--max 60]
      Legge l'archivio in streaming ed estrae in DIR solo i primi MAX file .wav
      (solo il nome, niente percorsi), poi si ferma: curl termina e il resto
      dell'archivio non viene scaricato.

  fleurs.py build TSV DIR OUT [--count 40] [--pause 0.5]
      Sceglie COUNT frasi diverse tra i WAV presenti in DIR (in ordine di nome) e le
      unisce in OUT.wav (16 kHz mono int16) con PAUSE secondi di zeri in mezzo.
      Scrive anche OUT.ref.txt (testo originale, una frase per riga),
      OUT.norm.txt (testo normalizzato di FLEURS) e OUT.seg.tsv (inizio, fine, file).
"""
import argparse
import os
import sys
import tarfile
import wave

import numpy as np


def cmd_fetch(a):
    os.makedirs(a.dir, exist_ok=True)
    n = 0
    with tarfile.open(fileobj=sys.stdin.buffer, mode="r|gz") as tar:
        for m in tar:
            name = os.path.basename(m.name)
            if not m.isfile() or not name.endswith(".wav") or name.startswith("."):
                continue
            data = tar.extractfile(m).read()
            with open(os.path.join(a.dir, name), "wb") as f:
                f.write(data)
            n += 1
            if n >= a.max:
                break
    print(f"fetch: {n} file .wav in {a.dir}")
    return 0 if n else 1


def read_tsv(path):
    rows = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            c = line.rstrip("\n").split("\t")
            # id, file, testo originale, testo normalizzato, caratteri, campioni, genere
            rows[c[1]] = (c[0], c[2], c[3])
    return rows


def cmd_build(a):
    rows = read_tsv(a.tsv)
    rate = 16000
    pause = np.zeros(int(a.pause * rate), dtype="<i2")
    seen, parts, segs, ref, norm = set(), [], [], [], []
    t = 0.0
    for name in sorted(os.listdir(a.dir)):
        if name not in rows or rows[name][0] in seen:
            continue
        with wave.open(os.path.join(a.dir, name), "rb") as w:
            if (w.getframerate(), w.getnchannels()) != (rate, 1) or w.getsampwidth() not in (2, 4):
                print(f"{name}: formato inatteso, saltato", file=sys.stderr)
                continue
            raw_pcm = w.readframes(w.getnframes())
            if w.getsampwidth() == 4:  # FLEURS: float32
                f32 = np.frombuffer(raw_pcm, dtype="<f4")
                x = (np.clip(f32, -1.0, 1.0) * 32767).round().astype("<i2")
            else:
                x = np.frombuffer(raw_pcm, dtype="<i2")
        if parts:
            parts.append(pause)
            t += a.pause
        sid, raw, nrm = rows[name]
        seen.add(sid)
        parts.append(x)
        segs.append(f"{t:.3f}\t{t + len(x) / rate:.3f}\t{name}")
        t += len(x) / rate
        ref.append(raw)
        norm.append(nrm)
        if len(seen) >= a.count:
            break
    out = np.concatenate(parts)
    with wave.open(a.out + ".wav", "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(out.tobytes())
    for ext, lines in ((".ref.txt", ref), (".norm.txt", norm), (".seg.tsv", segs)):
        with open(a.out + ext, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    print(f"build: {len(seen)} frasi, {len(out) / rate:.1f} s, {sum(len(r.split()) for r in norm)} parole -> {a.out}.wav")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(dest="cmd", required=True)
    f = sp.add_parser("fetch")
    f.add_argument("dir")
    f.add_argument("--max", type=int, default=60)
    b = sp.add_parser("build")
    b.add_argument("tsv")
    b.add_argument("dir")
    b.add_argument("out")
    b.add_argument("--count", type=int, default=40)
    b.add_argument("--pause", type=float, default=0.5)
    a = p.parse_args()
    return {"fetch": cmd_fetch, "build": cmd_build}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
