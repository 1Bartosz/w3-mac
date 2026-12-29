// The ordered loads and stores of runtime/ctx.h at every offset of a 16-byte line, with no SIGBUS
// handler: built once per W3_ORDER by tests/test_runtime.py. Values must equal memcpy. Under
// W3_ORDER_SIGBUS the first access across a 16-byte boundary must kill the process: that shows the
// test reaches such accesses at all.
#include "ctx.h"
#include <stdio.h>
#include <stdlib.h>

static u8 buf[96] __attribute__((aligned(64)));

static void fill(void) { for (int i = 0; i < 96; i++) buf[i] = (u8)(i * 37 + 11); }

#define CHECK(w)                                                                     \
    for (u64 off = 0; off < 32; off++) {                                             \
        fill();                                                                      \
        u64 a = (u64)(buf + 16 + off);                                               \
        u##w want; memcpy(&want, (void *)a, sizeof want);                            \
        if (L##w(a) != want) { printf("L%d at +%llu\n", w, off); return 1; }       \
        u##w v = (u##w)0x0123456789abcdefull ^ (u##w)off;                           \
        u8 copy[96]; memcpy(copy, buf, 96); memcpy(copy + 16 + off, &v, sizeof v);   \
        S##w(a, v);                                                                  \
        if (memcmp(copy, buf, 96)) { printf("S%d at +%llu\n", w, off); return 1; } \
    }

int main(void) {
    CHECK(8) CHECK(16) CHECK(32) CHECK(64)
    for (u64 off = 0; off < 32; off++) {
        fill();
        u64 a = (u64)(buf + 16 + off);
        V v = L128(a), w = P128(a);
        if (memcmp(&v, &w, 16)) { printf("L128 at +%llu\n", off); return 1; }
        u8 copy[96]; memcpy(copy, buf, 96);
        V n = vdupq_n_u32((u32)off * 0x01010101u);
        memcpy(copy + 16 + off, &n, 16);
        S128(a, n);
        if (memcmp(copy, buf, 96)) { printf("S128 at +%llu\n", off); return 1; }
    }
    puts("ok");
    return 0;
}
