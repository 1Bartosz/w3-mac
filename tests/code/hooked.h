// In front of the C that the lifter writes for tests/test_code.py.
#pragma once
#include "ctx.h"
extern u8 *w3_seen;
extern s64 w3_fuel;
void w3_cov(u32 block);
void w3_out_of_fuel(void) __attribute__((noreturn, cold));
void w3_hook(Ctx *, u64 target);
#define COV(id) do { if (__builtin_expect(!w3_seen[id], 0)) w3_cov(id); if (__builtin_expect(--w3_fuel < 0, 0)) w3_out_of_fuel(); } while (0)

// ---- with registers as arguments (Lifter.args)
static __attribute__((noinline)) W3_PN W3Ret w3_hook_args(W3_PARAMS) {
    W3_SPILL
    w3_hook(c, w3_to);
    return (W3Ret){c->ax, c->sp};
}
// Runs a function for the test. back: the registers it hands back in the context (bits as in recomp/regs.py).
// The others belong to the caller, which has them in its own variables: here they are put back, because
// calls on the way may leave anything in the context for them.
static __attribute__((noinline)) void w3_run_args(Ctx *c, FnArgs *f, u32 back) {
    u64 old[16], *now = &c->ax;
    memcpy(old, now, sizeof old);
    W3Ret r = f(W3_FROM_CTX, 0);
    c->ax = r.ax, c->sp = r.sp;
    for (int i = 1; i < 16; i++) if (W3_ARG_MASK >> i & 1 && i != 4 && !(back >> i & 1)) now[i] = old[i];
}
