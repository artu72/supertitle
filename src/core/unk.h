// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
#pragma once

#include <string>

namespace lc {

// Toglie il token "<unk>" (carattere fuori dal vocabolario del modello) dal testo del motore,
// poi gli spazi doppi e quelli ai bordi. NeMo-Speech.cpp fino alla v0.3.1 lo toglieva insieme ai
// tag di lingua; dalla v0.4.0 resta nel testo ("generali<unk> una" al posto dei due punti).
inline void strip_unk(std::string& t) {
    static const std::string unk = "<unk>";
    size_t p = t.find(unk);
    if (p == std::string::npos) return;
    do {
        t.erase(p, unk.size());
        p = t.find(unk, p);
    } while (p != std::string::npos);
    std::string out;
    out.reserve(t.size());
    for (char c : t)
        if (c != ' ' || (!out.empty() && out.back() != ' ')) out += c;
    if (!out.empty() && out.back() == ' ') out.pop_back();
    t = std::move(out);
}

}  // namespace lc
