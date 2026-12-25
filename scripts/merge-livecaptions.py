#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Rebuild the full transcript from capture-livecaptions.ps1 output.

Live Captions shows a scrolling text: old words leave from the top while the
last ones are still being revised. A word is final when it scrolls away.

Usage: merge-livecaptions.py windows.jsonl > windows.txt
"""
import json
import sys
from difflib import SequenceMatcher


def key(word):
    return "".join(c for c in word.lower() if c.isalnum())


def scroll(a, b):
    """How many words of a left from the top to get b (None: the box was cleared)."""
    if len(a) > 5 and len(b) < len(a) / 2:
        tail = a[len(a) - len(b):]
        same = sum(x == y for x, y in zip(tail, b))
        return len(a) - len(b) if len(b) > 2 and same * 2 > len(b) else None
    m = SequenceMatcher(None, a, b, autojunk=False).find_longest_match(0, len(a), 0, len(b))
    if m.size >= 3 or (m.size and m.a == m.b):
        return m.a - m.b
    return 0 if len(a) <= 5 else None           # only a few words, all revised


def merge(snapshots):
    done, current, breaks = [], [], 0
    for text in snapshots:
        new = text.split()
        if not new:
            continue
        b = [key(w) for w in new]
        shift = scroll([key(w) for w in current], b)
        if shift is None:
            done += current
            breaks += 1
        elif shift > 0:                         # words scrolled away
            done += current[:shift]
        elif shift < 0 and [key(w) for w in done[shift:]] == b[:-shift]:
            del done[shift:]                    # older words shown again
        current = new
    return done + current, breaks


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="utf-8-sig") as f:
        entries = [json.loads(line) for line in f if line.strip()]
    words, breaks = merge(e["text"] for e in entries)
    print(" ".join(words))
    print(f"{len(entries)} snapshots, {len(words)} words, {breaks} breaks", file=sys.stderr)


if __name__ == "__main__":
    main()
