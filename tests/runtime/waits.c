// The limits of the waits (runtime/teb.c, host/w3win), above all against a new time of day. Built and run by tests/test_runtime.py;
// prints "ok".
//
// The clock of the Mac stays as it is. This program has its own clock_gettime and gettimeofday, which ours then call, and
// they give a time of day that is an hour off; the system's own waits know the real one. For a wait that takes its end from the
// time of day this is the same as a clock that is set by an hour right after it began: it ends at once, or an hour late.
#include "../../host/w3win/w3win.h"
#include <dlfcn.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/time.h>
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

HANDLE w3_CreateEventW(void *, s32, s32, const WCHAR *);
s32 w3_SetEvent(HANDLE);
s32 w3_ResetEvent(HANDLE);
u32 w3_WaitForSingleObject(HANDLE, u32);
u32 w3_WaitForMultipleObjects(u32, const HANDLE *, s32, u32);
void w3_InitializeCriticalSection(void *);
void w3_EnterCriticalSection(void *);
void w3_LeaveCriticalSection(void *);
s32 w3_SleepConditionVariableCS(void *, void *, u32);
void w3_AcquireSRWLockExclusive(void *);
void w3_ReleaseSRWLockExclusive(void *);
s32 w3_SleepConditionVariableSRW(void *, void *, u32, u32);
void w3_Sleep(u32);
void *w3_CreateDialogParamA(HINSTANCE, const char *, void *, void *, s64);
s32 w3_DestroyWindow(void *);
s32 w3_PostMessageA(void *, u32, u64, s64);
s32 w3_GetMessageA(MSG *, void *, u32, u32);

static s64 ahead;  // of the time of day, in seconds
int clock_gettime(clockid_t id, struct timespec *t) {
    u64 ns = clock_gettime_nsec_np(id);
    *t = (struct timespec){(time_t)(ns / 1000000000) + (id == CLOCK_REALTIME ? ahead : 0), (long)(ns % 1000000000)};
    return 0;
}
int gettimeofday(struct timeval *t, void *zone) {
    (void)zone;
    struct timespec s;
    clock_gettime(CLOCK_REALTIME, &s);
    *t = (struct timeval){s.tv_sec, (int)(s.tv_nsec / 1000)};
    return 0;
}
static int timed_sleeps;  // of this program on a condition
#define COUNTED(name) \
    int name(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) { \
        __atomic_fetch_add(&timed_sleeps, 1, __ATOMIC_RELAXED); \
        return ((int (*)(pthread_cond_t *, pthread_mutex_t *, const struct timespec *))dlsym(RTLD_NEXT, #name))(c, m, t); \
    }
COUNTED(pthread_cond_timedwait)
COUNTED(pthread_cond_timedwait_relative_np)

static int failures;
static const char *what = "";
#define CHECK(c) do { if (!(c)) { printf("FAIL %s, line %d: %s (clock %+lld s)\n", what, __LINE__, #c, ahead); failures++; } } while (0)
static void stuck(int sig) {
    (void)sig;
    printf("FAIL %s: still waiting (clock %+lld s)\n", what, ahead);
    fflush(stdout);
    _exit(1);
}

static u64 now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
#define MS 1000000ull

static HANDLE never, other, late;
static u8 cs[40];
static u64 cv, srw;
static void nothing(Ctx *c) { G(ax) = 0; c->sp += 8; }

typedef struct { HANDLE h; u32 ms; } Later;
static void *sets_later(void *arg) { Later *l = arg; usleep(l->ms * 1000); w3_SetEvent(l->h); return 0; }
static volatile int stop;
static void *noise(void *arg) { (void)arg; while (!stop) { w3_SetEvent(other); w3_ResetEvent(other); usleep(1000); } return 0; }

#define LIMIT 60
// It has to end by its limit: not before, and not much after (a busy Mac may take its time)
#define TIMED(name, call, timed_out) do { \
        what = name; \
        alarm(5); \
        u64 t0 = now(); \
        int yes = (call) timed_out; \
        u64 took = now() - t0; \
        if (!yes || took < LIMIT * MS || took > 2000 * MS) \
            printf("FAIL %s: %s after %.1f ms of %d (clock %+lld s)\n", what, yes ? "timed out" : "another result", (double)took / MS, LIMIT, ahead), failures++; \
        alarm(30); \
    } while (0)

static void limits(void) {
    HANDLE two[2] = {never, late};  // late: signaled, and does not reset itself
    HANDLE none[2] = {never, never};
    TIMED("one object", w3_WaitForSingleObject(never, LIMIT), == WAIT_TIMEOUT_);
    TIMED("any of two", w3_WaitForMultipleObjects(2, none, 0, LIMIT), == WAIT_TIMEOUT_);
    TIMED("both of two", w3_WaitForMultipleObjects(2, two, 1, LIMIT), == WAIT_TIMEOUT_);
    W3ThreadHandle *th = w3_thread_start(w3_thunk_new(nothing, "nothing"), 0, 1 << 16, 1, 0);
    TIMED("the end of a thread", w3_thread_wait(th, LIMIT, 0), == 0);
    w3_thread_resume(th);
    CHECK(w3_thread_wait(th, 0xFFFFFFFFu, 0));
    w3_thread_close(th);
    w3_InitializeCriticalSection(cs);
    w3_EnterCriticalSection(cs);
    TIMED("a condition variable, critical section", w3_SleepConditionVariableCS(&cv, cs, LIMIT), == 0);
    w3_LeaveCriticalSection(cs);
    w3_AcquireSRWLockExclusive(&srw);
    TIMED("a condition variable, SRW lock", w3_SleepConditionVariableSRW(&cv, &srw, LIMIT, 0), == 0);
    w3_ReleaseSRWLockExclusive(&srw);
    TIMED("Sleep", (w3_Sleep(LIMIT), 0), == 0);
}

// Limit 0 and a very long one of the condition variables. After each the lock is held again, as deep and in the mode it was in.
u8 w3_TryAcquireSRWLockExclusive(void *);
void w3_AcquireSRWLockShared(void *);
void w3_ReleaseSRWLockShared(void *);
s32 w3_TryEnterCriticalSection(void *);
void w3_WakeAllConditionVariable(void *);
#define ERROR_TIMEOUT_ 1460
static int can_enter, can_write;  // what another thread gets of the locks
static void *tries(void *arg) {
    (void)arg;
    w3_thread_attach(w3_thread_new(1 << 16), 2);
    if ((can_enter = w3_TryEnterCriticalSection(cs))) w3_LeaveCriticalSection(cs);
    if ((can_write = w3_TryAcquireSRWLockExclusive(&srw))) w3_ReleaseSRWLockExclusive(&srw);
    w3_thread_detach();
    return 0;
}
static void other_thread_tries(void) { pthread_t t; pthread_create(&t, 0, tries, 0); pthread_join(t, 0); }
static void *wakes_later(void *arg) { (void)arg; usleep(30000); w3_WakeAllConditionVariable(&cv); return 0; }

static void condition_variables(void) {
    what = "a condition variable, limit 0";
    w3_InitializeCriticalSection(cs);
    w3_EnterCriticalSection(cs);
    w3_EnterCriticalSection(cs);
    w3_SetLastError(0);
    CHECK(w3_SleepConditionVariableCS(&cv, cs, 0) == 0 && w3_GetLastError() == ERROR_TIMEOUT_);
    other_thread_tries();
    CHECK(!can_enter);
    w3_LeaveCriticalSection(cs);
    other_thread_tries();
    CHECK(!can_enter);
    w3_LeaveCriticalSection(cs);
    other_thread_tries();
    CHECK(can_enter);
    w3_AcquireSRWLockExclusive(&srw);
    w3_SetLastError(0);
    CHECK(w3_SleepConditionVariableSRW(&cv, &srw, 0, 0) == 0 && w3_GetLastError() == ERROR_TIMEOUT_);
    other_thread_tries();
    CHECK(!can_write && (u32)srw == 0x80000000u);  // the writer
    w3_ReleaseSRWLockExclusive(&srw);
    w3_AcquireSRWLockShared(&srw);
    w3_SetLastError(0);
    CHECK(w3_SleepConditionVariableSRW(&cv, &srw, 0, 1) == 0 && w3_GetLastError() == ERROR_TIMEOUT_);
    other_thread_tries();
    CHECK(!can_write && (u32)srw == 1);  // one reader
    w3_ReleaseSRWLockShared(&srw);
    other_thread_tries();
    CHECK(can_write);
    what = "a condition variable, a very long limit";
    for (int k = 0; k < 2; k++) {
        pthread_t t;
        u64 t0 = now();
        w3_AcquireSRWLockExclusive(&srw);
        pthread_create(&t, 0, wakes_later, 0);
        CHECK(w3_SleepConditionVariableSRW(&cv, &srw, INFINITE - (u32)k, 0) && now() - t0 >= 25 * MS);
        w3_ReleaseSRWLockExclusive(&srw);
        pthread_join(t, 0);
    }
}

// Somebody signals another object all the time: the limit does not start again with every wake
static void woken(void) {
    pthread_t t;
    stop = 0;
    pthread_create(&t, 0, noise, 0);
    TIMED("one object, woken all the time", w3_WaitForSingleObject(never, LIMIT), == WAIT_TIMEOUT_);
    stop = 1;
    pthread_join(t, 0);
}

static void ends(void) {
    what = "no limit, a very long one, none";
    HANDLE e = w3_CreateEventW(0, 0, 0, 0);
    for (int k = 0; k < 3; k++) {
        static const u32 limit[] = {INFINITE, INFINITE - 1, 0x80000000u};
        pthread_t t;
        Later l = {e, 30};
        u64 t0 = now();
        pthread_create(&t, 0, sets_later, &l);
        CHECK(w3_WaitForSingleObject(e, limit[k]) == WAIT_OBJECT_0 && now() - t0 >= 25 * MS);
        pthread_join(t, 0);
    }
    CHECK(w3_WaitForSingleObject(e, 0) == WAIT_TIMEOUT_);  // it reset itself
    w3_SetEvent(e);
    CHECK(w3_WaitForSingleObject(e, 0) == WAIT_OBJECT_0 && w3_WaitForSingleObject(e, 0) == WAIT_TIMEOUT_);
    HANDLE both[2] = {e, late};
    CHECK(w3_WaitForMultipleObjects(2, both, 1, 0) == WAIT_TIMEOUT_ && w3_WaitForMultipleObjects(2, both, 0, 0) == WAIT_OBJECT_0 + 1);
    w3_SetEvent(e);
    CHECK(w3_WaitForMultipleObjects(2, both, 1, 0) == WAIT_OBJECT_0 && w3_WaitForSingleObject(e, 0) == WAIT_TIMEOUT_);
    // the object and the limit at about the same time: whichever the answer, the signal is there once
    what = "the object and the limit together";
    int came = 0;
    for (int i = 0; i < 200; i++) {
        pthread_t t;
        Later l = {e, 1};
        pthread_create(&t, 0, sets_later, &l);
        u32 r = w3_WaitForSingleObject(e, 1);
        pthread_join(t, 0);
        came += r == WAIT_OBJECT_0;
        CHECK((r == WAIT_OBJECT_0 || r == WAIT_TIMEOUT_) && w3_WaitForSingleObject(e, 0) == (r == WAIT_OBJECT_0 ? WAIT_TIMEOUT_ : WAIT_OBJECT_0));
    }
    printf("object and limit together: the object won %d of 200\n", came);
    w3_CloseHandle(e);
}

// GetMessage sleeps for 10 ms at a time, so that the events of AppKit get a turn while no message comes
static void *window;
static void *posts(void *arg) { (void)arg; usleep(300000); w3_PostMessageA(window, 0x400, 0, 0); return 0; }
static void messages(void) {
    what = "GetMessage";
    window = w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(nothing, "nothing"), 0);
    MSG m = {0};
    pthread_t t;
    timed_sleeps = 0;
    pthread_create(&t, 0, posts, 0);
    while (m.message != 0x400 && w3_GetMessageA(&m, 0, 0, 0) > 0) {}
    int n = timed_sleeps;
    pthread_join(t, 0);
    if (n < 5 || n > 60) printf("FAIL GetMessage: %d sleeps in 300 ms (clock %+lld s)\n", n, ahead), failures++;
    w3_DestroyWindow(window);
}

int main(void) {
    signal(SIGALRM, stuck);
    if (mmap((void *)IMG, 1 << 14, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0) != (void *)IMG) { perror("mmap"); return 1; }
    Q32(IMG + 0x3C, 0x80);
    Q64(IMG + 0x80 + 24 + 72, 1 << 20);
    w3_thunk_base = (u64)mmap(0, 16 * W3_THUNKS, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    w3_thread_attach(w3_thread_new(1 << 16), 2);
    never = w3_CreateEventW(0, 1, 0, 0);
    other = w3_CreateEventW(0, 1, 0, 0);
    late = w3_CreateEventW(0, 1, 1, 0);
    static const s64 clocks[] = {0, -3600, 3600};
    for (int k = 0; k < 3; k++) { ahead = clocks[k]; limits(); woken(); messages(); }
    alarm(30);
    ends();
    condition_variables();
    if (failures) return 1;
    puts("ok");
    return 0;
}
