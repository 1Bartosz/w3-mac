// Calls through pointers: x86 address -> recompiled function, or a host function in the thunk area.
#include "w3rt.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

u64 w3_thunk_base;
_Thread_local W3Land *w3_land;   // landing points of a try range, newest first (ctx.h W3_TRY; except.c)
W3Thunk w3_thunk[W3_THUNKS];
static u32 thunks_used = 1;  // 0 is the sentinel return address of w3_game_call
int w3_trace_imports;

u64 w3_thunk_new(Fn *fn, const char *name) {
    u32 i = __atomic_fetch_add(&thunks_used, 1, __ATOMIC_RELAXED);
    if (i >= W3_THUNKS) w3_red(0, 0, "out of thunk addresses");
    w3_thunk[i].name = name;
    __atomic_store_n(&w3_thunk[i].fn, fn, __ATOMIC_RELEASE);
    return w3_thunk_base + 16ull * i;
}

// Open addressing over the rvas, built once. At most a third of the slots is used: with the 167,867
// functions of W3 PC 5.01 a lookup reads 1.18 slots on average and 12 at most (8 MB). Two thirds used
// gave 1.75 and 79, and twice the time for random targets.
typedef struct { u32 rva; Fn *fn; } Slot;
static Slot *slots;
static u32 mask, shift;
static pthread_once_t built = PTHREAD_ONCE_INIT;

static inline u32 hash(u32 rva) { return (u32)(((u64)rva * 0x9E3779B97F4A7C15ull) >> shift); }  // the top bits

static void build(void) {
    u32 size = 1024;
    shift = 54;
    while (size < 3 * w3_function_count) size *= 2, shift--;
    Slot *t = calloc(size, sizeof *t);
    for (u32 i = 0; i < w3_function_count; i++) {
        u32 k = hash(w3_functions[i].rva) & (size - 1);
        while (t[k].fn) k = (k + 1) & (size - 1);
        t[k] = (Slot){w3_functions[i].rva, w3_functions[i].fn};
    }
    mask = size - 1;
    __atomic_store_n(&slots, t, __ATOMIC_RELEASE);
}

static Fn *in_image(u64 target) {
    u64 rva = target - IMG;
    Slot *t = __atomic_load_n(&slots, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!t, 0)) { pthread_once(&built, build); t = slots; }
    if (rva >> 32) return 0;
    for (u32 k = hash((u32)rva) & mask;; k = (k + 1) & mask) {
        if (t[k].rva == (u32)rva && t[k].fn) return t[k].fn;
        if (!t[k].fn) return 0;
    }
}

static void missing(Ctx *c, u64 target) {
    u64 i = (target - w3_thunk_base) / 16;
    char t[160];
    if (!i) snprintf(t, sizeof t, "return to the w3_game_call sentinel");
    else snprintf(t, sizeof t, "call to an unbound host address %#llx (%s)", target, w3_thunk[i].name ? w3_thunk[i].name : "?");
    w3_red(c, 0, t);
}

static void trace(Ctx *c, u64 i) {
    fprintf(stderr, "import %s(%#llx, %#llx, %#llx, %#llx) from %#llx\n", w3_thunk[i].name ? w3_thunk[i].name : "?",
            c->cx, c->dx, c->r8, c->r9, P64(c->sp) - IMG);
}

static inline Fn *host(Ctx *c, u64 target) {
    u64 off = target - w3_thunk_base;
    if (!w3_thunk_base || off >= 16ull * W3_THUNKS || off & 15) return 0;
    Fn *f = __atomic_load_n(&w3_thunk[off / 16].fn, __ATOMIC_ACQUIRE);
    if (!f) missing(c, target);
    if (__builtin_expect(w3_trace_imports, 0)) trace(c, off / 16);
    return f;
}

Fn *w3_lookup(u64 target) {
    Fn *f = in_image(target);
    if (f || !w3_thunk_base) return f;
    u64 off = target - w3_thunk_base;
    return off < 16ull * W3_THUNKS && !(off & 15) ? w3_thunk[off / 16].fn : 0;
}

#ifdef W3_ARGS  // the functions of w3_functions are FnArgs
static __attribute__((noinline)) W3_PN W3Ret to_host(W3_PARAMS) {
    W3_SPILL
    Fn *f = host(c, w3_to);
    if (!f) { char t[64]; snprintf(t, sizeof t, "call to %#llx", w3_to); w3_red(c, w3_to - IMG, t); }
    f(c);
    return (W3Ret){c->ax, c->sp};
}

W3_PN W3Ret w3_call_args(W3_PARAMS) {
    Fn *f = in_image(w3_to);
    if (__builtin_expect(!f, 0)) TAIL return to_host(c, R_ax, R_cx, R_dx, R_r8, R_r9, R_sp, R_bx, R_bp, R_si, R_di, R_r12, R_r13, R_r14, R_r15, w3_to);
    TAIL return ((FnArgs *)(void *)f)(c, R_ax, R_cx, R_dx, R_r8, R_r9, R_sp, R_bx, R_bp, R_si, R_di, R_r12, R_r13, R_r14, R_r15, w3_to);
}

// From the host. The nonvolatile registers of the context are the host's caller's: the game's calls back
// to the host wrote theirs there, so they are put back.
void w3_call(Ctx *c, u64 target) {
    u64 bx = c->bx, bp = c->bp, si = c->si, di = c->di, r12 = c->r12, r13 = c->r13, r14 = c->r14, r15 = c->r15;
    W3Ret r = w3_call_args(W3_FROM_CTX, target);
    c->ax = r.ax, c->sp = r.sp;
    c->bx = bx, c->bp = bp, c->si = si, c->di = di, c->r12 = r12, c->r13 = r13, c->r14 = r14, c->r15 = r15;
}
void w3_jump(Ctx *c) { w3_call(c, c->rip); }
#else
void w3_call(Ctx *c, u64 target) {
    Fn *f = in_image(target);
    if (!f) f = host(c, target);
    if (!f) { char t[64]; snprintf(t, sizeof t, "call to %#llx", target); w3_red(c, target - IMG, t); }
    f(c);
}

void w3_jump(Ctx *c) {
    Fn *f = in_image(c->rip);
    if (!f) f = host(c, c->rip);
    if (!f) { char t[64]; snprintf(t, sizeof t, "jump to %#llx", c->rip); w3_red(c, c->rip - IMG, t); }
    TAIL return f(c);
}
#endif
