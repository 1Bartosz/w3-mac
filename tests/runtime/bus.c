// SIGBUS: an ordered access across 16 bytes is done by runtime/unaligned.c, one without the right to its page is reported.
// Built with W3_ORDER_SIGBUS, so every access below is one ldapr or stlr. The handler is that of runtime/main.c.
//   bus good            every size at every offset, inside a page and across two
//   bus <case>          prints the address, then touches it: must end with exit code 4 and [RED], not run for ever
#include "../../runtime/w3rt.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/ucontext.h>
#include <unistd.h>

const W3TryScope w3_try_scopes[1] = {{0, 0, 0}};
const u32 w3_try_scope_count = 0;
int w3_readonly(u64 a) { (void)a; return 0; }

static void on_fault(int sig, siginfo_t *si, void *context) {
    if (sig == SIGBUS && w3_fix_unaligned(context)) return;
    ucontext_t *u = context;
    w3_on_fault(sig, si->si_addr, (u64)u->uc_mcontext->__ss.__pc);
    _exit(4);
}

#define PAGE 16384ull
#define VALUE 0x8182838485868788ull
#define CHECK(w) do { \
    memset((void *)from, 0, 64); \
    S##w(a, (u##w)VALUE); \
    u##w v; \
    memcpy(&v, (void *)a, sizeof v); \
    if (v != (u##w)VALUE || L##w(a) != v || ((u8 *)a)[-1] || ((u8 *)a)[sizeof v]) { printf("FAIL %d bits at offset %d\n", w, i); return 1; } \
} while (0)
static int good(u64 pages) {
    for (int place = 0; place < 2; place++)
        for (int i = 8; i < 40; i++) {
            const u64 from = pages + (place ? PAGE - 32 : 0), a = from + (u64)i;
            CHECK(16); CHECK(32); CHECK(64);
        }
    if (!w3_unaligned_count) { printf("FAIL nothing came to the handler\n"); return 1; }
    puts("ok");
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, 0, _IONBF, 0);
    alarm(5);  // a loop of signals ends, whoever runs this
    setrlimit(RLIMIT_CPU, &(struct rlimit){3, 3});
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGSEGV, &sa, 0);
    const u64 p = (u64)mmap(0, 3 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0), second = p + PAGE;
    if (argc < 2 || p == (u64)MAP_FAILED) return 2;
    const char *what = argv[1];
    if (!strcmp(what, "good")) return good(p);
    const int none = strstr(what, "none") != 0, load = strstr(what, "load") != 0;
    // aligned; across 16 bytes inside the page; across from a page with the right to one without
    const u64 a = second + (strstr(what, "inside") ? 12 : strstr(what, "border") ? (u64)-4 : 16);
    if (strstr(what, "file")) {  // a page of a file past its end: the page gives the right, the access fails all the same
        char name[] = "/tmp/w3-bus-XXXXXX";
        const int f = mkstemp(name);
        unlink(name);
        if (f < 0 || mmap((void *)second, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, f, 0) == MAP_FAILED) return 2;
    } else if (mprotect((void *)second, PAGE, none ? PROT_NONE : PROT_READ)) return 2;
    printf("%#llx\n", a);
    if (load) printf("read %llu\n", L64(a)); else S64(a, 1);
    puts("FAIL the access went through");
    return 1;
}
