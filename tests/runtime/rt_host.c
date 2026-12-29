// Host side of the rt fixture (tests/fixtures/rt): w3test.dll, the DLL of the fixture itself. The
// kernel32 functions rt.exe and win.exe import come from host/w3win, as for the game.
#include "w3rt.h"

// ---- w3test.dll, the same arithmetic as tests/fixtures/rt/w3test.c
f64 w3_w3_mix6(s32 a, f32 b, f64 c, u64 d, f32 e, f64 f) {
    return a * 1000000.0 + b * 10000.0 + c * 100.0 + (f64)(s64)d + e * 0.5 + f * 0.25;
}

u64 w3_w3_call5(void *fn, s32 base) {
    u64 r = W3_CALL((u64)fn, W3I((s64)(base + 1)), {.d = base + 2.5, .fp = 2}, W3I((s64)base + 3), {.d = base + 4.25f, .fp = 1},
                    W3I((s64)(base + 5)));
    return r * 3 + 7;
}
