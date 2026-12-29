// w3run: starts a recompiled executable. Maps the image, binds its imports to host thunks, makes the
// PEB and the first thread, runs the TLS callbacks and then the entry point.
//
// Usage: w3run [--names functions.tsv] [--trace-imports] [--timeout s] [--win-path C:\...\game.exe]
//              [--game-dir folder] [--data-dir folder] <witcher3.exe> [arguments for the game]
// --game-dir is the folder of the installation (bin, content), when the exe is not inside it.
// In an application (tools/app.py) the exe may be left out: host/w3win/app.m knows the game's folder. --data-dir
// is where drive C: lives (saves, temporary files), by default ~/Library/Application Support/w3.
// The library (libw3game.dylib of recomp/generate.py) is linked in; this file is not part of it.
#include "w3rt.h"
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ucontext.h>
#include <unistd.h>

// ---- function names (functions.tsv of the Ghidra export: rva, size, ..., name last)
typedef struct { u64 rva; char *name; } Name;
static Name *names;
static size_t name_count;

static int by_rva(const void *a, const void *b) {
    u64 x = ((const Name *)a)->rva, y = ((const Name *)b)->rva;
    return x < y ? -1 : x > y;
}

static void add_name(u64 rva, char *name) {
    static size_t cap;
    if (name_count == cap) names = realloc(names, (cap = cap ? cap * 2 : 1 << 16) * sizeof *names);
    names[name_count++] = (Name){rva, name};
}

// The functions of a recompiled DLL have the names of its exports: the nearest one before an address.
static void add_exports(void) {
    for (u32 i = 0; i < w3_module_count; i++) {
        u32 at = w3_modules[i].at, dir = P32(w3_image_directory(IMG + at, 0));
        char *start = 0;
        asprintf(&start, "%s", w3_modules[i].name);
        add_name(at, start);
        if (!dir) continue;
        u64 base = IMG + at, e = base + dir;
        for (u32 k = 0; k < P32(e + 24); k++) {
            u32 rva = P32(base + P32(e + 28) + 4 * P16(base + P32(e + 36) + 2 * k));
            char *name = 0;
            asprintf(&name, "%s!%s", w3_modules[i].name, (const char *)(base + P32(base + P32(e + 32) + 4 * k)));
            add_name(at + rva, name);
        }
    }
    qsort(names, name_count, sizeof *names, by_rva);
}

static void load_names(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "[RED] cannot read names from %s\n", path); return; }
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "0x", 2)) continue;
        line[strcspn(line, "\r\n")] = 0;
        char *last = strrchr(line, '\t');
        if (!last) continue;
        add_name(strtoull(line, 0, 16), strdup(last + 1));
    }
    fclose(f);
}

const char *w3_name_of(u64 rva, u64 *start) {
    size_t lo = 0, hi = name_count;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (names[mid].rva <= rva) lo = mid + 1; else hi = mid; }
    if (!lo) return 0;
    if (start) *start = names[lo - 1].rva;
    return names[lo - 1].name;
}

static void where(char *out, size_t n, u64 a) {
    u64 s, rva = a - IMG;
    const char *name = rva < 0x10000000 ? w3_name_of(rva, &s) : 0;
    if (name) snprintf(out, n, "%#llx %s+%#llx", rva, name, rva - s);
    else snprintf(out, n, "%#llx", rva);
}

// x86 return addresses on the emulated stack: a value in the image right after a call instruction.
static int after_call(u64 v) {
    u64 image = w3_image_at(v);
    if (!image || v - image < 0x1000) return 0;
    const u8 *p = (const u8 *)v;
    return p[-5] == 0xE8 || (p[-6] == 0xFF && p[-5] == 0x15) || (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0)
        || (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) || (p[-7] == 0xFF && (p[-6] & 0x38) == 0x10);
}

static void x86_stack(Ctx *c) {
    if (!c || !w3_self) return;
    u64 top = P64(c->teb + 8), found = 0;
    for (u64 a = c->sp & ~7ull; a + 8 <= top && found < 24; a += 8) {
        u64 v = P64(a);
        if (!after_call(v)) continue;
        char w[256];
        where(w, sizeof w, v);
        fprintf(stderr, "  x86 stack +%#llx: return to %s\n", a - c->sp, w);
        found++;
    }
}

void w3_red(Ctx *c, u64 rva, const char *what) {
    if (!c) c = w3_ctx();
    char w[256];
    where(w, sizeof w, IMG + rva);
    fprintf(stderr, "[RED] %s: %s\n", rva && w3_image_at(IMG + rva) ? w : "-", what);
    x86_stack(c);
    fflush(stderr);
    _exit(3);
}

// ---- signals
static void fault(int sig, siginfo_t *si, void *context) {
    if (sig == SIGBUS && w3_fix_unaligned(context)) return;
    ucontext_t *u = context;
    w3_on_fault(sig, si->si_addr, (u64)u->uc_mcontext->__ss.__pc);
    void *frames[32];
    backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
    x86_stack(w3_ctx());
    _exit(4);
}

static void timeout(int sig) {
    (void)sig;
    static const char m[] = "[RED] time limit reached\n";
    write(2, m, sizeof m - 1);
    _exit(5);
}

// ---- start
static u16 *widen(const char *s) {
    size_t n = strlen(s);
    u16 *w = calloc(n + 1, 2);
    for (size_t i = 0; i < n; i++) w[i] = (u8)s[i];
    return w;
}

typedef struct { u64 entry; u64 result; volatile int done; } Main;

// The host's main-thread loop (host/w3win/window_appkit.m): AppKit lives on the main thread, so it
// serves the main queue while the game runs on its own thread. Without a host, main just waits.
void w3_appkit_run_main(volatile int *done) __attribute__((weak_import));
// The host's files (host/w3win/path.c): 0, or what is wrong
const char *w3win_files_init(const u16 *image, const char *host_image, const char *game_dir, const char *data_dir) __attribute__((weak_import));

// The port as an application (host/w3win/app.m): the exe of the user's game, or 0; and a window with what went wrong
int w3win_app(void) __attribute__((weak_import));
const char *w3win_app_exe(void) __attribute__((weak_import));
void w3win_app_failed(const char *what) __attribute__((weak_import));

static int failed(const char *of, const char *what) {
    fprintf(stderr, "[RED] %s: %s\n", of, what);
    if (w3win_app_failed) w3win_app_failed(what);
    return 2;
}

static void *game_main(void *arg) {
    Main *m = arg;
    u64 reserve = P64(IMG + P32(IMG + 0x3C) + 24 + 72);  // SizeOfStackReserve
    W3Thread *t = w3_thread_new(reserve);
    if (!t) { fprintf(stderr, "[RED] cannot make the first thread\n"); _exit(2); }
    w3_thread_attach(t, 1);  // DLL_PROCESS_ATTACH for the TLS callbacks
    m->result = w3_game_call(m->entry, 0, 0);
    m->done = 1;
    return 0;
}

int main(int argc, char **argv) {
    const char *win_path = "C:\\witcher3\\bin\\x64_dx12\\witcher3.exe";
    const char *game_dir = 0, *data_dir = 0;
    unsigned seconds = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (!strcmp(argv[i], "--names") && i + 1 < argc) load_names(argv[++i]);
        else if (!strcmp(argv[i], "--trace-imports")) w3_trace_imports = 1;
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) seconds = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--win-path") && i + 1 < argc) win_path = argv[++i];
        else if (!strcmp(argv[i], "--game-dir") && i + 1 < argc) game_dir = argv[++i];
        else if (!strcmp(argv[i], "--data-dir") && i + 1 < argc) data_dir = argv[++i];
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    const char *exe = i < argc ? argv[i] : w3win_app_exe ? w3win_app_exe() : 0;
    if (!exe) {
        if (w3win_app && w3win_app()) return 0;  // the user gave no folder
        fprintf(stderr, "usage: w3run [options] <exe> [arguments]\n");
        return 2;
    }
    // No ray tracing unless the caller sets 1: the game makes ray tracing pipelines in the world even with the option
    // off, Metal compiles one for about 3 minutes, and loading another save waits for it
    setenv("MULLION_D3D12_RAYTRACING", "0", 0);
    // A pipeline is ready when its creation returns, unless the caller sets 1: the game makes most of them on worker
    // threads and does not draw what has none yet. Mullion's own way answers at once and compiles later, so the game
    // draws and its render thread waits: frames of up to 177 ms
    setenv("MULLION_D3D12_DEFER_PIPELINES", "0", 0);
    // Mullion compares every row that a shader reads through a table's CBV with the buffer's size: past the end D3D12
    // reads 0. Without that the frame is 0.9 ms shorter, and a shader that does read past an
    // end gets what lies there. MULLION_AIRCONV_SKIP= (empty) has the check back. It is in the key of the shader cache.
    setenv("MULLION_AIRCONV_SKIP", "cbuffer-bounds", 0);

    struct sigaction sa = {0};
    sa.sa_sigaction = fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGILL, &sa, 0);
    if (seconds) { signal(SIGALRM, timeout); alarm(seconds); }

    const char *e = w3_load_image(exe);
    if (e) return failed(exe, e);
    add_exports();
    // the command line as Windows writes it: the quoted program, then the arguments
    size_t n = strlen(win_path) + 3;
    for (int k = i + 1; k < argc; k++) n += strlen(argv[k]) + 1;
    char *line = malloc(n + 1);
    snprintf(line, n + 1, "\"%s\"", win_path);
    for (int k = i + 1; k < argc; k++) { strcat(line, " "); strcat(line, argv[k]); }
    u16 *path = widen(win_path);
    e = w3win_files_init ? w3win_files_init(path, exe, game_dir, data_dir) : 0;
    if (e) return failed("files", e);
    w3_process_init(widen(line), path);
    w3_bind_imports(path);
    w3_tls_init();
    w3_protect_image();

    Main m = {IMG + P32(IMG + P32(IMG + 0x3C) + 24 + 16), 0, 0};  // AddressOfEntryPoint
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512u << 20);  // native frames are larger than the x86 ones
    pthread_t h;
    if (pthread_create(&h, &a, game_main, &m)) { fprintf(stderr, "[RED] cannot start the game thread\n"); return 2; }
    if (w3_appkit_run_main) w3_appkit_run_main(&m.done);
    pthread_join(h, 0);
    fprintf(stderr, "entry point returned %#llx\n", m.result);
    fflush(stdout);
    fflush(stderr);
    _exit((int)m.result);  // as ExitProcess: other threads may still run, and exit() takes away what they use
}
