// eh_c.c: __try/__except in C, as in the CRT parts of witcher3.exe. There MSVC keeps
// a few values in nonvolatile registers across the guarded call and the continuation reads them back
// from the registers (e.g. rbx at 0xfcf51b of W3 PC 4.04), so they come from the unwinder alone. In
// C++ (eh.cpp r1, r2) MSVC 19.52 stores them to the stack instead. The exception passes eh_churn,
// whose frames save and change every nonvolatile register and throw through a pointer.
#include <windows.h>

unsigned long long eh_churn(int n, int code);   // eh.cpp
extern volatile unsigned long long eh_seed;

__declspec(noinline) unsigned long long c_one(int n) {
    unsigned long long a = eh_seed * 7;
    __try {
        eh_churn(n, -1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return a + 1;
    }
    return 0;
}

__declspec(noinline) unsigned long long c_two(int n) {
    unsigned long long a = eh_seed * 9, b = eh_seed ^ 0x77;
    __try {
        eh_churn(n, -1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        a ^= 0x100;
    }
    return a * 3 + b;
}

__declspec(noinline) unsigned long long c_four(int n) {
    unsigned long long a = eh_seed * 13, b = eh_seed + 17, c = eh_seed >> 19, d = eh_seed - 23;
    int caught = 0;
    __try {
        eh_churn(n, -1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        caught = 1;
    }
    return caught ? a ^ b ^ (c << 1) ^ (d << 2) : 0;
}
