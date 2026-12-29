// MXCSR of the emulated thread on the FPCR and FPSR of the host thread.
#include "ctx.h"
#include <sys/sysctl.h>

static int has_afp(void) {
    static int v = -1;
    if (v < 0) {
        int on = 0; size_t n = sizeof on;
        v = !sysctlbyname("hw.optional.arm.FEAT_AFP", &on, &n, 0, 0) && on;
    }
    return v;
}

void w3_set_mxcsr(Ctx *c, u32 m) {
    static const u64 round[4] = {0, 2, 1, 3};  // x86: nearest, down, up, zero; ARM: nearest, up, down, zero
    u64 f = round[m >> 13 & 3] << 22;
    int ftz = m >> 15 & 1, daz = m >> 6 & 1;
    if (has_afp()) f |= 2 | (u64)ftz << 24 | (u64)daz;  // AH: NaNs like x86, FZ results, FIZ inputs
    else f |= (u64)(ftz | daz) << 24;
    c->mxcsr = m;
    u64 s = (m & 1) | (u64)(m >> 1 & 1) << 7 | (u64)(m >> 2 & 15) << 1;
    __asm__ volatile("msr fpcr, %0\nmsr fpsr, %1\nisb" :: "r"(f), "r"(s));
}

u32 w3_get_mxcsr(Ctx *c) {
    u64 s;
    __asm__ volatile("mrs %0, fpsr" : "=r"(s));
    return (c->mxcsr & ~0x3Fu) | (u32)((s & 1) | (s >> 7 & 1) << 1 | (s >> 1 & 15) << 2);
}
