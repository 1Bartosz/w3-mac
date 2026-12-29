// w3test.dll: the DLL rt.exe imports from (build.sh). No CRT, no entry point.
//
// w3_mix6 takes six arguments of mixed kinds, so that in Win64 some go in general registers
// (a: rcx, d: r9), some in xmm registers (b: xmm1, c: xmm2) and two on the stack (e, f), and it
// returns a double in xmm0. w3_call5 calls a function of the program through a pointer with five
// mixed arguments: rcx, xmm1, r8, xmm3 and one on the stack.

int _fltused = 0;

__declspec(dllexport) double w3_mix6(int a, float b, double c, long long d, float e, double f) {
    // every value is exact in binary, so the sum is the same on every machine
    return a * 1000000.0 + b * 10000.0 + c * 100.0 + (double)d + e * 0.5 + f * 0.25;
}

typedef long long (*cb5)(int, double, long long, float, int);

__declspec(dllexport) long long w3_call5(cb5 fn, int base) {
    long long r = fn(base + 1, base + 2.5, base + 3LL, base + 4.25f, base + 5);
    return r * 3 + 7;
}
