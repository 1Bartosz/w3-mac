// What a real x86-64 CPU does where our lifter and Rosetta disagree:
// the bits above a scalar VEX result, and the upper half of rax after a 32-bit cmpxchg.
// The probes are machine code, so no compiler can change them. Printed: xmm1 (high, low half), or ZF and rax.
//
// Windows: cl /O2 tests\code\x86_probe.c && x86_probe.exe
// Mac:     clang -arch x86_64 -O2 tests/code/x86_probe.c -o x86_probe && ./x86_probe   (Rosetta)
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <intrin.h>
#define ABI
static void brand(int *r, int leaf) { __cpuid(r, leaf); }
#else
#include <cpuid.h>
#include <sys/mman.h>
#define ABI __attribute__((ms_abi))
static void brand(int *r, int leaf) { __cpuid(leaf, r[0], r[1], r[2], r[3]); }
#endif

static const struct { const char *name, *code; int size; } probes[] = {
    // vmovdqu xmm1,[rcx]; vxorps xmm0,xmm0,xmm0; mov eax,7; vcvtsi2ss xmm0,xmm0,eax; vcvtss2sd xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vcvtss2sd, src1 from vxorps+vcvtsi2ss", "\xc5\xfa\x6f\x09\xc5\xf8\x57\xc0\xb8\x07\x00\x00\x00\xc5\xfa\x2a\xc0\xc5\xfa\x5a\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 30},
    // vmovdqu xmm1,[rcx]; vmovss xmm0,dword ptr [rcx+0x20]; vcvtss2sd xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vcvtss2sd, src1 from vmovss", "\xc5\xfa\x6f\x09\xc5\xfa\x10\x41\x20\xc5\xfa\x5a\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // vmovdqu xmm1,[rcx]; vmovsd xmm0,qword ptr [rcx+0x28]; vcvtsd2ss xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vcvtsd2ss, src1 from vmovsd", "\xc5\xfa\x6f\x09\xc5\xfb\x10\x41\x28\xc5\xfb\x5a\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // vmovdqu xmm1,[rcx]; vmovss xmm0,dword ptr [rcx+0x20]; vsqrtss xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vsqrtss, src1 from vmovss", "\xc5\xfa\x6f\x09\xc5\xfa\x10\x41\x20\xc5\xfa\x51\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // vmovdqu xmm1,[rcx]; vmovsd xmm0,qword ptr [rcx+0x28]; vsqrtsd xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vsqrtsd, src1 from vmovsd", "\xc5\xfa\x6f\x09\xc5\xfb\x10\x41\x28\xc5\xfb\x51\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // vmovdqu xmm1,[rcx]; vmovss xmm0,dword ptr [rcx+0x20]; vaddss xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vaddss, src1 from vmovss", "\xc5\xfa\x6f\x09\xc5\xfa\x10\x41\x20\xc5\xfa\x58\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // vmovdqu xmm1,[rcx]; vmovdqu xmm0,[rcx+0x20]; vsqrtss xmm1,xmm0,xmm0; vmovdqu [rcx+0x10],xmm1; vzeroupper; ret
    {"vsqrtss, src1 from vmovdqu", "\xc5\xfa\x6f\x09\xc5\xfa\x6f\x41\x20\xc5\xfa\x51\xc8\xc5\xfa\x7f\x49\x10\xc5\xf8\x77\xc3", 22},
    // mov eax,dword ptr [rcx+0x20]; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; lock cmpxchg dword ptr [rcx+0x20],edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"lock cmpxchg m32, equal", "\x8b\x41\x20\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\xf0\x0f\xb1\x51\x20\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 41},
    // mov eax,dword ptr [rcx+0x20]; xor eax,1; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; lock cmpxchg dword ptr [rcx+0x20],edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"lock cmpxchg m32, not equal", "\x8b\x41\x20\x83\xf0\x01\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\xf0\x0f\xb1\x51\x20\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 44},
    // mov eax,dword ptr [rcx+0x20]; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; cmpxchg dword ptr [rcx+0x20],edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"cmpxchg m32, equal", "\x8b\x41\x20\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\x0f\xb1\x51\x20\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 40},
    // mov eax,dword ptr [rcx+0x20]; xor eax,1; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; cmpxchg dword ptr [rcx+0x20],edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"cmpxchg m32, not equal", "\x8b\x41\x20\x83\xf0\x01\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\x0f\xb1\x51\x20\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 43},
    // mov eax,dword ptr [rcx+0x20]; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; mov r8d,dword ptr [rcx+0x20]; cmpxchg r8d,edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"cmpxchg r32, equal", "\x8b\x41\x20\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\x44\x8b\x41\x20\x41\x0f\xb1\xd0\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 44},
    // mov eax,dword ptr [rcx+0x20]; xor eax,1; mov r9,0x1122334400000000; or rax,r9; mov edx,0x55; mov r8d,dword ptr [rcx+0x20]; cmpxchg r8d,edx; mov [rcx+0x10],rax; sete al; movzx eax,al; mov [rcx+0x18],rax; ret
    {"cmpxchg r32, not equal", "\x8b\x41\x20\x83\xf0\x01\x49\xb9\x00\x00\x00\x00\x44\x33\x22\x11\x4c\x09\xc8\xba\x55\x00\x00\x00\x44\x8b\x41\x20\x41\x0f\xb1\xd0\x48\x89\x41\x10\x0f\x94\xc0\x0f\xb6\xc0\x48\x89\x41\x18\xc3", 47},
};

int main(void) {
    int cpu[13] = {0};
    for (int i = 0; i < 3; i++) brand(cpu + 4 * i, (int)(0x80000002u + i));
    printf("%s\n", (const char *)cpu);
#ifdef _WIN32
    unsigned char *page = VirtualAlloc(0, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!page) return 1;
#endif
    for (int i = 0; i < (int)(sizeof probes / sizeof *probes); i++) {
        uint64_t s[8] = {0x5555555555555555, 0x6666666666666666, 0, 0, 0x4110000040800000, 0x4022000000000000, 0, 0};
#ifdef _WIN32
        DWORD old;
        VirtualProtect(page, 4096, PAGE_READWRITE, &old);
        memcpy(page, probes[i].code, probes[i].size);
        VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old);
        FlushInstructionCache(GetCurrentProcess(), page, 4096);
#else
        unsigned char *page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (page == MAP_FAILED) return 1;
        memcpy(page, probes[i].code, probes[i].size);
        mprotect(page, 4096, PROT_READ | PROT_EXEC);
#endif
        ((void(ABI *)(uint64_t *))page)(s);
        printf("%-40s %016llx %016llx\n", probes[i].name, (unsigned long long)s[3], (unsigned long long)s[2]);
    }
    return 0;
}
