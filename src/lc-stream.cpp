// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// lc-stream: sottotitoli in tempo reale con NeMo-Speech.cpp (C ABI nemo_speech_asr_*).
//
// Ingresso: file WAV (PCM16 o float32, qualsiasi frequenza/canali) oppure "-" =
// stdin con float32le mono 16 kHz grezzo (es. da pw-record --raw).
// Uscita: su terminale il testo provvisorio riscrive la riga corrente e ogni
// frase definitiva va a capo; se stdout non è un terminale escono solo le frasi
// definitive. Con --jsonl FILE ogni evento viene registrato con i tempi.
//
// Il lavoro vero (modelli, seconda passata, silenzio, righe) è in
// src/core/captioner.cpp; qui ci sono solo opzioni, ingresso e uscita.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <memory>
#include <vector>

#include <sys/ioctl.h>
#include <unistd.h>

#include "core/captioner.h"
#include "nemo_speech/asr.h"

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop.store(true); }

double secs_since(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

// ---------------------------------------------------------------- opzioni

struct Args {
    std::string input;
    std::string model = "models/nemotron-3.5-asr-streaming-0.6b.q8_0.gguf";
    std::string device = "cpu";
    std::string language = "it-IT";
    int latency_ms = 160;
    bool realtime = false;       // per i file: alimenta a velocità reale
    int block_ms = 80;           // dimensione dei blocchi passati al motore
    int silence_flush_ms = 640;  // zeri passati prima di sospendere l'alimentazione
    bool silence_gate = true;
    bool quiet_gate = false;     // pause anche dal livello (microfono)
    int refine_ms = 0;           // seconda passata A: secondo stream a latenza maggiore (0 = no)
    bool refine_pk = false;      // seconda passata B: Parakeet su finestra scorrevole
    std::string refine_model = "models/parakeet-tdt-0.6b-v3.q8_0.gguf";
    double pk_step = 1.0, pk_window = 15.0;
    std::string refine_device;   // vuoto = come --device
    bool endpointing = false;    // fine enunciato automatica del motore (solo per prove, issue #48)
    size_t soft_chars = 120;     // oltre: chiude la frase alla prima , ; :
    size_t hard_chars = 220;     // oltre: chiude comunque
    std::string jsonl;
    bool quiet = false;
};

void usage(const char* argv0) {
    std::fprintf(stderr,
        "Usage: %s INPUT [options]\n"
        "  INPUT                 WAV file, or - for float32le mono 16 kHz from stdin\n"
        "  -m, --model PATH      GGUF (default: models/nemotron-3.5-asr-streaming-0.6b.q8_0.gguf)\n"
        "  -d, --device DEV      cpu | vulkan[:N] (default: cpu)\n"
        "  -l, --language CODE   it-IT, en-US, ... or auto (default it-IT)\n"
        "  --latency MS          80 | 160 | 320 | 560 | 1120 (default 160)\n"
        "  --realtime            feed the WAV file at real-time speed (default: as fast as possible)\n"
        "  --block-ms MS         blocks passed to the engine (default 80)\n"
        "  --no-silence-gate     also pass long runs of digital silence to the engine\n"
        "  --quiet-gate          also detect pauses from the signal level (microphone input)\n"
        "  --silence-flush-ms MS zeros passed before pausing (default 640)\n"
        "  --refine MS           second pass: second stream with latency MS (e.g. 1120);\n"
        "                        final lines come from it, the fast stream only fills\n"
        "                        the tail of the provisional line\n"
        "  --refine parakeet     second pass B: Parakeet on a sliding window\n"
        "  --refine-model PATH   GGUF for B (default models/parakeet-tdt-0.6b-v3.q8_0.gguf)\n"
        "  --refine-device DEV   second pass device (default: same as --device)\n"
        "  --pk-step S           B: re-transcribe every S seconds (default 1)\n"
        "  --pk-window S         B: maximum window in seconds (default 15)\n"
        "  --endpointing         enable the engine's automatic end of utterance (testing, issue #48)\n"
        "  --soft-chars N        end the sentence at , ; : beyond N characters (default 120)\n"
        "  --hard-chars N        end the sentence beyond N characters (default 220)\n"
        "  --jsonl FILE          log events with timestamps\n"
        "  -q, --quiet           no status messages on stderr\n",
        argv0);
}

bool parse_args(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; i++) {
        std::string s = argv[i];
        auto val = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (s == "-h" || s == "--help") { usage(argv[0]); std::exit(0); }
        else if (s == "-m" || s == "--model") a.model = val("--model");
        else if (s == "-d" || s == "--device") a.device = val("--device");
        else if (s == "-l" || s == "--language") a.language = val("--language");
        else if (s == "--latency") a.latency_ms = std::atoi(val("--latency"));
        else if (s == "--realtime") a.realtime = true;
        else if (s == "--block-ms") a.block_ms = std::atoi(val("--block-ms"));
        else if (s == "--no-silence-gate") a.silence_gate = false;
        else if (s == "--quiet-gate") a.quiet_gate = true;
        else if (s == "--refine") {
            const std::string v = val("--refine");
            if (v == "parakeet") a.refine_pk = true;
            else a.refine_ms = std::atoi(v.c_str());
        }
        else if (s == "--refine-model") a.refine_model = val("--refine-model");
        else if (s == "--refine-device") a.refine_device = val("--refine-device");
        else if (s == "--pk-step") a.pk_step = std::atof(val("--pk-step"));
        else if (s == "--pk-window") a.pk_window = std::atof(val("--pk-window"));
        else if (s == "--endpointing") a.endpointing = true;
        else if (s == "--silence-flush-ms") a.silence_flush_ms = std::atoi(val("--silence-flush-ms"));
        else if (s == "--soft-chars") a.soft_chars = std::strtoul(val("--soft-chars"), nullptr, 10);
        else if (s == "--hard-chars") a.hard_chars = std::strtoul(val("--hard-chars"), nullptr, 10);
        else if (s == "--jsonl") a.jsonl = val("--jsonl");
        else if (s == "-q" || s == "--quiet") a.quiet = true;
        else if (!s.empty() && s[0] == '-' && s != "-") {
            std::fprintf(stderr, "unknown option: %s\n", s.c_str());
            return false;
        } else if (a.input.empty()) a.input = s;
        else { std::fprintf(stderr, "input already given: %s\n", s.c_str()); return false; }
    }
    if (a.input.empty()) return false;
    if (a.block_ms < 10) a.block_ms = 10;
    return true;
}

// ---------------------------------------------------------------- WAV

bool read_wav(const std::string& path, std::vector<float>& out, int& rate, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open the file"; return false; }
    std::vector<uint8_t> b;
    uint8_t tmp[1 << 16];
    size_t n;
    while ((n = std::fread(tmp, 1, sizeof tmp, f)) > 0) b.insert(b.end(), tmp, tmp + n);
    std::fclose(f);
    auto u16 = [&](size_t o) { uint16_t v; std::memcpy(&v, &b[o], 2); return v; };
    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &b[o], 4); return v; };
    if (b.size() < 12 || std::memcmp(&b[0], "RIFF", 4) || std::memcmp(&b[8], "WAVE", 4)) {
        err = "not a RIFF/WAVE file";
        return false;
    }
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t sr = 0;
    size_t data = 0, data_len = 0;
    for (size_t o = 12; o + 8 <= b.size();) {
        const uint32_t len = u32(o + 4);
        const size_t body = o + 8;
        if (!std::memcmp(&b[o], "fmt ", 4) && len >= 16 && body + 16 <= b.size()) {
            fmt = u16(body);
            ch = u16(body + 2);
            sr = u32(body + 4);
            bits = u16(body + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = u16(body + 24);  // WAVE_FORMAT_EXTENSIBLE
        } else if (!std::memcmp(&b[o], "data", 4)) {
            data = body;
            data_len = std::min<size_t>(len, b.size() - body);
            break;
        }
        o = body + len + (len & 1);
    }
    if (!data || !ch || !sr) { err = "incomplete WAV header"; return false; }
    const bool pcm16 = fmt == 1 && bits == 16, f32 = fmt == 3 && bits == 32;
    if (!pcm16 && !f32) { err = "unsupported format (PCM16 or float32 required)"; return false; }
    const size_t bps = bits / 8, frames = data_len / (bps * ch);
    out.assign(frames, 0.0f);
    for (size_t i = 0; i < frames; i++) {
        float acc = 0;
        for (size_t c = 0; c < ch; c++) {
            const uint8_t* p = &b[data + (i * ch + c) * bps];
            if (pcm16) { int16_t v; std::memcpy(&v, p, 2); acc += v / 32768.0f; }
            else { float v; std::memcpy(&v, p, 4); acc += v; }
        }
        out[i] = acc / ch;
    }
    rate = static_cast<int>(sr);
    return true;
}

// ---------------------------------------------------------------- sorgente audio

// Coda tra il thread che legge (stdin o file) e il ciclo principale.
struct AudioQueue {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<float> buf;
    bool eof = false;

    void put(const float* p, size_t n) {
        { std::lock_guard<std::mutex> l(mu); buf.insert(buf.end(), p, p + n); }
        cv.notify_one();
    }
    void close() {
        { std::lock_guard<std::mutex> l(mu); eof = true; }
        cv.notify_one();
    }
    // Estrae esattamente n campioni (meno solo a fine flusso). false = finito.
    bool take(std::vector<float>& out, size_t n, bool& at_eof) {
        std::unique_lock<std::mutex> l(mu);
        cv.wait_for(l, std::chrono::milliseconds(50), [&] { return buf.size() >= n || eof; });
        at_eof = eof && buf.size() <= n;
        const size_t k = (buf.size() >= n) ? n : (eof ? buf.size() : 0);
        out.assign(buf.begin(), buf.begin() + k);
        buf.erase(buf.begin(), buf.begin() + k);
        return !(eof && buf.empty() && k == 0);
    }
};

void stdin_reader(AudioQueue& q) {
    std::vector<float> tmp(1600);  // 100 ms
    std::vector<uint8_t> raw(tmp.size() * 4);
    size_t carry = 0;
    while (!g_stop.load()) {
        const ssize_t r = ::read(STDIN_FILENO, raw.data() + carry, raw.size() - carry);
        if (r <= 0) break;
        const size_t have = carry + static_cast<size_t>(r), nf = have / 4;
        std::memcpy(tmp.data(), raw.data(), nf * 4);
        q.put(tmp.data(), nf);
        carry = have - nf * 4;
        std::memmove(raw.data(), raw.data() + nf * 4, carry);
    }
    q.close();
}

void file_feeder(AudioQueue& q, const std::vector<float>& s, int rate, bool realtime) {
    const size_t step = static_cast<size_t>(rate) / 50;  // 20 ms
    const auto t0 = Clock::now();
    for (size_t i = 0; i < s.size() && !g_stop.load(); i += step) {
        if (realtime) {
            std::this_thread::sleep_until(t0 + std::chrono::duration_cast<Clock::duration>(
                                                   std::chrono::duration<double>(double(i) / rate)));
        }
        q.put(s.data() + i, std::min(step, s.size() - i));
    }
    q.close();
}

// ---------------------------------------------------------------- uscita

struct Display {
    bool tty = false;
    int cols = 80;
    bool line_dirty = false;

    void init() {
        tty = isatty(STDOUT_FILENO);
        winsize ws{};
        if (tty && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) cols = ws.ws_col;
    }
    // Coda di s che sta in w colonne (conta i code point UTF-8).
    static std::string tail_fit(const std::string& s, int w) {
        size_t cps = 0;
        for (unsigned char c : s) cps += (c & 0xC0) != 0x80;
        if (static_cast<int>(cps) <= w) return s;
        size_t skip = cps - static_cast<size_t>(w - 1), i = 0, seen = 0;
        for (; i < s.size(); i++) {
            if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
                if (seen == skip) break;
                seen++;
            }
        }
        return "…" + s.substr(i);
    }
    void partial(const std::string& text) {
        if (!tty) return;
        std::printf("\r\033[K%s", tail_fit(text, cols - 1).c_str());
        std::fflush(stdout);
        line_dirty = true;
    }
    void final_(const std::string& text) {
        if (tty) std::printf("\r\033[K");
        if (!text.empty()) std::printf("%s\n", text.c_str());
        else if (tty && line_dirty) std::printf("\r\033[K");
        std::fflush(stdout);
        line_dirty = false;
    }
};

std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += static_cast<char>(c);
        }
    }
    return o;
}

}  // namespace

// ---------------------------------------------------------------- main

int main(int argc, char** argv) {
    Args a;
    if (!parse_args(argc, argv, a)) { usage(argv[0]); return 2; }
    auto logf = [&](const char* fmt, auto... xs) {
        if (!a.quiet) std::fprintf(stderr, fmt, xs...);
    };

    // Audio da file: caricato prima del modello per fallire subito.
    std::vector<float> file_audio;
    int rate = 16000;
    const bool from_stdin = a.input == "-";
    if (!from_stdin) {
        std::string err;
        if (!read_wav(a.input, file_audio, rate, err)) {
            std::fprintf(stderr, "%s: %s\n", a.input.c_str(), err.c_str());
            return 2;
        }
    }
    if (lc::right_context_for(a.latency_ms) < -1) { std::fprintf(stderr, "invalid latency: %d\n", a.latency_ms); return 2; }
    if (a.refine_ms && lc::right_context_for(a.refine_ms) < -1) { std::fprintf(stderr, "invalid --refine latency: %d\n", a.refine_ms); return 2; }
    if (lc::gpu_for(a.device) < -1) { std::fprintf(stderr, "invalid device: %s\n", a.device.c_str()); return 2; }
    if (!a.refine_device.empty() && lc::gpu_for(a.refine_device) < -1) { std::fprintf(stderr, "invalid device: %s\n", a.refine_device.c_str()); return 2; }

    FILE* jl = nullptr;
    if (!a.jsonl.empty() && !(jl = std::fopen(a.jsonl.c_str(), "w"))) {
        std::fprintf(stderr, "cannot write %s\n", a.jsonl.c_str());
        return 2;
    }

    lc::CaptionerConfig cfg;
    cfg.model = a.model;
    cfg.device = a.device;
    cfg.language = a.language;
    cfg.latency_ms = a.latency_ms;
    cfg.sample_rate = rate;
    cfg.endpointing = a.endpointing;
    cfg.silence_gate = a.silence_gate;
    cfg.quiet_gate = a.quiet_gate;
    cfg.silence_flush_ms = a.silence_flush_ms;
    cfg.soft_chars = a.soft_chars;
    cfg.hard_chars = a.hard_chars;
    cfg.refine_ms = a.refine_ms;
    cfg.refine_pk = a.refine_pk;
    cfg.refine_model = a.refine_model;
    cfg.refine_device = a.refine_device;
    cfg.pk_step = a.pk_step;
    cfg.pk_window = a.pk_window;
    cfg.pk_wait = !from_stdin && !a.realtime;  // file alla massima velocità: riproducibile
    cfg.log_prefix = "[lc-stream]";

    Display disp;
    disp.init();
    Clock::time_point t0 = Clock::now();
    const lc::Captioner* capp = nullptr;
    lc::CaptionerCallbacks cb;
    cb.partial = [&](const std::string& v, size_t) { disp.partial(v); };
    cb.line = [&](const std::string& l) { disp.final_(l); };
    cb.event = [&](const char* kind, const std::string& text, float processed) {
        if (!jl) return;
        const auto& st = capp->stats();
        std::fprintf(jl,
                     "{\"t\":%.4f,\"in\":%.4f,\"pushed\":%.4f,\"processed\":%.4f,\"ev\":\"%s\","
                     "\"text\":\"%s\"}\n",
                     secs_since(t0), st.pushed_s + st.skipped_s, st.pushed_s, processed, kind,
                     json_escape(text).c_str());
    };
    cb.log = [&](const std::string& m) { logf("%s", m.c_str()); };

    std::string err;
    auto cap = lc::Captioner::create(cfg, cb, err);
    if (!cap) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 3;
    }
    capp = cap.get();

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    AudioQueue q;
    std::thread src = from_stdin ? std::thread(stdin_reader, std::ref(q))
                                 : std::thread(file_feeder, std::ref(q), std::cref(file_audio), rate,
                                               a.realtime);
    if (from_stdin) logf("%s", "[lc-stream] listening on stdin (float32le mono 16 kHz), Ctrl-C to quit\n");

    t0 = Clock::now();
    if (jl) {
        // ora assoluta dell'istante t = 0, per confrontare con eventi esterni (es. pw-play)
        const double epoch = std::chrono::duration<double>(
                                 std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(jl, "{\"t\":0,\"ev\":\"start\",\"epoch\":%.6f}\n", epoch);
        std::fflush(jl);  // chi attende l'avvio (scripts/e2e-latency.sh) lo vede subito
    }
    const size_t block = static_cast<size_t>(rate) * a.block_ms / 1000;
    bool failed = false;
    std::vector<float> buf;
    for (;;) {
        if (g_stop.load()) break;
        bool at_eof = false;
        if (!q.take(buf, block, at_eof)) break;
        if (!cap->push(buf.data(), buf.size())) {
            std::fprintf(stderr, "\n[lc-stream] %s\n", cap->error().c_str());
            failed = true;
            break;
        }
        if (at_eof) break;
    }

    // ---- chiusura: svuota la coda del modello e stampa il resto
    g_stop.store(true);
    cap->finish();
    if (disp.line_dirty) disp.final_("");
    src.join();

    const auto& st = cap->stats();
    const double wall = secs_since(t0);
    logf("[lc-stream] audio %.2f s (passed %.2f, silence skipped %.2f) | time %.2f s | "
         "compute %.2f s | compute RTF %.3f (%.1fx real time) | lines %ld | utterances %ld (forced %ld)\n",
         st.pushed_s + st.skipped_s, st.pushed_s, st.skipped_s, wall, st.compute_s,
         st.pushed_s > 0 ? st.compute_s / st.pushed_s : 0.0, st.compute_s > 0 ? st.pushed_s / st.compute_s : 0.0,
         st.n_lines, st.n_finals, st.n_forced);
    if (a.refine_ms)
        logf("[lc-stream] second pass %d ms: compute %.2f s | compute RTF %.3f | utterances %ld\n",
             a.refine_ms, st.compute2_s, st.pushed_s > 0 ? st.compute2_s / st.pushed_s : 0.0, st.n_finals2);
    if (a.refine_pk)
        logf("[lc-stream] second pass Parakeet: %ld transcriptions | compute %.2f s | compute RTF %.3f\n",
             st.pk_runs, st.pk_compute_s, st.pushed_s > 0 ? st.pk_compute_s / st.pushed_s : 0.0);

    if (jl) std::fclose(jl);
    if (!failed && !cap->error().empty()) {
        std::fprintf(stderr, "\n[lc-stream] %s\n", cap->error().c_str());
        failed = true;
    }
    cap.reset();
    return failed ? 4 : 0;
}
