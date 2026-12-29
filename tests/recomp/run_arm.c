// Runs lifted C on test vectors: run_arm <in> <out>. File: u32 cases, then for each a Case.
// The same file goes through run_x86 under Rosetta; the outputs must match.
#include "../../runtime/w3rt.h"
#include <signal.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "case.h"

extern Fn *const w3_tests[];
static sigjmp_buf back;
static void fault(int s, siginfo_t *i, void *u) { if (s != SIGBUS || !w3_fix_unaligned(u)) siglongjmp(back, s); }
void w3_red(Ctx *c, u64 rva, const char *what) { if (getenv("W3_RED")) fprintf(stderr, "[RED] %#llx %s\n", rva, what); siglongjmp(back, 99); }
void w3_call(Ctx *c, u64 t) { siglongjmp(back, 98); }
void w3_jump(Ctx *c) { siglongjmp(back, 98); }
void w3_cpuid(Ctx *c) { siglongjmp(back, 97); }
void w3_xgetbv(Ctx *c) { siglongjmp(back, 97); }

int main(int argc, char **argv) {
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    u8 *mem = mmap((void *)MEM, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    if (!in || !out || mem == MAP_FAILED || mmap(mem + MEM_SIZE, GUARD, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED) return perror("run_arm"), 1;
    struct sigaction sa = {.sa_sigaction = fault, .sa_flags = SA_NODEFER | SA_SIGINFO};
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGTRAP, &sa, 0); sigaction(SIGILL, &sa, 0);
    u32 n; fread(&n, 4, 1, in);
    static Case k;
    _Static_assert(sizeof(Ctx) == sizeof(k.state), "Ctx and case.h disagree");
    for (u32 i = 0; i < n; i++) {
        if (fread(&k, sizeof k, 1, in) != 1) return 2;
        memcpy(mem + k.at, k.mem, MEM_USED(k));
        Ctx c __attribute__((aligned(16)));
        memcpy(&c, k.state, sizeof c);
        k.error = sigsetjmp(back, 0);
        if (!k.error) { w3_set_mxcsr(&c, c.mxcsr & ~0x3Fu); w3_tests[k.test](&c); }
        w3_set_mxcsr(&(Ctx){0}, 0x1F80);
        memcpy(k.state, &c, sizeof c);
        memcpy(k.mem, mem + k.at, MEM_USED(k));
        fwrite(&k, sizeof k, 1, out);
    }
    return fclose(out) != 0;
}
