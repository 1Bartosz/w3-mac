// guest.dll: the DLL of two.exe, recompiled together with it. See two.c.
#define GUEST
#include "two.h"
void *_ReturnAddress(void);
#pragma intrinsic(_ReturnAddress)

static __declspec(thread) int own = 1000;
static int events[4], callbacks[4];
static void *base;

static void on_tls(void *h, u32 reason, void *reserved) { callbacks[reason & 3]++; own += 1; }
TLS_DIRECTORY(on_tls)

static volatile int inside, overlaps;        // Windows calls DllMain of one thread at a time (the loader lock)
int guest_overlaps(void) { return overlaps; }

int __stdcall DllMain(void *h, u32 reason, void *reserved) {
    if (inside) overlaps++;
    inside = 1;
    Sleep(1);  // long enough for the other threads to come here too
    inside = 0;
    if (callbacks[reason & 3] != events[reason & 3] + 1) return 0;  // the TLS callback comes first
    events[reason & 3]++;
    if (reason == 1) base = h;
    return reason != 1 || reserved;  // not 0: loaded with the process
}

static int twice(int v) { return 2 * v; }
static int negate(int v) { return -v; }
int guest_data = 42;
int (*const guest_table[2])(int) = {twice, negate};
double guest_mix(int a, double b, float c, long long d, int e, double f) { return a + 10 * b + 100 * c + 1000 * (double)d + 10000 * e + 100000 * f; }
int guest_callback(int (*f)(int), int v) { return f(v + 1) + guest_data; }
int guest_tls(int add) { return own += add; }
int guest_events(int reason) { return events[reason & 3] + 100 * callbacks[reason & 3]; }
void *guest_base(void) { return base; }

static __declspec(noinline) void deeper(u32 code) {
    volatile u64 pad[8];
    pad[0] = code;
    RaiseException((u32)pad[0], 0, 0, 0);
    pad[1] = 1;
}
void guest_raise(u32 code) {
    deeper(code);
    guest_data++;  // reached only when a handler of the exe continued the execution
}

u64 guest_caller(void) {
    u64 image = 0;
    return RtlLookupFunctionEntry((u64)_ReturnAddress(), &image, 0) ? image : 0;
}
