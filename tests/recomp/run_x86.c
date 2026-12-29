// The oracle: runs the original machine code on the same vectors as run_arm, as an x86-64 process
// under Rosetta (or on a real x86). run_x86 <code> <in> <out>
// code: u32 count, then for each u32 length and the bytes; it must run to its end.
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "case.h"

typedef struct {  // the layout of Ctx
    uint64_t ax, cx, dx, bx, sp, bp, si, di, r8, r9, r10, r11, r12, r13, r14, r15;
    uint8_t x[16][16], y[16][16];
    uint64_t rip, teb;
    uint8_t cf, pf, zf, sf, of;
    uint32_t mxcsr;
    double st[8];
    uint32_t top;
} State;

__attribute__((used)) State now;
__attribute__((used)) uint64_t host_sp, code, rflags;
void run(void);
#define R(n, o) "movq _now+" #o "(%rip), %" #n "\n"
#define W(n, o) "movq %" #n ", _now+" #o "(%rip)\n"
#define GPRS(F) F(rax, 0) F(rcx, 8) F(rdx, 16) F(rbx, 24) F(rbp, 40) F(rsi, 48) F(rdi, 56) F(r8, 64) F(r9, 72) \
    F(r10, 80) F(r11, 88) F(r12, 96) F(r13, 104) F(r14, 112) F(r15, 120) F(rsp, 32)
#define LV(i, x, y) "vmovdqu _now+" #x "(%rip), %xmm" #i "\nvinsertf128 $1, _now+" #y "(%rip), %ymm" #i ", %ymm" #i "\n"
#define SV(i, x, y) "vmovdqu %xmm" #i ", _now+" #x "(%rip)\nvextractf128 $1, %ymm" #i ", _now+" #y "(%rip)\n"
#define VECS(F) F(0, 128, 384) F(1, 144, 400) F(2, 160, 416) F(3, 176, 432) F(4, 192, 448) F(5, 208, 464) \
    F(6, 224, 480) F(7, 240, 496) F(8, 256, 512) F(9, 272, 528) F(10, 288, 544) F(11, 304, 560) \
    F(12, 320, 576) F(13, 336, 592) F(14, 352, 608) F(15, 368, 624)
__asm__(".text\n.globl _run\n_run:\n"
        "pushq %rbx\npushq %rbp\npushq %r12\npushq %r13\npushq %r14\npushq %r15\nsubq $8, %rsp\n"
        "ldmxcsr _now+664(%rip)\n" VECS(LV)
        "pushq _rflags(%rip)\npopfq\nmovq %rsp, _host_sp(%rip)\n" GPRS(R) "jmpq *_code(%rip)\n"
        ".globl _done\n_done:\n" GPRS(W) "movq _host_sp(%rip), %rsp\npushfq\npopq _rflags(%rip)\n" VECS(SV)
        "stmxcsr _now+664(%rip)\nvzeroupper\ncld\n"
        "addq $8, %rsp\npopq %r15\npopq %r14\npopq %r13\npopq %r12\npopq %rbp\npopq %rbx\nretq\n");
extern char done[];

static sigjmp_buf back;
static void fault(int s) { siglongjmp(back, s); }

int main(int argc, char **argv) {
    FILE *cf = fopen(argv[1], "rb"), *in = fopen(argv[2], "rb"), *out = fopen(argv[3], "wb");
    uint8_t *mem = mmap((void *)MEM, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    uint32_t count, n;
    if (!cf || !in || !out || mem == MAP_FAILED || fread(&count, 4, 1, cf) != 1) return perror("run_x86"), 1;
    if (mmap(mem + MEM_SIZE, GUARD, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED) return perror("run_x86"), 1;
    static uint8_t alt[65536];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, 0);
    struct sigaction sa = {.sa_handler = fault, .sa_flags = SA_NODEFER | SA_ONSTACK};
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGTRAP, &sa, 0);
    uint8_t *page = mmap(0, (size_t)count * 64 + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len;
        uint8_t *p = page + i * 64;
        if (fread(&len, 4, 1, cf) != 1 || len > 48 || fread(p, 1, len, cf) != len) return 3;
        memcpy(p + len, "\xFF\x25\0\0\0\0", 6);  // jmp [rip]
        void *d = done;
        memcpy(p + len + 6, &d, 8);
    }
    mprotect(page, (size_t)count * 64 + 4096, PROT_READ | PROT_EXEC);
    if (fread(&n, 4, 1, in) != 1) return 2;
    static Case k;
    for (uint32_t i = 0; i < n; i++) {
        if (fread(&k, sizeof k, 1, in) != 1) return 2;
        memcpy(mem + k.at, k.mem, MEM_USED(k));
        memcpy(&now, k.state, sizeof now);
        now.mxcsr &= ~0x3Fu;
        code = (uint64_t)(page + (size_t)k.test * 64);
        rflags = 0x202 | now.cf | now.pf << 2 | now.zf << 6 | now.sf << 7 | now.of << 11;
        k.error = sigsetjmp(back, 0);
        if (!k.error) {
            run();
            now.cf = rflags & 1; now.pf = rflags >> 2 & 1; now.zf = rflags >> 6 & 1; now.sf = rflags >> 7 & 1; now.of = rflags >> 11 & 1;
        }
        memcpy(k.state, &now, sizeof now);
        memcpy(k.mem, mem + k.at, MEM_USED(k));
        fwrite(&k, sizeof k, 1, out);
    }
    return fclose(out) != 0;
}
