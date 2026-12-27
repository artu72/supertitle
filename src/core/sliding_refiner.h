// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Seconda passata B: modello offline (Parakeet TDT) su finestra scorrevole con
// "local agreement": l'audio non ancora confermato viene ritrascritto ogni
// step_s secondi; una parola diventa definitiva quando due ipotesi consecutive
// concordano su di essa (prefisso comune). La finestra tiene sempre ctx_s
// secondi di audio già confermato come contesto: su finestre corte Parakeet può
// restituire testo vuoto (visto con 2,9 s di parlato + 0,64 s di zeri).
//
// Il riconoscimento gira in un thread separato (dal vivo non deve fermare il
// flusso veloce); con wait = true il chiamante aspetta ogni risultato (file alla
// massima velocità: risultato riproducibile).
#pragma once

#include <nemo_speech/asr.h>

#include "unk.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class SlidingRefiner {
public:
    struct Word {
        std::string w;
        double s, e;  // secondi, stessa base dei tempi del flusso veloce (audio passato)
    };

    double window_s = 15.0;  // audio massimo ritrascritto
    double step_s = 1.0;     // intervallo tra due trascrizioni
    double trim_s = 8.0;     // oltre questa durata la finestra viene accorciata
    double ctx_s = 4.0;      // audio già confermato tenuto come contesto a sinistra
    static constexpr double kQuietSpan = 8.0;  // senza parole oltre questa durata: è silenzio
    static constexpr double kQuietKeep = 2.0;  // ...e si tengono gli ultimi kQuietKeep secondi
    double compute_s = 0;    // tempo di calcolo totale (nel thread)
    long runs = 0;

    SlidingRefiner(nemo_speech_asr_recognizer* rec, int rate) : rec_(rec), rate_(rate) {
        opts_ = nemo_speech_asr_recognition_options_default();
        opts_.enable_word_time_offsets = true;
        opts_.enable_automatic_punctuation = true;
        opts_.language_code = nullptr;  // Parakeet v3: lingua rilevata da sé
        worker_ = std::thread([this] { loop(); });
    }
    ~SlidingRefiner() {
        {
            std::lock_guard<std::mutex> lk(m_);
            quit_ = true;
        }
        cv_.notify_all();
        worker_.join();
    }

    // Audio passato al motore veloce (stessi blocchi, stessa base dei tempi).
    void append(const float* x, size_t n) {
        buf_.insert(buf_.end(), x, x + n);
        audio_end_ += double(n) / rate_;
    }
    // Il silenzio digitale saltato non entra nella base dei tempi: niente da fare.

    bool busy() const {
        std::lock_guard<std::mutex> lk(m_);
        return job_pending_ || job_running_;
    }
    // Avvia una trascrizione se è il momento (o subito con flush: conferma tutto).
    bool maybe_submit(bool flush, bool wait) {
        if (busy()) {
            if (!wait) return false;
            wait_idle();
        }
        if (!flush && audio_end_ - last_submit_end_ < step_s) return false;
        if (buf_.empty() || audio_end_ <= commit_t_ + 0.05) {
            if (flush) flush_done_ = true;
            return false;
        }
        // Dopo una trascrizione senza parole nuove la finestra comincia più avanti nel contesto
        // (mai oltre il punto confermato): vedi retry_ in apply.
        static constexpr double kShift[] = {0.8, 1.6, 2.4, 3.2, 0.4, 1.2, 2.0, 2.8};
        double shift = retry_ ? kShift[(retry_ - 1) % 8] : 0.0;
        shift = std::min(shift, commit_t_ - buf_start_ - 0.2);
        const size_t skip = shift > 0 ? std::min(buf_.size(), static_cast<size_t>(shift * rate_)) : 0;
        {
            std::lock_guard<std::mutex> lk(m_);
            job_audio_.assign(buf_.begin() + static_cast<long>(skip), buf_.end());
            job_start_ = buf_start_ + double(skip) / rate_;
            job_flush_ = flush;
            job_pending_ = true;
        }
        last_submit_end_ = audio_end_;
        cv_.notify_all();
        if (wait) wait_idle();
        return true;
    }
    void wait_idle() {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait(lk, [this] { return !job_pending_ && !job_running_; });
    }
    // Applica l'ultimo risultato pronto. Ritorna true se qualcosa è cambiato.
    // committed: testo appena confermato (da aggiungere); errore in err.
    bool poll(std::string& committed, std::string& err) {
        std::vector<Word> words;
        double end;
        bool flush;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (!result_ready_) return false;
            result_ready_ = false;
            if (!result_err_.empty()) {
                err = result_err_;
                return true;
            }
            words = std::move(result_words_);
            end = result_end_;
            flush = result_flush_;
        }
        apply(words, end, flush, committed);
        return true;
    }

    // Ipotesi non ancora confermata (per la riga provvisoria) e fin dove arriva.
    const std::vector<Word>& tentative() const { return prev_; }
    double covered_until() const { return covered_; }
    double commit_time() const { return commit_t_; }
    // Punto tolto all'ultima parola confermata, in attesa della parola dopo (vedi apply).
    const std::string& held_stop() const { return stop_; }

private:
    static std::string key(const std::string& w) {
        std::string o;
        for (unsigned char c : w)
            if (std::isalnum(c) || c >= 0x80 || c == '\'') o += static_cast<char>(std::tolower(c));
        return o;
    }

    // Distanza di edit (Levenshtein) tra due chiavi, in byte.
    static size_t edit_distance(const std::string& a, const std::string& b) {
        std::vector<size_t> row(b.size() + 1);
        for (size_t j = 0; j <= b.size(); j++) row[j] = j;
        for (size_t i = 1; i <= a.size(); i++) {
            size_t diag = row[0];
            row[0] = i;
            for (size_t j = 1; j <= b.size(); j++) {
                const size_t up = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1)});
                diag = up;
            }
        }
        return row[b.size()];
    }

    // La stessa parola trascritta in un altro modo (confermata "SWAPO.", poi "suapo."):
    // sovrapposta nel tempo per almeno metà della più corta, al più un carattere diverso
    // su tre. Una ripetizione voluta ("se se", "molto molto") viene dopo, non sopra.
    static bool same_word_respelled(const Word& a, const Word& b) {
        const double shorter = std::min(a.e - a.s, b.e - b.s);
        if (shorter <= 0 || std::min(a.e, b.e) - std::max(a.s, b.s) < shorter / 2) return false;
        const std::string ka = key(a.w), kb = key(b.w);
        const size_t len = std::max(ka.size(), kb.size());
        return len > 0 && 3 * edit_distance(ka, kb) <= len;
    }

    // Punto, ? o ! in fondo a una parola, dopo una lettera o una cifra ("U.S.", "...",
    // "fiume)." restano come sono).
    static bool ends_with_stop(const std::string& w) {
        if (w.size() < 2) return false;
        const char c = w.back();
        if (c != '.' && c != '?' && c != '!') return false;
        const unsigned char before = static_cast<unsigned char>(w[w.size() - 2]);
        return (std::isalnum(before) || before >= 0x80) && w.find('.') >= w.size() - 1;
    }
    // Inizia con una lettera minuscola (ASCII o latina accentata, U+00DF-U+00FF in UTF-8).
    static bool starts_lowercase(const std::string& w) {
        if (w.empty()) return false;
        const unsigned char c = static_cast<unsigned char>(w[0]);
        if (c < 0x80) return std::islower(c);
        return c == 0xC3 && w.size() > 1 && static_cast<unsigned char>(w[1]) >= 0x9F;
    }

    void apply(const std::vector<Word>& all, double end, bool flush, std::string& committed) {
        // solo le parole oltre il punto confermato (centro della parola); niente raffiche di tre o
        // più parole nello stesso istante (sul brusio Parakeet ne emette fino a 10 per fotogramma:
        // non è parlato)
        auto burst = [&all](const Word& w) {
            int n = 0;
            for (const auto& o : all) n += std::abs(o.s - w.s) < 1e-3 && std::abs(o.e - w.e) < 1e-3;
            return n >= 3;
        };
        std::vector<Word> hyp;
        for (const auto& w : all)
            if ((w.s + w.e) / 2 > commit_t_ && !burst(w)) hyp.push_back(w);
        // Con un contesto diverso i tempi di una parola si spostano un po': l'ultima
        // parola confermata può ricomparire oltre commit_t_. Se l'ipotesi inizia con
        // le ultime 1-3 parole confermate, e vicino al punto di conferma, scartarle.
        bool dropped = false;
        for (size_t n = std::min<size_t>(3, std::min(hyp.size(), last_.size())); n > 0; n--) {
            if (hyp[0].s > commit_t_ + 0.5) break;
            bool same = true;
            for (size_t i = 0; i < n && same; i++) same = key(last_[last_.size() - n + i].w) == key(hyp[i].w);
            if (same) {
                hyp.erase(hyp.begin(), hyp.begin() + static_cast<long>(n));
                dropped = true;
                break;
            }
        }
        // ...e se ricompare scritta in un altro modo, sovrapposta all'ultima confermata.
        if (!dropped && !hyp.empty() && !last_.empty() && same_word_respelled(last_.back(), hyp[0]))
            hyp.erase(hyp.begin());
        // L'ipotesi precedente oltre il punto confermato (che può essere avanzato a forza).
        while (!prev_.empty() && (prev_[0].s + prev_[0].e) / 2 <= commit_t_) prev_.erase(prev_.begin());
        // Parakeet v3, su certe finestre, salta frasi intere o non restituisce nulla, anche col
        // parlato chiaro: basta spostare la finestra di 0,4 s perché cambi (segnalato anche a monte,
        // parakeet-tdt-0.6b-v3 discussioni 12 e 42). Il caso più comune: la finestra comincia nel
        // contesto già confermato, Parakeet trascrive la frase del contesto e si ferma lì. Senza
        // rimedio la frase non concordava mai e il punto confermato passava oltre.
        // - Dopo una trascrizione senza parole nuove (con oltre 1 s non confermato) la successiva
        //   comincia più avanti nel contesto (retry_, maybe_submit). Una finestra spostata che trova
        //   parole nuove resta dov'è finché non si conferma qualcosa: la trascrizione dopo, che deve
        //   concordare, vede lo stesso audio (tornando indietro saltava di nuovo la frase).
        // - Un'ipotesi vuota non cancella quella precedente.
        // Una parola resta confermata solo da due trascrizioni concordi: tenere anche quelle sparite
        // dalla trascrizione nuova (provato) recuperava qualche parola ma confermava il brusio.
        const bool no_new = hyp.empty();
        size_t agree = 0;
        const bool lost_all = !flush && no_new && !prev_.empty();
        if (lost_all) hyp = prev_;
        else
            while (agree < hyp.size() && agree < prev_.size() && key(hyp[agree].w) == key(prev_[agree].w))
                agree++;
        if (flush) {
            // Pausa o fine: conferma tutto. Se il modello ha restituito meno della
            // precedente ipotesi (anche nulla), tiene quella.
            if (hyp.size() < prev_.size()) hyp = prev_;
            agree = hyp.size();
        } else {
            if (lost_all) agree = 0;
            // finestra piena senza accordo: conferma comunque le parole lontane dalla fine
            if (agree == 0 && end - buf_start_ > window_s) {
                while (agree < hyp.size() && hyp[agree].e < end - 4.0) agree++;
            }
        }
        if (flush || agree > 0) retry_ = 0;
        else if (no_new && end - commit_t_ > 1.0) retry_++;
        // Niente parole oltre il punto confermato (rumore, musica, microfono in una stanza
        // silenziosa: niente zeri esatti, quindi niente pause): senza questo la finestra
        // crescerebbe senza limite e ogni trascrizione costerebbe sempre di più.
        // - due ipotesi vuote di fila su oltre kQuietSpan secondi non confermati: il punto
        //   confermato avanza fino a kQuietKeep dalla fine (su finestre corte Parakeet a volte
        //   restituisce testo vuoto anche col parlato: senza la soglia si perdevano parole);
        // - finestra comunque oltre window_s: avanza fino alla prima parola non confermata
        //   (al massimo a 4 s dalla fine).
        double advance = commit_t_;
        if (!flush && hyp.empty() && prev_.empty() && end - commit_t_ > kQuietSpan) advance = end - kQuietKeep;
        if (!flush && end - buf_start_ > window_s) {
            double first = end - 4.0;
            if (agree < hyp.size()) first = std::min(first, hyp[agree].s);
            advance = std::max(advance, first);
        }
        // Due ipotesi che finiscono sulla stessa pausa breve chiudono l'ultima parola con un
        // punto anche se la frase prosegue ("dal Congresso." / "a partire dall'anno…"): il
        // punto dell'ultima parola dell'ipotesi resta da parte (stop_, intanto mostrato nella
        // riga provvisoria) e lo decide la parola confermata dopo: in minuscolo la frase
        // prosegue e il punto cade, altrimenti torna (in testa a committed, da attaccare alla
        // parola prima). La maiuscola di una parola non ancora confermata è meno affidabile
        // (provato: un punto sbagliato in più e due giusti persi su it40). Pausa vera o fine:
        // il punto resta.
        for (size_t i = 0; i < agree; i++) {
            std::string w = hyp[i].w;
            if (i == 0 && !stop_.empty()) {
                if (!starts_lowercase(w)) committed = stop_;
                stop_.clear();
            }
            if (!flush && i + 1 == hyp.size() && ends_with_stop(w)) {
                stop_ = w.substr(w.size() - 1);
                w.pop_back();
            }
            if (!committed.empty()) committed += ' ';
            committed += w;
            commit_t_ = std::max(commit_t_, hyp[i].e);
            last_.push_back(hyp[i]);
            if (last_.size() > 3) last_.erase(last_.begin());
        }
        prev_.assign(hyp.begin() + static_cast<long>(agree), hyp.end());
        if (advance > commit_t_) commit_t_ = advance;
        covered_ = end;
        if (flush) {
            // pausa o fine: tutto confermato; l'audio fino a end resta solo come contesto
            if (!stop_.empty()) committed.insert(0, stop_);  // nessuna parola dopo il punto
            stop_.clear();
            commit_t_ = std::max(commit_t_, end);
            prev_.clear();
            flush_done_ = true;
        }
        // accorcia la finestra oltre trim_s, tenendo ctx_s secondi prima di commit_t_
        if (audio_end_ - buf_start_ > trim_s && commit_t_ - ctx_s > buf_start_) cut(commit_t_ - ctx_s);
    }

    void cut(double t) {
        const double off = std::min(t, audio_end_) - buf_start_;
        const size_t n = std::min(buf_.size(), static_cast<size_t>(std::max(0.0, off) * rate_));
        buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(n));
        buf_start_ += double(n) / rate_;
    }

    void loop() {
        for (;;) {
            std::vector<float> audio;
            double start;
            bool flush;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return quit_ || job_pending_; });
                if (quit_) return;
                audio.swap(job_audio_);
                start = job_start_;
                flush = job_flush_;
                job_pending_ = false;
                job_running_ = true;
            }
            std::vector<Word> words;
            std::string err;
            const auto t0 = std::chrono::steady_clock::now();
            nemo_speech_asr_result* res = nullptr;
            if (nemo_speech_asr_recognize_f32(rec_, &opts_, audio.data(), audio.size(), rate_, &res) !=
                    NEMO_SPEECH_ASR_OK || !res) {
                const char* e = nemo_speech_asr_last_error();
                err = e && *e ? e : "recognition failed";
            } else {
                const size_t n = nemo_speech_asr_result_word_count(res, 0);
                for (size_t i = 0; i < n; i++) {
                    const char* t = nemo_speech_asr_result_word_text(res, 0, i);
                    std::string w = t ? t : "";
                    lc::strip_unk(w);
                    if (w.empty()) continue;
                    words.push_back({std::move(w), start + nemo_speech_asr_result_word_start_time(res, 0, i) / 1000.0,
                                     start + nemo_speech_asr_result_word_end_time(res, 0, i) / 1000.0});
                }
                nemo_speech_asr_result_destroy(res);
            }
            const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            {
                std::lock_guard<std::mutex> lk(m_);
                compute_s += dt;
                runs++;
                result_words_ = std::move(words);
                result_end_ = start + double(audio.size()) / rate_;
                result_flush_ = flush;
                result_err_ = err;
                result_ready_ = true;
                job_running_ = false;
            }
            cv_.notify_all();
        }
    }

    nemo_speech_asr_recognizer* rec_;
    int rate_;
    nemo_speech_asr_recognition_options opts_{};

    // stato del thread principale
    std::vector<float> buf_;      // audio non ancora confermato (da buf_start_)
    double buf_start_ = 0, audio_end_ = 0, last_submit_end_ = 0;
    double commit_t_ = 0, covered_ = 0;
    std::vector<Word> prev_;      // ipotesi precedente oltre commit_t_
    std::vector<Word> last_;      // ultime parole confermate (per i doppioni al confine)
    std::string stop_;            // punto tolto all'ultima parola confermata, in attesa
    unsigned retry_ = 0;          // trascrizioni senza parole nuove dall'ultima conferma
    bool flush_done_ = false;

    // scambio con il thread
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::thread worker_;
    bool quit_ = false, job_pending_ = false, job_running_ = false, job_flush_ = false;
    std::vector<float> job_audio_;
    double job_start_ = 0;
    bool result_ready_ = false, result_flush_ = false;
    std::vector<Word> result_words_;
    double result_end_ = 0;
    std::string result_err_;
};
