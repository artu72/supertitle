// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Somma di più flussi audio (stesso formato: float mono, stessa frequenza) che arrivano a
// pezzi da pipe diverse, a blocchi di lunghezza fissa. Usato da supertitled per unire l'audio
// di sistema e il microfono ripulito dall'eco; con un solo flusso passa i blocchi così come sono.
//
// - Un blocco esce quando tutti i flussi attivi ne hanno uno; un flusso è attivo se ha mandato
//   dati negli ultimi stall_us (un flusso fermo o non ancora partito non blocca gli altri; i suoi
//   campioni in attesa entrano comunque nella somma).
// - Se un flusso attivo resta avanti agli altri di oltre realign campioni (orologi diversi), i
//   suoi campioni più vecchi in eccesso vengono scartati: il ritardo non cresce nel tempo.
// Non è thread-safe.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lc {

class Mixer {
public:
    Mixer(size_t inputs, size_t block, size_t realign, int64_t stall_us)
        : q_(inputs), last_(inputs, kNever), block_(block), realign_(realign), stall_us_(stall_us) {}

    void add(size_t k, const float* x, size_t n, int64_t now_us) {
        if (!n) return;
        q_[k].insert(q_[k].end(), x, x + n);
        last_[k] = now_us;
    }

    // Prossimo blocco (block campioni) in out; false se non è ancora pronto.
    bool next(float* out, int64_t now_us) {
        size_t lo = SIZE_MAX, hi = 0;
        for (size_t k = 0; k < q_.size(); k++) {
            if (!active(k, now_us)) continue;
            lo = std::min(lo, q_[k].size());
            hi = std::max(hi, q_[k].size());
        }
        if (hi == 0 && lo == SIZE_MAX) return false;  // nessun flusso attivo
        if (hi - lo > realign_) {
            for (size_t k = 0; k < q_.size(); k++) {
                if (!active(k, now_us) || q_[k].size() <= lo) continue;
                dropped_ += q_[k].size() - lo;
                q_[k].erase(q_[k].begin(), q_[k].begin() + static_cast<std::ptrdiff_t>(q_[k].size() - lo));
            }
            hi = lo;
        }
        if (lo < block_) return false;
        take(out, block_);
        return true;
    }

    // Alla fine: somma di quanto resta (al più max campioni); restituisce quanti.
    size_t rest(float* out, size_t max) {
        size_t n = 0;
        for (const auto& q : q_) n = std::max(n, q.size());
        n = std::min(n, max);
        take(out, n);
        return n;
    }

    size_t dropped() const { return dropped_; }  // campioni scartati per riallineare

private:
    static constexpr int64_t kNever = INT64_MIN;

    bool active(size_t k, int64_t now_us) const {
        return last_[k] != kNever && now_us - last_[k] <= stall_us_;
    }

    void take(float* out, size_t n) {
        std::fill(out, out + n, 0.0f);
        for (auto& q : q_) {
            const size_t m = std::min(n, q.size());
            for (size_t i = 0; i < m; i++) out[i] += q[i];
            q.erase(q.begin(), q.begin() + static_cast<std::ptrdiff_t>(m));
        }
    }

    std::vector<std::vector<float>> q_;
    std::vector<int64_t> last_;
    size_t block_, realign_;
    int64_t stall_us_;
    size_t dropped_ = 0;
};

}  // namespace lc
