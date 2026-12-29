// Hardware faults (SIGSEGV / SIGBUS / SIGILL) and __try scopes.
// A signal inside a __try/__except range ends the process with the scope named; Windows would run
// the filter. No __try in a correct program waits for a hardware fault.
#include "w3rt.h"
#include <signal.h>
#include <stdio.h>

// Libraries that link fault.c without teb.c have no thread context.
__attribute__((weak)) Ctx *w3_ctx(void) { return 0; }

const W3TryScope *w3_try_at(u64 rva) {
    if (!w3_try_scope_count || rva > 0xffffffffull) return 0;
    u32 x = (u32)rva, lo = 0, hi = w3_try_scope_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (w3_try_scopes[mid].begin <= x) lo = mid + 1;
        else hi = mid;
    }
    // Prefer the innermost scope (latest begin) among those covering x.
    for (u32 i = lo; i > 0; i--) {
        const W3TryScope *s = &w3_try_scopes[i - 1];
        if (x < s->end) return s;
    }
    return 0;
}

void w3_on_fault(int sig, void *addr, u64 host_pc) {
    const char *name = sig == SIGBUS ? "SIGBUS" : sig == SIGSEGV ? "SIGSEGV" : sig == SIGILL ? "SIGILL" : "signal";
    Ctx *c = w3_ctx();
    u64 rva = c ? c->x86_pc : 0;
    const W3TryScope *scope = rva ? w3_try_at(rva) : 0;
    if (scope) {
        fprintf(stderr, "[RED] hardware fault in __try scope %#x-%#x (filter %#x)\n",
                scope->begin, scope->end, scope->filter);
        fprintf(stderr, "  %s at %p, host pc %#llx, x86 rva %#llx\n", name, addr, host_pc, rva);
    } else {
        fprintf(stderr, "[RED] %s at %p, pc %#llx\n", name, addr, host_pc);
        if (rva) fprintf(stderr, "  x86 rva %#llx\n", rva);
        if (w3_readonly((u64)addr))
            fprintf(stderr, "  in image data without write access (rva %#llx)\n", (u64)addr - IMG);
    }
    fflush(stderr);
}
