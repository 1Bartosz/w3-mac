// A null read inside a synthetic __try scope must name the scope on stderr.
#include "../../runtime/w3rt.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ucontext.h>
#include <unistd.h>

const W3Function w3_functions[] = {{0x1000, 0}};
const u32 w3_function_count = 0;
const W3Import w3_imports[] = {{"test.dll", "none", 0, 0}};
const u32 w3_import_count = 1;
// One scope covering 0x40ad0..0x40ae0 with filter EXCEPTION_EXECUTE_HANDLER (1), as in the game.
const W3TryScope w3_try_scopes[] = {{0x40ad0, 0x40ae0, 1}};
const u32 w3_try_scope_count = 1;

int w3_readonly(u64 a) { (void)a; return 0; }
int w3_fix_unaligned(void *u) { (void)u; return 0; }
static Ctx current;
Ctx *w3_ctx(void) { return &current; }

static void on_fault(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *u = ctx;
    w3_on_fault(sig, si->si_addr, (u64)u->uc_mcontext->__ss.__pc);
    _exit(4);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "lookup")) {
        const W3TryScope *s = w3_try_at(0x40ad8);
        if (!s || s->begin != 0x40ad0 || s->end != 0x40ae0 || s->filter != 1) {
            fprintf(stderr, "FAIL lookup inside\n");
            return 1;
        }
        if (w3_try_at(0x40acf) || w3_try_at(0x40ae0)) {
            fprintf(stderr, "FAIL lookup outside\n");
            return 1;
        }
        printf("ok\n");
        return 0;
    }
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, 0);
    current.x86_pc = 0x40ad8;
    *(volatile int *)0 = 1;
    return 2;
}
