// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Nucleo dei sottotitoli: dal PCM mono alle righe di testo.
//
// Flusso veloce Nemotron (C ABI di NeMo-Speech.cpp) per il testo immediato,
// seconda passata facoltativa (A: secondo stream Nemotron a latenza maggiore;
// B: Parakeet su finestra scorrevole, vedi sliding_refiner.h), filtro del silenzio
// digitale e divisione in righe. Usato da lc-stream (terminale) e da supertitled
// (servizio D-Bus). Non è thread-safe: push() e finish() dallo stesso thread; le
// callback vengono chiamate da dentro push() e finish().
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace lc {

struct CaptionerConfig {
    std::string model = "models/nemotron-3.5-asr-streaming-0.6b.q8_0.gguf";
    std::string device = "cpu";       // cpu | vulkan[:N]
    std::string language = "it-IT";   // '' = automatica
    int latency_ms = 160;             // 80 | 160 | 320 | 560 | 1120
    int sample_rate = 16000;          // frequenza dell'audio passato a push()
    bool endpointing = false;         // fine enunciato automatica del motore (solo prove)
    bool silence_gate = true;         // non passare al motore i lunghi tratti di zeri
    int silence_flush_ms = 640;
    // Silenzio a livello (microfono: rumore di fondo, mai zeri esatti): un blocco è silenzioso
    // entro quiet_margin_db dal rumore di fondo stimato; dopo quiet_flush_ms è una pausa, trattata
    // come il silenzio digitale. Alla ripresa si passano anche gli ultimi quiet_preroll_ms.
    bool quiet_gate = false;
    double quiet_margin_db = 10.0;
    int quiet_flush_ms = 800;
    double quiet_warmup_s = 2.0;      // niente pause a livello finché la stima del fondo si assesta
    int quiet_preroll_ms = 480;
    size_t soft_chars = 120;          // oltre: riga chiusa alla prima , ; :
    size_t hard_chars = 220;          // oltre: riga chiusa comunque
    // seconda passata
    int refine_ms = 0;                // A: latenza del secondo stream (0 = no)
    bool refine_pk = false;           // B: Parakeet su finestra scorrevole
    std::string refine_model = "models/parakeet-tdt-0.6b-v3.q8_0.gguf";
    std::string refine_device;        // vuoto = come device
    double pk_step = 1.0, pk_window = 15.0;
    bool pk_wait = false;             // B sincrona (file alla massima velocità)
    std::string log_prefix = "[lc]";  // per i messaggi di stato
};

struct CaptionerStats {
    double pushed_s = 0, skipped_s = 0;  // audio passato al motore / silenzio saltato
    double compute_s = 0;                // calcolo del flusso veloce
    double compute2_s = 0;               // calcolo della seconda passata A
    double pk_compute_s = 0;             // calcolo della seconda passata B
    long pk_runs = 0;
    long n_lines = 0, n_finals = 0, n_forced = 0, n_finals2 = 0;
};

struct CaptionerCallbacks {
    // riga provvisoria completa da mostrare; i primi `confirmed` byte sono definitivi (confermati
    // dalla seconda passata), il resto può ancora cambiare. Senza seconda passata confirmed = 0.
    std::function<void(const std::string& text, size_t confirmed)> partial;
    std::function<void(const std::string&)> line;     // riga definitiva
    // eventi per il registro: tipo, testo, posizione decodificata (-1 se non pertinente)
    std::function<void(const char*, const std::string&, float)> event;
    std::function<void(const std::string&)> log;      // messaggi di stato
};

class Captioner {
public:
    // nullptr in caso di errore (messaggio in err).
    static std::unique_ptr<Captioner> create(const CaptionerConfig& cfg, CaptionerCallbacks cb, std::string& err);
    ~Captioner();
    Captioner(const Captioner&) = delete;
    Captioner& operator=(const Captioner&) = delete;

    // Un blocco di audio (di norma 80 ms). false in caso di errore (vedi error()).
    bool push(const float* x, size_t n);
    // Fine dell'audio: svuota i modelli ed emette il resto come riga.
    void finish();

    const std::string& error() const;
    const CaptionerStats& stats() const;
    bool refining() const;

    struct Impl;

private:
    explicit Captioner(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// Utilità condivise con i programmi.
int right_context_for(int latency_ms);  // -2 se non valida
int gpu_for(const std::string& device); // -1 cpu, N gpu, -2 non valido

}  // namespace lc
