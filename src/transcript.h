// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Trascrizione di una sessione di sottotitoli: un file .srt (righe con i tempi dall'inizio della
// sessione) e un .txt (solo il testo), "Supertitle AAAA-MM-GG HH-MM-SS.{srt,txt}" nella cartella
// scelta. I file nascono alla prima riga (niente file vuoti) e sono svuotati su disco a ogni riga.
// Tempi di una riga: dalla comparsa del suo testo nella riga provvisoria a quando diventa
// definitiva. Chiamabile da più thread.

#pragma once

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>

namespace lc {

class Transcript {
public:
    using Log = void (*)(const std::string&);

    explicit Transcript(Log log) : log_(log) {}
    ~Transcript() { end(); }

    /** Nuova sessione; dir vuota = trascrizione spenta. */
    void begin(const std::string& dir) {
        std::lock_guard<std::mutex> lk(mu_);
        close_files();
        dir_ = dir;
        failed_ = false;
        t0_ = Clock::now();
        started_ = std::time(nullptr);
        n_ = 0;
        prev_end_ = 0;
        line_start_ = -1;
    }

    void partial(const std::string& text) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!dir_.empty() && line_start_ < 0 && !text.empty()) line_start_ = now();
    }

    void line(const std::string& text) {
        std::lock_guard<std::mutex> lk(mu_);
        if (dir_.empty() || failed_ || text.empty()) return;
        if (!srt_ && !open_files()) return;
        const double end = now();
        double start = line_start_ >= 0 ? line_start_ : end - kMinDuration;
        start = std::max(prev_end_, std::min(start, end - kMinDuration));
        start = std::max(0.0, start);
        std::fprintf(srt_, "%d\n%s --> %s\n%s\n\n", ++n_, stamp(start).c_str(), stamp(end).c_str(), text.c_str());
        std::fprintf(txt_, "%s\n", text.c_str());
        std::fflush(srt_);
        std::fflush(txt_);
        prev_end_ = end;
        line_start_ = -1;
    }

    /** Fine della sessione (dopo l'ultima riga). */
    void end() {
        std::lock_guard<std::mutex> lk(mu_);
        if (srt_) log_("[supertitled] transcript saved: " + base_ + ".{srt,txt}, " + std::to_string(n_) + " lines\n");
        close_files();
        dir_.clear();
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr double kMinDuration = 1.0;  // durata minima di una riga nel .srt (s)

    double now() const { return std::chrono::duration<double>(Clock::now() - t0_).count(); }

    static std::string stamp(double s) {
        const long ms = std::lround(s * 1000.0);
        char b[32];
        std::snprintf(b, sizeof b, "%02ld:%02ld:%02ld,%03ld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
        return b;
    }

    // Crea la cartella e i due file, senza sovrascrivere: "… (2)" se il nome esiste già.
    bool open_files() {
        if (g_mkdir_with_parents(dir_.c_str(), 0755) != 0) return fail("cannot create " + dir_);
        char date[32];
        std::tm tm{};
        localtime_r(&started_, &tm);
        std::strftime(date, sizeof date, "%Y-%m-%d %H-%M-%S", &tm);
        for (int i = 1; i < 100; i++) {
            std::string base = dir_ + "/Supertitle " + date;
            if (i > 1) base += " (" + std::to_string(i) + ")";
            FILE* s = std::fopen((base + ".srt").c_str(), "wx");
            if (!s) {
                if (errno == EEXIST) continue;
                return fail(base + ".srt: " + std::strerror(errno));
            }
            FILE* t = std::fopen((base + ".txt").c_str(), "wx");
            if (!t) {
                const int e = errno;
                std::fclose(s);
                g_remove((base + ".srt").c_str());
                if (e == EEXIST) continue;
                return fail(base + ".txt: " + std::strerror(e));
            }
            srt_ = s;
            txt_ = t;
            base_ = base;
            return true;
        }
        return fail("too many transcripts with the same name in " + dir_);
    }

    bool fail(const std::string& why) {
        log_("[supertitled] transcript disabled for this session: " + why + "\n");
        failed_ = true;
        return false;
    }

    void close_files() {
        if (srt_) std::fclose(srt_);
        if (txt_) std::fclose(txt_);
        srt_ = txt_ = nullptr;
    }

    Log log_;
    std::mutex mu_;
    std::string dir_, base_;
    bool failed_ = false;
    FILE* srt_ = nullptr;
    FILE* txt_ = nullptr;
    Clock::time_point t0_;
    std::time_t started_ = 0;
    int n_ = 0;
    double prev_end_ = 0, line_start_ = -1;
};

}  // namespace lc
