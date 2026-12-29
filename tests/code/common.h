// Shared by the two runners of tests/test_code.py: how a run starts, what memory holds, what a call
// returns and what is compared. Both sides must do exactly the same here.
#pragma once
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct {  // the layout of Ctx in runtime/ctx.h
    uint64_t ax, cx, dx, bx, sp, bp, si, di, r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t x[32], y[32];
    uint64_t rip, teb;
    uint8_t cf, pf, zf, sf, of;
    uint32_t mxcsr;
    double st[8];
    uint32_t top;
} __attribute__((aligned(16))) State;

#define BASE 0x10040000000ull
#define IMAGE_SIZE 0x9F04000ull  // SIZE in recomp/testimage.py
#define STUBS (BASE + 0x8000000)
#define HOST (BASE + 0x9F00000)
#define STACK 0x10100000000ull
#define SAND 0x11000000000ull
#define PAGE 0x4000ull
enum { DONE = 1, CALLS, BAD, TRAP, LIMIT, FUEL, HANG, SPLIT };  // SPLIT: a locked operation across a 16-byte boundary, which the runtime refuses
enum { MAX_CALLS = 24, MAX_PAGES = 40 };

typedef struct { uint32_t test, entry, owner; } Case;  // owner: the function the entry belongs to
typedef struct { uint32_t status, calls; uint64_t memory, where, hash[MAX_CALLS + 1], nan_memory, nan_hash[MAX_CALLS + 1]; } Result;  // nan_*: all NaNs count as one

static uint64_t seed, data_lo, data_hi, chkstk, text_hi;  // the writable section, __chkstk, end of the game's code
static int image_file, dump;
static struct { uint64_t at; int image; } pages[MAX_PAGES];
static int page_count;
static uint8_t *pristine, scratch[PAGE];
static Result res;
static sigjmp_buf stop_at, *stop_to = &stop_at;

// With W3_MASKS (recomp/regs.py, Lifter.proto): which registers a checkpoint compares and a call
// changes. Without it every register counts. Bits as in regs.py: 0-15 general, 16-31 xmm, 32-47 upper ymm.
typedef struct { uint32_t rva, pad; uint64_t r, w, leave; } Mask;
static const Mask *masks;
static size_t mask_count;
static uint64_t end_mask = ~0ull;
#define R_ABI 0xffcff3feull      // regs.R_ABI
#define W_ABI 0xffff003f0f17ull   // regs.W_ABI
static Mask mask_of(uint64_t at) {
    Mask m = {0, 0, ~0ull, ~0ull, ~0ull};
    if (!masks) return m;
    m.r = R_ABI, m.w = W_ABI;
    size_t lo = 0, hi = mask_count;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (masks[mid].rva < at - BASE) lo = mid + 1; else hi = mid; }
    return lo < mask_count && masks[lo].rva == at - BASE ? masks[lo] : m;
}
// With W3_SITES (Protocol.catch): a call inside a try range also hands over the nonvolatiles its catch
// continuations read, because the unwinder takes them from the context. Keyed by the return address.
typedef struct { uint32_t rva, pad; uint64_t caught; } Site;
static const Site *sites;
static size_t site_count;
static uint64_t site_of(uint64_t back) {
    size_t lo = 0, hi = site_count;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (sites[mid].rva < back - BASE) lo = mid + 1; else hi = mid; }
    return lo < site_count && sites[lo].rva == back - BASE ? sites[lo].caught : 0;
}
static const void *map_table(const char *name, size_t *n, size_t size, int may_be_empty) {
    const char *path = getenv(name);
    if (!path) return 0;
    int f = open(path, O_RDONLY);
    if (f < 0) { fprintf(stderr, "[RED] %s: cannot open %s: %s\n", name, path, strerror(errno)); exit(3); }
    off_t z = lseek(f, 0, SEEK_END);
    if (z <= 0) {
        close(f);
        if (may_be_empty) return 0;
        fprintf(stderr, "[RED] %s: %s is empty\n", name, path); exit(3);
    }
    const void *m = mmap(0, z, PROT_READ, MAP_PRIVATE, f, 0);
    if (m == MAP_FAILED) { fprintf(stderr, "[RED] %s: cannot map %s: %s\n", name, path, strerror(errno)); exit(3); }
    close(f);  // the mapping stays
    *n = z / size;
    return m;
}
static void open_masks(void) {
    masks = map_table("W3_MASKS", &mask_count, sizeof(Mask), 0);
    sites = map_table("W3_SITES", &site_count, sizeof(Site), 1);
}
static inline int counted(uint64_t mask, int word) {
    return mask >> (word < 16 ? word : word < 48 ? 16 + (word - 16) / 2 : 32 + (word - 48) / 2) & 1;
}

static inline uint64_t one_nan(uint64_t v) {
    if ((v >> 32 & 0x7FFFFFFF) > 0x7F800000 || (v & ~0ull >> 1) > 0x7FF0000000000000ull) return 0x7FF8000000000000ull;  // a double or the upper float
    return (v & 0x7FFFFFFF) > 0x7F800000 ? v >> 32 << 32 | 0x7FC00000 : v;
}

static inline uint64_t mix(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ z >> 27) * 0x94D049BB133111EBull;
    return z ^ z >> 31;
}

// One 8-byte value: pointers, small numbers, floats, doubles, noise. The seed shifts the odds, so that
// some runs are full of pointers and others of zeros.
static inline uint64_t value(uint64_t h) {
    static const uint8_t odds[8][5] = {{9, 12, 14, 15, 16}, {13, 15, 15, 15, 16}, {4, 13, 14, 15, 16}, {6, 8, 13, 15, 16},
                                       {16}, {15, 16}, {14, 16}, {12, 12, 16}};
    const uint8_t *o = odds[seed & 7];
    unsigned k = h & 15, v;
    h >>= 4;
    if (k < o[0]) return SAND + (h & 15) * 0x10000 + (h >> 4 & 0x1FF) * 16;
    if (k < o[1]) return h & 1 ? 0 : h & 2 ? h >> 3 & 7 : h >> 3 & 0xFF;
    if (k < o[2]) {
        float f[2] = {(float)(int)((h >> 4 & 0xFFFF) - 0x8000) / 256, (float)(int)((h >> 24 & 0xFFFF) - 0x8000) / 4096};
        uint64_t r;
        memcpy(&r, f, 8);
        return r;
    }
    if (k < o[3]) {
        double d = (double)((int64_t)(h >> 4 & 0xFFFFFF) - 0x800000) / 1024;
        uint64_t r;
        memcpy(&r, &d, 8);
        return r;
    }
    v = h & 3;
    return v == 0 ? (uint64_t)(int64_t)(int32_t)(h >> 8) : v == 1 ? (uint32_t)(h >> 8) : v == 2 ? ~0ull : mix(h);
}

static void fill(uint64_t at, uint64_t *p) {
    uint64_t k = mix(at ^ mix(seed >> 3));
    for (unsigned i = 0; i < PAGE / 8; i++) p[i] = value(mix(k + i));
}

static void stop(int status) { res.status = status; siglongjmp(*stop_to, 1); }

// A fault at `at`: 1 when memory is there now and the access can be repeated.
static int supply(uint64_t at) {
    uint64_t page = at & ~(PAGE - 1);
    int image = at >= BASE && at < BASE + IMAGE_SIZE;
    res.where = at;
    if (image ? at < data_lo || at >= data_hi : at < 0x8000000000ull || at >= 0x600000000000ull) return 0;
    for (int i = 0; i < page_count; i++) if (pages[i].at == page) return 0;
    if (page_count == MAX_PAGES) stop(LIMIT);
    if (image) { if (mprotect((void *)page, PAGE, PROT_READ | PROT_WRITE)) return 0; }
    else {
        if (mmap((void *)page, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED) return 0;
        fill(page, (uint64_t *)page);
    }
    pages[page_count].at = page;
    pages[page_count++].image = image;
    return 1;
}

// Can the 8 bytes be read without a fault?
static int known(uint64_t at) {
    if (at >= BASE && at + 8 <= BASE + IMAGE_SIZE) return 1;
    int a = 0, b = 0;
    for (int i = 0; i < page_count; i++) { a |= pages[i].at == (at & ~(PAGE - 1)); b |= pages[i].at == (at + 7 & ~(PAGE - 1)); }
    return a && b;
}

// Does an indirect call end at this address?
static int after_call(uint64_t at) {
    if (at < BASE + 16 || at >= text_hi) return 0;
    for (int n = 2; n < 9; n++) {
        const uint8_t *p = (const uint8_t *)at - n;
        if ((*p & 0xF0) == 0x40) p++;
        if (p[0] == 0xFF && (p[1] >> 3 & 7) == 2) return 1;
    }
    return 0;
}

// Did the original get to this address without code by ret, from a frame nobody called? The rest are calls and jumps.
static int by_ret(uint64_t sp, uint64_t rip) {
    return !(known(sp) && (*(uint64_t *)sp == STUBS || after_call(*(uint64_t *)sp))) && known(sp - 8) && *(uint64_t *)(sp - 8) == rip;
}

static inline int counted(uint64_t mask, int word);
static void show(const char *what, const State *s, uint64_t target, uint64_t m) {  // only what the checkpoint compares
    static const char *n[] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "8", "9", "10", "11", "12", "13", "14", "15"};
    printf("%s %#llx\n", what, target - BASE);
    for (int i = 0; i < 16; i++) if (counted(m, i)) printf("  r%s %#llx\n", n[i], ((uint64_t *)s)[i]);
    for (int i = 0; i < 16; i++) {
        if (counted(m, 16 + 2 * i)) printf("  x%d %016llx %016llx\n", i, s->x[2 * i + 1], s->x[2 * i]);
        if (counted(m, 48 + 2 * i)) printf("  y%d %016llx %016llx\n", i, s->y[2 * i + 1], s->y[2 * i]);
    }
}

static void checkpoint(const State *s, uint64_t target) {
    uint64_t h = mix(target), l = h, m = target ? mask_of(target).r : end_mask;
    if (target && sites && known(s->sp)) m |= site_of(*(const uint64_t *)s->sp);
    const uint64_t *w = (const uint64_t *)s;
    for (int i = 0; i < 80; i++) h = (h ^ (counted(m, i) ? w[i] : 0)) * 0x9FB21C651E98DF25ull, h ^= h >> 32;
    for (int i = 0; i < 80; i++) l = (l ^ (!counted(m, i) ? 0 : i < 16 ? w[i] : one_nan(w[i]))) * 0x9FB21C651E98DF25ull, l ^= l >> 32;
    if (dump) show(target ? "call" : "end", s, target, m);
    res.nan_hash[res.calls] = l;
    res.hash[res.calls++] = h;
}

// The function called `target`. Records the state and returns made-up results.
static void event(State *s, uint64_t target) {
    res.where = target;
    if (target >= 0x800000000000ull) stop(BAD);
    checkpoint(s, target);
    if (res.calls == MAX_CALLS) stop(CALLS);
    if (target != chkstk) {
        uint64_t k = mix(seed ^ res.calls * 0x1234567ull ^ target), m = mask_of(target).w, *g = (uint64_t *)s;
        static const int gpr[] = {0, 1, 2, 8, 9, 10, 11};
        for (int i = 0; i < 7; i++) if (m >> gpr[i] & 1) g[gpr[i]] = value(mix(k + i));
        for (int i = 0; i < 12; i++) if (m >> (16 + i / 2) & 1) s->x[i] = value(mix(k + 7 + i) & ~15ull | 12);
        for (int i = 0; i < 32; i++) if (masks && m >> (32 + i / 2) & 1) s->y[i] = value(mix(k + 19 + i));  // some return a whole ymm register
    }
    s->sp += 8;
}

// State before run `n` of an entry point. Starts of functions get the exit stub as return address.
static void begin(State *s, uint64_t entry, int function, uint64_t run, uint32_t owner) {
    seed = run;
    // Entered at its start, the function must also keep what it does not change. Entered in the middle
    // its prologue did not run, so the nonvolatiles it restores come from random stack.
    if (masks) { Mask m = mask_of(BASE + owner); end_mask = (m.leave | (function ? ~m.w : 0)) & 0xFFFFFFFFFFFFull; }
    static uint64_t entry_shown, run_shown;
    static int asked = -1;
    if (asked < 0) {  // W3_DUMP=entry:run prints that run
        char *e = getenv("W3_DUMP");
        if ((asked = e != 0)) entry_shown = BASE + strtoull(e, &e, 0), run_shown = strtoull(e + 1, 0, 0);
    }
    dump = asked && entry == entry_shown && run == run_shown;
    memset(s, 0, sizeof *s);
    uint64_t k = mix(mix(run) ^ entry), *w = (uint64_t *)s;
    for (int i = 0; i < 16; i++) w[i] = value(mix(k + i));
    for (int i = 0; i < 32; i++) { w[16 + i] = value(mix(k + 16 + i) & ~15ull | (i & 2 ? 11 : 13)); w[48 + i] = value(mix(k + 48 + i)); }
    if (function) s->cx = SAND + (k & 15) * 0x10000 + 0x100;
    int side = mix(run) & 1;  // which way the stack is aligned inside a function
    s->sp = STACK + 0x8000 - (function || side ? 8 : 0);
    if (!(mix(run) & 2)) s->bp = s->sp + 0x80 + (side ? 8 : 0);
    s->rip = entry;
    s->mxcsr = 0x1F80;
    k = mix(k + 99);
    s->cf = k & 1; s->pf = k >> 1 & 1; s->zf = k >> 2 & 1; s->sf = k >> 3 & 1; s->of = k >> 4 & 1;
    memset(&res, 0, sizeof res);
    page_count = 0;
    if (function) { supply(s->sp); *(uint64_t *)s->sp = STUBS; }
}

// Hash of all memory that changed; puts everything back.
static void finish(void) {
    uint64_t sum = 0, loose = 0;
    for (int i = 0; i < page_count; i++) {
        uint64_t at = pages[i].at, *now = (uint64_t *)at, *was = (uint64_t *)scratch;
        if (dump) printf("page %#llx%s\n", at, pages[i].image ? " image" : "");
        if (pages[i].image) was = (uint64_t *)(pristine + (at - BASE)); else fill(at, was);
        for (unsigned k = 0; k < PAGE / 8; k++)
            if (now[k] != was[k]) {
                sum += mix((at + 8 * k) ^ mix(now[k]));
                if (one_nan(now[k]) != one_nan(was[k])) loose += mix((at + 8 * k) ^ mix(one_nan(now[k])));
                if (dump) printf("  mem %#llx %016llx\n", at + 8 * k, now[k]);
            }
        if (pages[i].image) { memcpy(now, was, PAGE); mprotect(now, PAGE, PROT_READ); }
        else munmap(now, PAGE);
    }
    res.memory = sum;
    res.nan_memory = loose;
}

static void open_image(const char *path, const char *lo, const char *hi, const char *probe) {
    open_masks();
    image_file = open(path, O_RDONLY);
    data_lo = BASE + strtoull(lo, 0, 0), data_hi = BASE + strtoull(hi, 0, 0), chkstk = BASE + strtoull(probe, 0, 0);
    pristine = mmap(0, IMAGE_SIZE, PROT_READ, MAP_PRIVATE, image_file, 0);
    if (image_file < 0 || pristine == MAP_FAILED || mmap((void *)BASE, IMAGE_SIZE, PROT_READ, MAP_PRIVATE | MAP_FIXED, image_file, 0) == MAP_FAILED) {
        perror("[RED] image"); exit(3);
    }
}
