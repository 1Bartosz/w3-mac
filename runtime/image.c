// Puts the PE images of the process in memory: the exe at W3_IMAGE_BASE, the thunk area after it, then the DLLs
// that were recompiled with it. Sections, zero fill, relocations. Code is data here, never run.
#include "w3rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

static u32 u32at(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 u64at(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }

// Without recomp/build.py's table of them there are no DLLs. Weak: the compiler may not take these values for granted.
__attribute__((weak)) const W3Module w3_modules[1] = {{0}};
__attribute__((weak)) const u32 w3_module_count = 0;

// One image at base. module: what the code was made from, 0 for the exe.
static const char *load(const char *path, u64 base, const W3Module *module) {
    FILE *f = fopen(path, "rb");
    if (!f) return "cannot open the image";
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    u8 *file = malloc((size_t)n);
    if (fread(file, 1, (size_t)n, f) != (size_t)n) return "cannot read the image";
    fclose(f);
    const u8 *pe = file + u32at(file + 0x3C), *opt = pe + 24;
    u64 old = u64at(opt + 24);
    u32 size = u32at(opt + 56), headers = u32at(opt + 60), sections = pe[6] | pe[7] << 8;
    if (module && (size != module->size || u32at(pe + 8) != module->stamp)) return "not the build its code was recompiled from";
    // Writable as a whole: PE sections are 4 KB aligned, pages here are 16 KB.
    void *at = mmap((void *)base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    if (at == MAP_FAILED) return "cannot map the image at its base";
    memcpy(at, file, headers);
    const u8 *s = opt + (pe[20] | pe[21] << 8);
    for (u32 i = 0; i < sections; i++, s += 40) {
        u32 vsize = u32at(s + 8), rva = u32at(s + 12), raw = u32at(s + 16), off = u32at(s + 20);
        memcpy((u8 *)base + rva, file + off, raw < vsize ? raw : vsize);
    }
    u32 r = u32at(opt + 112 + 40), end = r + u32at(opt + 112 + 44);
    while (r + 8 <= end) {
        u32 page = P32(base + r), block = P32(base + r + 4);
        if (block < 8) break;
        for (u32 k = 8; k < block; k += 2) {
            u16 x = P16(base + r + k);
            if (x >> 12 == 10) Q64(base + page + (x & 0xFFF), P64(base + page + (x & 0xFFF)) - old + base);
            else if (x >> 12) return "unknown relocation type";
        }
        r += block;
    }
    free(file);
    return 0;
}

static u32 exe_size;  // 0 until the images are loaded

// 0, or a text that says what is wrong
const char *w3_load_image(const char *path) {
    const char *e = load(path, IMG, 0);
    if (e) return e;
    // The thunk area right after the exe: int3 everywhere, never run, only an address range.
    u64 area = (IMG + w3_image_size(IMG) + 0xFFFF) & ~0xFFFFull, end = area + 16ull * W3_THUNKS;
    void *t = mmap((void *)area, 16ull * W3_THUNKS, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    if (t == MAP_FAILED) return "cannot map the thunk area";
    memset(t, 0xCC, 16ull * W3_THUNKS);
    mprotect(t, 16ull * W3_THUNKS, PROT_READ);
    if (w3_module_count > W3_MODULES) return "more DLLs than W3_MODULES";
    const char *slash = strrchr(path, '/');
    for (u32 i = 0; i < w3_module_count; i++) {
        const W3Module *m = &w3_modules[i];
        static char dll[2048], what[2200];
        snprintf(dll, sizeof dll, "%.*s%s", slash ? (int)(slash + 1 - path) : 0, path, m->name);
        if (IMG + m->at < end) return "the place of a DLL is inside the exe or its thunk area";
        if ((e = load(dll, IMG + m->at, m))) { snprintf(what, sizeof what, "%s: %s", dll, e); return what; }
        end = IMG + m->at + m->size;
    }
    w3_thunk_base = area;
    exe_size = w3_image_size(IMG);
    return 0;
}

u64 w3_image_at(u64 a) {
    if (a - IMG < exe_size) return IMG;
    for (u32 i = 0; exe_size && i < w3_module_count; i++) if (a - IMG - w3_modules[i].at < w3_modules[i].size) return IMG + w3_modules[i].at;
    return 0;
}

static struct { u64 start, end; } readonly[32];  // for the fault message
static u32 readonly_count;

int w3_readonly(u64 a) {
    for (u32 i = 0; i < readonly_count; i++) if (a >= readonly[i].start && a < readonly[i].end) return 1;
    return 0;
}

static void protect(u64 base) {
    const u8 *pe = (const u8 *)base + P32(base + 0x3C), *opt = pe + 24;
    const u8 *s = opt + (pe[20] | pe[21] << 8);
    u32 sections = pe[6] | pe[7] << 8, start = 0, end = 0;
    for (u32 i = 0; i <= sections; i++, s += 40) {
        u32 rva = i < sections ? u32at(s + 12) : 0, vsize = i < sections ? u32at(s + 8) : 0;
        int ro = i < sections && !(u32at(s + 36) & 0x80000000u);
        if (ro && end && rva <= ((end + 0xFFF) & ~0xFFFu)) { end = rva + vsize; continue; }  // runs on
        u64 a = (base + start + 0x3FFF) & ~0x3FFFull, b = (base + ((end + 0xFFF) & ~0xFFFu)) & ~0x3FFFull;  // a section fills its 4 KB pages
        if (end && b > a) {
            mprotect((void *)a, b - a, PROT_READ);
            if (readonly_count < 32) readonly[readonly_count].start = a, readonly[readonly_count++].end = b;
        }
        start = rva, end = ro ? rva + vsize : 0;
    }
}

// After the loader has written the IATs: sections without write access become read-only, as far as
// whole 16 KB pages lie in them. recomp/semantics.py loads from them without x86 order, which is right
// only while nothing writes there; a write now stops with SIGBUS instead of passing unnoticed.
void w3_protect_image(void) {
    protect(IMG);
    for (u32 i = 0; i < w3_module_count; i++) protect(IMG + w3_modules[i].at);
}
