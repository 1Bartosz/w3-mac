// Unit test of the runtime without the game: hand-written "recompiled" functions in place of
// lifted code, a host import table of two functions, and the thread, TLS, FLS and call machinery.
// Built and run by tests/test_runtime.py; prints "ok" and returns 0 when everything holds.
#include "../../runtime/w3rt.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

void w3_red(Ctx *c, u64 rva, const char *what) { fprintf(stderr, "[RED] %#llx %s\n", rva, what); exit(3); }

// ---- "game" functions, written as the lifter would: arguments from the context, ret = sp += 8
static f64 got_d;
static f32 got_f;
static void f_six(Ctx *c) {  // u64 six(u64 a, double b, u64 c, float d, u64 e, u64 f)
    got_d = f64_(Q2(X(1))[0]);
    got_f = f32_(W4(X(3))[0]);
    c->ax = c->cx * 1000 + c->r8 * 100 + P64(c->sp + 0x28) * 10 + P64(c->sp + 0x30);
    c->sp += 8;
}
static u64 destroyed;
static void f_destructor(Ctx *c) { destroyed = c->cx; c->sp += 8; }
// calls the host import at the address in rcx with (rdx, 7), the way lifted code does: push, w3_call
static void f_calls_import(Ctx *c) {
    u64 target = c->cx;
    c->cx = c->dx; c->dx = 7;
    c->sp -= 8 + 32;
    Q64(c->sp, IMG + 0x1234);  // its return address
    w3_call(c, target);
    c->sp += 32;
    c->sp += 8;
}
static u64 thread_result;
static void f_thread(Ctx *c) { thread_result = c->ax = c->cx + P64(c->teb + 0x30) - c->teb; c->sp += 8; }

const W3Function w3_functions[] = {{0x1000, f_six}, {0x2000, f_destructor}, {0x3000, f_calls_import}, {0x4000, f_thread}};
const u32 w3_function_count = 4;
const W3TryScope w3_try_scopes[1] = {{0, 0, 0}};
const u32 w3_try_scope_count = 0;

// ---- host imports, as recomp/thunks.py would write them
static u64 w3_Add(u64 a, u64 b) { return a + b; }
static void t_Add(Ctx *c) { c->ax = w3_Add(c->cx, c->dx); c->sp += 8; }
static void t_Missing(Ctx *c) { w3_red(c, 0, "unimplemented import Missing (test.dll)"); }
const W3Import w3_imports[] = {{"test.dll", "Add", t_Add, (const void *)w3_Add}, {"test.dll", "Missing", t_Missing, 0}};
const u32 w3_import_count = 2;

u32 w3_TlsAlloc(void); void *w3_TlsGetValue(u32); s32 w3_TlsSetValue(u32, void *);
u32 w3_FlsAlloc(void *); s32 w3_FlsSetValue(u32, void *); void *w3_FlsGetValue(u32);
u32 w3_GetLastError(void); void w3_SetLastError(u32);
void *w3_GetProcAddress(void *, const char *); void *w3_LoadLibraryA(const char *);

static int no_thread(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *arg) {
    (void)t, (void)a, (void)f, (void)arg;
    return EAGAIN;
}

static void *second(void *arg) {
    (void)arg;
    W3Thread *t = w3_thread_new(1 << 16);
    w3_thread_attach(t, 2);
    u32 *slot = arg;
    CHECK(w3_TlsGetValue(*slot) == 0);  // another thread sees its own zero
    w3_SetLastError(5);
    w3_thread_detach();
    return 0;
}

int main(void) {
    // an address range in place of the image's thunk area
    w3_thunk_base = (u64)mmap(0, 16ull * W3_THUNKS, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
    w3_process_init((const u16 *)u"\"C:\\t.exe\"", (const u16 *)u"C:\\t.exe");
    W3Thread *t = w3_thread_new(1 << 20);
    w3_thread_attach(t, 1);
    Ctx *c = w3_ctx();
    u64 sp = c->sp;

    // host -> game: six arguments of mixed classes
    u64 r = W3_CALL(IMG + 0x1000, W3I(1), {.d = 2.5, .fp = 2}, W3I(3), {.d = 4.25, .fp = 1}, W3I(5), W3I(6));
    CHECK(r == 1000 + 300 + 50 + 6);
    CHECK(got_d == 2.5 && got_f == 4.25f);
    CHECK(c->sp == sp);

    // game -> host through a thunk address, as from an IAT slot
    u64 add = w3_thunk_of(w3_import("TEST.DLL", "Add"));
    CHECK(add && add == w3_thunk_of(w3_import("test.dll", "Add")));
    CHECK(W3_CALL(IMG + 0x3000, W3I(add), W3I(35)) == 42);
    CHECK(c->sp == sp);

    // modules: a DLL exists when something in it is implemented; GetProcAddress gives 0 for the rest
    void *h = w3_LoadLibraryA("Test");
    CHECK(h != 0);
    CHECK((u64)w3_GetProcAddress(h, "Add") == add);
    CHECK(w3_GetProcAddress(h, "Missing") == 0 && w3_GetLastError() == 127);
    CHECK(w3_LoadLibraryA("nvapi64.dll") == 0 && w3_GetLastError() == 126);

    // TLS slots and LastError live in the TEB
    u32 slot = w3_TlsAlloc();
    CHECK(slot < 64);
    CHECK(w3_TlsSetValue(slot, (void *)0x55) && w3_TlsGetValue(slot) == (void *)0x55);
    CHECK(P64(c->teb + 0x1480 + 8 * slot) == 0x55);
    w3_SetLastError(9);
    CHECK(P32(c->teb + 0x68) == 9);
    pthread_t other;
    pthread_create(&other, 0, second, &slot);
    pthread_join(other, 0);
    CHECK(w3_GetLastError() == 9);  // the other thread set 5 in its own TEB

    // a game thread through the runtime, and FLS destructors at its end
    u32 tid = 0;
    W3ThreadHandle *th = w3_thread_start(IMG + 0x4000, 0x77, 1 << 16, 1, &tid);
    CHECK(th && tid);
    u32 code = 0;
    CHECK(!w3_thread_wait(th, 50, &code));  // suspended: it cannot end
    CHECK(w3_thread_resume(th) == 1);
    CHECK(w3_thread_wait(th, 0xFFFFFFFFu, &code) && thread_result == 0x77 && code == 0x77);
    w3_thread_close(th);

    // a host thread that cannot start: no handle, and the game thread made for it is freed again
    int live = w3_threads_live;
    w3_pthread_create = no_thread;
    CHECK(w3_thread_start(IMG + 0x4000, 0, 1 << 16, 0, 0) == 0);
    w3_pthread_create = pthread_create;
    CHECK(w3_threads_live == live);
    u32 fls = w3_FlsAlloc((void *)(IMG + 0x2000));
    CHECK(fls != 0xFFFFFFFFu);
    CHECK(w3_FlsSetValue(fls, (void *)0x99) && w3_FlsGetValue(fls) == (void *)0x99);
    w3_thread_detach();
    CHECK(destroyed == 0x99);

    if (failures) return 1;
    puts("ok");
    return 0;
}
