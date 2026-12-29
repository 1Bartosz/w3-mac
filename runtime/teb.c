// Threads of the game: context, x86 stack, TEB, static TLS, TLS and FLS slots, and the PEB.
//
// The TEB is a zeroed block at the offsets of the x64 TEB; only the fields the game reads are set
// StackBase, StackLimit, Self, ClientId, ThreadLocalStoragePointer,
// ProcessEnvironmentBlock, LastErrorValue, TlsSlots, TlsExpansionSlots. gs: is c->teb.
#include "w3rt.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum {
    TEB_STACK_BASE = 0x8, TEB_STACK_LIMIT = 0x10, TEB_SELF = 0x30, TEB_PID = 0x40, TEB_TID = 0x48,
    TEB_TLS_POINTER = 0x58, TEB_PEB = 0x60, TEB_LAST_ERROR = 0x68, TEB_TLS_SLOTS = 0x1480,
    TEB_TLS_EXPANSION = 0x1780, TEB_SIZE = 0x2000,
    PEB_IMAGE_BASE = 0x10, PEB_PARAMETERS = 0x20, PEB_SIZE = 0x400,
    PARAMS_FLAGS = 0x8, PARAMS_CURRENT_DIRECTORY = 0x38, PARAMS_IMAGE_PATH = 0x60, PARAMS_COMMAND_LINE = 0x70, PARAMS_SIZE = 0x400,
    TLS_SLOTS = 64, TLS_EXPANSION = 1024, FLS_SLOTS = 128,
    DLL_PROCESS_ATTACH = 1, DLL_THREAD_ATTACH = 2, DLL_THREAD_DETACH = 3,
};

struct W3Thread {
    Ctx ctx;                 // first: 16-byte aligned with the structure
    u8 *teb, *stack;
    u64 stack_size;
    void *fls[FLS_SLOTS];
    void *tls_pointer[1 + W3_MODULES];  // ThreadLocalStoragePointer: the exe is 0, then the DLLs
    u64 *tls_expansion;
    void *signal_stack;
    u32 tid;
};

_Thread_local W3Thread *w3_self;
static u8 *peb;

Ctx *w3_ctx(void) { return w3_self ? &w3_self->ctx : 0; }

// ---- the images: their TLS directories, and the entry points of the DLLs
typedef struct { u64 base, start, end, zero, callbacks, entry; } Image;
static Image images[1 + W3_MODULES];  // the exe first
static u32 image_count;

void w3_tls_init(void) {
    image_count = 1 + w3_module_count;
    for (u32 i = 0; i < image_count; i++) {
        Image *m = &images[i];
        m->base = i ? IMG + w3_modules[i - 1].at : IMG;
        u32 entry = P32(m->base + P32(m->base + 0x3C) + 24 + 16);
        m->entry = i && entry ? m->base + entry : 0;  // the exe's own is called by the program
        u64 dir = w3_image_directory(m->base, 9);
        if (!P32(dir) || !P32(dir + 4)) continue;
        u64 d = m->base + P32(dir);  // addresses in it are already relocated
        m->start = P64(d); m->end = P64(d + 8);
        Q32(P64(d + 16), i);  // _tls_index
        m->callbacks = P64(d + 24);
        m->zero = P32(d + 32);
    }
}

// What the loader calls in an image: its TLS callbacks, then DllMain.
static void notify(const Image *m, u32 reason) {
    for (u64 at = m->callbacks; at && P64(at); at += 8) W3_CALL(P64(at), W3I(m->base), W3I(reason), W3I(0));
    if (!m->entry) return;
    u64 reserved = reason == DLL_PROCESS_ATTACH;  // not 0: loaded with the process
    if (!(u32)W3_CALL(m->entry, W3I(m->base), W3I(reason), W3I(reserved)) && reason == DLL_PROCESS_ATTACH)
        w3_red(0, m->entry - IMG, "DllMain refused the process");
}

// DLLs before the exe that needs them; at the end of a thread the last DLL first, and again the exe after them all.
// One thread at a time, as under the loader lock of Windows: the CRT's and the game's code there may count on it.
static pthread_mutex_t loader = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;

static void run_tls_callbacks(u32 reason) {
    pthread_mutex_lock(&loader);
    if (reason == DLL_THREAD_DETACH) for (u32 i = image_count; i-- > 0;) notify(&images[i], reason);
    else for (u32 i = 1; i <= image_count; i++) notify(&images[i % image_count], reason);
    pthread_mutex_unlock(&loader);
}

// ---- PEB and process parameters
static void unicode_string(u8 *at, const u16 *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    u16 *copy = calloc(n + 1, 2);
    if (n) memcpy(copy, s, n * 2);
    Q16((u64)at, (u16)(n * 2)); Q16((u64)at + 2, (u16)(n * 2 + 2)); Q64((u64)at + 8, (u64)copy);
}

void w3_process_init(const u16 *command_line, const u16 *image_path) {
    peb = calloc(1, PEB_SIZE);
    u8 *params = calloc(1, PARAMS_SIZE);
    Q64((u64)peb + PEB_IMAGE_BASE, IMG);
    Q64((u64)peb + PEB_PARAMETERS, (u64)params);
    Q32((u64)params + PARAMS_FLAGS, 1);  // RTL_USER_PROC_PARAMS_NORMALIZED
    unicode_string(params + PARAMS_IMAGE_PATH, image_path);
    unicode_string(params + PARAMS_COMMAND_LINE, command_line);
}

u64 w3_peb(void) { return (u64)peb; }

// ---- threads
int w3_threads_live;  // made by w3_thread_new and not yet freed
int (*w3_pthread_create)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *) = pthread_create;

W3Thread *w3_thread_new(u64 stack_size) {
    W3Thread *t;
    if (posix_memalign((void **)&t, 64, sizeof *t)) return 0;
    memset(t, 0, sizeof *t);
    u64 page = (u64)getpagesize();
    stack_size = (stack_size + page - 1) & ~(page - 1);
    if (!stack_size) stack_size = 1 << 20;
    u8 *m = mmap(0, stack_size + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED) { free(t); return 0; }
    mprotect(m, page, PROT_NONE);  // guard below the stack
    t->stack = m + page; t->stack_size = stack_size;
    t->teb = calloc(1, TEB_SIZE);
    t->tls_expansion = calloc(TLS_EXPANSION, 8);
    for (u32 i = 0; i < image_count; i++) {
        u64 n = images[i].end - images[i].start;
        if (!n && !images[i].zero) continue;
        t->tls_pointer[i] = calloc(1, n + images[i].zero + 16);
        memcpy(t->tls_pointer[i], (const void *)images[i].start, n);
    }
    u64 teb = (u64)t->teb, top = (u64)(t->stack + stack_size);
    Q64(teb + TEB_STACK_BASE, top);
    Q64(teb + TEB_STACK_LIMIT, (u64)t->stack);
    Q64(teb + TEB_SELF, teb);
    Q64(teb + TEB_PID, (u64)getpid());
    Q64(teb + TEB_TLS_POINTER, (u64)t->tls_pointer);
    Q64(teb + TEB_PEB, (u64)peb);
    Q64(teb + TEB_TLS_EXPANSION, (u64)t->tls_expansion);
    t->ctx.teb = teb;
    t->ctx.sp = top - 64;  // like a fresh thread: some room above the first frame
    t->ctx.mxcsr = 0x1F80;
    __atomic_fetch_add(&w3_threads_live, 1, __ATOMIC_RELAXED);
    return t;
}

void w3_thread_attach(W3Thread *t, u32 reason) {
    u64 tid;
    pthread_threadid_np(0, &tid);
    t->tid = (u32)tid;
    Q64((u64)t->teb + TEB_TID, tid);
    w3_self = t;
    stack_t ss = {.ss_sp = t->signal_stack = malloc(1 << 16), .ss_size = 1 << 16};  // faults on a full stack still get reported
    sigaltstack(&ss, 0);
    w3_set_mxcsr(&t->ctx, t->ctx.mxcsr);
    run_tls_callbacks(reason);
}

// FLS: one table of destructors for the process, values per thread
static void *fls_destructor[FLS_SLOTS];
// fls_used changes only under slots; FlsGetValue and FlsSetValue, which the CRT calls all the time,
// read it without the mutex, so every access is atomic.
static u8 fls_used[FLS_SLOTS];
#define FLS_USED(i) __atomic_load_n(&fls_used[i], __ATOMIC_ACQUIRE)
#define SET_FLS_USED(i, v) __atomic_store_n(&fls_used[i], (u8)(v), __ATOMIC_RELEASE)
static u8 tls_used[TLS_SLOTS + TLS_EXPANSION];
static pthread_mutex_t slots = PTHREAD_MUTEX_INITIALIZER;

static void free_thread(W3Thread *t) {
    __atomic_fetch_sub(&w3_threads_live, 1, __ATOMIC_RELAXED);
    for (u32 i = 0; i < 1 + W3_MODULES; i++) free(t->tls_pointer[i]);
    free(t->tls_expansion); free(t->teb);
    munmap(t->stack - getpagesize(), t->stack_size + (u64)getpagesize());
    free(t);
}

void w3_thread_detach(void) {
    W3Thread *t = w3_self;
    if (!t) return;
    for (int round = 0; round < 4; round++) {  // a destructor may set another slot
        int again = 0;
        for (u32 i = 0; i < FLS_SLOTS; i++) {
            void *v = t->fls[i];
            if (!v) continue;
            pthread_mutex_lock(&slots);
            void *d = FLS_USED(i) ? fls_destructor[i] : 0;
            pthread_mutex_unlock(&slots);
            if (d) { t->fls[i] = 0; W3_CALL((u64)d, W3I(v)); again = 1; }
        }
        if (!again) break;
    }
    run_tls_callbacks(DLL_THREAD_DETACH);
    w3_self = 0;
    stack_t off = {.ss_flags = SS_DISABLE};
    sigaltstack(&off, 0);
    free(t->signal_stack);
    free_thread(t);
}

static void set_error(u32 e) { if (w3_self) Q32((u64)w3_self->teb + TEB_LAST_ERROR, e); }

u32 w3_GetLastError(void) { return w3_self ? P32((u64)w3_self->teb + TEB_LAST_ERROR) : 0; }
void w3_SetLastError(u32 e) { set_error(e); }

#define TLS_OUT_OF_INDEXES 0xFFFFFFFFu
#define ERROR_INVALID_PARAMETER 87
#define ERROR_NO_MORE_ITEMS 259

u32 w3_TlsAlloc(void) {
    pthread_mutex_lock(&slots);
    u32 i = 0;
    while (i < TLS_SLOTS + TLS_EXPANSION && tls_used[i]) i++;
    if (i < TLS_SLOTS + TLS_EXPANSION) tls_used[i] = 1;
    pthread_mutex_unlock(&slots);
    if (i == TLS_SLOTS + TLS_EXPANSION) { set_error(ERROR_NO_MORE_ITEMS); return TLS_OUT_OF_INDEXES; }
    // Windows clears the slot in every thread; the threads here start with zeros and a freed slot
    // is cleared below in the calling thread only, which is what the game's users need.
    if (w3_self) { if (i < TLS_SLOTS) Q64((u64)w3_self->teb + TEB_TLS_SLOTS + 8 * i, 0); else w3_self->tls_expansion[i - TLS_SLOTS] = 0; }
    return i;
}

s32 w3_TlsFree(u32 i) {
    pthread_mutex_lock(&slots);
    int ok = i < TLS_SLOTS + TLS_EXPANSION && tls_used[i];
    if (ok) tls_used[i] = 0;
    pthread_mutex_unlock(&slots);
    if (!ok) set_error(ERROR_INVALID_PARAMETER);
    return ok;
}

void *w3_TlsGetValue(u32 i) {
    if (i >= TLS_SLOTS + TLS_EXPANSION) { set_error(ERROR_INVALID_PARAMETER); return 0; }
    set_error(0);
    return i < TLS_SLOTS ? (void *)P64((u64)w3_self->teb + TEB_TLS_SLOTS + 8 * i) : (void *)w3_self->tls_expansion[i - TLS_SLOTS];
}

s32 w3_TlsSetValue(u32 i, void *v) {
    if (i >= TLS_SLOTS + TLS_EXPANSION) { set_error(ERROR_INVALID_PARAMETER); return 0; }
    if (i < TLS_SLOTS) Q64((u64)w3_self->teb + TEB_TLS_SLOTS + 8 * i, (u64)v); else w3_self->tls_expansion[i - TLS_SLOTS] = (u64)v;
    return 1;
}

#define FLS_OUT_OF_INDEXES 0xFFFFFFFFu

u32 w3_FlsAlloc(void *destructor) {
    pthread_mutex_lock(&slots);
    u32 i = 1;  // Windows never hands out 0
    while (i < FLS_SLOTS && FLS_USED(i)) i++;
    if (i < FLS_SLOTS) { fls_destructor[i] = destructor; SET_FLS_USED(i, 1); }
    pthread_mutex_unlock(&slots);
    if (i == FLS_SLOTS) { set_error(ERROR_NO_MORE_ITEMS); return FLS_OUT_OF_INDEXES; }
    w3_self->fls[i] = 0;
    return i;
}

s32 w3_FlsFree(u32 i) {
    pthread_mutex_lock(&slots);
    int ok = i < FLS_SLOTS && FLS_USED(i);
    void *d = ok ? fls_destructor[i] : 0;
    if (ok) { SET_FLS_USED(i, 0); fls_destructor[i] = 0; }
    pthread_mutex_unlock(&slots);
    if (!ok) { set_error(ERROR_INVALID_PARAMETER); return 0; }
    // Windows runs the destructor for the value of every thread; here for the calling thread only.
    // It runs outside the lock: the game's destructor may allocate or free slots itself.
    void *v = w3_self->fls[i];
    w3_self->fls[i] = 0;
    if (v && d) W3_CALL((u64)d, W3I(v));
    return 1;
}

void *w3_FlsGetValue(u32 i) {
    if (i >= FLS_SLOTS || !FLS_USED(i)) { set_error(ERROR_INVALID_PARAMETER); return 0; }
    set_error(0);
    return w3_self->fls[i];
}

s32 w3_FlsSetValue(u32 i, void *v) {
    if (i >= FLS_SLOTS || !FLS_USED(i)) { set_error(ERROR_INVALID_PARAMETER); return 0; }
    w3_self->fls[i] = v;
    return 1;
}

void (*w3_thread_ended)(W3ThreadHandle *);

// ---- a new game thread on a host thread
// The handle stays valid after the thread ends, for its exit code, until w3_thread_close.
struct W3ThreadHandle {
    pthread_t thread;
    pthread_mutex_t m;
    pthread_cond_t cv;
    int suspended, done, refs;  // refs: the creator's handle and the thread itself
    u32 tid, code;  // tid: from the thread itself, before anything else it does; until then 0
    W3Thread *t;
    u64 entry, param;
};

static void release(W3ThreadHandle *h) {
    pthread_mutex_lock(&h->m);
    int last = --h->refs == 0;
    pthread_mutex_unlock(&h->m);
    if (last) { pthread_mutex_destroy(&h->m); pthread_cond_destroy(&h->cv); free(h); }
}

static _Thread_local W3ThreadHandle *own_handle;  // of a thread w3_thread_start made

static void thread_end(W3ThreadHandle *h, u32 code) {
    w3_thread_detach();
    pthread_mutex_lock(&h->m);
    h->code = code;
    h->done = 1;
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->m);
    if (w3_thread_ended) w3_thread_ended(h);  // after the detach, as Windows signals the handle
    release(h);
}

static void *thread_main(void *arg) {
    W3ThreadHandle *h = arg;
    own_handle = h;
    u64 tid;
    pthread_threadid_np(0, &tid);
    pthread_mutex_lock(&h->m);
    h->tid = (u32)tid;
    pthread_cond_broadcast(&h->cv);
    while (h->suspended) pthread_cond_wait(&h->cv, &h->m);
    pthread_mutex_unlock(&h->m);
    w3_thread_attach(h->t, DLL_THREAD_ATTACH);  // after the resume, as on Windows
    thread_end(h, (u32)W3_CALL(h->entry, W3I(h->param)));
    return 0;
}

// ExitThread: what returning from the entry does, from anywhere in the thread. The frames below are left
// as they are, on both stacks: Windows runs no handlers for them either.
void w3_thread_exit(u32 code) {
    if (!own_handle) {
        fprintf(stderr, "[RED] ExitThread(%u) on a thread the game did not start\n", code);
        _exit(3);
    }
    thread_end(own_handle, code);
    pthread_exit(0);
}

// Native frames of the recompiled code are larger than the x86 ones: the host stack is 8 times the x86 one.
W3ThreadHandle *w3_thread_start(u64 entry, u64 param, u64 stack_size, int suspended, u32 *tid) {
    if (!stack_size) stack_size = P64(IMG + P32(IMG + 0x3C) + 24 + 72);  // SizeOfStackReserve
    W3Thread *t = w3_thread_new(stack_size);
    if (!t) return 0;
    W3ThreadHandle *h = calloc(1, sizeof *h);
    pthread_mutex_init(&h->m, 0);
    pthread_cond_init(&h->cv, 0);
    h->suspended = suspended; h->refs = 2; h->t = t; h->entry = entry; h->param = param;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, (size_t)(stack_size * 8 < (64u << 20) ? 64u << 20 : stack_size * 8));
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int e = w3_pthread_create(&h->thread, &a, thread_main, h);
    pthread_attr_destroy(&a);
    if (e) {
        pthread_mutex_destroy(&h->m); pthread_cond_destroy(&h->cv);
        free(h);
        free_thread(t);  // never attached: no signal stack yet
        return 0;
    }
    // The thread says who it is: asked from here (pthread_threadid_np), one that has ended already has no id. It does so
    // before it is held by CREATE_SUSPENDED and before the DLLs hear of it, so nothing that the caller has can keep it.
    pthread_mutex_lock(&h->m);
    while (!h->tid) pthread_cond_wait(&h->cv, &h->m);
    if (tid) *tid = h->tid;
    pthread_mutex_unlock(&h->m);
    return h;
}

u32 w3_thread_resume(W3ThreadHandle *h) {  // the previous suspend count, as ResumeThread
    pthread_mutex_lock(&h->m);
    u32 was = (u32)h->suspended;
    if (h->suspended) h->suspended--;
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->m);
    return was;
}

// The clock is the one that the relative wait sleeps by (libpthread, _psynch_cvwait). pthread_cond_timedwait would take the
// time of day at every call and sleep for what is left until then: wrong after somebody set the clock.
#define NEVER (~0ull)
u64 w3_wait_end(u32 ms) { return ms == 0xFFFFFFFFu ? NEVER : ms ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + ms * 1000000ull : 0; }

int w3_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m, u64 end) {
    if (end == NEVER) { pthread_cond_wait(cv, m); return 1; }
    u64 now = end ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
    if (now >= end) return 0;
    struct timespec left = {(time_t)((end - now) / 1000000000), (long)((end - now) % 1000000000)};
    pthread_cond_timedwait_relative_np(cv, m, &left);
    return 1;
}

// 1 when the thread has ended within ms (0xFFFFFFFF: no limit), with its exit code
int w3_thread_wait(W3ThreadHandle *h, u32 ms, u32 *code) {
    u64 end = w3_wait_end(ms);
    pthread_mutex_lock(&h->m);
    while (!h->done && w3_cond_wait(&h->cv, &h->m, end)) {}
    int done = h->done;
    if (done && code) *code = h->code;
    pthread_mutex_unlock(&h->m);
    return done;
}

void w3_thread_close(W3ThreadHandle *h) { release(h); }
u32 w3_thread_id(void) { return w3_self ? w3_self->tid : 0; }
