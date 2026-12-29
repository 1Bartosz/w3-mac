// The original side, an x86-64 process under Rosetta: runs the game's code in place and compares
// with the results of run_arm. run_x86 <image> <data lo> <data hi> <__chkstk stub> <text hi> <cases> <results of run_arm> <blocks out> <first run> <runs>
// Prints one line per disagreement: test entry run kind ours theirs checkpoint where.
#include "common.h"
#include <mach-o/getsect.h>
#include <sys/ucontext.h>

__attribute__((used)) State now;
__attribute__((used)) uint64_t host_sp, rflags;
__attribute__((used)) uint16_t windows_fpu = 0x27F;  // x87 as Windows starts a thread, as in runtime/ctx.h
void enter(void);
void common(void);
#define R(n, o) "movq _now+" #o "(%rip), %" #n "\n"
#define W(n, o) "movq %" #n ", _now+" #o "(%rip)\n"
#define GPRS(F) F(rax, 0) F(rcx, 8) F(rdx, 16) F(rbx, 24) F(rbp, 40) F(rsi, 48) F(rdi, 56) F(r8, 64) F(r9, 72) \
    F(r10, 80) F(r11, 88) F(r12, 96) F(r13, 104) F(r14, 112) F(r15, 120) F(rsp, 32)
#define LV(i, x, y) "vmovdqu _now+" #x "(%rip), %xmm" #i "\nvinsertf128 $1, _now+" #y "(%rip), %ymm" #i ", %ymm" #i "\n"
#define SV(i, x, y) "vmovdqu %xmm" #i ", _now+" #x "(%rip)\nvextractf128 $1, %ymm" #i ", _now+" #y "(%rip)\n"
#define VECS(F) F(0, 128, 384) F(1, 144, 400) F(2, 160, 416) F(3, 176, 432) F(4, 192, 448) F(5, 208, 464) \
    F(6, 224, 480) F(7, 240, 496) F(8, 256, 512) F(9, 272, 528) F(10, 288, 544) F(11, 304, 560) \
    F(12, 320, 576) F(13, 336, 592) F(14, 352, 608) F(15, 368, 624)
// enter loads the state and jumps to now.rip on the game's stack; common is where every stub ends.
__asm__(".text\n.globl _enter\n_enter:\n"
        "pushq %rbx\npushq %rbp\npushq %r12\npushq %r13\npushq %r14\npushq %r15\nsubq $8, %rsp\n"
        "movq %rsp, _host_sp(%rip)\nldmxcsr _now+664(%rip)\nfldcw _windows_fpu(%rip)\n"
        "1:\n" VECS(LV) "pushq _rflags(%rip)\npopfq\n" GPRS(R) "jmpq *_now+640(%rip)\n"
        ".globl _common\n_common:\n" GPRS(W) VECS(SV) "stmxcsr _now+664(%rip)\n"
        "movq _host_sp(%rip), %rsp\nvzeroupper\ncld\ncallq _hook\njmp 1b\n");

static uint64_t own_lo, own_hi;  // our own code
// W3_STEP: run the game's code one instruction at a time (the trap flag). Rosetta then translates every
// instruction alone, without what it knows from the ones before, which is where its wrong upper bits come from.
static int stepping;
static uint64_t bad_at;  // the address of the last bad access
static int last_ret;  // when stepping: was the last instruction of the game a ret

// cmpxchg with a 32-bit operand: a processor leaves all of rax alone when the values were equal, Rosetta
// clears the upper half (tests/code/x86_probe.c, run on a Core i7). When stepping, that is put right.
static int is_cmpxchg32(const uint8_t *p) {
    while (*p == 0xF0 || *p == 0xF2 || *p == 0xF3) p++;
    if ((*p & 0xF0) == 0x40) { if (*p & 8) return 0; p++; }
    return p[0] == 0x0F && p[1] == 0xB1;
}
static uint64_t rax_before, after_one;  // the last instruction was such a cmpxchg
static void step(ucontext_t *u, uint64_t rip, int own) {
    __auto_type s = &u->uc_mcontext->__ss;
    if (after_one && s->__rflags & 0x40) s->__rax = (uint32_t)s->__rax | rax_before >> 32 << 32;
    after_one = rip >= BASE && rip < text_hi && is_cmpxchg32((const uint8_t *)rip);
    rax_before = s->__rax;
    if (rip >= BASE && rip < text_hi) {
        const uint8_t *p = (const uint8_t *)rip;
        last_ret = *p == 0xC3 || *p == 0xC2 || *p == 0xF3 && p[1] == 0xC3;
    }
    if (own && !(rip >= (uint64_t)enter && rip < (uint64_t)common)) s->__rflags &= ~0x100ull;  // back in our code
}

__attribute__((used)) void hook(void) {
    uint32_t id = *(uint32_t *)HOST;
    if (!id) { checkpoint(&now, 0); stop(DONE); }
    event(&now, STUBS + 16ull * id);
    now.rip = ((uint64_t *)now.sp)[-1];
    last_ret = 1;  // the made-up callee returned
}

// Between checkpoints the state lives in the processor; a fault hands it over in the signal frame.
static void from_frame(const ucontext_t *u) {
    __auto_type s = &u->uc_mcontext->__ss;
    now.ax = s->__rax; now.cx = s->__rcx; now.dx = s->__rdx; now.bx = s->__rbx; now.sp = s->__rsp; now.bp = s->__rbp;
    now.si = s->__rsi; now.di = s->__rdi; now.r8 = s->__r8; now.r9 = s->__r9; now.r10 = s->__r10; now.r11 = s->__r11;
    now.r12 = s->__r12; now.r13 = s->__r13; now.r14 = s->__r14; now.r15 = s->__r15;
    const uint8_t *f = (const uint8_t *)&u->uc_mcontext->__fs.__fpu_xmm0;
    now.mxcsr = u->uc_mcontext->__fs.__fpu_mxcsr;
    memcpy(now.x, f, sizeof now.x);
    const uint8_t *h = (const uint8_t *)&((const struct __darwin_mcontext_avx64 *)u->uc_mcontext)->__fs.__fpu_ymmh0;
    memcpy(now.y, h, sizeof now.y);
}

static int handle(int sig, siginfo_t *i, ucontext_t *u) {
    uint64_t rip = u->uc_mcontext->__ss.__rip, sp = u->uc_mcontext->__ss.__rsp;
    if (sig == SIGALRM) stop(HANG);
    if (sig != SIGSEGV && sig != SIGBUS) { res.where = rip; stop(TRAP); }
    if (rip < BASE || rip >= BASE + IMAGE_SIZE || rip >= text_hi && rip < STUBS) {  // it went to an address without code
        if (rip >= own_lo && rip < own_hi || rip >= 0x7FF000000000ull && rip < 0x800000000000ull) {  // our own code touching the game's memory
            if (supply((uint64_t)i->si_addr)) return 1;
            stop(BAD);
        }
        from_frame(u);
        if (stepping ? last_ret : by_ret(sp, rip)) { checkpoint(&now, 0); stop(DONE); }  // by ret, from a frame nobody called
        event(&now, rip);
        now.rip = ((uint64_t *)now.sp)[-1];
        last_ret = 1;  // the made-up callee returned
        stop(0);  // main enters again at now.rip
    }
    const uint8_t *op = (const uint8_t *)rip;
    if (op[0] == 0xC3 || op[0] == 0xF3 && op[1] == 0xC3) {  // ret to a non-canonical address
        uint64_t to = known(sp) ? *(uint64_t *)sp : 0;
        if (to >= 0x800000000000ull) { from_frame(u); now.sp += 8; checkpoint(&now, 0); stop(DONE); }
    }
    if (supply((uint64_t)i->si_addr)) return 1;
    if (dump) printf("bad address %#llx at %#llx\n", (uint64_t)i->si_addr, rip - BASE);
    res.where = rip;
    bad_at = (uint64_t)i->si_addr;
    stop(BAD);
    return 0;
}

static void bounce(void) { siglongjmp(*stop_to, 1); }

// Always leaves through the normal return of the signal. Jumping out instead leaves the kernel thinking
// that the signal stack is in use; the next fault then goes to the game's stack, and when that is not
// mapped, the process faults for ever and eats kernel memory until the whole machine hangs. A fault
// can also come from our own code inside this handler: then it ends in the outer handler's `here`.
static void fault(int sig, siginfo_t *i, void *p) {
    ucontext_t *u = p;
    sigjmp_buf here, *outer = stop_to;
    uint64_t rip = u->uc_mcontext->__ss.__rip;
    int own = rip >= own_lo && rip < own_hi;
    if (sig == SIGTRAP && stepping && u->uc_mcontext->__es.__trapno == 1) { step(u, rip, own); return; }  // one instruction done
    stop_to = &here;
    if (sigsetjmp(here, 0) || !handle(sig, i, u)) {
        u->uc_mcontext->__ss.__rip = (uint64_t)bounce;
        u->uc_mcontext->__ss.__rsp = ((own ? u->uc_mcontext->__ss.__rsp : host_sp) - 512 & ~15ull) - 8;
        u->uc_mcontext->__ss.__rflags = 0x202;
    }
    stop_to = outer;
}

int main(int argc, char **argv) {
    open_image(argv[1], argv[2], argv[3], argv[4]);
    extern const struct mach_header_64 _mh_execute_header;
    unsigned long own_size;
    own_lo = (uint64_t)getsectiondata(&_mh_execute_header, "__TEXT", "__text", &own_size);
    own_hi = own_lo + own_size;
    text_hi = BASE + strtoull(argv[5], 0, 0);
    mprotect((void *)BASE, (text_hi - BASE + 4095) & ~4095ull, PROT_READ | PROT_EXEC);
    mprotect((void *)STUBS, HOST - STUBS, PROT_READ | PROT_EXEC);
    mprotect((void *)HOST, PAGE, PROT_READ | PROT_WRITE);
    *(void **)(HOST + 8) = (void *)common;
    FILE *in = fopen(argv[6], "rb"), *theirs = fopen(argv[7], "rb"), *out = fopen(argv[8], "wb");
    uint64_t first = strtoull(argv[9], 0, 0), runs = strtoull(argv[10], 0, 0);
    static uint8_t alt[1 << 18];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, 0);
    struct sigaction sa = {.sa_sigaction = fault, .sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK};
    int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGALRM};
    for (int i = 0; i < 6; i++) sigaction(sigs[i], &sa, 0);
    stepping = getenv("W3_STEP") != 0;
    static uint64_t tally[SPLIT + 1][SPLIT + 1];
    // Rosetta can abort the process on a strange state. Everything up to the case it was in survives:
    // lines go out at once, and W3_PROGRESS gets the number of the case and the tally before each case.
    char *progress = getenv("W3_PROGRESS");
    int pf = progress ? open(progress, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    uint32_t number = 0;
    setvbuf(stdout, 0, _IOLBF, 0);
    static struct { uint32_t block, after; } seen[1 << 16];
    Case k;
    while (fread(&k, sizeof k, 1, in) == 1) {
        if (pf >= 0) { fflush(out); pwrite(pf, tally, sizeof tally, 4); pwrite(pf, &number, 4, 0); }
        number++;
        for (uint64_t r = first; r < first + runs; r++) {
            Result ours;
            bad_at = after_one = 0;
            uint32_t n;
            if (fread(&ours, sizeof ours, 1, theirs) != 1 || fread(&n, 4, 1, theirs) != 1 || fread(seen, 8, n, theirs) != n) return 2;
            if (ours.status == FUEL || ours.status == SPLIT) { tally[ours.status][0]++; continue; }
            begin(&now, BASE + (k.entry & 0x7FFFFFFF), k.entry >> 31, r, k.owner);
            rflags = (stepping ? 0x302 : 0x202) | now.cf | now.pf << 2 | now.zf << 6 | now.sf << 7 | now.of << 11;
            struct itimerval t = {{0, 0}, {stepping ? 20 : 2, 0}}, off = {{0, 0}, {0, 0}};
            setitimer(ITIMER_REAL, &t, 0);
            sigsetjmp(stop_at, 0);  // comes back here after a stop, and with status 0 after a call to nowhere
            if (!res.status) enter();
            setitimer(ITIMER_REAL, &off, 0);
            finish();
            uint32_t both = ours.calls < res.calls ? ours.calls : res.calls, ok = 0;
            while (ok < both && ours.hash[ok] == res.hash[ok]) ok++;
            int ended = (ours.status == DONE || ours.status == CALLS) && ours.status == res.status && ours.calls == res.calls;
            const char *why = ok < both ? "registers" : ended && ours.memory != res.memory ? "memory"
                : ended || ours.status > CALLS && res.status > CALLS ? 0 : "stop";
            if (why && ok < both || why && !strcmp(why, "memory")) {  // again with all NaNs equal
                while (ok < both && ours.nan_hash[ok] == res.nan_hash[ok]) ok++;
                why = ok < both ? "registers" : ended && ours.nan_memory != res.nan_memory ? "memory"
                    : ended || ours.status > CALLS && res.status > CALLS ? "nan" : "stop";
            }
            // Below the test's memory lies the arm64 process of run_arm itself (the shared cache of the system):
            // it reads there without a fault, so the run says nothing about the code.
            if (why && !strcmp(why, "stop") && res.status == BAD && ours.status <= CALLS && bad_at >= 0x100000000ull && bad_at < 0x8000000000ull) why = "own";
            tally[ours.status][res.status]++;
            if (!why && stepping) printf("same %#x %llu\n", k.entry, r);  // only a run that took place counts as agreeing
            if (why) printf("%s %u %#x %llu %u %u %u %#llx %#llx %#llx %#llx\n", why, k.test, k.entry, r, ours.status, res.status, ok, ours.where - BASE, res.where - BASE,
                            strcmp(why, "memory") ? ours.nan_hash[ok] : ours.nan_memory, strcmp(why, "memory") ? res.nan_hash[ok] : res.nan_memory);
            if (!strcmp(why ? why : "", "memory")) ok--;
            for (uint32_t i = 0; i < n; i++) if (seen[i].after < ok) fwrite(&seen[i].block, 4, 1, out);
        }
    }
    for (int a = 0; a <= SPLIT; a++) for (int b = 0; b <= SPLIT; b++) if (tally[a][b]) printf("tally %d %d %llu\n", a, b, tally[a][b]);
    return fclose(out) != 0;
}
