// The processor the game sees: the features of the reference PC's Intel Core i7-13850HX (Raptor
// Lake), so the game, its CRT and its libraries pick the same paths
// there and here, and their results can be compared with recordings made there: SSE4.2, AVX, AVX2,
// FMA, F16C, BMI1, BMI2, LZCNT, ERMS, with XCR0 enabling the x87, SSE and AVX state. Not reported:
// AVX-512 (that processor has none), the hybrid bit (leaf 7 edx 15: its paths ask which core a
// thread is on, which the runtime cannot answer yet), RDRAND, RDSEED, SHA, MOVBE, WAITPKG and the
// leaves past 7. The lifter covers every instruction form of these features in W3 PC 5.01
// (tests/recomp/forms.txt).
#include "w3rt.h"

enum { XCR0 = 1 << 0 | 1 << 1 | 1 << 2 };  // x87, SSE, AVX (YMM upper halves)

void w3_cpuid(Ctx *c) {
    static const char brand[48] = "w3recomp on arm64";
    u32 leaf = (u32)c->ax, sub = (u32)c->cx, r[4] = {0, 0, 0, 0};  // eax, ebx, ecx, edx
    switch (leaf) {
    case 0: r[0] = 7; memcpy(&r[1], "Genu", 4); memcpy(&r[3], "ineI", 4); memcpy(&r[2], "ntel", 4); break;
    case 1:
        r[0] = 0xB06A2;  // family 6, model 0xBA, stepping 2: Raptor Lake
        r[1] = 1 << 16 | 8 << 8;  // one logical processor here (the rest the game asks from Windows), clflush 64 bytes
        r[2] = 1 << 0 | 1 << 9 | 1 << 12 | 1 << 13 | 1 << 19 | 1 << 20 | 1 << 23  // SSE3 SSSE3 FMA CX16 SSE4.1 SSE4.2 POPCNT
             | 1 << 27 | 1 << 28 | 1 << 29;                                       // OSXSAVE AVX F16C
        r[3] = 1 << 0 | 1 << 4 | 1 << 8 | 1 << 15 | 1 << 23 | 1 << 24 | 1 << 25 | 1 << 26;  // FPU TSC CX8 CMOV MMX FXSR SSE SSE2
        break;
    case 7:
        if (sub == 0) r[1] = 1 << 3 | 1 << 5 | 1 << 8 | 1 << 9;  // BMI1 AVX2 BMI2 ERMS; eax 0: no subleaf past 0
        break;
    case 0x80000000: r[0] = 0x80000006; break;
    case 0x80000001: r[2] = 1 << 0 | 1 << 5; r[3] = 1 << 29; break;  // LAHF, LZCNT; long mode
    case 0x80000002: case 0x80000003: case 0x80000004: memcpy(r, brand + 16 * (leaf - 0x80000002), 16); break;
    case 0x80000006: r[2] = 256 << 16 | 64; break;  // L2 in KB, its line
    }
    c->ax = r[0]; c->bx = r[1]; c->cx = r[2]; c->dx = r[3];
}

// XCR0 only; XINUSE (ecx 1) needs leaf 0xD, which is not reported, so a real processor raises #UD.
void w3_xgetbv(Ctx *c) {
    if ((u32)c->cx != 0) w3_red(c, 0, "xgetbv of an XCR other than 0");
    c->ax = XCR0; c->dx = 0;
}
