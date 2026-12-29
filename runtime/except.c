// Exceptions (stage 6): what ntdll and kernelbase do on Windows, over x86 state in memory.
//
// RaiseException builds an EXCEPTION_RECORD and a CONTEXT of its caller and dispatches them as
// RtlDispatchException does: first the vectored handlers, then the frames, newest first, through
// the unwinder (runtime/unwind.c). Each frame whose unwind info has an exception handler gets it
// called, with the record, its establisher frame, the context of the raise and a
// DISPATCHER_CONTEXT. The handlers are game code (__C_specific_handler, __CxxFrameHandler4, ...),
// recompiled like the rest. An exception that no frame takes goes to UnhandledExceptionFilter,
// which calls the filter the game set; then the process ends, as on Windows.
//
// RtlUnwindEx (stage 6.4) runs the second phase: every frame up to the target gets its handler
// called again with EXCEPTION_UNWINDING (destructors, __finally), then execution continues at the
// target. For a C++ catch the record is STATUS_UNWIND_CONSOLIDATE: its callback (the CRT's
// __CxxCallCatchBlock) runs the catch block first, on the stack below, and returns the
// continuation. The jump itself is a longjmp to the landing point that the recompiled function
// set around its call in the try range (W3_TRY in ctx.h), found by the frame's rsp.
//
// Not here: nested and collided dispositions, hardware faults (they end with [RED] in
// runtime/main.c, stage 6.6).
#include "w3rt.h"
#include "unwind.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

// EXCEPTION_RECORD
enum { ER_CODE = 0x0, ER_FLAGS = 0x4, ER_RECORD = 0x8, ER_ADDRESS = 0x10, ER_COUNT = 0x18, ER_INFO = 0x20,
       ER_SIZE = 0x98, ER_MAX = 15 };
// DISPATCHER_CONTEXT
enum { DC_PC = 0x0, DC_BASE = 0x8, DC_FUNCTION = 0x10, DC_FRAME = 0x18, DC_TARGET = 0x20, DC_CONTEXT = 0x28,
       DC_HANDLER = 0x30, DC_DATA = 0x38, DC_HISTORY = 0x40, DC_SCOPE = 0x48, DC_SIZE = 0x50 };
enum { EXCEPTION_NONCONTINUABLE = 1, CONTINUE_EXECUTION = 0, CONTINUE_SEARCH = 1 };
#define EXCEPTION_CONTINUE_EXECUTION (-1)
#define EXCEPTION_CONTINUE_SEARCH 0

static void put64(u8 *p, u64 v) { memcpy(p, &v, 8); }
static u64 get64(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }

// ---- the process's unhandled exception filter, which the CRT sets at start
static u64 unhandled_filter;

void *w3_SetUnhandledExceptionFilter(void *filter) {
    return (void *)__atomic_exchange_n(&unhandled_filter, (u64)filter, __ATOMIC_ACQ_REL);
}

// LONG UnhandledExceptionFilter(EXCEPTION_POINTERS *): the game's filter if it set one, else
// EXCEPTION_EXECUTE_HANDLER, which is what Windows gives without a debugger after its error report.
s32 w3_UnhandledExceptionFilter(void *pointers) {
    u64 f = __atomic_load_n(&unhandled_filter, __ATOMIC_ACQUIRE);
    if (f) {
        s32 r = (s32)W3_CALL(f, W3I(pointers));
        if (r != EXCEPTION_CONTINUE_SEARCH) return r;
    }
    return 1;
}

// ---- vectored exception handlers: a list, called in order before the frames
typedef struct Vectored { struct Vectored *next; u64 handler; } Vectored;
static Vectored *vectored;
static pthread_mutex_t vectored_lock = PTHREAD_MUTEX_INITIALIZER;

void *w3_AddVectoredExceptionHandler(u32 first, void *handler) {
    Vectored *v = malloc(sizeof *v);
    v->handler = (u64)handler;
    pthread_mutex_lock(&vectored_lock);
    if (first || !vectored) { v->next = vectored; vectored = v; }
    else { Vectored *t = vectored; while (t->next) t = t->next; v->next = 0; t->next = v; }
    pthread_mutex_unlock(&vectored_lock);
    return v;
}

u32 w3_RemoveVectoredExceptionHandler(void *handle) {
    pthread_mutex_lock(&vectored_lock);
    for (Vectored **p = &vectored; *p; p = &(*p)->next)
        if (*p == handle) {
            *p = (*p)->next;
            pthread_mutex_unlock(&vectored_lock);
            free(handle);  // a handler being called now is not freed under it: calls copy the address first
            return 1;
        }
    pthread_mutex_unlock(&vectored_lock);
    return 0;
}

// 1 when a vectored handler continues execution
static int call_vectored(u8 *record, u8 *context) {
    pthread_mutex_lock(&vectored_lock);
    int n = 0;
    for (Vectored *v = vectored; v; v = v->next) n++;
    u64 *handlers = n ? malloc(n * sizeof *handlers) : 0;   // the whole list: a rare path, no limit
    n = 0;
    for (Vectored *v = vectored; v && handlers; v = v->next) handlers[n++] = v->handler;
    pthread_mutex_unlock(&vectored_lock);
    u64 pointers[2] = {(u64)record, (u64)context};
    int done = 0;
    for (int i = 0; i < n && !done; i++)
        done = (s32)W3_CALL(handlers[i], W3I(pointers)) == EXCEPTION_CONTINUE_EXECUTION;
    free(handlers);
    return done;
}

// ---- contexts
static void ctx_to_context(const Ctx *c, u8 *k, u64 rip, u64 rsp) {
    memset(k, 0, W3_CONTEXT_SIZE);
    u32 flags = 0x10001f;   // CONTEXT_AMD64 | CONTROL | INTEGER | SEGMENTS | FLOATING_POINT | DEBUG_REGISTERS
    memcpy(k + W3_CONTEXT_FLAGS, &flags, 4);
    memcpy(k + 0x34, &c->mxcsr, 4);                  // MxCsr
    u16 cs = 0x33, ss = 0x2b; u32 eflags = 0x202;
    memcpy(k + 0x38, &cs, 2); memcpy(k + 0x42, &ss, 2); memcpy(k + 0x44, &eflags, 4);
    memcpy(k + W3_CONTEXT_GPR(0), &c->ax, 16 * 8);   // rax..r15 in Ctx order, the x86 order
    put64(k + W3_CONTEXT_RSP, rsp);
    put64(k + W3_CONTEXT_RIP, rip);
    memcpy(k + 0x100 + 0x18, &c->mxcsr, 4);          // FltSave.MxCsr
    for (int i = 0; i < 16; i++) memcpy(k + W3_CONTEXT_XMM(i), &c->x[i], 16);
}

static void context_to_ctx(const u8 *k, Ctx *c) {
    u64 sp = c->sp;
    memcpy(&c->ax, k + W3_CONTEXT_GPR(0), 16 * 8);
    c->sp = sp;
    for (int i = 0; i < 16; i++) memcpy(&c->x[i], k + W3_CONTEXT_XMM(i), 16);
    // MXCSR is in the context twice; Windows 11 takes MxCsr and ignores FltSave.MxCsr (eh.exe d6)
    u32 mxcsr;
    memcpy(&mxcsr, k + 0x34, 4);
    if (mxcsr != c->mxcsr) w3_set_mxcsr(c, mxcsr);
}

// ---- dispatch
static int in_stack(u64 a, u64 low, u64 high) { return a >= low && a < high && !(a & 7); }

// Bridges over the host. On Windows the frames of ntdll have unwind data, so a walk that starts in
// a handler goes on through the dispatcher to the frame that raised; one that starts in a catch
// block (a consolidation callback) goes on at the target frame, through the machine frame of
// RcConsolidateFrames. Here the dispatcher and RtlUnwindEx are host code, so each leaves the
// context the walk goes on at, for game code it calls through W3_CALL.
typedef struct Bridge { struct Bridge *prev; u64 sp; const u8 *context; } Bridge;
static _Thread_local Bridge *bridges;

// A walk that came out of game code into the host: on at the next bridge's context, if there is
// one. *next is the walk's own cursor into the list, newest first.
static int beyond_host(u8 *walk, u64 pc, Bridge **next) {
    Bridge *k = *next;
    // Only the return slot of w3_game_call (thunk slot 0) leads back to a bridge: the dispatcher and
    // RtlUnwindEx call game code through W3_CALL and nothing else. A return into any other thunk is
    // host code the game called, and the walk ends there, as before.
    if (pc != w3_thunk_base || !k || get64(walk + W3_CONTEXT_RSP) > k->sp) return 0;
    memcpy(walk, k->context, W3_CONTEXT_SIZE);
    *next = k->prev;
    return 1;
}

// RtlDispatchException: 1 when a handler continues execution at the context (which it may change).
static int dispatch(Ctx *c, u8 *record, u8 *context) {
    if (call_vectored(record, context)) return 1;
    u64 high = P64(c->teb + 0x8), low = P64(c->teb + 0x10);   // NT_TIB StackBase, StackLimit
    _Alignas(16) u8 walk[W3_CONTEXT_SIZE], dc[DC_SIZE];
    memcpy(walk, context, W3_CONTEXT_SIZE);
    Bridge *next = bridges, here = {bridges, c->sp, context};   // handlers that unwind walk on at the raise
    for (int depth = 0; depth < 4096; depth++) {
        u64 pc = get64(walk + W3_CONTEXT_RIP);
        u64 image = w3_image_at(pc), fn = image ? w3_unwind_lookup(image, pc) : 0;
        if (!fn) {
            // Code without unwind data is a leaf, unless it is not game code at all: a return into
            // the host (w3_game_call's return slot, a thunk) ends the frames the game can see.
            if (!image) {
                if (beyond_host(walk, pc, &next)) continue;
                return 0;
            }
            u64 sp = get64(walk + W3_CONTEXT_RSP);
            if (!in_stack(sp, low, high)) return 0;      // read the return address only on the stack
            put64(walk + W3_CONTEXT_RIP, P64(sp));
            put64(walk + W3_CONTEXT_RSP, sp + 8);
        } else {
            u64 data = 0, frame = 0;
            u64 handler = w3_unwind_virtual(W3_UNW_FLAG_EHANDLER, image, pc, fn, walk, &data, &frame, 0);
            if (!in_stack(frame, low, high)) return 0;   // Windows: EXCEPTION_STACK_INVALID, then unhandled
            if (handler) {
                memset(dc, 0, sizeof dc);
                put64(dc + DC_PC, pc);
                put64(dc + DC_BASE, image);
                put64(dc + DC_FUNCTION, fn);
                put64(dc + DC_FRAME, frame);
                put64(dc + DC_CONTEXT, (u64)walk);
                put64(dc + DC_HANDLER, handler);
                put64(dc + DC_DATA, data);
                bridges = &here;
                u32 r = (u32)W3_CALL(handler, W3I(record), W3I(frame), W3I(context), W3I(dc));
                bridges = here.prev;
                if (r == CONTINUE_EXECUTION) {
                    if (P32((u64)record + ER_FLAGS) & EXCEPTION_NONCONTINUABLE)
                        w3_red(c, pc - IMG, "a handler continued a noncontinuable exception");
                    return 1;
                }
                if (r != CONTINUE_SEARCH) {
                    char t[96];
                    snprintf(t, sizeof t, "exception handler disposition %u (nested or collided: stage 6.4)", r);
                    w3_red(c, pc - IMG, t);
                }
            }
        }
        if (!in_stack(get64(walk + W3_CONTEXT_RSP), low, high)) return 0;
    }
    return 0;
}

// What the thread start of Windows does with an exception no frame took: UnhandledExceptionFilter,
// then the end of the process with the exception code.
static void unhandled(Ctx *c, u8 *record, u8 *context) {
    u64 pointers[2] = {(u64)record, (u64)context};
    if (w3_UnhandledExceptionFilter(pointers) == EXCEPTION_CONTINUE_EXECUTION) return;
    char t[128];
    snprintf(t, sizeof t, "unhandled exception %#x at %#llx", P32((u64)record + ER_CODE),
             (unsigned long long)P64((u64)record + ER_ADDRESS));
    w3_red(c, P64((u64)record + ER_ADDRESS) - IMG, t);
}

// void RaiseException(DWORD code, DWORD flags, DWORD count, const ULONG_PTR *arguments)
void w3_RaiseException(u32 code, u32 flags, u32 count, void *arguments) {
    Ctx *c = w3_ctx();
    u64 ret = P64(c->sp);              // the thunk's caller: where the exception is raised
    _Alignas(16) u8 record[ER_SIZE], context[W3_CONTEXT_SIZE];
    memset(record, 0, sizeof record);
    memcpy(record + ER_CODE, &code, 4);
    u32 f = (flags & EXCEPTION_NONCONTINUABLE) | 0x80;   // EXCEPTION_SOFTWARE_ORIGINATE, as Windows 11 sets it
    memcpy(record + ER_FLAGS, &f, 4);
    put64(record + ER_ADDRESS, ret);
    if (count > ER_MAX) count = ER_MAX;
    if (!arguments) count = 0;
    memcpy(record + ER_COUNT, &count, 4);
    if (count) memcpy(record + ER_INFO, arguments, 8u * count);
    ctx_to_context(c, context, ret, c->sp + 8);
    if (!dispatch(c, record, context)) unhandled(c, record, context);
    if (get64(context + W3_CONTEXT_RIP) != ret || get64(context + W3_CONTEXT_RSP) != c->sp + 8)
        w3_red(c, ret - IMG, "a handler continued execution at another place (stage 6.4)");
    context_to_ctx(context, c);        // the handler may have changed registers
}

// ---- RtlUnwindEx
enum { EXCEPTION_UNWINDING = 2, EXCEPTION_EXIT_UNWIND = 4, EXCEPTION_TARGET_UNWIND = 0x20 };
#define STATUS_UNWIND 0xC0000027u
#define STATUS_UNWIND_CONSOLIDATE 0x80000029u

static void unwind_red(Ctx *c, u64 pc, const char *what, u64 v) {
    char t[160];
    snprintf(t, sizeof t, "RtlUnwindEx: %s %#llx", what, (unsigned long long)v);
    w3_red(c, pc - IMG, t);
}

static void unwind_ex(u64 target_frame, u64 target_ip, u8 *record, u64 retval, u8 *out) {
    Ctx *c = w3_ctx();
    u64 ret = P64(c->sp);                         // the caller: a handler of the first phase
    u64 high = P64(c->teb + 0x8), low = P64(c->teb + 0x10);
    _Alignas(16) u8 own[ER_SIZE], cur[W3_CONTEXT_SIZE], next[W3_CONTEXT_SIZE], dc[DC_SIZE];
    if (!record) {
        memset(own, 0, sizeof own);
        u32 code = STATUS_UNWIND;
        memcpy(own + ER_CODE, &code, 4);
        put64(own + ER_ADDRESS, ret);
        record = own;
    }
    if (!target_frame) unwind_red(c, ret, "exit unwind (no target frame) from", ret - IMG);
    u32 flags = P32((u64)record + ER_FLAGS) | EXCEPTION_UNWINDING;
    ctx_to_context(c, cur, ret, c->sp + 8);
    Bridge *next_bridge = bridges;
    for (int depth = 0;; depth++) {
        if (depth == 4096) unwind_red(c, ret, "no target frame after 4096 frames, target", target_frame);
        u64 pc = get64(cur + W3_CONTEXT_RIP), sp = get64(cur + W3_CONTEXT_RSP);
        u64 image = w3_image_at(pc), fn = image ? w3_unwind_lookup(image, pc) : 0, frame = sp;
        memcpy(next, cur, sizeof cur);
        if (!fn) {
            if (!image) {
                if (beyond_host(cur, pc, &next_bridge)) continue;
                unwind_red(c, ret, "the frames end in the host before the target frame", target_frame);
            }
            if (!in_stack(sp, low, high)) unwind_red(c, pc, "rsp outside the stack", sp);
            put64(next + W3_CONTEXT_RIP, P64(sp));
            put64(next + W3_CONTEXT_RSP, sp + 8);
        } else {
            u64 data = 0;
            u64 handler = w3_unwind_virtual(W3_UNW_FLAG_UHANDLER, image, pc, fn, next, &data, &frame, 0);
            if (!in_stack(frame, low, high)) unwind_red(c, pc, "establisher frame outside the stack", frame);
            if (frame > target_frame) unwind_red(c, pc, "the target frame is not on the stack:", target_frame);
            if (frame == target_frame) flags |= EXCEPTION_TARGET_UNWIND;
            if (handler) {
                memcpy(record + ER_FLAGS, &flags, 4);
                memset(dc, 0, sizeof dc);
                put64(dc + DC_PC, pc);
                put64(dc + DC_BASE, image);
                put64(dc + DC_FUNCTION, fn);
                put64(dc + DC_FRAME, frame);
                put64(dc + DC_TARGET, target_ip);
                put64(dc + DC_CONTEXT, (u64)cur);
                put64(dc + DC_HANDLER, handler);
                put64(dc + DC_DATA, data);
                u32 r = (u32)W3_CALL(handler, W3I(record), W3I(frame), W3I(cur), W3I(dc));
                if (r != CONTINUE_SEARCH) unwind_red(c, pc, "unwind handler disposition (collided unwind: not done)", r);
            }
        }
        if (frame == target_frame) break;         // cur is the target frame, as its code sees it
        memcpy(cur, next, sizeof cur);
    }
    flags &= ~(u32)EXCEPTION_TARGET_UNWIND;
    memcpy(record + ER_FLAGS, &flags, 4);
    put64(cur + W3_CONTEXT_GPR(0), retval);
    put64(cur + W3_CONTEXT_RIP, target_ip);
    if (P32((u64)record + ER_CODE) == STATUS_UNWIND_CONSOLIDATE) {
        // the catch block runs here, below the frames that were unwound, which keep the thrown object
        Bridge k = {next_bridge, c->sp, cur};      // a walk from the catch block goes on at the target
        Bridge *outer = bridges;
        bridges = &k;
        u64 ip = W3_CALL(P64((u64)record + ER_INFO), W3I(record));
        bridges = outer;
        put64(cur + W3_CONTEXT_RIP, ip);
    }
    if (out) memcpy(out, cur, sizeof cur);
    u64 sp = get64(cur + W3_CONTEXT_RSP), ip = get64(cur + W3_CONTEXT_RIP);
    W3Land *l = w3_land;
    while (l && l->sp != sp) l = l->prev;
    if (!l) unwind_red(c, ip, "no landing point for the continuation in the frame with rsp", sp);
    context_to_ctx(cur, c);
    c->sp = sp;
    c->rip = ip;
    w3_land = l;                                   // W3_TRY takes it off the list when it lands
    bridges = next_bridge;                         // the ones the walk passed belong to unwound frames
    _longjmp(l->jb, 1);
}

// void RtlUnwindEx(PVOID TargetFrame, PVOID TargetIp, PEXCEPTION_RECORD, PVOID ReturnValue,
//                  PCONTEXT ContextRecord, PUNWIND_HISTORY_TABLE)
void w3_RtlUnwindEx(void *frame, void *ip, void *record, void *retval, void *context, void *history) {
    (void)history;
    unwind_ex((u64)frame, (u64)ip, record, (u64)retval, context);
}

void w3_RtlUnwind(void *frame, void *ip, void *record, void *retval) {
    unwind_ex((u64)frame, (u64)ip, record, (u64)retval, 0);
}

// void RtlCaptureContext(PCONTEXT): the caller's registers, as if the call had returned
void w3_RtlCaptureContext(void *context) {
    Ctx *c = w3_ctx();
    ctx_to_context(c, context, P64(c->sp), c->sp + 8);
}
