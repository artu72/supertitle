#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Tasso d'errore sulle parole (WER) di una trascrizione rispetto al riferimento.

  wer.py IPOTESI.txt RIFERIMENTO.txt [--pc RIFERIMENTO_ORIGINALE.txt] [--show]

- WER normalizzata: minuscole, senza punteggiatura (apostrofi tenuti come in FLEURS).
- "senza numeri": esclude gli errori su parole del riferimento che contengono cifre e le
  inserzioni accanto a esse (il modello scrive i numeri in lettere, FLEURS in cifre).
- Con --pc: WER con punteggiatura e maiuscole (parola = token tra spazi, case-sensitive),
  approssimazione della "WER with P&C" delle schede dei modelli.
"""
import argparse
import re
import sys

QUOTES = str.maketrans({c: " " for c in "\"«»“”„()[]"})


def norm_words(text):
    text = text.lower().replace("’", "'").translate(QUOTES)
    text = re.sub(r"[^\w' ]+", " ", text)
    text = re.sub(r"\s'|'\s", " ", text)  # apostrofi isolati
    return text.split()


def pc_words(text):
    return text.replace("’", "'").translate(QUOTES).split()


def align(ref, hyp):
    """Levenshtein con percorso: lista di (op, i_ref, j_hyp), op in = S D I."""
    n, m = len(ref), len(hyp)
    d = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(n + 1):
        d[i][0] = i
    for j in range(m + 1):
        d[0][j] = j
    for i in range(1, n + 1):
        ri, row, prev = ref[i - 1], d[i], d[i - 1]
        for j in range(1, m + 1):
            row[j] = min(prev[j - 1] + (ri != hyp[j - 1]), prev[j] + 1, row[j - 1] + 1)
    ops, i, j = [], n, m
    while i or j:
        if i and j and d[i][j] == d[i - 1][j - 1] + (ref[i - 1] != hyp[j - 1]):
            ops.append(("=" if ref[i - 1] == hyp[j - 1] else "S", i - 1, j - 1))
            i, j = i - 1, j - 1
        elif i and d[i][j] == d[i - 1][j] + 1:
            ops.append(("D", i - 1, j))
            i -= 1
        else:
            ops.append(("I", i, j - 1))
            j -= 1
    return ops[::-1]


def score(ref, hyp, skip_digits=False):
    ops = align(ref, hyp)
    has_digit = [any(c.isdigit() for c in w) for w in ref]
    near = lambda i: any(0 <= k < len(ref) and has_digit[k] for k in (i - 1, i))
    errs = {"S": 0, "D": 0, "I": 0}
    nref = 0
    for op, i, j in ops:
        if op in "=SD":
            if skip_digits and has_digit[i]:
                continue
            nref += 1
        if op == "=":
            continue
        if skip_digits and op == "I" and near(i):
            continue
        errs[op] += 1
    return sum(errs.values()) / max(nref, 1), errs, nref, ops


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("hyp")
    p.add_argument("ref")
    p.add_argument("--pc", help="riferimento originale con punteggiatura e maiuscole")
    p.add_argument("--show", action="store_true", help="elenca gli errori")
    a = p.parse_args()
    hyp_text = open(a.hyp, encoding="utf-8").read()
    ref, hyp = norm_words(open(a.ref, encoding="utf-8").read()), norm_words(hyp_text)
    w, e, n, ops = score(ref, hyp)
    w2, e2, n2, _ = score(ref, hyp, skip_digits=True)
    line = (f"WER {100 * w:5.2f}% (S {e['S']} D {e['D']} I {e['I']} su {n})"
            f" | senza numeri {100 * w2:5.2f}% (su {n2})")
    if a.pc:
        wp, ep, npc, _ = score(pc_words(open(a.pc, encoding="utf-8").read()), pc_words(hyp_text))
        line += f" | con P&C {100 * wp:5.2f}%"
    print(line)
    if a.show:
        for op, i, j in ops:
            if op == "S":
                print(f"  S {ref[i]} -> {hyp[j]}")
            elif op == "D":
                print(f"  D {ref[i]}")
            elif op == "I":
                print(f"  I {hyp[j]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
