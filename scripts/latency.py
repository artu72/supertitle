#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Ritardo per parola dal registro --jsonl di lc-stream rispetto a tempi di riferimento.

  latency.py eventi.jsonl riferimento.json [--play-epoch E] [--max-time S]

riferimento.json: uscita di `nemo-speech transcribe --word-times -f json` sullo stesso file
(campo words: word, start, end in secondi dall'inizio del file).

--play-epoch: ora assoluta (date +%s.%N) in cui è partita la riproduzione del file
(prova end-to-end con pw-play). Senza, si usa l'avvio di lc-stream (file con --realtime).

Ritardo di una parola = istante (assoluto) in cui compare - (inizio riproduzione + fine
della parola nel riferimento). Due misure:
- provvisorio: la parola assume la sua forma finale nel flusso veloce (eventi partial/final);
- corretto: la parola confermata dalla seconda passata Parakeet compare corretta nella riga
  provvisoria (eventi r-commit);
- a capo: la parola esce in una riga stampata (eventi line), cioè a fine frase.
Le parole vengono abbinate al riferimento per allineamento (solo le coppie uguali).
"""
import argparse
import difflib
import json
import re
import statistics as st


def key(w):
    return re.sub(r"[^\w']", "", w.lower())


def fast_words(ev):
    """Parole del flusso veloce con l'istante t in cui assumono la forma finale."""
    done, first, cur = [], [], []
    for e in ev:
        if e["ev"] not in ("partial", "final"):
            continue
        w = e["text"].split()
        base = len(done)
        for i in range(len(cur), len(w)):
            first.append(e["t"])
        for i in range(min(len(cur), len(w))):
            if cur[i] != w[i]:
                first[base + i] = e["t"]
        del first[base + len(w):]
        cur = w
        if e["ev"] == "final":
            done += w
            cur = []
    return done + cur, first


def event_words(ev, kind):
    words, times = [], []
    for e in ev:
        if e["ev"] == kind:
            for w in e["text"].split():
                words.append(w)
                times.append(e["t"])
    return words, times


def lat(words, times, ref, t_epoch, play_epoch, max_time):
    sm = difflib.SequenceMatcher(a=[key(w) for w in words], b=[key(r["word"]) for r in ref], autojunk=False)
    out = []
    for blk in sm.get_matching_blocks():
        for k in range(blk.size):
            r = ref[blk.b + k]
            if max_time and r["end"] > max_time:
                continue
            out.append(t_epoch + times[blk.a + k] - (play_epoch + r["end"]))
    return out


def summary(name, v):
    if not v:
        return f"{name}: nessuna parola abbinata"
    s = sorted(v)
    q = lambda f: s[min(len(s) - 1, int(f * len(s)))]
    return (f"{name}: mediana {st.median(s):.2f} s, p90 {q(.9):.2f}, p95 {q(.95):.2f}, "
            f"min {s[0]:.2f}, max {s[-1]:.2f} ({len(s)} parole)")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("events")
    p.add_argument("ref")
    p.add_argument("--play-epoch", type=float)
    p.add_argument("--max-time", type=float, default=0, help="ignora le parole che finiscono dopo S secondi")
    a = p.parse_args()
    ev = [json.loads(l) for l in open(a.events)]
    start = next(e["epoch"] for e in ev if e["ev"] == "start")
    play = a.play_epoch if a.play_epoch else start
    ref = json.load(open(a.ref))["words"]
    fw, ft = fast_words(ev)
    print(summary("provvisorio", lat(fw, ft, ref, start, play, a.max_time)))
    cw, ct = event_words(ev, "r-commit")
    if cw:
        print(summary("corretto   ", lat(cw, ct, ref, start, play, a.max_time)))
    lw, lt = event_words(ev, "line")
    print(summary("a capo     ", lat(lw, lt, ref, start, play, a.max_time)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
