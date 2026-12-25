#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Confronta due trascrizioni con lo stesso riferimento, a parità di scrittura dei numeri.

  compare-captions.py RIFERIMENTO.norm.txt A.txt B.txt [--show]

Il riferimento ha una frase per riga. Stampa la WER di A e B e l'intervallo di confidenza
al 95% della differenza (bootstrap sulle frasi). Usa wer.py, nella stessa cartella.
"""
import argparse
import random
import re

from wer import norm_words, score

# Uguale per riferimento e ipotesi. ATTENZIONE: copre i numeri di it40, it150 e dialogo; con
# altre frasi l'elenco va esteso guardando gli errori con --show.
_UNITS = {"due": 2, "tre": 3, "quattro": 4, "cinque": 5, "sette": 7, "otto": 8, "nove": 9, "dieci": 10,
          "undici": 11, "dodici": 12, "tredici": 13, "quattordici": 14, "quindici": 15, "sedici": 16,
          "diciassette": 17, "diciotto": 18, "diciannove": 19, "venti": 20, "trenta": 30, "quaranta": 40,
          "cinquanta": 50, "settanta": 70, "ottanta": 80, "novanta": 90, "cento": 100, "mille": 1000}
NUMBERS = [
    # it40
    (r"(\d+) ?: ?(\d+)", r"\1 \2"), (r"\b0(\d)\b", r"\1"),
    (r"\b15 m\b", "15 metri"), (r"quindici metri", "15 metri"),
    (r"vent'anni", "20 anni"), (r"sessant'anni", "60 anni"), (r"sessanta\b", "60"),
    (r"\banni (xx|venti)\b", "anni 20"), (r"sette e trenta", "7 30"), (r"sei e trenta", "6 30"),
    (r"\bcinque volte\b", "5 volte"),
    # it150 e dialogo (2026-12-25)
    (r"\b(\d{1,2}) 0\b", r"\1"),                   # "22:00" = "22"
    (r"\b(\d{1,3}) 000\b", r"\g<1>000"),           # "6 000" = "6000"
    (r"\bp(\d+)\b", r"pagina \1"), (r"\biii\b", "terzo"),
    (r"trent'anni", "30 anni"), (r"\bformula uno\b", "formula 1"),
    (r"\bduemila nove\b", "2009"), (r"\bmillenovecento ottantanove\b", "1989"),
    (r"\bcinquantatré\b", "53"),
    # numeri in lettere (non "sei" e "uno": anche verbo e articolo)
    (r"\b(" + "|".join(_UNITS) + r")\b", lambda m: str(_UNITS[m.group(1)])),
]


def words(text):
    text = " ".join(norm_words(text))
    for pattern, new in NUMBERS:
        text = re.sub(pattern, new, text)
    return text.split()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("ref")
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--show", action="store_true", help="elenca gli errori")
    args = p.parse_args()

    ref, owner, size = [], [], []
    for line in open(args.ref, encoding="utf-8"):
        w = words(line)
        if w:
            owner += [len(size)] * len(w)
            size.append(len(w))
            ref += w
    n = len(size)
    errors = []
    for name in (args.a, args.b):
        hyp = words(open(name, encoding="utf-8").read())
        wer, e, total, ops = score(ref, hyp)
        per = [0] * n
        for op, i, j in ops:
            if op != "=":
                per[owner[min(i, len(ref) - 1)]] += 1
                if args.show:
                    print(f"  {op} {ref[i] if op != 'I' else ''} -> {hyp[j] if op != 'D' else ''}")
        errors.append(per)
        print(f"{name}: WER {100 * wer:.2f}% (S {e['S']} D {e['D']} I {e['I']} su {total})"
              f" | frasi senza errori {per.count(0)}/{n}")
    rng = random.Random(1)
    diffs = []
    for _ in range(20000):
        s = [rng.randrange(n) for _ in range(n)]
        diffs.append(100 * sum(errors[0][k] - errors[1][k] for k in s) / sum(size[k] for k in s))
    diffs.sort()
    print(f"differenza A - B: {100 * (sum(errors[0]) - sum(errors[1])) / sum(size):.2f} punti,"
          f" IC 95% [{diffs[500]:.2f}, {diffs[19499]:.2f}]")


if __name__ == "__main__":
    main()
