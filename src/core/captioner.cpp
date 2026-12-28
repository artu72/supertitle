// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Nucleo dei sottotitoli: vedi captioner.h.
//
// Fine frase: il rilevatore del motore resta spento; le frasi si chiudono con
// nemo_speech_asr_stream_force_endpoint() secondo una regola nostra
// (punteggiatura finale, lunghezza). La fine frase non azzera lo stato acustico
// del modello, svuota solo il testo dell'enunciato.
//
// Seconda passata (refine_ms o refine_pk): le righe definitive vengono da lei; la
// riga provvisoria è il suo testo non ancora stampato più la coda del flusso
// veloce oltre la posizione che lei ha già decodificato.
//
// Silenzio digitale: dopo silence_flush_ms di campioni esattamente a zero, i
// blocchi successivi a zero non vengono più passati al motore (risparmia il
// calcolo; evita il caso dell'issue #48). L'enunciato NON viene chiuso: il
// modello mette il punto finale solo quando vede l'inizio del parlato successivo,
// quindi la riga resta provvisoria finché la voce non riprende.
//
// Silenzio a livello (quiet_gate, per il microfono): stessa cosa per i tratti che restano
// vicini al rumore di fondo, stimato come minimo del livello (scende subito, risale piano).
// Senza pause la correzione Parakeet non conferma mai tutto e lavora di continuo.

#include "captioner.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <utility>
#include <vector>

#include "nemo_speech/asr.h"
#include "sliding_refiner.h"
#include "unk.h"

namespace lc {

namespace {

using Clock = std::chrono::steady_clock;

double secs_since(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

std::string trim(const std::string& s) {
    const size_t b = s.find_first_not_of(' ');
    if (b == std::string::npos) return "";
    return s.substr(b, s.find_last_not_of(' ') - b + 1);
}

std::string format(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return buf;
}

void split_words(const std::string& t, std::vector<std::string>& out) {
    size_t i = 0;
    while (i < t.size()) {
        const size_t j = t.find(' ', i);
        const size_t e = j == std::string::npos ? t.size() : j;
        if (e > i) out.push_back(t.substr(i, e - i));
        i = e + 1;
    }
}

// Divide il testo in righe. Il decoder RNNT greedy aggiunge token senza
// ritrattarli, quindi il testo di un enunciato cresce per prefissi e una frase
// già chiusa da . ? ! è definitiva. Il testo mostrato è
//   carry (resto dell'enunciato precedente non ancora stampato) + testo provvisorio;
// printed = quanti byte di questo testo sono già usciti come righe.
struct Segmenter {
    size_t soft = 120, hard = 220;
    std::string carry;
    size_t printed = 0;

    std::string view(const std::string& interim) const {
        if (carry.empty()) return interim;
        if (interim.empty()) return carry;
        return carry + " " + interim;
    }
    // Estrae le righe complete da v (a partire da printed).
    std::vector<std::string> cut(const std::string& v) {
        std::vector<std::string> out;
        if (printed > v.size()) printed = v.size();  // difesa: testo non più prefisso
        for (;;) {
            const std::string rest = v.substr(printed);
            size_t end = std::string::npos;
            for (size_t i = 0; i < rest.size(); i++) {
                const char c = rest[i];
                const bool term = c == '.' || c == '?' || c == '!';
                if (term && (i + 1 == rest.size() || rest[i + 1] == ' ')) { end = i + 1; break; }
            }
            if (end == std::string::npos && rest.size() > soft) {
                const size_t c = rest.find_last_of(",;:", rest.size() - 1);
                if (c != std::string::npos && c + 1 < rest.size() && rest[c + 1] == ' ' && c > soft / 2)
                    end = c + 1;
            }
            if (end == std::string::npos && rest.size() > hard) {
                const size_t sp = rest.rfind(' ', hard);
                end = (sp != std::string::npos && sp > 0) ? sp : hard;
                // Taglio senza spazi: indietro fino all'inizio di un carattere UTF-8
                // (i byte 10xxxxxx sono di continuazione).
                while (end > 1 && (static_cast<unsigned char>(rest[end]) & 0xC0) == 0x80) end--;
            }
            if (end == std::string::npos) break;
            const std::string line = trim(rest.substr(0, end));
            printed += end;
            if (!line.empty()) out.push_back(line);
        }
        return out;
    }
    std::string pending(const std::string& v) const {
        return printed < v.size() ? trim(v.substr(printed)) : "";
    }
    // Fine enunciato del motore: il non stampato diventa carry.
    void on_final(const std::string& final_text) {
        carry = pending(view(final_text));
        printed = 0;
    }
};

}  // namespace

int right_context_for(int latency_ms) {
    switch (latency_ms) {
        case 80: return 0;
        case 160: return 1;
        case 320: return 3;
        case 560: return 6;
        case 1120: return 13;
        default: return -2;
    }
}

int gpu_for(const std::string& dev) {
    if (dev == "cpu") return -1;
    for (const char* p : {"vulkan", "gpu"}) {
        const size_t n = std::strlen(p);
        if (dev.compare(0, n, p) == 0) {
            if (dev.size() == n) return 0;
            if (dev[n] == ':') return std::atoi(dev.c_str() + n + 1);
        }
    }
    return -2;
}

struct Captioner::Impl {
    CaptionerConfig a;
    CaptionerCallbacks cb;
    std::string err;
    CaptionerStats st;
    bool failed = false;

    nemo_speech_asr_recognizer* rec = nullptr;
    nemo_speech_asr_stream* stream = nullptr;
    nemo_speech_asr_recognizer* rec2 = nullptr;
    nemo_speech_asr_stream* stream2 = nullptr;
    std::unique_ptr<SlidingRefiner> refiner;
    bool refining = false;

    // flusso veloce
    size_t flush_samples = 0, zero_run = 0;
    // silenzio a livello
    size_t quiet_flush_samples = 0, quiet_preroll_samples = 0, quiet_run = 0;
    double floor_db = 0, level_s = 0;  // fondo stimato (dB), audio misurato (s)
    bool floor_init = false;
    std::deque<std::vector<float>> preroll;  // ultimi blocchi silenziosi non passati al motore
    size_t preroll_n = 0;
    bool feed(const float* x, size_t n);
    bool force_pending = false;
    std::string current;  // testo provvisorio dell'enunciato in corso (dal motore)
    Segmenter seg;
    // Una riga è stata stampata: chiudere l'enunciato del motore appena il suo
    // testo finisce con un segno di punteggiatura, cioè a fine parola. Chiudendo
    // a metà parola il resto (token senza spazio iniziale) aprirebbe l'enunciato
    // successivo e la parola risulterebbe spezzata.
    bool want_force = false;
    bool in_silence = false;

    // ---- seconda passata: stato condiviso con il flusso veloce
    // Confine tra testo corretto e testo veloce: la posizione decodificata
    // (audio_processed). Il testo veloce emesso fino alla posizione raggiunta dalla
    // seconda passata è già coperto da lei; le parole successive formano la coda.
    // (I tempi per parola nei risultati provvisori non sono esposti dalla C ABI.)
    std::string current2;        // A: enunciato in corso; B: testo confermato non stampato
    bool force2_pending = false;
    Segmenter rseg;              // righe definitive dalla seconda passata
    float r_proc = 0;            // posizione decodificata dalla seconda passata (s)
    std::vector<std::string> f_done, f_cur;  // parole veloci: enunciati chiusi / in corso
    std::deque<std::pair<float, size_t>> f_hist;  // (posizione, parole veloci emesse fin lì)
    std::string last_view;
    size_t last_confirmed = 0;  // byte definitivi di last_view

    ~Impl() {
        refiner.reset();  // ferma il thread prima di distruggere il recognizer
        if (stream2) nemo_speech_asr_stream_close(stream2);
        if (rec2) nemo_speech_asr_destroy(rec2);
        if (stream) nemo_speech_asr_stream_close(stream);
        if (rec) nemo_speech_asr_destroy(rec);
    }

    void log(const std::string& m) {
        if (cb.log) cb.log(m);
    }
    void emit(const char* kind, const std::string& text, float processed) {
        if (cb.event) cb.event(kind, text, processed);
    }
    void partial(const std::string& v, size_t confirmed = 0) {
        if (cb.partial) cb.partial(v, confirmed);
    }
    void print_line(const std::string& line, float processed) {
        if (cb.line) cb.line(line);
        emit("line", line, processed);
        st.n_lines++;
    }
    void fail(const std::string& m) {
        if (!failed) err = m;
        failed = true;
    }

    bool init(std::string& e);
    void force(const char* why);
    void refresh();
    void drain();
    void drain2();
    void pk_apply();
    void pk_step(bool flush);
    bool push(const float* x, size_t n);
    void finish();
};

bool Captioner::Impl::init(std::string& e) {
    const int rctx = right_context_for(a.latency_ms);
    const int gpu = gpu_for(a.device);
    if (rctx < -1) { e = format("invalid latency: %d", a.latency_ms); return false; }
    const int rctx2 = a.refine_ms ? right_context_for(a.refine_ms) : -1;
    if (rctx2 < -1) { e = format("invalid --refine latency: %d", a.refine_ms); return false; }
    if (gpu < -1) { e = "invalid device: " + a.device; return false; }
    if (a.refine_device.empty()) a.refine_device = a.device;
    const int gpu2 = gpu_for(a.refine_device);
    if (gpu2 < -1) { e = "invalid device: " + a.refine_device; return false; }
    seg.soft = rseg.soft = a.soft_chars;
    seg.hard = rseg.hard = a.hard_chars;
    flush_samples = static_cast<size_t>(a.sample_rate) * a.silence_flush_ms / 1000;
    quiet_flush_samples = static_cast<size_t>(a.sample_rate) * a.quiet_flush_ms / 1000;
    quiet_preroll_samples = static_cast<size_t>(a.sample_rate) * a.quiet_preroll_ms / 1000;

    nemo_speech_asr_backend_config backend{};
    backend.size = sizeof backend;
    backend.gpu = gpu;
    nemo_speech_asr_model_config model{};
    model.size = sizeof model;
    model.path = a.model.c_str();
    nemo_speech_asr_streaming_config streaming{};
    streaming.size = sizeof streaming;
    streaming.chunk_size = 0.16f;
    streaming.ctc_left_padding = 1.92f;
    streaming.ctc_right_padding = 1.92f;
    streaming.rnnt_right_context = rctx;
    nemo_speech_asr_endpointing_config endpointing{};
    endpointing.size = sizeof endpointing;
    endpointing.enable = a.endpointing;  // di norma off: fine frase decisa da noi (force_endpoint)
    endpointing.stop_history_eou_ms = 800;  // default della CLI
    nemo_speech_asr_recognizer_config cfg{};
    cfg.size = sizeof cfg;
    cfg.backend = &backend;
    cfg.model = &model;
    cfg.streaming = &streaming;
    cfg.endpointing = &endpointing;

    const auto t_load = Clock::now();
    if (nemo_speech_asr_create(&cfg, &rec) != NEMO_SPEECH_ASR_OK) {
        e = std::string("recognizer creation failed: ") + nemo_speech_asr_last_error();
        return false;
    }
    log(format("%s %s | model loaded in %.2f s | device %s | latency %d ms | language %s%s%s\n",
               a.log_prefix.c_str(), nemo_speech_asr_version(), secs_since(t_load), a.device.c_str(),
               a.latency_ms, a.language.empty() ? "auto" : a.language.c_str(),
               a.endpointing ? " | endpointing" : "",
               !a.silence_gate ? " | no silence gate" : a.quiet_gate ? " | level silence gate" : ""));

    nemo_speech_asr_recognition_options opts = nemo_speech_asr_recognition_options_default();
    opts.interim_results = true;
    opts.enable_automatic_punctuation = true;
    opts.language_code = a.language.empty() ? nullptr : a.language.c_str();
    if (nemo_speech_asr_streaming_recognize(rec, &opts, &stream) != NEMO_SPEECH_ASR_OK) {
        e = std::string("stream start failed: ") + nemo_speech_asr_last_error();
        return false;
    }

    // Seconda passata (variante A): stesso modello, secondo recognizer con contesto
    // destro maggiore (la latenza è un parametro del recognizer, non dello stream).
    if (a.refine_ms) {
        const auto t_load2 = Clock::now();
        nemo_speech_asr_streaming_config streaming2 = streaming;
        streaming2.rnnt_right_context = rctx2;
        nemo_speech_asr_endpointing_config endpointing2{};
        endpointing2.size = sizeof endpointing2;
        endpointing2.enable = false;
        nemo_speech_asr_backend_config backend2 = backend;
        backend2.gpu = gpu2;
        nemo_speech_asr_recognizer_config cfg2 = cfg;
        cfg2.backend = &backend2;
        cfg2.streaming = &streaming2;
        cfg2.endpointing = &endpointing2;
        if (nemo_speech_asr_create(&cfg2, &rec2) != NEMO_SPEECH_ASR_OK ||
            nemo_speech_asr_streaming_recognize(rec2, &opts, &stream2) != NEMO_SPEECH_ASR_OK) {
            e = std::string("second pass not started: ") + nemo_speech_asr_last_error();
            return false;
        }
        log(format("%s second pass: latency %d ms, loaded in %.2f s\n", a.log_prefix.c_str(),
                   a.refine_ms, secs_since(t_load2)));
    }
    // Seconda passata (variante B): modello offline su finestra scorrevole.
    if (a.refine_pk) {
        const auto t_load2 = Clock::now();
        nemo_speech_asr_model_config model2{};
        model2.size = sizeof model2;
        model2.path = a.refine_model.c_str();
        nemo_speech_asr_endpointing_config endpointing2{};
        endpointing2.size = sizeof endpointing2;
        nemo_speech_asr_backend_config backend2 = backend;
        backend2.gpu = gpu2;
        nemo_speech_asr_recognizer_config cfg2 = cfg;
        cfg2.backend = &backend2;
        cfg2.model = &model2;
        cfg2.streaming = nullptr;
        cfg2.endpointing = &endpointing2;
        if (nemo_speech_asr_create(&cfg2, &rec2) != NEMO_SPEECH_ASR_OK) {
            e = std::string("second pass not started: ") + nemo_speech_asr_last_error();
            return false;
        }
        refiner = std::make_unique<SlidingRefiner>(rec2, a.sample_rate);
        refiner->step_s = a.pk_step;
        refiner->window_s = a.pk_window;
        log(format("%s second pass: %s on %s, window %.1f s every %.1f s%s, loaded in %.2f s\n",
                   a.log_prefix.c_str(), a.refine_model.c_str(), a.refine_device.c_str(), a.pk_window,
                   a.pk_step, a.pk_wait ? " (synchronous)" : "", secs_since(t_load2)));
    }
    refining = stream2 != nullptr || refiner != nullptr;
    return true;
}

// Chiede al motore di chiudere l'enunciato (tiene corto il suo testo cumulativo).
void Captioner::Impl::force(const char* why) {
    if (force_pending || current.empty()) return;
    if (nemo_speech_asr_stream_force_endpoint(stream) == NEMO_SPEECH_ASR_OK) {
        force_pending = true;
        st.n_forced++;
        emit(why, current, -1);
    }
}

void Captioner::Impl::refresh() {
    // ultimo stato del flusso veloce non oltre la posizione della seconda passata
    size_t covered = 0;
    while (!f_hist.empty() && f_hist.front().first <= r_proc) {
        covered = f_hist.front().second;
        if (f_hist.size() > 1 && f_hist[1].first <= r_proc) f_hist.pop_front();
        else break;
    }
    // scarta le parole già coperte (tiene corti i vettori)
    if (covered > 0 && covered <= f_done.size()) {
        f_done.erase(f_done.begin(), f_done.begin() + static_cast<long>(covered));
        for (auto& h : f_hist) h.second -= std::min(h.second, covered);
        covered = 0;
    }
    std::string v = rseg.pending(rseg.view(current2));
    // fin qui il testo è definitivo; il punto tenuto da parte, le parole viste una volta sola
    // dalla seconda passata e la coda veloce possono ancora cambiare
    const size_t confirmed = v.size();
    // il punto tenuto da parte dalla seconda passata si vede subito (sparisce se la frase
    // prosegue in minuscolo); nelle righe stampate entra solo quando è deciso
    if (refiner && !v.empty()) v += refiner->held_stop();
    if (refiner)
        for (const auto& w : refiner->tentative()) v += (v.empty() ? "" : " ") + w.w;
    std::vector<std::string> tail;
    size_t k = 0;
    for (const auto* ws : {&f_done, &f_cur})
        for (const auto& w : *ws)
            if (k++ >= covered) tail.push_back(w);
    // La seconda passata a volte emette una parola un attimo prima del flusso
    // veloce: se la coda ricomincia con le ultime 1-3 parole corrette, saltarle.
    {
        auto key = [](const std::string& w) {
            std::string o;
            for (unsigned char c : w)
                if (std::isalnum(c) || c >= 0x80 || c == '\'') o += static_cast<char>(std::tolower(c));
            return o;
        };
        std::vector<std::string> rw;
        split_words(v, rw);
        for (size_t n = std::min<size_t>(3, std::min(rw.size(), tail.size())); n > 0; n--) {
            bool same = true;
            for (size_t i = 0; i < n && same; i++) same = key(rw[rw.size() - n + i]) == key(tail[i]);
            if (same) {
                tail.erase(tail.begin(), tail.begin() + static_cast<long>(n));
                break;
            }
        }
    }
    for (const auto& w : tail) v += (v.empty() ? "" : " ") + w;
    if (v == last_view && confirmed == last_confirmed) return;
    if (v != last_view) emit("view", v, -1);  // registro: solo i cambi del testo, come prima
    last_view = v;
    last_confirmed = confirmed;
    partial(v, confirmed);
}

void Captioner::Impl::drain() {
    nemo_speech_asr_result* res = nullptr;
    for (;;) {
        const auto tc = Clock::now();
        const auto s = nemo_speech_asr_stream_next(stream, &res);
        st.compute_s += secs_since(tc);
        if (s != NEMO_SPEECH_ASR_OK) {
            fail(std::string("decoding error: ") + nemo_speech_asr_last_error());
            return;
        }
        if (!res) return;
        const char* t = nemo_speech_asr_result_transcript(res, 0);
        std::string text = t ? t : "";
        lc::strip_unk(text);
        const float processed = nemo_speech_asr_result_audio_processed(res);
        if (refining) {
            // Con la seconda passata il flusso veloce non stampa righe: fornisce
            // solo la coda provvisoria. Chiude i propri enunciati a fine parola
            // (punteggiatura) per tenere corti testo e lista delle parole.
            if (nemo_speech_asr_result_is_final(res)) {
                emit("final", text, processed);
                if (!text.empty()) st.n_finals++;
                split_words(text, f_done);
                f_cur.clear();
                f_hist.emplace_back(processed, f_done.size());
                current.clear();
                force_pending = false;
                refresh();
            } else if (text != current) {
                current = text;
                emit("partial", text, processed);
                f_cur.clear();
                split_words(text, f_cur);
                f_hist.emplace_back(processed, f_done.size() + f_cur.size());
                const char last = text.empty() ? 0 : text.back();
                const bool at_punct = last != 0 && std::strchr(".,;:?!", last) != nullptr;
                if ((at_punct && text.size() > a.soft_chars) || text.size() > 2 * a.hard_chars) force("force");
                refresh();
            }
        } else if (nemo_speech_asr_result_is_final(res)) {
            emit("final", text, processed);
            if (!text.empty()) st.n_finals++;
            for (const auto& line : seg.cut(seg.view(text))) print_line(line, processed);
            seg.on_final(text);
            current.clear();
            force_pending = false;
            want_force = false;
            partial(seg.carry);
        } else if (text != current) {
            current = text;
            emit("partial", text, processed);
            const std::string v = seg.view(text);
            const auto lines = seg.cut(v);
            for (const auto& line : lines) print_line(line, processed);
            if (!lines.empty()) want_force = true;
            const char last = text.empty() ? 0 : text.back();
            const bool at_punct = std::strchr(".,;:?!", last) != nullptr && last != 0;
            if ((want_force && at_punct) || text.size() > 2 * a.hard_chars) force("force");
            partial(seg.pending(v));
        }
        nemo_speech_asr_result_destroy(res);
    }
}

// Seconda passata A: produce le righe definitive. Di norma il suo enunciato non
// viene chiuso: dopo una fine enunciato forzata il punto finale arriverebbe come
// "punteggiatura tardiva", che la C ABI non espone. Chiusure (per non far crescere
// il testo senza limite): testo che finisce con . ? ! (raro a 1,12 s); oltre 2000
// caratteri durante un silenzio digitale (sicuramente a fine parola); oltre 8000
// caratteri comunque (riserva, può spezzare una parola).
void Captioner::Impl::drain2() {
    if (!stream2) return;
    nemo_speech_asr_result* res = nullptr;
    for (;;) {
        const auto tc = Clock::now();
        const auto s = nemo_speech_asr_stream_next(stream2, &res);
        st.compute2_s += secs_since(tc);
        if (s != NEMO_SPEECH_ASR_OK) {
            fail(std::string("second pass error: ") + nemo_speech_asr_last_error());
            return;
        }
        if (!res) return;
        const char* t = nemo_speech_asr_result_transcript(res, 0);
        std::string text = t ? t : "";
        lc::strip_unk(text);
        const float processed = nemo_speech_asr_result_audio_processed(res);
        r_proc = std::max(r_proc, processed);
        if (nemo_speech_asr_result_is_final(res)) {
            emit("r-final", text, processed);
            if (!text.empty()) st.n_finals2++;
            for (const auto& line : rseg.cut(rseg.view(text))) print_line(line, processed);
            rseg.on_final(text);
            current2.clear();
            force2_pending = false;
            refresh();
        } else if (text != current2) {
            current2 = text;
            emit("r-partial", text, processed);
            for (const auto& line : rseg.cut(rseg.view(text))) print_line(line, processed);
            const char last = text.empty() ? 0 : text.back();
            const bool at_end = last != 0 && std::strchr(".?!", last) != nullptr;
            if (!force2_pending &&
                ((at_end && text.size() > a.soft_chars) || (in_silence && text.size() > 2000) ||
                 text.size() > 8000) &&
                nemo_speech_asr_stream_force_endpoint(stream2) == NEMO_SPEECH_ASR_OK)
                force2_pending = true;
            refresh();
        }
        nemo_speech_asr_result_destroy(res);
    }
}

// Seconda passata B: applica i risultati pronti. current2 contiene il testo
// confermato non ancora stampato.
void Captioner::Impl::pk_apply() {
    std::string committed, e;
    if (!refiner->poll(committed, e)) return;
    if (!e.empty()) {
        fail("second pass error: " + e);
        return;
    }
    // Punto rimesso dalla seconda passata (vedi stop_ in sliding_refiner.h): si attacca alla
    // parola prima; se la riga è già stata stampata (a capo per lunghezza) non serve più.
    const bool glue = !committed.empty() && std::strchr(".?!", committed[0]);
    if (glue && current2.empty()) committed.erase(0, committed.find_first_not_of(".?! "));
    if (committed.find_first_not_of(' ') == std::string::npos) committed.clear();
    if (!committed.empty()) {
        current2 += (current2.empty() || glue ? "" : " ") + committed;
        // processed = fine dell'ultima parola confermata (per misurare il ritardo)
        emit("r-commit", committed, static_cast<float>(refiner->commit_time()));
        for (const auto& line : rseg.cut(rseg.view(current2))) print_line(line, -1);
        current2.erase(0, std::min(rseg.printed, current2.size()));
        rseg.printed = 0;
    }
    r_proc = static_cast<float>(refiner->covered_until());
    refresh();
}

// Applica i risultati pronti e avvia le trascrizioni dovute (o, con flush, la
// trascrizione finale che conferma tutto).
void Captioner::Impl::pk_step(bool flush) {
    if (!refiner) return;
    pk_apply();
    if (refiner->maybe_submit(flush, a.pk_wait || flush) && a.pk_wait) pk_apply();
    if (flush && !a.pk_wait) {
        refiner->wait_idle();
        pk_apply();
    }
}

// Passa un blocco ai motori (flusso veloce, seconda passata).
bool Captioner::Impl::feed(const float* x, size_t n) {
    const auto tc = Clock::now();
    const auto s = nemo_speech_asr_stream_push_f32(stream, x, n, a.sample_rate);
    st.compute_s += secs_since(tc);
    if (s != NEMO_SPEECH_ASR_OK) {
        fail(std::string("push failed: ") + nemo_speech_asr_last_error());
        return false;
    }
    if (stream2) {
        const auto tc2 = Clock::now();
        const auto s2 = nemo_speech_asr_stream_push_f32(stream2, x, n, a.sample_rate);
        st.compute2_s += secs_since(tc2);
        if (s2 != NEMO_SPEECH_ASR_OK) {
            fail(std::string("push failed (second pass): ") + nemo_speech_asr_last_error());
            return false;
        }
    }
    if (refiner) refiner->append(x, n);
    st.pushed_s += double(n) / a.sample_rate;
    return true;
}

bool Captioner::Impl::push(const float* x, size_t n) {
    if (failed) return false;
    if (n) {
        const bool all_zero = std::all_of(x, x + n, [](float v) { return v == 0.0f; });
        zero_run = all_zero ? zero_run + n : 0;
        bool quiet = all_zero;
        if (a.quiet_gate && !all_zero) {
            double e = 0;
            for (size_t i = 0; i < n; i++) e += double(x[i]) * x[i];
            const double db = 10.0 * std::log10(e / double(n) + 1e-12);
            const double dur = double(n) / a.sample_rate;
            if (!floor_init || db < floor_db) floor_db = db;  // il minimo scende subito
            else floor_db += 0.5 * dur;                      // e risale di 0,5 dB/s
            floor_init = true;
            level_s += dur;
            quiet = level_s > a.quiet_warmup_s && db < floor_db + a.quiet_margin_db;
        }
        quiet_run = quiet ? quiet_run + n : 0;
        const double dur = double(n) / a.sample_rate;
        const bool gated = a.silence_gate && all_zero && zero_run > flush_samples;
        const bool qgated = a.silence_gate && a.quiet_gate && !gated && quiet_run > quiet_flush_samples;
        if (gated || qgated) {
            // Silenzio prolungato: smette di alimentare il motore finché non torna il
            // segnale (vedi in testa al file).
            if (!in_silence) {
                emit("silence", current, -1);
                pk_step(true);  // inizio pausa: conferma tutto
            }
            in_silence = true;
            st.skipped_s += dur;
            if (qgated) {
                preroll.emplace_back(x, x + n);
                preroll_n += n;
                while (preroll_n - preroll.front().size() >= quiet_preroll_samples && preroll.size() > 1) {
                    preroll_n -= preroll.front().size();
                    preroll.pop_front();
                }
            } else {
                preroll.clear();
                preroll_n = 0;
            }
        } else {
            // ripresa dopo un silenzio a livello: prima l'attacco tenuto da parte
            for (const auto& b : preroll) {
                if (!feed(b.data(), b.size())) return false;
                st.skipped_s -= double(b.size()) / a.sample_rate;
            }
            preroll.clear();
            preroll_n = 0;
            if (!feed(x, n)) return false;
            in_silence = false;
        }
    }
    drain();
    drain2();
    if (!in_silence) pk_step(false);
    return !failed;
}

void Captioner::Impl::finish() {
    nemo_speech_asr_stream_finish(stream);
    drain();
    if (stream2) {
        nemo_speech_asr_stream_finish(stream2);
        drain2();
    }
    if (refiner) pk_step(true);
    const std::string rest = refining ? rseg.pending(rseg.view(current2)) : seg.pending(seg.view(current));
    if (!rest.empty()) print_line(rest, -1);
    if (refiner) {
        st.pk_compute_s = refiner->compute_s;
        st.pk_runs = refiner->runs;
    }
}

// ---------------------------------------------------------------- Captioner

std::unique_ptr<Captioner> Captioner::create(const CaptionerConfig& cfg, CaptionerCallbacks cb, std::string& err) {
    auto impl = std::make_unique<Impl>();
    impl->a = cfg;
    impl->cb = std::move(cb);
    if (!impl->init(err)) return nullptr;
    return std::unique_ptr<Captioner>(new Captioner(std::move(impl)));
}

Captioner::Captioner(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Captioner::~Captioner() = default;

bool Captioner::push(const float* x, size_t n) { return impl_->push(x, n); }
void Captioner::finish() { impl_->finish(); }
const std::string& Captioner::error() const { return impl_->err; }
const CaptionerStats& Captioner::stats() const {
    if (impl_->refiner) {
        impl_->st.pk_compute_s = impl_->refiner->compute_s;
        impl_->st.pk_runs = impl_->refiner->runs;
    }
    return impl_->st;
}
bool Captioner::refining() const { return impl_->refining; }

}  // namespace lc
