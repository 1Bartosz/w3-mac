// Threads: CreateThread and its handle on the w3_thread_* primitives of runtime/teb.c, priorities,
// affinity, names.
#include "w3win.h"
#include <pthread.h>
#include <stdlib.h>
#include <sys/sysctl.h>

typedef struct {
    Object o;
    W3ThreadHandle *h;
    u32 tid;
    s32 priority;
} Thread;

static void thread_destroy(Object *o) {
    w3_thread_close(((Thread *)o)->h);
    free(o);
}

void w3win_thread_changed(void);
static void ended(W3ThreadHandle *h) { (void)h; w3win_thread_changed(); }
__attribute__((constructor)) static void hook(void) { w3_thread_ended = ended; }  // before there are threads to read it

int w3win_thread_ended(Object *o) { return w3_thread_wait(((Thread *)o)->h, 0, 0); }

#define CREATE_SUSPENDED 4
#define STACK_SIZE_PARAM_IS_A_RESERVATION 0x10000

HANDLE w3_CreateThread(void *attr, u64 stack, void *start, void *param, u32 flags, u32 *tid) {
    (void)attr;
    // a commit size (without the flag) smaller than the image's reserve still gets the reserve
    u64 reserve = P64(IMG + P32(IMG + 0x3C) + 24 + 72);
    if (!(flags & STACK_SIZE_PARAM_IS_A_RESERVATION) && stack < reserve) stack = 0;
    Thread *t = calloc(1, sizeof *t);
    t->o.type = H_THREAD; t->o.refs = 1; t->o.destroy = thread_destroy;
    t->h = w3_thread_start((u64)start, (u64)param, stack, (flags & CREATE_SUSPENDED) != 0, &t->tid);
    if (!t->h) { free(t); w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    if (tid) *tid = t->tid;
    HANDLE h = w3h_new(&t->o);
    if (!h) w3h_put(&t->o);  // the thread runs on; nobody can wait for it
    return h;
}

u32 w3_ResumeThread(HANDLE h) {
    Thread *t = (Thread *)w3h_get(h, H_THREAD);
    if (!t) return 0xFFFFFFFFu;
    u32 was = w3_thread_resume(t->h);
    w3h_put(&t->o);
    return was;
}

u32 w3_SuspendThread(HANDLE h) {
    w3win_red("SuspendThread: threads are not suspended");
    w3_SetLastError(ERROR_NOT_SUPPORTED);
    return 0xFFFFFFFFu;
}

s32 w3_GetExitCodeThread(HANDLE h, u32 *code) {
    Thread *t = (Thread *)w3h_get(h, H_THREAD);
    if (!t) return FALSE;
    u32 c = 259;  // STILL_ACTIVE
    w3_thread_wait(t->h, 0, &c);
    *code = c;
    w3h_put(&t->o);
    return TRUE;
}

void w3_ExitThread(u32 code) { w3_thread_exit(code); }
// The CRT ends its threads this way; the module is the exe, which is never unloaded
void w3_FreeLibraryAndExitThread(HMODULE m, u32 code) { (void)m; w3_thread_exit(code); }

u32 w3_GetThreadId(HANDLE h) {
    if (h == PSEUDO_THREAD) return w3_thread_id();
    Thread *t = (Thread *)w3h_get(h, H_THREAD);
    if (!t) return 0;
    u32 id = t->tid;
    w3h_put(&t->o);
    return id;
}

// ---- priorities: kept and given back. Mapping them to QoS comes with the
// measurements of the running game.
static _Thread_local s32 own_priority;

s32 w3_SetThreadPriority(HANDLE h, s32 p) {
    if ((p < -2 || p > 2) && p != -15 && p != 15) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (h == PSEUDO_THREAD) { own_priority = p; return TRUE; }
    Thread *t = (Thread *)w3h_get(h, H_THREAD);
    if (!t) return FALSE;
    t->priority = p;
    w3h_put(&t->o);
    return TRUE;
}

s32 w3_GetThreadPriority(HANDLE h) {
    if (h == PSEUDO_THREAD) return own_priority;
    Thread *t = (Thread *)w3h_get(h, H_THREAD);
    if (!t) return 0x7FFFFFFF;  // THREAD_PRIORITY_ERROR_RETURN
    s32 p = t->priority;
    w3h_put(&t->o);
    return p;
}

// ---- processors: macOS does not pin threads; the masks are what Windows would give back
u32 w3win_cpus(void) {
    static u32 n;
    if (!n) {
        int v = 0;
        size_t size = sizeof v;
        n = sysctlbyname("hw.logicalcpu", &v, &size, 0, 0) || v <= 0 ? 1 : (u32)v;
        if (n > 64) n = 64;
    }
    return n;
}

static u64 all_cpus(void) { return w3win_cpus() == 64 ? ~0ull : (1ull << w3win_cpus()) - 1; }

s32 w3_GetProcessAffinityMask(HANDLE h, u64 *process, u64 *system) {
    if (h != PSEUDO_PROCESS) { w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    *process = *system = all_cpus();
    return TRUE;
}

u64 w3_SetThreadAffinityMask(HANDLE h, u64 mask) {
    if (!(mask & all_cpus())) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    return all_cpus();
}

s32 w3_IsThreadAFiber(void) { return FALSE; }  // the host has no fibers

// SetThreadDescription: the host thread's name, for the debugger and crash reports (only the own one)
s32 w3_SetThreadDescription(HANDLE h, const WCHAR *name) {
    if (h == PSEUDO_THREAD || w3_GetThreadId(h) == w3_thread_id()) {
        char n[64];
        w3_utf16_to_utf8(n, sizeof n, name, w3_wcslen(name));
        pthread_setname_np(n);
    }
    return 0x10000000;  // what Windows 11 gives back: HRESULT_FROM_NT(STATUS_SUCCESS), a success
}
