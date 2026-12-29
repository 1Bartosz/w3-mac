// For tests that drive recompiled functions from Python: stops come back as a text.
#include "../../runtime/w3rt.h"
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

static jmp_buf back;
static char why[200];
void w3_red(Ctx *c, u64 rva, const char *what) { snprintf(why, sizeof why, "[RED] %#llx %s", rva, what); longjmp(back, 1); }
static void fault(int s, siginfo_t *i, void *u) {
    if (s == SIGBUS && w3_fix_unaligned(u)) return;
    snprintf(why, sizeof why, "signal %d at %p", s, i->si_addr); siglongjmp(back, 1);
}

// For timing: the handlers once, then w3_enter as often as wanted (a stop then ends the process).
static void fatal(int s, siginfo_t *i, void *u) {
    if (s == SIGBUS && w3_fix_unaligned(u)) return;
    fprintf(stderr, "[RED] signal %d at %p\n", s, i->si_addr); _exit(3);
}
void w3_handlers(void) {
    struct sigaction sa = {.sa_sigaction = fatal, .sa_flags = SA_SIGINFO | SA_NODEFER};
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGTRAP, &sa, 0);
}
void w3_enter(Ctx *c, u64 target) { w3_call(c, target); }

const char *w3_run(Ctx *c, u64 target) {
    struct sigaction sa = {.sa_sigaction = fault, .sa_flags = SA_SIGINFO | SA_NODEFER}, old[3];
    sigaction(SIGSEGV, &sa, &old[0]); sigaction(SIGBUS, &sa, &old[1]); sigaction(SIGTRAP, &sa, &old[2]);
    const char *r = 0;
    if (setjmp(back)) r = why;
    else { w3_set_mxcsr(c, c->mxcsr); w3_call(c, target); }
    w3_set_mxcsr(&(Ctx){0}, 0x1F80);
    sigaction(SIGSEGV, &old[0], 0); sigaction(SIGBUS, &old[1], 0); sigaction(SIGTRAP, &old[2], 0);
    return r;
}
