// x86 lets any load or store straddle a 16-byte boundary; ldapr and stlr raise SIGBUS then. The
// handler does the access in two steps with fences (x86 does not make it atomic across a cache line
// either) and goes on after the instruction. About 2 us each: places that come here often must be
// compiled to a checked access instead.
//
// macOS also raises SIGBUS for a page that is there without the right to it (read-only, reserved). Such an access is not
// ours to do: again in the handler, where SIGBUS is blocked, it would raise the same one for ever.
#include "w3rt.h"
#include <signal.h>
#include <sys/ucontext.h>

u64 w3_unaligned_count;

int w3_fix_unaligned(void *context) {
    ucontext_t *u = context;
    __auto_type s = &u->uc_mcontext->__ss;
    u32 op = *(const u32 *)(uintptr_t)s->__pc, size = op >> 30, n = op >> 5 & 31, t = op & 31;
    s64 off = 0;
    int load, extend = 0;
    if ((op & 0x3FFFFC00) == 0x38BFC000 || (op & 0x3FFFFC00) == 0x08DFFC00) load = 1;  // ldapr, ldar
    else if ((op & 0x3FFFFC00) == 0x089FFC00) load = 0;                                // stlr
    else if ((op & 0x3F200C00) == 0x19000000) {                                        // ldapur, stlur
        load = (op >> 22 & 3) != 0;
        extend = (op >> 22 & 3) > 1 ? (op >> 22 & 3) == 2 ? 64 : 32 : 0;
        off = (s64)((u64)(op >> 12 & 0x1FF) << 55) >> 55;
    } else return 0;  // an atomic across the boundary is not expected: let it stop
    u64 *x = (u64 *)s->__x;  // x0-x28, then fp, lr, sp follow in the same structure
    u64 a = (n == 31 ? s->__sp : n == 30 ? s->__lr : n == 29 ? s->__fp : x[n]) + (u64)off, v = 0;
    size_t bytes = (size_t)1 << size;
    if ((a & 15) + bytes <= 16) return 0;  // not for its alignment
    // One across the boundary may lack the right too: the plain access below then comes back here, is none of the
    // instructions above and is reported. Leaving the handler blocks the signal again.
    sigset_t bus;
    sigemptyset(&bus);
    sigaddset(&bus, SIGBUS);
    pthread_sigmask(SIG_UNBLOCK, &bus, 0);
    if (load) {
        memcpy(&v, (const void *)a, bytes);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (extend) {
            int sh = 64 - (int)bytes * 8;
            v = (u64)((s64)(v << sh) >> sh);
            if (extend == 32) v = (u32)v;
        }
        if (t == 30) s->__lr = v; else if (t == 29) s->__fp = v; else if (t != 31) x[t] = v;
    } else {
        v = t == 31 ? 0 : t == 30 ? s->__lr : t == 29 ? s->__fp : x[t];
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy((void *)a, &v, bytes);
    }
    s->__pc += 4;
    __atomic_fetch_add(&w3_unaligned_count, 1, __ATOMIC_RELAXED);
    return 1;
}
