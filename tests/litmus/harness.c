// Runs one litmus test of tests/litmus/litmus.S many times and prints how often each outcome came.
// Built twice by tests/test_litmus.py: with the recompiled functions (arm64, runtime/ctx.h, one
// W3_ORDER) and with -DNATIVE for x86_64, where the original functions run under Rosetta.
//
// Usage: harness <test> <iterations> <p|e|mix>   (QoS of the threads: P cores, E cores, both)
// Output: "outcome v0 v1 ... count" lines, then "done <seconds>".
#include <pthread.h>
#include <pthread/qos.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef NATIVE
typedef uint64_t u64;
typedef uint32_t u32;
#define ABI __attribute__((ms_abi))
#define X(n, f) extern void ABI n(void *cell, void *res, u64 k);
#include "names.h"
#undef X
#define CALL(n, cell, res, k) n(cell, res, k)
#else
#include "ctx.h"
#define ABI
#define X(n, f) void f(Ctx *);
#include "names.h"
#undef X
#define X(n, f) static void n(void *cell, void *res, u64 k) { call(f, cell, res, k); }
static _Thread_local Ctx ctx;
static _Thread_local u64 stack[64];
static void call(Fn *f, void *cell, void *res, u64 k) {
    ctx.cx = (u64)cell, ctx.dx = (u64)res, ctx.r8 = k;
    ctx.sp = (u64)&stack[56];
    stack[56] = 0;  // the return address; ret only takes it off
    f(&ctx);
}
#include "names.h"
#undef X
#define CALL(n, cell, res, k) n(cell, res, k)
void w3_red(Ctx *c, u64 rva, const char *what) { (void)c; fprintf(stderr, "[RED] %#llx: %s\n", rva, what); exit(3); }
void w3_call(Ctx *c, u64 t) { w3_red(c, t, "call"); }
void w3_jump(Ctx *c) { w3_red(c, c->rip, "jump"); }
void w3_cpuid(Ctx *c) { w3_red(c, 0, "cpuid"); }
void w3_xgetbv(Ctx *c) { w3_red(c, 0, "xgetbv"); }
void w3_set_mxcsr(Ctx *c, u32 v) { (void)c, (void)v; }
u32 w3_get_mxcsr(Ctx *c) { (void)c; return 0x1f80; }
#endif

typedef void ABI Thread(void *cell, void *res, u64 k);
typedef struct {
    const char *name;
    int threads;
    Thread *fn[4];
    int shown;  // how many values make the outcome
    // which values: r(t, i) is what thread t read at i; w(i) is the cell's word i at the end
    int from[4][2];  // {thread, index}; thread -1: the cell at the end, index in u32 words
} Test;

#define CELL 256  // x at +0, y at +64, two more lines for the lock add tests
#define BATCH 4096
#define DELAY 256  // spins of the random wait

static const Test TESTS[] = {
    {"mp", 2, {mp_0, mp_1}, 2, {{1, 0}, {1, 1}}},
    {"mpo", 2, {mpo_0, mpo_1}, 2, {{1, 0}, {1, 1}}},
    {"mpi", 2, {mpi_0, mpi_1}, 2, {{1, 0}, {1, 1}}},
    {"mpw", 2, {mpw_0, mpw_1}, 2, {{1, 0}, {1, 1}}},
    {"mpn", 2, {weak_mpn_0, weak_mpn_1}, 2, {{1, 0}, {1, 1}}},
    {"mpm", 2, {meta_mpm_0, meta_mpm_1}, 2, {{1, 0}, {1, 1}}},
    {"mpu", 2, {meta_mpu_0, meta_mpu_1}, 2, {{1, 0}, {1, 1}}},
    {"mpq", 2, {meta_mpq_0, meta_mpq_1}, 2, {{1, 0}, {1, 1}}},
    {"sbm", 2, {meta_sbm_0, meta_sbm_1}, 2, {{0, 0}, {1, 0}}},
    {"lb", 2, {lb_0, lb_1}, 2, {{0, 0}, {1, 0}}},
    {"sb", 2, {sb_0, sb_1}, 2, {{0, 0}, {1, 0}}},
    {"sbx", 2, {sbx_0, sbx_1}, 2, {{0, 0}, {1, 0}}},
    {"sbl", 2, {sbl_0, sbl_1}, 2, {{0, 0}, {1, 0}}},
    {"sbc", 2, {sbc_0, sbc_1}, 2, {{0, 0}, {1, 0}}},
    {"w22", 2, {w22_0, w22_1}, 2, {{-1, 0}, {-1, 16}}},
    {"iriw", 4, {iriw_0, iriw_1, iriw_2, iriw_3}, 4, {{2, 0}, {2, 1}, {3, 0}, {3, 1}}},
};

static const Test *test;
static long iterations;
static const char *qos;
static u32 *cells, *res;  // res: [k][thread][2]
static _Atomic unsigned arrived, phase;
static u64 counts[256];

static void barrier(unsigned n, unsigned *local) {
    unsigned p = *local ^= 1;
    if (atomic_fetch_add(&arrived, 1) == n - 1) {
        atomic_store(&arrived, 0);
        atomic_store(&phase, p);
    } else
        while (atomic_load_explicit(&phase, memory_order_relaxed) != p) {}
}

static void collect(long n) {
    for (long k = 0; k < n; k++) {
        unsigned key = 0;
        for (int i = 0; i < test->shown; i++) {
            int t = test->from[i][0], at = test->from[i][1];
            u32 v = t < 0 ? cells[k * (CELL / 4) + at] : res[(k * 4 + t) * 2 + at];
            key = key * 4 + (v & 3);
        }
        counts[key]++;
    }
}

typedef struct { int id; unsigned local; u64 seed; } Me;

// After the barrier the threads leave at different moments (the last one first). A short random
// wait for each one makes the few instructions of the test meet often enough.
static void jitter(Me *me) {
    me->seed ^= me->seed << 13, me->seed ^= me->seed >> 7, me->seed ^= me->seed << 17;
    for (unsigned i = (unsigned)(me->seed % DELAY); i; i--) __asm__ volatile("");
}

static void *worker(void *arg) {
    Me *me = arg;
    int p = !strcmp(qos, "p") || (!strcmp(qos, "mix") && me->id % 2 == 0);
    pthread_set_qos_class_self_np(p ? QOS_CLASS_USER_INTERACTIVE : QOS_CLASS_BACKGROUND, 0);
    for (long done = 0; done < iterations; done += BATCH) {
        long n = iterations - done < BATCH ? iterations - done : BATCH;
        for (long k = 0; k < n; k++) {
            barrier(test->threads, &me->local);
            jitter(me);
            CALL(test->fn[me->id], (char *)cells + k * CELL, &res[(k * 4 + me->id) * 2], 0);
        }
        barrier(test->threads, &me->local);
        if (me->id == 0) {
            collect(n);
            memset(cells, 0, BATCH * CELL);
            memset(res, 0, BATCH * 4 * 2 * 4);
        }
        barrier(test->threads, &me->local);
    }
    return 0;
}

// Spinlocks: 4 threads take the lock n times each; no update may be lost.
static long lock_n_count;
static _Atomic int lock_go;
static int lock_kind;  // 0 = lock_n (cmpxchg+pause), 1 = lock_x (xchg, game queue), 2 = meta_lock
static void *lock_worker(void *arg) {
    Me *me = arg;
    int p = !strcmp(qos, "p") || (!strcmp(qos, "mix") && me->id % 2 == 0);
    pthread_set_qos_class_self_np(p ? QOS_CLASS_USER_INTERACTIVE : QOS_CLASS_BACKGROUND, 0);
    while (!atomic_load(&lock_go)) {}
    if (lock_kind == 2) CALL(meta_lock, cells, 0, (u64)lock_n_count);
    else if (lock_kind) CALL(lock_x, cells, 0, (u64)lock_n_count);
    else CALL(lock_n, cells, 0, (u64)lock_n_count);
    return 0;
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: harness <test> <iterations> <p|e|mix>\n"); return 2; }
    iterations = atol(argv[2]);
    qos = argv[3];
    alarm(600);  // a hang ends the process, never the machine
    cells = calloc(BATCH, CELL);
    res = calloc(BATCH * 4 * 2, 4);
    double t0 = now();
    if (!strcmp(argv[1], "lock") || !strcmp(argv[1], "lockx") || !strcmp(argv[1], "lockm")) {  // 4 threads, iterations updates each, 20 rounds
        lock_kind = !strcmp(argv[1], "lockm") ? 2 : !strcmp(argv[1], "lockx");
        lock_n_count = iterations / 20;
        long lost = 0;
        for (int r = 0; r < 20; r++) {
            memset(cells, 0, CELL);
            atomic_store(&lock_go, 0);
            pthread_t h[4];
            Me me[4];
            for (int t = 0; t < 4; t++) { me[t] = (Me){t, 0, 0x9E3779B97F4A7C15ull * (u64)(t + 1)}; pthread_create(&h[t], 0, lock_worker, &me[t]); }
            atomic_store(&lock_go, 1);
            for (int t = 0; t < 4; t++) pthread_join(h[t], 0);
            lost += 4 * lock_n_count - cells[16];
        }
        printf("outcome lost %ld\n", lost);
        printf("done %.2f\n", now() - t0);
        return 0;
    }
    for (size_t i = 0; i < sizeof TESTS / sizeof *TESTS; i++)
        if (!strcmp(TESTS[i].name, argv[1])) test = &TESTS[i];
    if (!test) { fprintf(stderr, "unknown test %s\n", argv[1]); return 2; }
    pthread_t h[4];
    Me me[4];
    for (int t = 0; t < test->threads; t++) { me[t] = (Me){t, 0, 0x9E3779B97F4A7C15ull * (u64)(t + 1)}; pthread_create(&h[t], 0, worker, &me[t]); }
    for (int t = 0; t < test->threads; t++) pthread_join(h[t], 0);
    for (unsigned key = 0; key < 256; key++) {
        if (!counts[key]) continue;
        printf("outcome");
        for (int i = test->shown - 1; i >= 0; i--) printf(" %u", key >> (2 * i) & 3);
        printf(" %llu\n", (unsigned long long)counts[key]);
    }
    printf("done %.2f\n", now() - t0);
    return 0;
}
