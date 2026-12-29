// Many threads on the kernel objects of host/w3win/sync.c: no signal is lost or counted twice, and a signal wakes only who waits
// for that object. Built and run by tests/test_runtime.py; prints "ok".
#include "../../host/w3win/w3win.h"
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

// what the generated code has
void w3_red(Ctx *c, u64 rva, const char *what) { (void)c; fprintf(stderr, "[RED] %#llx %s\n", rva, what); _exit(3); }
const W3Function w3_functions[] = {{0x1000, 0}};
const u32 w3_function_count = 0;
const W3TryScope w3_try_scopes[1] = {{0, 0, 0}};
const u32 w3_try_scope_count = 0;
const W3Import w3_imports[] = {{"test.dll", "none", 0, 0}};
const u32 w3_import_count = 1;

HANDLE w3_CreateMutexW(void *, s32, const WCHAR *);
HANDLE w3_CreateThread(void *, u64, void *, void *, u32, u32 *);
u32 w3_ResumeThread(HANDLE);
s32 w3_ReleaseMutex(HANDLE);
HANDLE w3_CreateEventA(void *, s32, s32, const char *);
HANDLE w3_CreateMutexA(void *, s32, const char *);
HANDLE w3_CreateFileMappingA(HANDLE, void *, u32, u32, u32, const char *);
void *w3_MapViewOfFile(HANDLE, u32, u32, u32, u64);
s32 w3_UnmapViewOfFile(const void *);
u32 w3_GetThreadId(HANDLE);
u32 w3_WaitForMultipleObjects(u32, const HANDLE *, s32, u32);

#define ADD(x, n) __atomic_add_fetch(&(x), n, __ATOMIC_ACQ_REL)  // ordered: who sees the return of a thread sees it no longer asleep
#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)

// The sleeps on a condition of this program, ours in runtime/teb.c included: how many now, and how many have ended.
// A thread counts as asleep while it still has the lock, so who then gets the lock finds it on the lists.
static int asleep, wakes;
#define COUNTED(name, params, args) \
    int name params { \
        static int (*real) params; \
        if (!__atomic_load_n(&real, __ATOMIC_RELAXED)) __atomic_store_n(&real, (int (*) params)dlsym(RTLD_NEXT, #name), __ATOMIC_RELAXED); \
        ADD(asleep, 1); \
        int r = __atomic_load_n(&real, __ATOMIC_RELAXED) args; \
        ADD(asleep, -1); ADD(wakes, 1); \
        return r; \
    }
COUNTED(pthread_cond_wait, (pthread_cond_t *c, pthread_mutex_t *m), (c, m))
COUNTED(pthread_cond_timedwait_relative_np, (pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t), (c, m, t))

static int failures;
static const char *what = "";
#define CHECK(c) do { if (!(c) && ADD(failures, 1) < 20) printf("FAIL %s, line %d: %s\n", what, __LINE__, #c); } while (0)
static void stuck(int sig) {
    (void)sig;
    printf("FAIL %s: a wait does not end\n", what);
    fflush(stdout);
    _exit(1);
}
static void until(int *x, int v) { while (GET(*x) != v) usleep(20); }

static HANDLE event(int manual, int set) { return w3_CreateEventW(0, manual, set, 0); }
static HANDLE semaphore(int n) { return w3_CreateSemaphoreW(0, n, 1 << 30, 0); }
static HANDLE mutex(void) { return w3_CreateMutexW(0, 0, 0); }
static HANDLE again(HANDLE h) { return w3h_new(w3h_get(h, H_NONE)); }  // DuplicateHandle
static u32 one(HANDLE h, u32 ms) { return w3_WaitForSingleObject(h, ms); }
static u32 any(u32 n, const HANDLE *h, u32 ms) { return w3_WaitForMultipleObjects(n, h, 0, ms); }
static u32 all(u32 n, const HANDLE *h, u32 ms) { return w3_WaitForMultipleObjects(n, h, 1, ms); }

typedef struct { void (*fn)(int); int i; } Start;
static pthread_t threads[64];
static int started, at_gate, gate;
static void *thread_main(void *arg) {
    Start s = *(Start *)arg;
    free(arg);
    w3_thread_attach(w3_thread_new(1 << 16), 2);
    ADD(at_gate, 1);
    while (!GET(gate)) sched_yield();  // all begin together
    s.fn(s.i);
    w3_thread_detach();
    return 0;
}
static void start(int n, void (*fn)(int)) {
    for (int i = 0; i < n; i++) {
        Start *s = malloc(sizeof *s);
        *s = (Start){fn, i};
        pthread_create(&threads[started++], 0, thread_main, s);
    }
}
static void run(void) { until(&at_gate, started); ADD(gate, 1); }
static void join(void) { if (!gate) run(); while (started) pthread_join(threads[--started], 0); at_gate = gate = 0; }
static u32 dice(u32 *seed) { *seed ^= *seed << 13; *seed ^= *seed >> 17; return *seed ^= *seed << 5; }

static HANDLE A, B, C, never, always;
static int claimed, got, made;
#define SHARE(total) (ADD(claimed, 1) <= (total))

// ---- an auto-reset event lets one through: one slot, filled and emptied in turn by many
#define ITEMS 12000
static int slot;
static void fills(int i) { (void)i; for (int k = 0; k < ITEMS / 3; k++) { CHECK(one(A, INFINITE) == 0); CHECK(!slot); slot = 1; w3_SetEvent(B); } }
static void empties(int i) {
    while (SHARE(ITEMS)) {
        CHECK(i & 1 ? one(B, INFINITE) == 0 : any(2, (HANDLE[]){never, B}, INFINITE) == 1);
        CHECK(slot);
        slot = 0;
        ADD(got, 1);
        w3_SetEvent(A);
    }
}
static void auto_reset(void) {
    A = event(0, 1); B = event(0, 0);
    start(3, fills); start(4, empties);
    join();
    CHECK(got == ITEMS && !slot && one(A, 0) == 0 && one(A, 0) == WAIT_TIMEOUT_ && one(B, 0) == WAIT_TIMEOUT_);
}

// ---- a semaphore lets as many through as were released
#define PAUSE(k) do { if ((k) % 16 == 0) usleep(1); } while (0)  // so that the others fall asleep
static void releases(int i) { for (int k = 0; k < ITEMS / 6; k++) { PAUSE(k); s32 n = 1 + (k + i) % 3; ADD(made, n); CHECK(w3_ReleaseSemaphore(A, n, 0)); } }
static void takes(int i) { (void)i; while (SHARE(ITEMS)) { CHECK(one(A, INFINITE) == 0); CHECK(ADD(made, -1) >= 0); ADD(got, 1); } }
static void semaphores(void) {
    A = semaphore(0);
    start(3, releases); start(5, takes);  // 3 * 2000 * 2 on average
    join();
    CHECK(got == ITEMS && made == 0 && one(A, 0) == WAIT_TIMEOUT_);
}

// ---- a mutex belongs to the thread that waited, as often as it took it
static int inside, count;
static void locks(int i) {
    for (int k = 0; k < 3000; k++) {
        CHECK(i & 1 ? one(A, INFINITE) == 0 : any(2, (HANDLE[]){never, A}, INFINITE) == 1);
        CHECK(!inside);
        inside = 1;
        PAUSE(k + i);
        if (k % 4 == 0) { CHECK(all(2, (HANDLE[]){A, always}, INFINITE) == 0); CHECK(w3_ReleaseMutex(A)); }
        count++;
        inside = 0;
        CHECK(w3_ReleaseMutex(A));
        if (k % 16 == 0) CHECK(!w3_ReleaseMutex(A));  // not ours any more
    }
}
static void mutexes(void) {
    A = mutex();
    count = 0;
    CHECK(one(A, 0) == 0);  // so that all of them wait at least once
    start(6, locks);
    run();
    until(&asleep, 6);
    CHECK(w3_ReleaseMutex(A));
    join();
    CHECK(count == 18000 && one(A, 0) == 0);
}

// ---- a manual-reset event lets everybody through who waits, also when it is reset at once
#define ROUNDS 500
static void passes(int i) {
    for (int k = 0; k < ROUNDS; k++) {
        CHECK(i == 0 ? any(2, (HANDLE[]){never, A}, INFINITE) == 1 : i == 1 ? all(2, (HANDLE[]){A, always}, INFINITE) == 0 : one(A, INFINITE) == 0);
        ADD(got, 1);
        while (GET(made) == k) sched_yield();  // until the reset: before it a new wait would end at once
    }
}
static void manual_reset(void) {
    A = event(1, 0);
    start(5, passes);
    run();
    for (int k = 1; k <= ROUNDS; k++) { until(&asleep, 5); w3_SetEvent(A); w3_ResetEvent(A); until(&got, 5 * k); ADD(made, 1); }
    join();
}

// ---- any: each signal ends one wait, for the object that it belongs to
static int from[3];
static void feeds(int i) { for (int k = 0; k < 4000; k++) { PAUSE(k + i); CHECK(w3_ReleaseSemaphore(i & 1 ? A : B, 1, 0)); } }
static void picks(int i) {
    (void)i;
    for (u32 r; (r = any(3, (HANDLE[]){A, B, C}, INFINITE)) != 2;) { CHECK(r < 2); ADD(from[r & 1], 1); ADD(got, 1); }
}
static void waits_twice(int i) {
    if (i) until(&asleep, 1);  // the second on the list
    CHECK(i ? one(A, INFINITE) == 0 : any(3, (HANDLE[]){A, A, A}, INFINITE) == 0);
    ADD(got, 1);
}
static void whichever(void) {
    A = semaphore(0); B = semaphore(0); C = event(1, 0);
    start(3, feeds); start(5, picks);
    run();
    until(&got, 12000);
    w3_SetEvent(C);
    join();
    CHECK(from[0] == 4000 && from[1] == 8000 && one(A, 0) == WAIT_TIMEOUT_ && one(B, 0) == WAIT_TIMEOUT_);
    HANDLE two[] = {event(0, 1), event(0, 1)};
    CHECK(any(2, two, INFINITE) == 0 && any(2, two, INFINITE) == 1 && any(2, two, 0) == WAIT_TIMEOUT_);  // the first of them
    HANDLE twice[] = {two[0], two[0]};  // not allowed on Windows; here as if it was given once
    w3_SetEvent(two[0]);
    CHECK(any(2, twice, INFINITE) == 0 && one(two[0], 0) == WAIT_TIMEOUT_);
    A = semaphore(0);
    got = 0;
    start(2, waits_twice);
    run();
    until(&asleep, 2);
    w3_ReleaseSemaphore(A, 2, 0);  // one for each of them
    join();
    CHECK(got == 2 && one(A, 0) == WAIT_TIMEOUT_);
}

// ---- all: the philosophers, with forks of three kinds; one more takes single forks
#define SEATS 5
static HANDLE fork_[SEATS];
static int held[SEATS];
static void put_back(int f) {
    held[f] = 0;
    CHECK(f % 3 == 0 ? w3_SetEvent(fork_[f]) : f % 3 == 1 ? w3_ReleaseMutex(fork_[f]) : w3_ReleaseSemaphore(fork_[f], 1, 0));
}
static void eats(int i) {
    int a = i, b = (i + 1) % SEATS;
    for (int k = 0; k < 3000; k++) {
        CHECK(all(3, (HANDLE[]){fork_[a], always, fork_[b]}, INFINITE) == 0);
        CHECK(!held[a] && !held[b]);
        held[a] = held[b] = 1;
        PAUSE(k + i);
        put_back(a); put_back(b);
        ADD(got, 1);
    }
}
static void borrows(int i) {
    for (int k = 0; k < 3000; k++) { int f = (k + i) % SEATS; CHECK(one(fork_[f], INFINITE) == 0); CHECK(!held[f]); held[f] = 1; put_back(f); }
}
static void every(void) {
    for (int f = 0; f < SEATS; f++) fork_[f] = f % 3 == 0 ? event(0, 1) : f % 3 == 1 ? mutex() : semaphore(1);
    start(SEATS, eats); start(1, borrows);
    join();
    CHECK(got == SEATS * 3000);
    // none is taken while one is missing
    HANDLE two[] = {event(0, 1), event(0, 0)};
    CHECK(all(2, two, 1) == WAIT_TIMEOUT_ && one(two[0], 0) == 0);
}

// ---- a signal and the limit in the same moment: what came is counted once, what did not is still there
static void hurries(int i) {
    u32 seed = 77u + (u32)i;
    while (!GET(count)) {
        u32 ms = dice(&seed) % 3;
        u32 r = i % 3 == 0 ? one(A, ms) : i % 3 == 1 ? any(2, (HANDLE[]){A, never}, ms) : all(2, (HANDLE[]){A, always}, ms);
        CHECK(r == 0 || r == WAIT_TIMEOUT_);
        ADD(*(r ? &made : &got), 1);
        if (dice(&seed) % 4 == 0 && one(B, 1) == 0) { CHECK(!inside); inside = 1; usleep(dice(&seed) % 1200); inside = 0; CHECK(w3_ReleaseMutex(B)); }
    }
}
static void with_limits(void) {
    A = semaphore(0); B = mutex();
    count = 0;
    start(6, hurries);
    run();
    u32 seed = 5;
    for (int k = 0; k < 4000; k++) { w3_ReleaseSemaphore(A, 1, 0); if (k % 2) usleep(dice(&seed) % 700); }
    ADD(count, 1);
    join();
    int left = 0;
    while (one(A, 0) == 0) left++;
    printf("signals and limits: %d taken, %d left, %d limits\n", got, left, made);
    CHECK(got + left == 4000 && one(B, 0) == 0);
}

// ---- a handle closed during the wait: another handle of the object still ends it, and so does the limit
static void waits_closed(int i) { CHECK(i ? all(2, (HANDLE[]){A, always}, INFINITE) == 0 : one(A, INFINITE) == 0); }
static void runs_out(int i) { (void)i; CHECK(any(2, (HANDLE[]){A, never}, 20) == WAIT_TIMEOUT_); }
static void closed(void) {
    for (int k = 0; k < 200; k++) {
        A = event(1, 0);
        HANDLE other = again(A);
        start(2, waits_closed);
        run();
        until(&asleep, 2);
        w3_CloseHandle(A);
        w3_SetEvent(other);
        w3_CloseHandle(other);  // the waits have the last references
        join();
    }
    for (int k = 0; k < 10; k++) { A = event(0, 0); start(2, runs_out); run(); until(&asleep, 2); w3_CloseHandle(A); join(); }
}

// ---- the end of threads, waited for by one, any and all, with the handles closed meanwhile
static HANDLE t[3];
static void nothing(Ctx *c) { G(ax) = 0; c->sp += 8; }
static void waits_thread(int i) {
    if (i == 0) CHECK(one(t[0], INFINITE) == 0);
    else if (i == 1) CHECK(any(3, t, INFINITE) < 3);
    else if (i == 2) CHECK(all(3, t, INFINITE) == 0);
    else CHECK(any(3, (HANDLE[]){never, t[2], A}, INFINITE) == 1);
}
static void thread_ends(void) {
    void *fn = (void *)w3_thunk_new(nothing, "nothing");
    A = event(0, 0);
    for (int k = 0; k < 300; k++) {
        for (int i = 0; i < 3; i++) t[i] = w3_CreateThread(0, 0, fn, 0, 4, 0);  // suspended
        start(4, waits_thread);
        run();
        until(&asleep, 7);
        for (int i = 0; i < 3; i++) w3_ResumeThread(t[i]);
        for (int i = 0; i < 3; i++) w3_CloseHandle(t[i]);
        join();
        until(&asleep, 0);
    }
    for (int k = 0; k < 300; k++) {  // it ends while the wait begins
        HANDLE h = w3_CreateThread(0, 0, fn, 0, 0, 0);
        CHECK(one(h, INFINITE) == 0 && one(h, 0) == 0);
        w3_CloseHandle(h);
    }
}

// ---- a new thread says who it is, also when it has ended before anybody could ask
static void tells(Ctx *c) { __atomic_store_n((u32 *)G(cx), w3_thread_id(), __ATOMIC_RELEASE); G(ax) = 0; c->sp += 8; }
static int slow_create(pthread_t *p, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    int e = pthread_create(p, a, fn, arg);
    usleep(300);
    return e;
}
static void thread_ids(void) {
    void *fn = (void *)w3_thunk_new(tells, "tells");
    for (int k = 0; k < 600; k++) {
        w3_pthread_create = k < 300 ? slow_create : pthread_create;
        u32 own = 0, id = 0, flags = k % 3 == 0 ? 4 : 0;  // CREATE_SUSPENDED
        HANDLE h = w3_CreateThread(0, 0, fn, &own, flags, &id);
        CHECK(id && w3_GetThreadId(h) == id && (!flags || !GET(own)));
        if (flags) w3_ResumeThread(h);
        CHECK(one(h, INFINITE) == 0 && GET(own) == id);
        w3_CloseHandle(h);
    }
    w3_pthread_create = pthread_create;
}

// ---- named objects: two threads that make the same one at once get one, and one of them hears that it was there
#define NAMES 3000
static u32 last_error[2];
static int met;
static void both(int k) { ADD(met, 1); while (GET(met) < 2 * (k + 1)) {} }  // the k-th time that the two meet
static void names_it(int i) {
    for (int k = 0; k < NAMES; k++) {
        char name[32];
        snprintf(name, sizeof name, "one %d", k);
        both(4 * k);
        HANDLE h = k % 3 == 0 ? w3_CreateEventA(0, 1, 0, name) : k % 3 == 1 ? w3_CreateMutexA(0, 1, name) : w3_CreateFileMappingA(INVALID_HANDLE_VALUE, 0, 4, 0, 64, name);
        last_error[i] = w3_GetLastError();
        both(4 * k + 1);
        if (k % 3 == 0) { if (i) w3_SetEvent(h); CHECK(one(h, 1000) == 0); }
        else if (k % 3 == 1) { if (last_error[i] == 0) CHECK(w3_ReleaseMutex(h)); else CHECK(one(h, 1000) == 0 && w3_ReleaseMutex(h)); }  // whose it is from the start
        else {
            u32 *at = w3_MapViewOfFile(h, 0, 0, 0, 0);
            CHECK(at);
            __atomic_store_n(&at[i], 1, __ATOMIC_RELEASE);
            u64 end = w3_wait_end(1000);
            while (!GET(at[!i]) && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < end) {}
            CHECK(GET(at[!i]));
            CHECK(w3_UnmapViewOfFile(at));
        }
        both(4 * k + 2);
        if (!i) CHECK((last_error[0] == ERROR_ALREADY_EXISTS) + (last_error[1] == ERROR_ALREADY_EXISTS) == 1 && last_error[0] + last_error[1] == ERROR_ALREADY_EXISTS);
        both(4 * k + 3);
        w3_CloseHandle(h);
    }
}
static void names_clash(int i) {
    for (int k = 0; k < 100000; k++) {
        HANDLE h = i == 0 ? w3_CreateEventA(0, 0, 0, "x") : i == 1 ? w3_CreateMutexA(0, 0, "x") : w3_CreateFileMappingA(INVALID_HANDLE_VALUE, 0, 4, 0, 64, "x");
        if (h) { ADD(got, 1); w3_CloseHandle(h); } else if (w3_GetLastError() == ERROR_INVALID_HANDLE) ADD(made, 1);
    }
}
static void named(void) {
    met = 0;
    start(2, names_it);
    join();
    start(3, names_clash);
    join();
    printf("names: %d made, %d of another type\n", got, made);
    CHECK(got + made == 300000 && got && made);
}

// ---- who is woken
#define SPURIOUS 5  // allowed by POSIX
static void sleeps(int i) { CHECK(i == 0 ? one(A, INFINITE) == 0 : i == 1 ? any(2, (HANDLE[]){B, A}, INFINITE) == 1 : all(2, (HANDLE[]){A, C}, INFINITE) == 0); }
static void single(int i) { (void)i; while (SHARE(1000)) { CHECK(one(A, INFINITE) == 0); ADD(got, 1); } }
static void only_those(void) {
    A = event(1, 0); B = event(0, 0); C = event(0, 0);
    HANDLE e = event(0, 0), s = semaphore(0), m = mutex();
    start(3, sleeps);
    run();
    until(&asleep, 3);
    int before = GET(wakes);
    for (int k = 0; k < 5000; k++) {
        w3_SetEvent(e); CHECK(one(e, INFINITE) == 0);
        w3_ReleaseSemaphore(s, 1, 0); CHECK(one(s, INFINITE) == 0);
        CHECK(one(m, INFINITE) == 0); w3_ReleaseMutex(m);
        w3_SetEvent(C);  // the third waits for A too
    }
    usleep(20000);
    int others = GET(wakes) - before;
    printf("wakes by 20000 signals of other objects: %d\n", others);
    CHECK(others <= SPURIOUS && GET(asleep) == 3);
    w3_SetEvent(A);
    join();
    CHECK(one(C, 0) == WAIT_TIMEOUT_);  // taken by the third

    A = event(0, 0);
    claimed = 0;
    start(5, single);
    run();
    before = GET(wakes);
    for (int k = 1; k <= 1000; k++) { until(&asleep, k <= 996 ? 5 : 1001 - k); w3_SetEvent(A); until(&got, k); }
    join();
    printf("wakes by 1000 signals of an auto-reset event with 5 threads: %d\n", GET(wakes) - before);
    CHECK(GET(wakes) - before <= 1000 + SPURIOUS);
}

int main(int argc, char **argv) {
    signal(SIGALRM, stuck);
    unsigned limit = argc > 1 ? (unsigned)atoi(argv[1]) : 20;  // seconds for each part
    if (mmap((void *)IMG, 1 << 14, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0) != (void *)IMG) { perror("mmap"); return 1; }
    Q32(IMG + 0x3C, 0x80);
    Q64(IMG + 0x80 + 24 + 72, 1 << 20);
    w3_thunk_base = (u64)mmap(0, 16 * W3_THUNKS, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    w3_thread_attach(w3_thread_new(1 << 16), 2);
    never = event(1, 0);
    always = event(1, 1);
    static const struct { const char *name; void (*run)(void); } parts[] = {
        {"auto-reset event", auto_reset}, {"semaphore", semaphores}, {"mutex", mutexes}, {"manual-reset event", manual_reset}, {"any", whichever}, {"all", every},
        {"a signal and the limit", with_limits}, {"a closed handle", closed}, {"the end of a thread", thread_ends},
        {"the id of a thread", thread_ids}, {"names", named}, {"who is woken", only_those},
    };
    for (size_t i = 0; i < sizeof parts / sizeof *parts; i++) {
        what = parts[i].name;
        claimed = got = made = 0;
        alarm(limit);
        u64 t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        int before = GET(wakes);
        parts[i].run();
        printf("%s: %d sleeps, %llu ms\n", what, GET(wakes) - before, (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0) / 1000000);
        fflush(stdout);
    }
    if (failures) return 1;
    puts("ok");
    return 0;
}
