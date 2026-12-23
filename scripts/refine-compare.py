#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Confronta nel registro --jsonl di lc-stream il flusso veloce con la seconda passata
(eventi r-partial/r-final): differenze di testo e ritardo per parola.

  scripts/refine-compare.py eventi.jsonl [PREFISSO]

Con PREFISSO scrive anche i testi completi in PREFISSO.fast.txt e PREFISSO.refine.txt.

Ritardo = istante (audio ricevuto, campo "in") in cui ogni parola uguale assume la forma
finale nella seconda passata meno lo stesso istante nel flusso veloce.
"""
import json, sys, difflib, statistics as st
ev = [json.loads(l) for l in open(sys.argv[1])]
def stream(prefix):
    # testo completo + istante (in) di prima comparsa di ogni parola
    done, words, first = [], [], []
    cur = []
    for e in ev:
        k = e["ev"]
        if k == prefix + "partial" or k == prefix + "final":
            w = e["text"].split()
            for i in range(len(cur), len(w)):
                first.append(e["in"])
            # se una parola provvisoria cambia, aggiorna la sua comparsa
            for i in range(min(len(cur), len(w))):
                if cur[i] != w[i]:
                    first[len(done) + i] = e["in"]
            first = first[:len(done) + len(w)]
            cur = w
            if k.endswith("final"):
                done += w; cur = []
    words = done + cur
    return words, first
fw, ft = stream("")
rw, rt = stream("r-")
if len(sys.argv) > 2:
    for ext, w in ((".fast.txt", fw), (".refine.txt", rw)):
        with open(sys.argv[2] + ext, "w", encoding="utf-8") as f:
            f.write(" ".join(w) + "\n")
else:
    print("veloce :", " ".join(fw)); print()
    print("1120 ms:", " ".join(rw)); print()
sm = difflib.SequenceMatcher(a=fw, b=rw, autojunk=False)
lags = []
for tag, i1, i2, j1, j2 in sm.get_opcodes():
    if tag == "equal":
        lags += [rt[j1 + k] - ft[i1 + k] for k in range(i2 - i1)]
    else:
        print(f"{tag:8} veloce: {' '.join(fw[i1:i2])!r:40} 1120: {' '.join(rw[j1:j2])!r}")
print(f"\nparole {len(fw)} / {len(rw)}, uguali {sum(b.size for b in sm.get_matching_blocks())}")
print(f"ritardo della 2a passata sulle parole uguali: mediana {st.median(lags):.2f} s, min {min(lags):.2f}, max {max(lags):.2f}")
