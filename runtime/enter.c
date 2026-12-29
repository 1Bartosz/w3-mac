// Calls from the host into the game with the Win64 convention: the first four arguments in rcx, rdx,
// r8, r9 or xmm0-xmm3 by position, the rest on the stack above 32 bytes of home space, and a return
// address on top. The return address is the thunk area's slot 0, which nothing may jump to: the
// callee's ret only takes it off the stack.
#include "w3rt.h"
#include <stdio.h>

u64 w3_game_call(u64 target, const W3Arg *a, int n) {
    Ctx *c = w3_ctx();
    if (!c) w3_red(0, target - IMG, "w3_game_call outside a game thread");
    u64 old = c->sp;
    int stack = n > 4 ? n : 4;
    u64 sp = (old - 8u * (u64)stack - 8) & ~15ull;  // 16-aligned at the home space...
    sp -= 8;                                       // ...and 8 below it at the callee's entry
    for (int i = 0; i < n; i++) {
        u64 bits = a[i].fp == 1 ? bits32((f32)a[i].d) : a[i].fp == 2 ? bits64(a[i].d) : a[i].i;
        if (i < 4) {
            if (a[i].fp) c->x[i] = (V)vsetq_lane_u64(bits, vdupq_n_u64(0), 0);
            else if (i == 0) c->cx = bits;
            else if (i == 1) c->dx = bits;
            else if (i == 2) c->r8 = bits;
            else c->r9 = bits;
        } else {
            Q64(sp + 8 + 8u * (u64)i, bits);
        }
    }
    Q64(sp, w3_thunk_base);
    c->sp = sp;
    w3_call(c, target);
    if (c->sp != sp + 8) {
        char t[96];
        snprintf(t, sizeof t, "w3_game_call: the stack is %+lld bytes off after the call", (long long)(c->sp - (sp + 8)));
        w3_red(c, target - IMG, t);
    }
    c->sp = old;
    return c->ax;
}
