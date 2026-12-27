#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Confronta due trascrizioni con lo stesso riferimento, a parità di scrittura dei numeri.

  compare-captions.py RIFERIMENTO.norm.txt A.txt B.txt [--lang it|en] [--show]

Il riferimento ha una frase per riga. Stampa la WER di A e B e l'intervallo di confidenza
al 95% della differenza (bootstrap sulle frasi). Usa wer.py, nella stessa cartella.
--lang sceglie le regole dei numeri (predefinito: it).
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


# Inglese (2026-12-27; en150, en150n e dialogue). Prima i numeri in lettere diventano cifre
# (_en_numbers), poi le regole sotto. Uguale per riferimento e ipotesi.
_EN_DIGIT = {"zero": 0, "oh": 0, "one": 1, "two": 2, "three": 3, "four": 4, "five": 5, "six": 6,
             "seven": 7, "eight": 8, "nine": 9}
_EN_SMALL = dict(_EN_DIGIT, ten=10, eleven=11, twelve=12, thirteen=13, fourteen=14, fifteen=15,
                 sixteen=16, seventeen=17, eighteen=18, nineteen=19)
del _EN_SMALL["oh"]
_EN_TENS = {"twenty": 20, "thirty": 30, "forty": 40, "fifty": 50, "sixty": 60, "seventy": 70,
            "eighty": 80, "ninety": 90}
_EN_TENS.update({w[:-1] + "ies": v for w, v in _EN_TENS.items()})  # "sixties" = 60 (anni '60)
_EN_ORD = {"first": 1, "second": 2, "third": 3, "fourth": 4, "fifth": 5, "sixth": 6, "seventh": 7,
           "eighth": 8, "ninth": 9, "tenth": 10, "eleventh": 11, "twelfth": 12, "thirteenth": 13,
           "fourteenth": 14, "fifteenth": 15, "sixteenth": 16, "seventeenth": 17, "eighteenth": 18,
           "nineteenth": 19, "twentieth": 20, "thirtieth": 30}
_EN_SCALE = {"hundred": 100, "thousand": 1000, "million": 10 ** 6}
_EN_MONTHS = ("january", "february", "march", "april", "may", "june", "july", "august", "september",
              "october", "november", "december")


def _en_two(t, i):
    """Numero da 1 a 99 in t[i:] ("five", "seventeen", "forty", "forty two"): (valore, parole)."""
    if i < len(t) and t[i] in _EN_SMALL:
        return _EN_SMALL[t[i]], 1
    if i < len(t) and t[i] in _EN_TENS:
        v = _EN_TENS[t[i]]
        if i + 1 < len(t) and t[i + 1] in _EN_DIGIT and t[i + 1] not in ("zero", "oh") and not t[i].endswith("ies"):
            return v + _EN_DIGIT[t[i + 1]], 2
        return v, 1
    return None, 0


def _en_numbers(t):
    """Numeri in lettere → cifre: "one hundred and twenty" = 120, "two thousand five" = 2005,
    "nineteen forty" = 1940 (anni), "eight oh two" = 802 (cifre una per una, almeno tre),
    "eleventh" = 11. "a hundred" = 100. Le parole che non sono numeri restano come sono."""
    out, i = [], 0
    while i < len(t):
        w = t[i]
        if w in _EN_ORD:
            out.append(str(_EN_ORD[w]))
            i += 1
            continue
        # cifre una per una ("eight zero two", "eight oh two"): almeno tre
        j = i
        while j < len(t) and t[j] in _EN_DIGIT:
            j += 1
        if j - i >= 3:
            out.append("".join(str(_EN_DIGIT[x]) for x in t[i:j]))
            i = j
            continue
        if w == "a" and i + 1 < len(t) and t[i + 1] in _EN_SCALE:  # "a hundred"
            v, n = 1, 1
        else:
            v, n = _en_two(t, i)
        if v is None:
            out.append(w)
            i += 1
            continue
        k = i + n
        # anni: "nineteen forty", "eighteen eighty nine", "nineteen sixties"
        if 11 <= v <= 99 and t[i] not in _EN_TENS and k < len(t) and t[k] not in _EN_SCALE:
            v2, n2 = _en_two(t, k)
            if v2 is not None and v2 >= 10:
                out.append(str(v * 100 + v2))
                i = k + n2
                continue
        total, cur = 0, v
        while k < len(t) and t[k] in _EN_SCALE:
            if _EN_SCALE[t[k]] == 100:
                cur *= 100
            else:
                total += cur * _EN_SCALE[t[k]]
                cur = 0
            k += 1
            # "and" o un numero più piccolo dopo hundred/thousand: "hundred and twenty", "thousand five"
            a = 1 if k < len(t) and t[k] == "and" else 0
            v3, n3 = _en_two(t, k + a)
            if v3 is not None:
                cur += v3
                k += a + n3
            elif a:
                break
        out.append(str(total + cur))
        i = k
    return out


NUMBERS_EN = [
    (r"\b(\d+)(st|nd|rd|th|s)\b", r"\1"),                # "11th" = "11", "1960s" = "1960"
    (r"\b(\d+)([a-z]+)(\d+)\b", r"\1 \2 \3"),           # "80km50" = "80 km 50"
    (r"\b(\d+)([a-z]+)\b", r"\1 \2"),                   # "70km" = "70 km", "11a" = "11 a"
    (r"\b(\d{1,3}) 000\b", r"\g<1>000"),                 # "10,000" = "10000"
    (r"\b(\d+) point (\d+)", r"\1 \2"),                  # "802.11" = "802 point 11"
    (r"\b(\d+) to (\d+)\b", r"\1 \2"),                  # "10–60" = "10 to 60"
    (r"\b(\d{1,2}) 00\b", r"\1"), (r"\b0(\d)\b", r"\1"),  # "10:00" = "10", "06:30" = "6 30"
    (r"\b([ap]) m\b", r"\1m"),                            # "p.m." = "pm"
    (r"\bkilomet(er|re)s?\b", "km"), (r"\bkm per hour\b", "km h"),
    (r"\bmillimet(er|re)s?\b", "mm"), (r"\bmiles?\b", "mi"), (r"\bper cent\b", "percent"),
    (r"\b(\d{1,2}) (?:of )?(" + "|".join(_EN_MONTHS) + r")\b", r"\2 \1"),  # "15 august" = "august 15"
]


def words(text, lang="it"):
    if lang == "en":
        text = text.replace("%", " percent ")  # norm_words toglie i simboli
        text = " ".join(_en_numbers(norm_words(text)))
        rules = NUMBERS_EN
    else:
        text = " ".join(norm_words(text))
        rules = NUMBERS
    for pattern, new in rules:
        text = re.sub(pattern, new, text)
    return text.split()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("ref")
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--lang", choices=("it", "en"), default="it", help="regole dei numeri")
    p.add_argument("--show", action="store_true", help="elenca gli errori")
    args = p.parse_args()

    ref, owner, size = [], [], []
    for line in open(args.ref, encoding="utf-8"):
        w = words(line, args.lang)
        if w:
            owner += [len(size)] * len(w)
            size.append(len(w))
            ref += w
    n = len(size)
    errors = []
    for name in (args.a, args.b):
        hyp = words(open(name, encoding="utf-8").read(), args.lang)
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
