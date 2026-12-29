// The recompiled side: run_arm <library> <image> <data lo> <data hi> <__chkstk stub> <cases> <out> <first run> <runs>
// Writes for every run its Result, then a u32 count and the blocks it ran, each with the number of
// checkpoints passed before (u32 block, u32 checkpoint).
#include "../../runtime/w3rt.h"
#include "common.h"
#include <dlfcn.h>
#include <sys/ucontext.h>

u8 *w3_seen;
s64 w3_fuel;
enum { MAX_SEEN = 1 << 16 };
static struct { u32 block, after; } seen[MAX_SEEN];
static u32 seen_count;
void w3_cov(u32 id) { w3_seen[id] = 1; if (seen_count < MAX_SEEN) { seen[seen_count].block = id; seen[seen_count++].after = res.calls; } }
void w3_out_of_fuel(void) { stop(FUEL); }
void w3_red(Ctx *c, u64 rva, const char *what) { res.where = BASE + rva; stop(TRAP); }
void w3_hook(Ctx *c, u64 target) { event((State *)c, target); }

static void fault(int sig, siginfo_t *i, void *u) {
    if (sig == SIGBUS && w3_fix_unaligned(u)) return;
    u64 at = (u64)i->si_addr;
    if ((sig == SIGSEGV || sig == SIGBUS) && (supply(at) || (at & PAGE - 1) > PAGE - 16 && supply(at + 15))) return;
    if (sig == SIGBUS && known(at & ~15ull) && (at & 15)) stop(SPLIT);
    stop(sig == SIGSEGV || sig == SIGBUS ? BAD : TRAP);
}

int main(int argc, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) return fprintf(stderr, "[RED] %s\n", dlerror()), 3;
    Fn *const *tests = dlsym(lib, "w3_tests");
    w3_seen = calloc(*(const u32 *)dlsym(lib, "w3_block_count") + 1, 1);
    open_image(argv[2], argv[3], argv[4], argv[5]);
    FILE *in = fopen(argv[6], "rb"), *out = fopen(argv[7], "wb");
    u64 first = strtoull(argv[8], 0, 0), runs = strtoull(argv[9], 0, 0);
    stack_t ss = {.ss_sp = malloc(1 << 20), .ss_size = 1 << 20};
    sigaltstack(&ss, 0);
    struct sigaction sa = {.sa_sigaction = fault, .sa_flags = SA_SIGINFO | SA_NODEFER};
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGTRAP, &sa, 0); sigaction(SIGILL, &sa, 0);
    // A store through a random pointer can hit this process itself and kill it: W3_PROGRESS gets the number
    // of the case before each case, so that the test can leave that one out.
    char *progress = getenv("W3_PROGRESS");
    int pf = progress ? open(progress, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    u32 number = 0;
    Case k;
    while (fread(&k, sizeof k, 1, in) == 1) {
        if (pf >= 0) pwrite(pf, &number, 4, 0);
        number++;
        for (u64 r = first; r < first + runs; r++) {
            static State s;
            begin(&s, BASE + (k.entry & 0x7FFFFFFF), k.entry >> 31, r, k.owner);
            seen_count = 0;
            w3_fuel = 20000;
            if (!sigsetjmp(stop_at, 0)) {
                w3_set_mxcsr((Ctx *)&s, s.mxcsr);
                tests[k.test]((Ctx *)&s);
                checkpoint(&s, 0);
                res.status = DONE;
            }
            finish();
            for (u32 i = 0; i < seen_count; i++) w3_seen[seen[i].block] = 0;
            fwrite(&res, sizeof res, 1, out);
            fwrite(&seen_count, 4, 1, out);
            fwrite(seen, 8, seen_count, out);
        }
    }
    return fclose(out) != 0;
}
