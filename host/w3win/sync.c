// Synchronization: critical sections, SRW locks, condition variables and InitOnce (structures in
// the game's memory, waits through os_sync_wait_on_address), and the kernel objects behind handles
// (events, mutexes, semaphores, threads) with WaitForSingleObject and WaitForMultipleObjects.
#include "w3win.h"
#include <errno.h>
#include <os/os_sync_wait_on_address.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>

#define AT32(p) ((u32 *)(p))

// Waits for *word != v, at most ms (INFINITE: no limit). 0 on a wake (or a spurious one), -1 on timeout. The other errors of
// the call (EINTR, EFAULT, ENOMEM) count as a spurious wake: who waits looks at the word again, or at his condition.
static int wait32(u32 *word, u32 v, u32 ms) {
    if (!ms) return __atomic_load_n(word, __ATOMIC_ACQUIRE) == v ? -1 : 0;  // EINVAL from the call
    int r = ms == INFINITE ? os_sync_wait_on_address(word, v, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE)
                           : os_sync_wait_on_address_with_timeout(word, v, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE, OS_CLOCK_MACH_ABSOLUTE_TIME,
                                                                  (u64)ms * 1000000);
    return r < 0 && errno == ETIMEDOUT ? -1 : 0;
}
static void wake_one(u32 *word) { os_sync_wake_by_address_any(word, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); }
static void wake_all(u32 *word) { os_sync_wake_by_address_all(word, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); }

// ---- critical sections: the RTL_CRITICAL_SECTION of Win64 (40 bytes), with the counting of
// Windows XP: LockCount is -1 when free and counts every enter, recursive ones included;
// RecursionCount and OwningThread (the thread id) as Windows keeps them. LockSemaphore holds a
// counting semaphore of the waiters in its low 32 bits.
typedef struct {
    u64 debug_info;
    s32 lock_count, recursion;
    u64 owner;
    u32 sem, sem_high;
    u64 spin;
} CritSec;
_Static_assert(sizeof(CritSec) == 40, "RTL_CRITICAL_SECTION");

#define CS_SPIN_MASK 0x00FFFFFFu

static void cs_init(CritSec *cs, u32 spin) {
    memset(cs, 0, sizeof *cs);
    cs->debug_info = (u64)-1;  // Windows 8 and later: no debug information
    cs->lock_count = -1;
    cs->spin = spin & CS_SPIN_MASK;
}

void w3_InitializeCriticalSection(CritSec *cs) { cs_init(cs, 2000); }  // the default spin of Windows 11
s32 w3_InitializeCriticalSectionAndSpinCount(CritSec *cs, u32 spin) { cs_init(cs, spin); return TRUE; }
s32 w3_InitializeCriticalSectionEx(CritSec *cs, u32 spin, u32 flags) { (void)flags; cs_init(cs, spin); return TRUE; }
void w3_DeleteCriticalSection(CritSec *cs) { (void)cs; }

u32 w3_SetCriticalSectionSpinCount(CritSec *cs, u32 spin) {
    u32 old = (u32)cs->spin;
    cs->spin = spin & CS_SPIN_MASK;
    return old;
}

static void sem_down(u32 *s) {
    for (;;) {
        u32 v = __atomic_load_n(s, __ATOMIC_ACQUIRE);
        if (v && __atomic_compare_exchange_n(s, &v, v - 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
        if (!v) wait32(s, 0, INFINITE);
    }
}
static void sem_up(u32 *s) { __atomic_fetch_add(s, 1, __ATOMIC_RELEASE); wake_one(s); }

void w3_EnterCriticalSection(CritSec *cs) {
    u64 me = w3_thread_id();
    for (u64 n = cs->spin; n; n--) {  // spin while it is held, only to take it free
        s32 free_ = -1;
        if (__atomic_compare_exchange_n(&cs->lock_count, &free_, 0, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            cs->owner = me; cs->recursion = 1;
            return;
        }
        if (__atomic_load_n(&cs->owner, __ATOMIC_RELAXED) == me) break;
        __asm__ volatile("yield");
    }
    if (__atomic_add_fetch(&cs->lock_count, 1, __ATOMIC_ACQUIRE) == 0) {
        __atomic_store_n(&cs->owner, me, __ATOMIC_RELAXED);
        cs->recursion = 1;
        return;
    }
    if (__atomic_load_n(&cs->owner, __ATOMIC_RELAXED) == me) { cs->recursion++; return; }
    sem_down(&cs->sem);
    __atomic_store_n(&cs->owner, me, __ATOMIC_RELAXED);
    cs->recursion = 1;
}

s32 w3_TryEnterCriticalSection(CritSec *cs) {
    u64 me = w3_thread_id();
    s32 free_ = -1;
    if (__atomic_compare_exchange_n(&cs->lock_count, &free_, 0, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        __atomic_store_n(&cs->owner, me, __ATOMIC_RELAXED);
        cs->recursion = 1;
        return TRUE;
    }
    if (__atomic_load_n(&cs->owner, __ATOMIC_RELAXED) == me) {
        __atomic_add_fetch(&cs->lock_count, 1, __ATOMIC_RELAXED);
        cs->recursion++;
        return TRUE;
    }
    return FALSE;
}

void w3_LeaveCriticalSection(CritSec *cs) {
    if (--cs->recursion > 0) { __atomic_sub_fetch(&cs->lock_count, 1, __ATOMIC_RELEASE); return; }
    __atomic_store_n(&cs->owner, 0, __ATOMIC_RELAXED);
    if (__atomic_sub_fetch(&cs->lock_count, 1, __ATOMIC_RELEASE) >= 0) sem_up(&cs->sem);  // someone waits
}

// ---- SRW locks: one 32-bit word in the SRWLOCK (8 bytes): the writer bit, a waiters bit, readers
#define SRW_WRITER 0x80000000u
#define SRW_WAITERS 0x40000000u
#define SRW_READERS 0x3FFFFFFFu

void w3_InitializeSRWLock(void *l) { Q64((u64)l, 0); }

static void srw_wait(u32 *w, u32 v) {  // marks waiters, then sleeps while the word is v|WAITERS
    if (!(v & SRW_WAITERS) && !__atomic_compare_exchange_n(w, &v, v | SRW_WAITERS, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    wait32(w, v | SRW_WAITERS, INFINITE);
}

void w3_AcquireSRWLockExclusive(void *l) {
    u32 *w = AT32(l);
    for (;;) {
        u32 v = __atomic_load_n(w, __ATOMIC_RELAXED);
        if (!(v & (SRW_WRITER | SRW_READERS))) {
            if (__atomic_compare_exchange_n(w, &v, v | SRW_WRITER, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
            continue;
        }
        srw_wait(w, v);
    }
}

u8 w3_TryAcquireSRWLockExclusive(void *l) {
    u32 *w = AT32(l), v = __atomic_load_n(w, __ATOMIC_RELAXED);
    return !(v & (SRW_WRITER | SRW_READERS)) && __atomic_compare_exchange_n(w, &v, v | SRW_WRITER, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void w3_ReleaseSRWLockExclusive(void *l) {
    u32 *w = AT32(l);
    if (__atomic_exchange_n(w, 0, __ATOMIC_RELEASE) & SRW_WAITERS) wake_all(w);
}

void w3_AcquireSRWLockShared(void *l) {
    u32 *w = AT32(l);
    for (;;) {
        u32 v = __atomic_load_n(w, __ATOMIC_RELAXED);
        if (!(v & SRW_WRITER)) {
            if (__atomic_compare_exchange_n(w, &v, v + 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
            continue;
        }
        srw_wait(w, v);
    }
}

void w3_ReleaseSRWLockShared(void *l) {
    u32 *w = AT32(l), v = __atomic_sub_fetch(w, 1, __ATOMIC_RELEASE);
    if (v == SRW_WAITERS && __atomic_compare_exchange_n(w, &v, 0, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) wake_all(w);
}

// ---- condition variables: a sequence number in the low 32 bits of the CONDITION_VARIABLE
void w3_InitializeConditionVariable(void *cv) { Q64((u64)cv, 0); }
void w3_WakeConditionVariable(void *cv) { __atomic_fetch_add(AT32(cv), 1, __ATOMIC_RELEASE); wake_one(AT32(cv)); }
void w3_WakeAllConditionVariable(void *cv) { __atomic_fetch_add(AT32(cv), 1, __ATOMIC_RELEASE); wake_all(AT32(cv)); }

s32 w3_SleepConditionVariableCS(void *cv, CritSec *cs, u32 ms) {
    u32 seq = __atomic_load_n(AT32(cv), __ATOMIC_ACQUIRE);
    s32 depth = cs->recursion;  // released completely, taken again as deep as before
    for (s32 i = 1; i < depth; i++) w3_LeaveCriticalSection(cs);
    w3_LeaveCriticalSection(cs);
    int timed_out = wait32(AT32(cv), seq, ms) < 0;
    w3_EnterCriticalSection(cs);
    for (s32 i = 1; i < depth; i++) w3_EnterCriticalSection(cs);
    if (timed_out) { w3_SetLastError(ERROR_TIMEOUT); return FALSE; }
    return TRUE;
}

// The lock is taken again in the mode it was in (flag CONDITION_VARIABLE_LOCKMODE_SHARED)
s32 w3_SleepConditionVariableSRW(void *cv, void *l, u32 ms, u32 flags) {
    u32 seq = __atomic_load_n(AT32(cv), __ATOMIC_ACQUIRE);
    int shared = flags & 1;
    if (shared) w3_ReleaseSRWLockShared(l); else w3_ReleaseSRWLockExclusive(l);
    int timed_out = wait32(AT32(cv), seq, ms) < 0;
    if (shared) w3_AcquireSRWLockShared(l); else w3_AcquireSRWLockExclusive(l);
    if (timed_out) { w3_SetLastError(ERROR_TIMEOUT); return FALSE; }
    return TRUE;
}

// ---- InitOnce: the INIT_ONCE word is 0 (not yet), 1 (running) or the context with bit 1 set (done)
#define ONCE_RUNNING 1u
#define ONCE_DONE 2u

s32 w3_InitOnceExecuteOnce(void *once, void *fn, void *param, void **context) {
    u64 *w = once;
    for (;;) {
        u64 v = __atomic_load_n(w, __ATOMIC_ACQUIRE);
        if (v & ONCE_DONE) { if (context) *context = (void *)(v & ~3ull); return TRUE; }
        if (v == ONCE_RUNNING) { wait32(AT32(w), ONCE_RUNNING, INFINITE); continue; }
        if (!__atomic_compare_exchange_n(w, &v, ONCE_RUNNING, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
        void *ctx = 0;
        s32 ok = (s32)W3_CALL((u64)fn, W3I(once), W3I(param), W3I(&ctx));
        __atomic_store_n(w, ok ? ((u64)ctx & ~3ull) | ONCE_DONE : 0, __ATOMIC_RELEASE);
        wake_all(AT32(w));
        if (context && ok) *context = (void *)((u64)ctx & ~3ull);
        return ok;
    }
}

// ---- kernel objects. One lock for all of them, like the dispatcher lock of the old NT kernel: a wait for several objects
// then checks and takes all of them at once. A thread that has to sleep puts itself on the list of each object it waits for.
// Who signals an object looks through the list of that object alone, takes the object for a thread that can now go on, and
// wakes only that thread. What holds:
//   1. All below is read and written under dispatch.
//   2. While nobody has dispatch, no thread on the lists could go on: a thread looks at its objects before it goes on the
//      lists, and everything that can make an object ready ends with offer(). The one gap: a thread's end is seen
//      (w3win_thread_ended) a moment before its offer; it only lets a wait end sooner.
//   3. Who sets a result has taken the objects for that thread, once, and has taken it off all lists. So a result wins
//      over a limit that ran out in the same moment, and nothing is lost when an event is reset right after SetEvent.
//   4. A Wait and its entries are on the stack of the waiting thread and leave the lists before the wait returns. Its
//      condition is signaled under dispatch, which the thread needs to return: nobody touches either after that.
//   5. The wait has a reference to each object, so a list lives as long as anybody is on it, also after CloseHandle.
//   6. Lock order: dispatch, then the lock of a W3ThreadHandle (w3win_thread_ended). A thread that ends has let go of the
//      latter when it calls w3win_thread_changed.
static pthread_mutex_t dispatch = PTHREAD_MUTEX_INITIALIZER;

typedef struct { Object o; int manual, signaled; } Event;
typedef struct { Object o; u32 owner, count; } Mutex;
typedef struct { Object o; s32 count, max; } Semaphore;

// Named objects: one name space for the process (there is no other process to share them with).
// A name stays while the object lives, as on Windows, where it goes with the last handle.
// Under name_lock an object is looked for, made and given its name in one go, so that threads that make the same one get
// the same one. free_object takes the lock too: nobody lets go of an object (w3h_put) while he has it.
typedef struct Name { struct Name *next; Object *o; char name[]; } Name;
static Name *names;
static pthread_mutex_t name_lock = PTHREAD_MUTEX_INITIALIZER;

static void free_object(Object *o) {
    pthread_mutex_lock(&name_lock);
    for (Name **n = &names; *n; n = &(*n)->next)
        if ((*n)->o == o) { Name *d = *n; *n = d->next; free(d); break; }
    pthread_mutex_unlock(&name_lock);
    free(o);
}

static void *new_object(size_t size, HandleType type) {
    Object *o = calloc(1, size);
    o->type = type; o->refs = 1; o->destroy = free_object;
    return o;
}

// Under name_lock: the object of that name with a new reference, or 0; *clash when the name has another type
static Object *find_named(const char *name, HandleType type, int *clash) {
    for (Name *n = names; n; n = n->next) {
        if (strcmp(n->name, name)) continue;
        int r = __atomic_load_n(&n->o->refs, __ATOMIC_RELAXED);
        if (r > 0 && n->o->type != type) { *clash = 1; return 0; }
        while (r > 0 && !__atomic_compare_exchange_n(&n->o->refs, &r, r + 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {}
        if (r > 0) return n->o;  // else it is going away
    }
    return 0;
}

static void add_name(const char *name, Object *o) {  // under name_lock
    Name *n = malloc(sizeof *n + strlen(name) + 1);
    strcpy(n->name, name);
    n->o = o;
    n->next = names;
    names = n;
}

// Creates an object or opens the one of that name. LastError is ERROR_ALREADY_EXISTS when it existed,
// else 0, as kernel32 sets it for every Create* with or without a name. make() runs under name_lock when there is a name.
static HANDLE create(const void *name, int wide, HandleType type, Object *(*make)(void *), void *arg) {
    char n[520] = "";
    if (name) {
        if (wide) w3_utf16_to_utf8(n, sizeof n, name, w3_wcslen(name));
        else snprintf(n, sizeof n, "%s", (const char *)name);
    }
    int clash = 0, existed = 0;
    Object *o;
    if (n[0]) {
        pthread_mutex_lock(&name_lock);
        o = find_named(n, type, &clash);
        existed = o != 0;
        if (!o && !clash && (o = make(arg))) add_name(n, o);
        pthread_mutex_unlock(&name_lock);
    } else o = make(arg);
    if (clash) w3_SetLastError(ERROR_INVALID_HANDLE);
    if (!o) return 0;
    HANDLE h = w3h_new(o);
    if (!h) { w3h_put(o); return 0; }
    w3_SetLastError(existed ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return h;
}

typedef struct { s32 a, b; } Two;

static Object *make_event(void *arg) {
    Two *t = arg;
    Event *e = new_object(sizeof *e, H_EVENT);
    e->manual = t->a != 0; e->signaled = t->b != 0;
    return &e->o;
}

HANDLE w3_CreateEventW(void *attr, s32 manual, s32 initial, const WCHAR *name) {
    (void)attr;
    return create(name, 1, H_EVENT, make_event, &(Two){manual, initial});
}

HANDLE w3_CreateEventA(void *attr, s32 manual, s32 initial, const char *name) {
    (void)attr;
    return create(name, 0, H_EVENT, make_event, &(Two){manual, initial});
}

static void offer(Waiters *l, Object *o);

static s32 event_set(HANDLE h, int v) {
    Event *e = (Event *)w3h_get(h, H_EVENT);
    if (!e) return FALSE;
    pthread_mutex_lock(&dispatch);
    e->signaled = v;
    if (v) offer(&e->o.waiters, &e->o);
    pthread_mutex_unlock(&dispatch);
    w3h_put(&e->o);
    return TRUE;
}

s32 w3_SetEvent(HANDLE h) { return event_set(h, 1); }
s32 w3_ResetEvent(HANDLE h) { return event_set(h, 0); }

static Object *make_mutex(void *arg) {
    Mutex *m = new_object(sizeof *m, H_MUTEX);
    if (*(s32 *)arg) { m->owner = w3_thread_id(); m->count = 1; }
    return &m->o;
}

// An existing mutex is opened without taking it, even when owned is set (as on Windows)
HANDLE w3_CreateMutexA(void *attr, s32 owned, const char *name) {
    (void)attr;
    return create(name, 0, H_MUTEX, make_mutex, &owned);
}

HANDLE w3_CreateMutexW(void *attr, s32 owned, const WCHAR *name) {
    (void)attr;
    return create(name, 1, H_MUTEX, make_mutex, &owned);
}

s32 w3_ReleaseMutex(HANDLE h) {
    Mutex *m = (Mutex *)w3h_get(h, H_MUTEX);
    if (!m) return FALSE;
    pthread_mutex_lock(&dispatch);
    int ok = m->count && m->owner == w3_thread_id();
    if (ok && !--m->count) { m->owner = 0; offer(&m->o.waiters, &m->o); }
    pthread_mutex_unlock(&dispatch);
    w3h_put(&m->o);
    if (!ok) w3_SetLastError(288);  // ERROR_NOT_OWNER
    return ok;
}

static Object *make_semaphore(void *arg) {
    Two *t = arg;
    if (t->b <= 0 || t->a < 0 || t->a > t->b) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    Semaphore *s = new_object(sizeof *s, H_SEMAPHORE);
    s->count = t->a; s->max = t->b;
    return &s->o;
}

HANDLE w3_CreateSemaphoreW(void *attr, s32 initial, s32 max, const WCHAR *name) {
    (void)attr;
    return create(name, 1, H_SEMAPHORE, make_semaphore, &(Two){initial, max});
}

HANDLE w3_CreateSemaphoreA(void *attr, s32 initial, s32 max, const char *name) {
    (void)attr;
    return create(name, 0, H_SEMAPHORE, make_semaphore, &(Two){initial, max});
}

s32 w3_ReleaseSemaphore(HANDLE h, s32 n, s32 *previous) {
    Semaphore *s = (Semaphore *)w3h_get(h, H_SEMAPHORE);
    if (!s) return FALSE;
    pthread_mutex_lock(&dispatch);
    int ok = n > 0 && s->count <= s->max - n;
    if (ok) {
        if (previous) *previous = s->count;
        s->count += n;
        offer(&s->o.waiters, &s->o);
    }
    pthread_mutex_unlock(&dispatch);
    w3h_put(&s->o);
    if (!ok) w3_SetLastError(n > 0 ? 298 : ERROR_INVALID_PARAMETER);  // ERROR_TOO_MANY_POSTS
    return ok;
}

// threads (thread.c): signaled once they ended. The end of a thread is rare and does not know its Object, which may be gone:
// all waits for any thread are on one list, and every end looks through it.
static Waiters thread_waiters;
int w3win_thread_ended(Object *);
void w3win_thread_changed(void) {
    pthread_mutex_lock(&dispatch);
    offer(&thread_waiters, 0);
    pthread_mutex_unlock(&dispatch);
}

// Under the dispatch lock: 1 when o is signaled for this thread; take: consume it (auto-reset events,
// semaphores, mutexes). 2 for an abandoned mutex: never here, the owner's end is not tracked.
static int ready(Object *o, u32 me, int take) {
    switch (o->type) {
    case H_EVENT: { Event *e = (Event *)o; if (!e->signaled) return 0; if (take && !e->manual) e->signaled = 0; return 1; }
    case H_MUTEX: { Mutex *m = (Mutex *)o; if (m->count && m->owner != me) return 0; if (take) { m->owner = me; m->count++; } return 1; }
    case H_SEMAPHORE: { Semaphore *s = (Semaphore *)o; if (!s->count) return 0; if (take) s->count--; return 1; }
    case H_THREAD: return w3win_thread_ended(o);
    default: return 0;
    }
}

#define PENDING 0xFFFFFFFEu
#define NOBODY 0  // the id of no thread: ready() for somebody who does not own the mutex
typedef struct Wait Wait;
typedef struct Waiting { struct Waiting *next, *prev; Waiters *list; Wait *w; } Waiting;  // a Wait on the list of one object
struct Wait {
    Object **os;
    u32 n, me, result;
    int all;
    pthread_cond_t *woken;
    Waiting on[64];
};

// The result when the wait can end now, with its objects taken: all or none; or PENDING
static u32 look(Wait *w) {
    u32 k = 0;
    if (w->all) {
        while (k < w->n && ready(w->os[k], w->me, 0)) k++;
        if (k < w->n) return PENDING;
        for (k = 0; k < w->n; k++) ready(w->os[k], w->me, 1);
        return WAIT_OBJECT_0;
    }
    while (k < w->n && !ready(w->os[k], w->me, 1)) k++;
    return k < w->n ? WAIT_OBJECT_0 + k : PENDING;
}

static void join_lists(Wait *w) {
    for (u32 i = 0; i < w->n; i++) {
        Waiters *l = w->os[i]->type == H_THREAD ? &thread_waiters : &w->os[i]->waiters;
        w->on[i] = (Waiting){0, l->last, l, w};
        if (l->last) l->last->next = &w->on[i]; else l->first = &w->on[i];
        l->last = &w->on[i];
    }
}

static void leave_lists(Wait *w) {
    for (Waiting *e = w->on; e < w->on + w->n; e++) {
        if (e->prev) e->prev->next = e->next; else e->list->first = e->next;
        if (e->next) e->next->prev = e->prev; else e->list->last = e->prev;
    }
}

// Under dispatch, after o became ready (0: some thread ended): the waits on the list that can end now do, until o is used up
static void offer(Waiters *l, Object *o) {
    for (Waiting *e = l->first, *next; e && (!o || ready(o, NOBODY, 0)); e = next) {
        Wait *w = e->w;
        for (next = e->next; next && next->w == w;) next = next->next;  // the same handle twice: both entries go
        if ((w->result = look(w)) == PENDING) continue;
        leave_lists(w);
        pthread_cond_signal(w->woken);
    }
}

static u32 wait_objects(u32 n, const HANDLE *hs, int all, u32 ms) {
    if (!n || n > 64) { w3_SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    Object *os[64];
    for (u32 i = 0; i < n; i++) {
        os[i] = w3h_get(hs[i], H_NONE);
        if (!os[i] || os[i]->type == H_FILE) {
            if (os[i]) w3win_red("a wait for a file handle");
            for (u32 k = 0; k <= i; k++) w3h_put(os[k]);
            w3_SetLastError(ERROR_INVALID_HANDLE);
            return WAIT_FAILED;
        }
    }
    u64 end = w3_wait_end(ms);
    static _Thread_local pthread_cond_t woken = PTHREAD_COND_INITIALIZER;
    Wait w;  // not cleared: 2 KB
    w.os = os; w.n = n; w.all = all; w.me = w3_thread_id(); w.woken = &woken;
    pthread_mutex_lock(&dispatch);
    w.result = look(&w);
    if (w.result == PENDING && ms) {
        join_lists(&w);
        while (w.result == PENDING && w3_cond_wait(&woken, &dispatch, end)) {}
        if (w.result == PENDING) leave_lists(&w);
    }
    pthread_mutex_unlock(&dispatch);
    for (u32 i = 0; i < n; i++) w3h_put(os[i]);
    return w.result == PENDING ? WAIT_TIMEOUT_ : w.result;
}

u32 w3_WaitForSingleObject(HANDLE h, u32 ms) { return wait_objects(1, &h, 0, ms); }
u32 w3_WaitForSingleObjectEx(HANDLE h, u32 ms, s32 alertable) { (void)alertable; return wait_objects(1, &h, 0, ms); }
u32 w3_WaitForMultipleObjects(u32 n, const HANDLE *hs, s32 all, u32 ms) { return wait_objects(n, hs, all, ms); }
u32 w3_WaitForMultipleObjectsEx(u32 n, const HANDLE *hs, s32 all, u32 ms, s32 alertable) { (void)alertable; return wait_objects(n, hs, all, ms); }

// ---- interlocked singly linked lists: the SLIST_HEADER of x64 (16 bytes, 16-aligned): depth (16
// bits) and sequence (48) in the first quadword, the header type bit and the first entry in the second.
// One 128-bit compare-and-swap, as cmpxchg16b in the code that pops.
void w3_InitializeSListHead(void *head) { Q64((u64)head, 0); Q64((u64)head + 8, 1); }

void *w3_InterlockedPushEntrySList(void *head, void *entry) {
    u128 *h = head, old = __atomic_load_n(h, __ATOMIC_RELAXED), now;
    do {
        u64 lo = (u64)old, hi = (u64)(old >> 64);
        Q64((u64)entry, hi & ~0xFull);
        u64 nlo = ((lo + 1) & 0xFFFF) | (((lo >> 16) + 1) << 16);
        now = (u128)((u64)entry | (hi & 0xF)) << 64 | nlo;
    } while (!__atomic_compare_exchange_n(h, &old, now, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    return (void *)((u64)(old >> 64) & ~0xFull);
}

// 0 when the list is empty. The first entry may be popped and reused by another thread between the two reads here:
// the sequence number then differs and the swap fails. It must stay mapped, though: Windows restarts after
// a fault there, here it would be a SIGSEGV at this line. Not checked for every list of PhysX.
void *w3_InterlockedPopEntrySList(void *head) {
    u128 *h = head, old = __atomic_load_n(h, __ATOMIC_ACQUIRE), now;
    u64 entry;
    do {
        u64 lo = (u64)old, hi = (u64)(old >> 64);
        if (!(entry = hi & ~0xFull)) return 0;
        u64 nlo = ((lo - 1) & 0xFFFF) | ((lo >> 16) + 1) << 16;
        now = (u128)((L64(entry) & ~0xFull) | (hi & 0xF)) << 64 | nlo;
    } while (!__atomic_compare_exchange_n(h, &old, now, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return (void *)entry;
}

// Takes the whole list: its first entry, the others follow from it.
void *w3_InterlockedFlushSList(void *head) {
    u128 *h = head, old = __atomic_load_n(h, __ATOMIC_ACQUIRE), now;
    do {
        u64 lo = (u64)old, hi = (u64)(old >> 64);
        if (!(hi & ~0xFull)) return 0;
        now = (u128)(hi & 0xF) << 64 | ((lo >> 16) + 1) << 16;
    } while (!__atomic_compare_exchange_n(h, &old, now, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return (void *)((u64)(old >> 64) & ~0xFull);
}

// ---- shared memory: sections of the page file, found by name within this process (PhysX and APEX keep
// 24 and 1024 bytes in them so that several DLLs find the same ones). A view is the section itself.
typedef struct Mapping { Object o; u8 *at; u64 size; struct Mapping *next; } Mapping;
static Mapping *mappings;
static pthread_mutex_t mapping_lock = PTHREAD_MUTEX_INITIALIZER;  // for mappings; taken under name_lock (make_mapping), never the other way

static void mapping_destroy(Object *o) {
    Mapping *m = (Mapping *)o;
    pthread_mutex_lock(&mapping_lock);
    for (Mapping **p = &mappings; *p; p = &(*p)->next) if (*p == m) { *p = m->next; break; }
    pthread_mutex_unlock(&mapping_lock);
    free(m->at);
    free_object(o);
}

static Object *make_mapping(void *arg) {
    Mapping *m = new_object(sizeof *m, H_MAPPING);
    m->o.destroy = mapping_destroy;
    m->size = *(u64 *)arg;
    if (posix_memalign((void **)&m->at, 0x10000, m->size)) { free(m); w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    memset(m->at, 0, m->size);
    pthread_mutex_lock(&mapping_lock);
    m->next = mappings;
    mappings = m;
    pthread_mutex_unlock(&mapping_lock);
    return &m->o;
}

HANDLE w3_CreateFileMappingA(HANDLE file, void *attr, u32 protect, u32 high, u32 low, const char *name) {
    (void)attr; (void)protect;
    if (file != INVALID_HANDLE_VALUE) { w3win_red("CreateFileMappingA of a file"); w3_SetLastError(ERROR_NOT_SUPPORTED); return 0; }
    u64 size = (u64)high << 32 | low;
    if (!size) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    return create(name, 0, H_MAPPING, make_mapping, &size);
}

HANDLE w3_OpenFileMappingA(u32 access, s32 inherit, const char *name) {
    (void)access; (void)inherit;
    int clash = 0;
    pthread_mutex_lock(&name_lock);
    Object *o = name ? find_named(name, H_MAPPING, &clash) : 0;
    pthread_mutex_unlock(&name_lock);
    if (!o) { w3_SetLastError(clash ? ERROR_INVALID_HANDLE : name ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_PARAMETER); return 0; }
    HANDLE h = w3h_new(o);
    if (!h) w3h_put(o);
    return h;
}

// A view keeps the section alive after its handle is closed
void *w3_MapViewOfFile(HANDLE h, u32 access, u32 high, u32 low, u64 n) {
    (void)access;
    Mapping *m = (Mapping *)w3h_get(h, H_MAPPING);
    if (!m) return 0;
    u64 at = (u64)high << 32 | low;
    if (at & 0xFFFF || at >= m->size || n > m->size - at) {
        w3h_put(&m->o);
        w3_SetLastError(at & 0xFFFF ? 1132 /* ERROR_MAPPED_ALIGNMENT */ : ERROR_ACCESS_DENIED);
        return 0;
    }
    return m->at + at;
}

s32 w3_UnmapViewOfFile(const void *p) {
    Mapping *m;
    pthread_mutex_lock(&mapping_lock);
    for (m = mappings; m && !((const u8 *)p >= m->at && (const u8 *)p < m->at + m->size); m = m->next) {}
    pthread_mutex_unlock(&mapping_lock);
    if (!m) { w3_SetLastError(487 /* ERROR_INVALID_ADDRESS */); return FALSE; }
    w3h_put(&m->o);
    return TRUE;
}
