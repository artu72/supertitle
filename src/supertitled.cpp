// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// supertitled: servizio D-Bus dei sottotitoli in tempo reale.
//
// Bus di sessione, nome io.github.artu72.Supertitle, oggetto /io/github/artu72/Supertitle.
//   Start()  carica i modelli e avvia la cattura del monitor dell'uscita predefinita
//   Stop()   ferma la cattura, emette l'ultima riga e scarica i modelli
//   Running  (proprietà, b) cattura in corso
//   Partial(s)  riga provvisoria completa (solo quando cambia)
//   Line(s)     riga definitiva
//   Error(s)    errore; la cattura si ferma
//
// Con [transcript] save=true ogni sessione è salvata in un .srt e un .txt (src/transcript.h),
// predefinito nella cartella documenti XDG, sottocartella Supertitle.
//
// La cattura usa pw-record come processo figlio (come scripts/live.sh): segue da sé
// i cambi dell'uscita predefinita e non altera la riproduzione.
//
// Configurazione: valori predefiniti < $XDG_CONFIG_HOME/supertitle/engine.conf (o
// --config) < opzioni da riga di comando. Modelli predefiniti in
// $XDG_DATA_HOME/supertitle/models. Con --exit-when-idle S il servizio esce dopo S
// secondi senza cattura (avviato da D-Bus/systemd: libera RAM e VRAM dopo Stop).

#include <gio/gio.h>
#include <glib-unix.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/captioner.h"
#include "transcript.h"

namespace {

constexpr const char* kBusName = "io.github.artu72.Supertitle";
constexpr const char* kPath = "/io/github/artu72/Supertitle";
constexpr const char* kIface = "io.github.artu72.Supertitle1";
constexpr int kRate = 16000;

const char* kIntrospection = R"(
<node>
  <interface name="io.github.artu72.Supertitle1">
    <method name="Start"/>
    <method name="Stop"/>
    <property name="Running" type="b" access="read"/>
    <signal name="Partial"><arg name="text" type="s"/></signal>
    <signal name="Line"><arg name="text" type="s"/></signal>
    <signal name="Error"><arg name="message" type="s"/></signal>
  </interface>
</node>)";

struct Options {
    lc::CaptionerConfig cfg;
    std::string pw_record = "pw-record";
    std::string source = "system";  // system (monitor dell'uscita predefinita) | microphone
    std::string target;             // nodo PipeWire da catturare (vuoto = predefinito; per le prove)
    bool transcripts = false;       // salva .srt + .txt di ogni sessione
    std::string transcript_dir;     // vuoto = <documenti>/Supertitle
    std::string config;   // file di configurazione (vuoto = predefinito)
    bool replace = false;
    int exit_when_idle = 0;  // secondi; 0 = mai
};

// Processo figlio con l'uscita standard su una pipe (lato lettura in fd).
struct Child {
    pid_t pid = -1;
    int fd = -1;
    bool audio = false;  // pw-record: dalla pipe arriva l'audio (float32 mono 16 kHz)
};

struct Daemon {
    Options opt;
    int argc = 0;
    char** argv = nullptr;  // per rileggere la configurazione a ogni Start
    GMainLoop* loop = nullptr;
    GDBusConnection* conn = nullptr;
    GDBusNodeInfo* info = nullptr;
    guint reg_id = 0, own_id = 0;

    bool running = false;
    std::vector<Child> children;
    std::thread worker;
    std::atomic<bool> stopping{false};
    std::unique_ptr<lc::Captioner> cap;
    std::mutex partial_mu;
    std::string last_partial;
    guint idle_id = 0;
    lc::Transcript transcript{[](const std::string& m) { std::fputs(m.c_str(), stderr); }};
};

Daemon* g = nullptr;

void emit(const char* name, const std::string& text) {
    if (!g->conn) return;
    gchar* valid = g_utf8_make_valid(text.c_str(), static_cast<gssize>(text.size()));
    g_dbus_connection_emit_signal(g->conn, nullptr, kPath, kIface, name, g_variant_new("(s)", valid), nullptr);
    g_free(valid);
}

gboolean on_idle_exit(gpointer) {
    g->idle_id = 0;
    std::fprintf(stderr, "[supertitled] no capture for %d s, exiting\n", g->opt.exit_when_idle);
    g_main_loop_quit(g->loop);
    return G_SOURCE_REMOVE;
}

// Senza cattura, con --exit-when-idle, esce dopo il tempo indicato.
void arm_idle_exit() {
    if (g->idle_id) { g_source_remove(g->idle_id); g->idle_id = 0; }
    if (!g->running && g->opt.exit_when_idle > 0)
        g->idle_id = g_timeout_add_seconds(static_cast<guint>(g->opt.exit_when_idle), on_idle_exit, nullptr);
}

void set_running(bool r) {
    if (g->running == r) return;
    g->running = r;
    arm_idle_exit();
    if (!g->conn) return;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_ARRAY);
    g_variant_builder_add(&b, "{sv}", "Running", g_variant_new_boolean(r));
    g_dbus_connection_emit_signal(g->conn, nullptr, kPath, "org.freedesktop.DBus.Properties",
                                  "PropertiesChanged",
                                  g_variant_new("(sa{sv}as)", kIface, &b, nullptr), nullptr);
}

// Avvia un processo figlio con l'uscita standard su una pipe; il figlio muore con il padre.
// path: percorso già risolto; args[0]: nome del programma. keep_stderr: errori del figlio
// nel registro del servizio (altrimenti scartati).
bool spawn_child(const std::string& path, const std::vector<std::string>& args, bool audio, bool keep_stderr,
                 std::string& err) {
    // argomenti preparati prima di fork(): nel figlio niente allocazioni
    std::vector<const char*> argv;
    for (const auto& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0) { err = std::string("pipe: ") + std::strerror(errno); return false; }
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid < 0) {
        err = std::string("fork: ") + std::strerror(errno);
        close(p[0]);
        close(p[1]);
        return false;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(1);
        dup2(p[1], STDOUT_FILENO);  // senza O_CLOEXEC: resta aperto dopo execv
        if (!keep_stderr) {
            const int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        }
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        // percorso già risolto: dopo fork() in un processo con thread niente ricerca nel PATH
        execv(path.c_str(), const_cast<char* const*>(argv.data()));
        _exit(127);
    }
    close(p[1]);
    g->children.push_back({pid, p[0], audio});
    return true;
}

// pw-record verso l'uscita standard: float32 mono a 16 kHz.
bool spawn_pw_record(const char* props, const std::string& target, std::string& err) {
    std::vector<std::string> args = {"pw-record", "--raw", "-P", props, "--rate", "16000",
                                     "--channels", "1", "--format", "f32"};
    if (!target.empty()) {
        args.push_back("--target");
        args.push_back(target);
    }
    args.push_back("-");
    return spawn_child(g->opt.pw_record, args, true, false, err);
}

bool spawn_capture(std::string& err) {
    // system: monitor dell'uscita predefinita; microphone: sorgente (ingresso) predefinita.
    // In entrambi i casi PipeWire segue i cambi del dispositivo predefinito.
    const char* props = g->opt.source == "microphone"
        ? "{ node.name = \"supertitle\", media.name = \"Supertitle\" }"
        : "{ stream.capture.sink = true, node.name = \"supertitle\", media.name = \"Supertitle\" }";
    return spawn_pw_record(props, g->opt.target, err);
}

// Ferma tutti i figli (SIGINT, fino a 1 s, poi SIGKILL) e chiude le loro pipe.
// Prima del join del thread di lettura: la fine delle pipe lo fa uscire.
void reap_children() {
    for (const auto& c : g->children)
        if (c.pid > 0) kill(c.pid, SIGINT);
    for (int i = 0; i < 50; i++) {
        bool left = false;
        for (auto& c : g->children) {
            if (c.pid > 0 && waitpid(c.pid, nullptr, WNOHANG) == c.pid) c.pid = -1;
            left = left || c.pid > 0;
        }
        if (!left) return;
        g_usleep(20000);
    }
    for (auto& c : g->children) {
        if (c.pid <= 0) continue;
        kill(c.pid, SIGKILL);
        waitpid(c.pid, nullptr, 0);
        c.pid = -1;
    }
}

// Dopo il join del thread di lettura.
void close_children() {
    for (const auto& c : g->children)
        if (c.fd >= 0) close(c.fd);
    g->children.clear();
}

gboolean on_capture_ended(gpointer msg_ptr);

// Thread di lettura: blocchi da 80 ms al Captioner. fd: pipe dell'audio (copia presa prima
// dell'avvio del thread: il thread non tocca g->children).
void worker_main(int fd) {
    const size_t block = kRate * 80 / 1000;
    std::vector<float> buf(block);
    std::vector<unsigned char> raw(block * sizeof(float));
    size_t have = 0;
    std::string err;
    for (;;) {
        const ssize_t r = read(fd, raw.data() + have, raw.size() - have);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;  // EOF: pw-record terminato (Stop o errore)
        have += static_cast<size_t>(r);
        if (have < raw.size()) continue;
        std::memcpy(buf.data(), raw.data(), raw.size());
        have = 0;
        if (!g->cap->push(buf.data(), block)) { err = g->cap->error(); break; }
    }
    if (err.empty() && have >= sizeof(float)) {
        const size_t n = have / sizeof(float);
        std::memcpy(buf.data(), raw.data(), n * sizeof(float));
        if (!g->cap->push(buf.data(), n)) err = g->cap->error();
    }
    g->cap->finish();
    // fine non richiesta da Stop: il thread principale ferma tutto e segnala l'errore
    if (!g->stopping.load()) {
        // l'estensione lo traduce (po/): non cambiare il testo senza aggiornare engine.js e po/
        if (err.empty()) err = "audio capture (pw-record) stopped";
        g_idle_add(on_capture_ended, new std::string(err));
    }
}

// Ferma tutto (dal thread principale). error: messaggio da segnalare, o vuoto.
void stop_capture(const std::string& error) {
    if (!g->running && !g->worker.joinable()) return;
    g->stopping.store(true);
    reap_children();
    if (g->worker.joinable()) g->worker.join();
    g->transcript.end();  // dopo l'ultima riga emessa da finish()
    close_children();
    if (g->cap) {
        const auto& st = g->cap->stats();
        std::fprintf(stderr, "[supertitled] stopped: audio %.1f s (silence skipped %.1f s), lines %ld\n",
                     st.pushed_s + st.skipped_s, st.skipped_s, st.n_lines);
    }
    g->cap.reset();
    {
        std::lock_guard<std::mutex> lk(g->partial_mu);
        g->last_partial.clear();
    }
    if (!error.empty()) {
        std::fprintf(stderr, "[supertitled] error: %s\n", error.c_str());
        emit("Error", error);
    }
    set_running(false);
}

gboolean on_capture_ended(gpointer msg_ptr) {
    std::unique_ptr<std::string> msg(static_cast<std::string*>(msg_ptr));
    if (g->worker.joinable() || g->running) stop_capture(*msg);
    return G_SOURCE_REMOVE;
}

bool parse(int argc, char** argv, Options& o);

// Cartella delle trascrizioni: scelta in engine.conf, altrimenti <documenti XDG>/Supertitle.
std::string transcript_dir() {
    if (!g->opt.transcript_dir.empty()) return g->opt.transcript_dir;
    const gchar* docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    return std::string(docs ? docs : g_get_home_dir()) + "/Supertitle";
}

// engine.conf e opzioni riletti a ogni Start: le preferenze cambiano il file e fanno Stop + Start
// sullo stesso processo. Configurazione non valida → resta quella precedente.
void reload_options() {
    Options o;
    if (!parse(g->argc, g->argv, o)) {
        std::fprintf(stderr, "[supertitled] invalid configuration, keeping the previous one\n");
        return;
    }
    o.pw_record = g->opt.pw_record;  // percorso già risolto
    g->opt = std::move(o);
}

bool start_capture(std::string& err) {
    if (g->running) return true;
    reload_options();
    lc::CaptionerCallbacks cb;
    cb.partial = [](const std::string& v) {
        {
            std::lock_guard<std::mutex> lk(g->partial_mu);
            if (v == g->last_partial) return;
            g->last_partial = v;
        }
        g->transcript.partial(v);
        emit("Partial", v);
    };
    cb.line = [](const std::string& l) {
        {
            std::lock_guard<std::mutex> lk(g->partial_mu);
            g->last_partial.clear();
        }
        g->transcript.line(l);
        emit("Line", l);
    };
    cb.log = [](const std::string& m) { std::fputs(m.c_str(), stderr); };
    lc::CaptionerConfig cfg = g->opt.cfg;
    cfg.quiet_gate = g->opt.source == "microphone";  // niente zeri esatti: pause dal livello
    for (const std::string* m : {&cfg.model, cfg.refine_pk ? &cfg.refine_model : nullptr}) {
        struct stat st;
        if (m && stat(m->c_str(), &st) != 0) {
            std::fprintf(stderr, "[supertitled] model not found: %s\n", m->c_str());
            // l'estensione lo traduce (po/): non cambiare il testo senza aggiornare engine.js e po/
            err = "speech models not found: run supertitle-download-models";
            return false;
        }
    }
    cfg.sample_rate = kRate;
    cfg.pk_wait = false;
    cfg.log_prefix = "[supertitled]";
    g->cap = lc::Captioner::create(cfg, cb, err);
    if (!g->cap) return false;
    if (!spawn_capture(err)) {
        reap_children();
        close_children();
        g->cap.reset();
        return false;
    }
    int audio_fd = -1;
    std::string pids;
    for (const auto& c : g->children) {
        if (c.audio) audio_fd = c.fd;
        pids += (pids.empty() ? "" : " ") + std::to_string(c.pid);
    }
    g->transcript.begin(g->opt.transcripts ? transcript_dir() : std::string());
    g->stopping.store(false);
    g->worker = std::thread(worker_main, audio_fd);
    set_running(true);
    std::fprintf(stderr, "[supertitled] capture started (child pids %s, source %s)\n", pids.c_str(),
                 g->opt.source.c_str());
    return true;
}

// Programma sostituito da un aggiornamento mentre il servizio era acceso (rpm/dnf rinomina il
// file nuovo sopra il vecchio: il nostro diventa "(deleted)").
bool binary_replaced() {
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return false;
    buf[n] = '\0';
    return g_str_has_suffix(buf, " (deleted)");
}

gboolean quit_loop(gpointer) {
    g_main_loop_quit(g->loop);
    return G_SOURCE_REMOVE;
}

void on_method(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
               GVariant*, GDBusMethodInvocation* inv, gpointer) {
    if (g_strcmp0(method, "Start") == 0 && !g->running && binary_replaced()) {
        // Si lascia il posto alla versione nuova: il client vede l'errore Updated, aspetta che
        // il nome sparisca dal bus e ripete Start, che attiva il programma aggiornato.
        std::fprintf(stderr, "[supertitled] program updated on disk, exiting to let the new version start\n");
        g_dbus_method_invocation_return_dbus_error(inv, "io.github.artu72.Supertitle1.Error.Updated",
                                                   "service updated, restarting");
        g_idle_add(quit_loop, nullptr);
    } else if (g_strcmp0(method, "Start") == 0) {
        std::string err;
        if (start_capture(err)) g_dbus_method_invocation_return_value(inv, nullptr);
        else {
            std::fprintf(stderr, "[supertitled] start failed: %s\n", err.c_str());
            g_dbus_method_invocation_return_dbus_error(inv, "io.github.artu72.Supertitle1.Error.Start", err.c_str());
        }
    } else if (g_strcmp0(method, "Stop") == 0) {
        stop_capture("");
        g_dbus_method_invocation_return_value(inv, nullptr);
    } else {
        g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.UnknownMethod", method);
    }
}

GVariant* on_get_property(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* prop,
                          GError** error, gpointer) {
    if (g_strcmp0(prop, "Running") == 0) return g_variant_new_boolean(g->running);
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "%s", prop);
    return nullptr;
}

const GDBusInterfaceVTable kVtable = {on_method, on_get_property, nullptr, {nullptr}};

void on_bus_acquired(GDBusConnection* conn, const gchar*, gpointer) {
    g->conn = conn;
    GError* err = nullptr;
    g->reg_id = g_dbus_connection_register_object(conn, kPath, g->info->interfaces[0], &kVtable, nullptr,
                                                  nullptr, &err);
    if (!g->reg_id) {
        std::fprintf(stderr, "[supertitled] object registration failed: %s\n", err->message);
        g_error_free(err);
        g_main_loop_quit(g->loop);
    }
}

void on_name_acquired(GDBusConnection*, const gchar* name, gpointer) {
    std::fprintf(stderr, "[supertitled] listening on D-Bus as %s\n", name);
    arm_idle_exit();
}

void on_name_lost(GDBusConnection* conn, const gchar* name, gpointer) {
    std::fprintf(stderr, "[supertitled] D-Bus name %s %s\n", name,
                 conn ? "already in use (service already running?)" : "not acquired: no session bus");
    g_main_loop_quit(g->loop);
}

gboolean on_unix_signal(gpointer) {
    std::fprintf(stderr, "[supertitled] signal received, shutting down\n");
    g_main_loop_quit(g->loop);
    return G_SOURCE_CONTINUE;
}

void usage(const char* argv0) {
    std::fprintf(stderr,
        "Usage: %s [options]\n"
        "  -m, --model PATH        GGUF of the fast stream (default %s)\n"
        "  -d, --device DEV        cpu | vulkan[:N] (default vulkan:0)\n"
        "  -l, --language CODE     it-IT, en-US, ... or auto (default it-IT)\n"
        "  --latency MS            80 | 160 | 320 | 560 | 1120 (default 160)\n"
        "  --refine none|parakeet|MS  second pass (default parakeet)\n"
        "  --refine-model PATH     Parakeet GGUF (default %s)\n"
        "  --refine-device DEV     second pass device (default cpu)\n"
        "  --source SRC            system (what the computer plays) | microphone (default system)\n"
        "  --target NODE           capture this PipeWire node instead of the default (for tests)\n"
        "  --transcripts on|off    save each session as .srt and .txt (default off)\n"
        "  --transcript-dir DIR    folder for transcripts (default <Documents>/Supertitle)\n"
        "  --config FILE           configuration (default $XDG_CONFIG_HOME/supertitle/engine.conf)\n"
        "  --exit-when-idle S      exit after S seconds without capture (default: never)\n"
        "  --replace               replace an instance already running on the bus\n"
        "  -V, --version           print the version\n"
        "Default models are searched in $XDG_DATA_HOME/supertitle/models, then in\n"
        "$XDG_DATA_DIRS/supertitle/models (download them with supertitle-download-models).\n",
        argv0, "<data>/nemotron-3.5-asr-streaming-0.6b.q8_0.gguf", "<data>/parakeet-tdt-0.6b-v3.q8_0.gguf");
}

bool is_true(const std::string& v) {
    return v == "true" || v == "1" || v == "yes" || v == "on";
}

void set_refine(Options& o, const std::string& v) {
    o.cfg.refine_pk = v == "parakeet";
    o.cfg.refine_ms = (v == "parakeet" || v == "none") ? 0 : std::atoi(v.c_str());
}

// engine.conf (GKeyFile):
//   [engine] model= device= language= latency=
//   [refine] mode=none|parakeet|MS model= device=
//   [capture] source=system|microphone
//   [transcript] save=true|false dir=
bool load_config(Options& o, const std::string& path, bool required) {
    GKeyFile* kf = g_key_file_new();
    GError* err = nullptr;
    if (!g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_NONE, &err)) {
        const bool missing = g_error_matches(err, G_FILE_ERROR, G_FILE_ERROR_NOENT);
        if (!missing || required) std::fprintf(stderr, "[supertitled] %s: %s\n", path.c_str(), err->message);
        g_error_free(err);
        g_key_file_free(kf);
        return missing && !required;
    }
    auto str = [&](const char* group, const char* key, auto&& apply) {
        if (gchar* v = g_key_file_get_string(kf, group, key, nullptr)) {
            gchar* t = g_strstrip(v);
            apply(std::string(t));
            g_free(v);
        }
    };
    str("engine", "model", [&](const std::string& v) { o.cfg.model = v; });
    str("engine", "device", [&](const std::string& v) { o.cfg.device = v; });
    str("engine", "language", [&](const std::string& v) { o.cfg.language = v; });
    str("engine", "latency", [&](const std::string& v) { o.cfg.latency_ms = std::atoi(v.c_str()); });
    str("refine", "mode", [&](const std::string& v) { set_refine(o, v); });
    str("refine", "model", [&](const std::string& v) { o.cfg.refine_model = v; });
    str("refine", "device", [&](const std::string& v) { o.cfg.refine_device = v; });
    str("capture", "source", [&](const std::string& v) { o.source = v; });
    str("transcript", "save", [&](const std::string& v) { o.transcripts = is_true(v); });
    str("transcript", "dir", [&](const std::string& v) { o.transcript_dir = v; });
    g_key_file_free(kf);
    std::fprintf(stderr, "[supertitled] configuration read from %s\n", path.c_str());
    return true;
}

// Modello predefinito: prima nella cartella dati dell'utente, poi in quelle di sistema
// (es. /usr/share/supertitle/models); se non c'è da nessuna parte, il percorso dell'utente.
std::string default_model(const char* name) {
    const std::string user = std::string(g_get_user_data_dir()) + "/supertitle/models/" + name;
    if (g_file_test(user.c_str(), G_FILE_TEST_EXISTS)) return user;
    for (const gchar* const* d = g_get_system_data_dirs(); *d; d++) {
        const std::string p = std::string(*d) + "/supertitle/models/" + name;
        if (g_file_test(p.c_str(), G_FILE_TEST_EXISTS)) return p;
    }
    return user;
}

bool parse(int argc, char** argv, Options& o) {
    o.cfg.model = default_model("nemotron-3.5-asr-streaming-0.6b.q8_0.gguf");
    o.cfg.refine_model = default_model("parakeet-tdt-0.6b-v3.q8_0.gguf");
    o.cfg.device = "vulkan:0";
    o.cfg.refine_pk = true;
    o.cfg.refine_device = "cpu";
    // prima il file di configurazione, poi le opzioni (che hanno la precedenza)
    for (int i = 1; i + 1 < argc; i++)
        if (std::string(argv[i]) == "--config") o.config = argv[i + 1];
    const bool required = !o.config.empty();
    if (o.config.empty()) o.config = std::string(g_get_user_config_dir()) + "/supertitle/engine.conf";
    if (!load_config(o, o.config, required)) return false;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", s.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (s == "-h" || s == "--help") { usage(argv[0]); std::exit(0); }
        else if (s == "-V" || s == "--version") { std::printf("supertitled %s\n", LC_VERSION); std::exit(0); }
        else if (s == "-m" || s == "--model") o.cfg.model = val();
        else if (s == "-d" || s == "--device") o.cfg.device = val();
        else if (s == "-l" || s == "--language") o.cfg.language = val();
        else if (s == "--latency") o.cfg.latency_ms = std::atoi(val().c_str());
        else if (s == "--refine") set_refine(o, val());
        else if (s == "--config") val();  // già letto
        else if (s == "--exit-when-idle") o.exit_when_idle = std::atoi(val().c_str());
        else if (s == "--refine-model") o.cfg.refine_model = val();
        else if (s == "--refine-device") o.cfg.refine_device = val();
        else if (s == "--source") o.source = val();
        else if (s == "--target") o.target = val();
        else if (s == "--transcripts") o.transcripts = is_true(val());
        else if (s == "--transcript-dir") o.transcript_dir = val();
        else if (s == "--replace") o.replace = true;
        else { std::fprintf(stderr, "unknown option: %s\n", s.c_str()); return false; }
    }
    if (lc::gpu_for(o.cfg.device) < -1 || lc::gpu_for(o.cfg.refine_device) < -1) {
        std::fprintf(stderr, "invalid device\n");
        return false;
    }
    if (lc::right_context_for(o.cfg.latency_ms) < -1 || (o.cfg.refine_ms && lc::right_context_for(o.cfg.refine_ms) < -1)) {
        std::fprintf(stderr, "invalid latency\n");
        return false;
    }
    if (o.source != "system" && o.source != "microphone") {
        std::fprintf(stderr, "invalid source: %s\n", o.source.c_str());
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    Daemon d;
    g = &d;
    d.argc = argc;
    d.argv = argv;
    if (!parse(argc, argv, d.opt)) { usage(argv[0]); return 2; }
    if (gchar* p = g_find_program_in_path(d.opt.pw_record.c_str())) {
        d.opt.pw_record = p;
        g_free(p);
    } else {
        std::fprintf(stderr, "pw-record not found (package pipewire-utils)\n");
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);

    d.info = g_dbus_node_info_new_for_xml(kIntrospection, nullptr);
    d.loop = g_main_loop_new(nullptr, FALSE);
    g_unix_signal_add(SIGINT, on_unix_signal, nullptr);
    g_unix_signal_add(SIGTERM, on_unix_signal, nullptr);
    d.own_id = g_bus_own_name(G_BUS_TYPE_SESSION, kBusName,
                              d.opt.replace ? static_cast<GBusNameOwnerFlags>(G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT |
                                                                               G_BUS_NAME_OWNER_FLAGS_REPLACE)
                                            : G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT,
                              on_bus_acquired, on_name_acquired, on_name_lost, nullptr, nullptr);
    g_main_loop_run(d.loop);

    stop_capture("");
    if (d.reg_id && d.conn) g_dbus_connection_unregister_object(d.conn, d.reg_id);
    g_bus_unown_name(d.own_id);
    g_dbus_node_info_unref(d.info);
    g_main_loop_unref(d.loop);
    std::fprintf(stderr, "[supertitled] terminated\n");
    return 0;
}
