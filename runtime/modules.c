// Modules: the images (the exe and the DLLs recompiled with it), and a pseudo-module for every DLL the host stands in for.
//
// A DLL exists when the image imports from it (Windows loaded it with the process) or when the host
// implements at least one of its functions. Everything else is missing: LoadLibrary returns 0 with
// ERROR_MOD_NOT_FOUND and the game takes its own way without it.
// GetProcAddress gives thunk addresses, and 0 for functions nothing implements, so the game's
// fallbacks for optional APIs work.
#include "w3rt.h"
#include "unwind.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define ERROR_MOD_NOT_FOUND 126
#define ERROR_PROC_NOT_FOUND 127
#define ERROR_INSUFFICIENT_BUFFER 122
void w3_SetLastError(u32);

// ---- import table lookups
static u64 import_thunk[W3_THUNKS];  // by index in w3_imports

u64 w3_thunk_of(const W3Import *im) {
    u32 k = (u32)(im - w3_imports);
    u64 a = __atomic_load_n(&import_thunk[k], __ATOMIC_ACQUIRE);
    if (a) return a;
    char *name = 0;
    asprintf(&name, "%s!%s", im->dll, im->name);
    u64 mine = w3_thunk_new(im->thunk, name), none = 0;
    // two threads may race: both addresses work, the first one stays
    return __atomic_compare_exchange_n(&import_thunk[k], &none, mine, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ? mine : none;
}

const W3Import *w3_import(const char *dll, const char *name) {
    u32 lo = 0, hi = w3_import_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        int d = strcasecmp(w3_imports[mid].dll, dll);
        if (!d) d = strcmp(w3_imports[mid].name, name);
        if (d < 0) lo = mid + 1; else hi = mid;
    }
    return lo < w3_import_count && !strcasecmp(w3_imports[lo].dll, dll) && !strcmp(w3_imports[lo].name, name) ? &w3_imports[lo] : 0;
}

// ---- the module table
typedef struct { char name[64]; u8 *base; int implemented; } Module;
static Module modules[256];
static int module_count;
static const u16 *image_path;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

// A header that code reading a module through its HMODULE can walk: MZ, PE, an empty optional header.
static u8 *fake_header(void) {
    u8 *h = aligned_alloc(0x1000, 0x1000);
    memset(h, 0, 0x1000);
    u64 b = (u64)h;
    Q16(b, 0x5A4D); Q32(b + 0x3C, 0x40);
    Q32(b + 0x40, 0x4550); Q16(b + 0x44, 0x8664); Q16(b + 0x54, 240); Q16(b + 0x56, 0x2022);
    Q16(b + 0x58, 0x20B); Q64(b + 0x58 + 24, b); Q32(b + 0x58 + 56, 0x1000); Q32(b + 0x58 + 108, 16);
    return h;
}

static void norm(char *out, const char *in) {  // lower case, no directory, with .dll
    const char *s = in;
    for (const char *p = in; *p; p++) if (*p == '\\' || *p == '/') s = p + 1;
    size_t n = 0;
    for (; s[n] && n < 59; n++) out[n] = (char)(s[n] >= 'A' && s[n] <= 'Z' ? s[n] + 32 : s[n]);
    out[n] = 0;
    if (!strchr(out, '.')) strcat(out, ".dll");
}

static void narrow(char *out, size_t size, const u16 *w) {
    size_t n = 0;
    for (; w && w[n] && n + 1 < size; n++) out[n] = w[n] < 128 ? (char)w[n] : '?';
    out[n] = 0;
}

static Module *find(const char *name, int create) {
    char n[64];
    norm(n, name);
    for (int i = 0; i < module_count; i++) if (!strcmp(modules[i].name, n)) return &modules[i];
    if (!create) return 0;
    int implemented = 0, known = 0;
    for (u32 i = 0; i < w3_import_count; i++)
        if (!strcasecmp(w3_imports[i].dll, n)) { known = 1; implemented |= w3_imports[i].impl != 0; }
    if (!known || (!implemented && create < 2) || module_count == 256) return 0;
    Module *m = &modules[module_count++];
    strcpy(m->name, n);
    m->base = fake_header();
    m->implemented = implemented;
    return m;
}

// Entries are only appended and never change once written, so a found one stays valid after the unlock.
static Module *by_base(u64 h) {
    Module *m = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < module_count && !m; i++) if ((u64)modules[i].base == h) m = &modules[i];
    pthread_mutex_unlock(&lock);
    return m;
}

// ---- the images: the exe and the DLLs recompiled with it (w3_modules). Their HMODULE is their base.
// The DLL a name means, or 0.
static u64 loaded(const char *name) {
    char n[64], m[64];
    norm(n, name);
    for (u32 i = 0; i < w3_module_count; i++) {
        norm(m, w3_modules[i].name);
        if (!strcmp(n, m)) return IMG + w3_modules[i].at;
    }
    return 0;
}

static int is_image(void *h) { return h && w3_image_at((u64)h) == (u64)h; }

// An export of an image: the address of its x86 code, which the dispatcher knows, or of its data. The names
// are in strcmp order, as GetProcAddress of Windows expects them.
static u64 export_of(u64 image, const char *name) {
    u64 d = w3_image_directory(image, 0);
    u32 dir = P32(d), size = P32(d + 4);
    if (!dir) return 0;
    u64 e = image + dir;
    u32 lo = 0, hi = P32(e + 24), funcs = P32(e + 28), names = P32(e + 32), ords = P32(e + 36);
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        int c = strcmp((const char *)(image + P32(image + names + 4 * mid)), name);
        if (!c) {
            u32 rva = P32(image + funcs + 4 * P16(image + ords + 2 * mid));
            return rva - dir < size ? 0 : image + rva;  // a forwarder: none expected
        }
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return 0;
}

// The import directory of an image: every slot gets the export of a DLL that was recompiled too, or the
// thunk of the host's function. One that neither knows gets a thunk that stops with its name.
static int bind(u64 image) {
    u32 dir = P32(w3_image_directory(image, 1)), delay = P32(w3_image_directory(image, 13));
    int unknown = 0;
    for (u64 d = image + dir; dir && P32(d + 12); d += 20) {
        const char *dll = (const char *)(image + P32(d + 12));
        u64 from = loaded(dll);
        if (!from) {
            pthread_mutex_lock(&lock);
            find(dll, 2);  // loaded with the process
            pthread_mutex_unlock(&lock);
        }
        u64 names = image + (P32(d) ? P32(d) : P32(d + 16)), slots = image + P32(d + 16);
        for (u64 k = 0; P64(names + 8 * k); k++) {
            u64 v = P64(names + 8 * k);
            char ord[16];
            const char *fn = v >> 63 ? (snprintf(ord, sizeof ord, "#%llu", v & 0xFFFF), ord) : (const char *)(image + (u32)v + 2);
            const W3Import *im = from ? 0 : w3_import(dll, fn);
            u64 a = from ? export_of(from, fn) : im ? w3_thunk_of(im) : 0;
            if (!a) {
                char *label = 0;
                asprintf(&label, "%s!%s (%s)", dll, fn, from ? "the DLL does not export it" : "not in the host table");
                a = w3_thunk_new(0, label);
                unknown++;
            }
            Q64(slots + 8 * k, a);
        }
    }
    if (delay) fprintf(stderr, "[RED] the image has delay imports, which the runtime does not bind\n");
    return unknown;
}

void w3_bind_imports(const u16 *path) {
    image_path = path;
    int unknown = bind(IMG);
    for (u32 i = 0; i < w3_module_count; i++) unknown += bind(IMG + w3_modules[i].at);
    if (unknown) fprintf(stderr, "[RED] %d imports have no function: they stop when called\n", unknown);
}

void *w3_GetModuleHandleA(const char *name) {
    if (!name) return (void *)IMG;
    u64 image = loaded(name);
    if (image) return (void *)image;
    pthread_mutex_lock(&lock);
    Module *m = find(name, 0);
    pthread_mutex_unlock(&lock);
    if (!m) { w3_SetLastError(ERROR_MOD_NOT_FOUND); return 0; }
    return m->base;
}

void *w3_GetModuleHandleW(const u16 *name) {
    if (!name) return (void *)IMG;
    char n[260];
    narrow(n, sizeof n, name);
    if (image_path) {  // the image by its own file name
        char self[260], a[64], b[64];
        narrow(self, sizeof self, image_path);
        norm(a, self); norm(b, n);
        if (!strcmp(a, b)) return (void *)IMG;
    }
    return w3_GetModuleHandleA(n);
}

#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 4

s32 w3_GetModuleHandleExW(u32 flags, const u16 *name, void **out) {
    if (!out) return 0;
    if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) {
        u64 a = (u64)name;
        void *found = (void *)w3_image_at(a);
        pthread_mutex_lock(&lock);
        for (int i = 0; i < module_count && !found; i++)
            if (a - (u64)modules[i].base < 0x1000) found = modules[i].base;
        pthread_mutex_unlock(&lock);
        if (found) { *out = found; return 1; }
        *out = 0;
        w3_SetLastError(ERROR_MOD_NOT_FOUND);
        return 0;
    }
    *out = w3_GetModuleHandleW(name);
    return *out != 0;
}

void *w3_LoadLibraryA(const char *name) {
    if (!name) return 0;
    u64 image = loaded(name);
    if (image) return (void *)image;
    pthread_mutex_lock(&lock);
    Module *m = find(name, 1);
    pthread_mutex_unlock(&lock);
    if (!m) {
        if (w3_trace_imports) fprintf(stderr, "LoadLibrary %s: missing\n", name);
        w3_SetLastError(ERROR_MOD_NOT_FOUND);
        return 0;
    }
    return m->base;
}

void *w3_LoadLibraryW(const u16 *name) {
    char n[260];
    narrow(n, sizeof n, name);
    return name ? w3_LoadLibraryA(n) : 0;
}

void *w3_LoadLibraryExW(const u16 *name, void *file, u32 flags) {
    (void)file;
    (void)flags;  // LOAD_LIBRARY_SEARCH_*, AS_DATAFILE: the pseudo-module serves all of them
    return w3_LoadLibraryW(name);
}

s32 w3_FreeLibrary(void *h) { return is_image(h) || by_base((u64)h) ? 1 : 0; }

void *w3_GetProcAddress(void *h, const char *name) {
    if ((u64)name < 0x10000) { w3_SetLastError(ERROR_PROC_NOT_FOUND); return 0; }  // ordinals: none needed
    if (is_image(h)) {
        void *f = (void *)export_of((u64)h, name);
        if (!f) w3_SetLastError(ERROR_PROC_NOT_FOUND);
        return f;
    }
    Module *m = by_base((u64)h);
    const W3Import *im = m ? w3_import(m->name, name) : 0;
    if (w3_trace_imports) fprintf(stderr, "GetProcAddress %s!%s: %s\n", m ? m->name : "?", name, im && im->impl ? "ok" : "missing");
    if (!im || !im->impl) { w3_SetLastError(ERROR_PROC_NOT_FOUND); return 0; }
    return (void *)w3_thunk_of(im);
}

static u32 copy_name(u16 *out, u32 size, const char *s) {
    u32 n = (u32)strlen(s);
    if (!size) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    u32 k = n < size ? n : size - 1;
    for (u32 i = 0; i < k; i++) out[i] = (u8)s[i];
    out[k] = 0;
    if (n >= size) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return size; }
    return n;
}

u32 w3_GetModuleFileNameW(void *h, u16 *out, u32 size) {
    if (!h || h == (void *)IMG) {
        u32 n = 0;
        while (image_path && image_path[n]) n++;
        if (!size) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
        u32 k = n < size ? n : size - 1;
        memcpy(out, image_path, 2 * k);
        out[k] = 0;
        if (n >= size) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return size; }
        return n;
    }
    for (u32 i = 0; i < w3_module_count; i++) {
        if ((u64)h != IMG + w3_modules[i].at) continue;
        char path[512];  // next to the exe
        narrow(path, sizeof path - 64, image_path);
        char *slash = strrchr(path, '\\');
        snprintf(slash ? slash + 1 : path, 64, "%s", w3_modules[i].name);
        return copy_name(out, size, path);
    }
    Module *m = by_base((u64)h);
    if (!m) { w3_SetLastError(ERROR_MOD_NOT_FOUND); return 0; }
    char path[96];
    snprintf(path, sizeof path, "C:\\Windows\\System32\\%s", m->name);
    return copy_name(out, size, path);
}

u32 w3_GetModuleFileNameA(void *h, char *out, u32 size) {
    u16 w[260];
    u32 n = w3_GetModuleFileNameW(h, w, 260);
    if (!size) return 0;
    u32 k = n < size ? n : size - 1;
    for (u32 i = 0; i < k; i++) out[i] = w[i] < 128 ? (char)w[i] : '?';
    out[k] = 0;
    return n < size ? n : size;
}

// ---- the two lookups of the exception group; the unwinder itself is runtime/unwind.c
void *w3_RtlPcToFileHeader(void *pc, void **base) {
    void *b = (void *)w3_image_at((u64)pc);
    if (base) *base = b;
    return b;
}

void *w3_RtlLookupFunctionEntry(u64 pc, u64 *base, void *history) {
    (void)history;
    u64 image = w3_image_at(pc), e = image ? w3_unwind_lookup(image, pc) : 0;  // runtime/unwind.c, checked against Windows
    if (base) *base = e ? image : 0;
    return (void *)e;
}
