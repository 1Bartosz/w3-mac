// eh.exe: exceptions as the game uses them, built by MSVC with its static CRT.
// The handlers (__C_specific_handler, __CxxFrameHandler4, __GSHandlerCheck_*) and _CxxThrowException
// come from the CRT inside the exe, as in witcher3.exe; the runtime gives what ntdll gives.
//
//   eh.exe dispatch    exceptions that come back without unwinding: filters and vectored handlers
//                      that continue execution, the order they are called in, what they see (6.3)
//   eh.exe unwind      __except blocks, __finally, C++ throw and catch with destructors, rethrow,
//                      a throw through library code, in another thread (6.4); FH3 frames
//                      (eh_fh3.cpp), __finally without an exception and __leave (gate 6.7)
//   eh.exe unhandled   an exception nobody takes: the top-level filter, then the end of the process
//   eh.exe regs        values the catching function keeps in nonvolatile registers (rbx, rbp, rsi,
//                      rdi, r12-r15, xmm6-15) across a call in a try range, while the frames in
//                      between change those registers: after the catch they must be intact (6.5)
//
// Every line is deterministic: no addresses, only relations between them. Output goes through
// WriteFile on the standard output, lines end in \n. Build: build.cmd (Windows, MSVC).
#include <windows.h>
#include <xmmintrin.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <stdexcept>

static void out(const char *fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, a);
    va_end(a);
    b[n++] = '\n';
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, (DWORD)n, &w, 0);
}

#define NOINLINE __declspec(noinline)
static volatile int sink;                  // keeps frames from folding away

// ================================================================ dispatch (6.3)

static int filter_calls;

// Prints what a filter sees and returns its verdict.
static int see(const char *who, EXCEPTION_POINTERS *p, int verdict) {
    EXCEPTION_RECORD *r = p->ExceptionRecord;
    filter_calls++;
    out("  %s: code %08lx flags %lu params %lu [%llx %llx %llx] address==rip %d", who, r->ExceptionCode,
        r->ExceptionFlags, r->NumberParameters, (unsigned long long)r->ExceptionInformation[0],
        (unsigned long long)r->ExceptionInformation[1], (unsigned long long)r->ExceptionInformation[2],
        (char *)r->ExceptionAddress == (char *)p->ContextRecord->Rip);
    return verdict;
}

NOINLINE static void raise3(DWORD code, DWORD flags) {
    ULONG_PTR args[3] = {0x11, 0x2222, 0x333333};
    RaiseException(code, flags, 3, args);
    sink++;
}

NOINLINE static int deep(int n, DWORD code) {   // frames with unwind data and no handler
    volatile char pad[64];
    pad[n] = (char)n;
    if (n) return deep(n - 1, code) + pad[n];
    raise3(code, 0);
    return 1;
}

static void d1_continue(void) {
    out("d1 filter continues execution");
    __try {
        raise3(0xE0000001, 0);
        out("  back after RaiseException, sink %d", sink);
    } __except (see("filter", GetExceptionInformation(), EXCEPTION_CONTINUE_EXECUTION)) {
        out("  [wrong] except block");
    }
}

static void d2_deep(void) {
    out("d2 through 5 frames without a handler");
    filter_calls = 0;
    __try {
        int v = deep(5, 0xE0000002);
        out("  back, value %d, filter calls %d", v, filter_calls);
    } __except (see("outer filter", GetExceptionInformation(), EXCEPTION_CONTINUE_EXECUTION)) {
        out("  [wrong] except block");
    }
}

NOINLINE static void d3_inner(void) {
    __try {
        raise3(0xE0000003, 0);
        out("  back in inner");
    } __except (see("inner filter", GetExceptionInformation(), EXCEPTION_CONTINUE_SEARCH)) {
        out("  [wrong] inner except");
    }
}

NOINLINE static void d3_middle(void) {
    __try {
        d3_inner();
    } __except (see("middle filter", GetExceptionInformation(), EXCEPTION_CONTINUE_SEARCH)) {
        out("  [wrong] middle except");
    }
}

static void d3_order(void) {
    out("d3 filters from the inside out");
    __try {
        d3_middle();
        out("  back in outer");
    } __except (see("outer filter", GetExceptionInformation(), EXCEPTION_CONTINUE_EXECUTION)) {
        out("  [wrong] outer except");
    }
}

static LONG CALLBACK vectored_a(EXCEPTION_POINTERS *p) {
    if (p->ExceptionRecord->ExceptionCode >> 8 != 0xE00000) return EXCEPTION_CONTINUE_SEARCH;
    see("vectored a", p, 0);
    return p->ExceptionRecord->ExceptionCode == 0xE0000004 ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

static LONG CALLBACK vectored_b(EXCEPTION_POINTERS *p) {
    if (p->ExceptionRecord->ExceptionCode >> 8 != 0xE00000) return EXCEPTION_CONTINUE_SEARCH;
    see("vectored b", p, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void d4_vectored(void) {
    out("d4 vectored handlers");
    PVOID a = AddVectoredExceptionHandler(0, vectored_a);
    PVOID b = AddVectoredExceptionHandler(1, vectored_b);   // first: called before a
    out("  handles %d %d", a != 0, b != 0 && b != a);
    raise3(0xE0000004, 0);                                   // b searches, a continues
    out("  back after the vectored continue");
    __try {
        raise3(0xE0000005, 0);                               // both search, then the frame
        out("  back after the frame filter");
    } __except (see("frame filter", GetExceptionInformation(), EXCEPTION_CONTINUE_EXECUTION)) {
        out("  [wrong] except block");
    }
    ULONG first = RemoveVectoredExceptionHandler(b);
    ULONG again = RemoveVectoredExceptionHandler(b);
    out("  remove b %lu, again %lu", first, again);
    raise3(0xE0000004, 0);                                   // only a
    out("  remove a %lu", RemoveVectoredExceptionHandler(a));
}

static int seen_count;
static DWORD seen_code;
static int count_filter(EXCEPTION_POINTERS *p) {
    seen_count = (int)p->ExceptionRecord->NumberParameters;
    seen_code = p->ExceptionRecord->ExceptionCode;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void d5_arguments(void) {
    out("d5 argument counts");
    ULONG_PTR many[20];
    for (int i = 0; i < 20; i++) many[i] = (ULONG_PTR)i;
    DWORD counts[] = {0, 1, 15, 16, 20};
    for (int k = 0; k < 5; k++) {
        __try {
            RaiseException(0xE0000006, 0, counts[k], many);
        } __except (count_filter(GetExceptionInformation())) {
        }
        out("  %lu given, %d seen, code %08lx", counts[k], seen_count, seen_code);
    }
    __try {
        RaiseException(0xE0000007, 0, 3, 0);                 // no array: no parameters
    } __except (count_filter(GetExceptionInformation())) {
    }
    out("  null array: %d seen", seen_count);
    __try {
        RaiseException(0xE0000008, 0x10, 0, 0);              // flags other than NONCONTINUABLE
    } __except (see("flags filter", GetExceptionInformation(), EXCEPTION_CONTINUE_EXECUTION)) {
    }
}

// A handler that continues execution may change MXCSR in the context: in MxCsr, in FltSave.MxCsr
// or in both. Which one the thread gets back shows in the rounding of a division.
static LONG CALLBACK set_rounding(EXCEPTION_POINTERS *p) {
    if (p->ExceptionRecord->ExceptionCode != 0xE0000009) return EXCEPTION_CONTINUE_SEARCH;
    ULONG_PTR where = p->ExceptionRecord->ExceptionInformation[0];
    if (where & 1) p->ContextRecord->MxCsr = 0x3F80;            // round down
    if (where & 2) p->ContextRecord->FltSave.MxCsr = 0x3F80;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static volatile float three = 3.0f;

static void d6_mxcsr(void) {
    out("d6 MXCSR from the context");
    PVOID h = AddVectoredExceptionHandler(1, set_rounding);
    const char *names[] = {"neither", "MxCsr", "FltSave.MxCsr", "both"};
    for (ULONG_PTR where = 0; where < 4; where++) {
        _mm_setcsr(0x1F80);
        RaiseException(0xE0000009, 0, 1, &where);
        unsigned csr = _mm_getcsr();
        float third = 1.0f / three;
        _mm_setcsr(0x1F80);
        unsigned bits;
        memcpy(&bits, &third, 4);
        out("  %s changed: mxcsr %04x, 1/3 = %08x", names[where], csr, bits);
    }
    RemoveVectoredExceptionHandler(h);
}

// ================================================================ unwind (6.4)

struct Noisy {
    const char *name;
    Noisy(const char *n) : name(n) { out("  make %s", name); }
    ~Noisy() { out("  drop %s", name); }
};

struct Error {
    int code;
    char what[32];
};

NOINLINE static void throw_error(int code) {
    Noisy n("thrower");
    Error e = {code, "boom"};
    throw e;
}

NOINLINE static int pass_through(int depth, int code) {
    Noisy n(depth == 1 ? "middle 1" : "middle 2");
    if (depth > 1) return pass_through(depth - 1, code) + 1;
    throw_error(code);
    return 0;
}

static void u1_catch(void) {
    out("u1 throw int, catch int");
    try {
        sink++;
        throw 42;
    } catch (int v) {
        out("  caught %d", v);
    }
}

static void u2_destructors(void) {
    out("u2 through frames with destructors");
    try {
        Noisy outer("outer");
        pass_through(2, 7);
        out("  [wrong] after the throw");
    } catch (const Error &e) {
        out("  caught Error %d %s", e.code, e.what);
    }
}

static void u3_rethrow(void) {
    out("u3 catch (...) and rethrow");
    try {
        try {
            throw_error(9);
        } catch (...) {
            out("  inner catch-all, rethrow");
            throw;
        }
    } catch (Error &e) {
        out("  outer caught %d", e.code);
    }
}

static void u4_std(void) {
    out("u4 std::runtime_error by base class");
    try {
        throw std::runtime_error("from std");
    } catch (const std::exception &e) {
        out("  caught %s", e.what());
    }
}

static void u5_nested(void) {
    out("u5 throw inside catch");
    try {
        try {
            throw 1;
        } catch (int) {
            out("  first catch, throw 2.5");
            throw 2.5;
        }
    } catch (double d) {
        out("  caught double %.1f", d);
    }
}

// /EHsc lets the compiler assume that extern "C" code such as qsort never throws, so the throw goes
// through std::sort instead: many frames of library code, none of them with a catch.
static bool less_throws(int a, int b) {
    if (a == 3 || b == 3) throw 3;
    return a < b;
}

NOINLINE static void sort_throws(int *v, int n) {
    std::sort(v, v + n, less_throws);
}

static void u6_through_library(void) {
    out("u6 throw through std::sort");
    int v[] = {5, 1, 4, 3, 2, 9, 8, 7, 6, 0, 11, 10, 12, 13, 15, 14, 16, 17, 19, 18};
    try {
        sort_throws(v, 20);
        out("  [wrong] sorted");
    } catch (int x) {
        out("  caught %d from the comparator", x);
    }
}

NOINLINE static void seh_raise_finally(void) {
    __try {
        raise3(0xE0000010, 0);
        out("  [wrong] after raise");
    } __finally {
        out("  finally, abnormal %d", AbnormalTermination());
    }
}

static void u7_seh(void) {
    out("u7 __except block and __finally");
    __try {
        seh_raise_finally();
        out("  [wrong] after the call");
    } __except (see("filter", GetExceptionInformation(), EXCEPTION_EXECUTE_HANDLER)) {
        out("  except block, code %08lx", GetExceptionCode());
    }
}

static void u8_thread_name(void) {
    out("u8 thread name exception");
#pragma pack(push, 8)
    struct { DWORD type; LPCSTR name; DWORD thread; DWORD flags; } info = {0x1000, "eh worker", (DWORD)-1, 0};
#pragma pack(pop)
    __try {
        RaiseException(0x406D1388, 0, sizeof info / sizeof(ULONG_PTR), (ULONG_PTR *)&info);
        out("  [wrong] no debugger, so the filter runs");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("  caught, as without a debugger");
    }
}

static DWORD WINAPI thread_main(LPVOID) {
    try {
        Noisy n("thread local");
        throw_error(11);
    } catch (const Error &e) {
        out("  thread caught %d", e.code);
    }
    return 5;
}

static void u9_thread(void) {
    out("u9 throw and catch in another thread");
    HANDLE t = CreateThread(0, 0, thread_main, 0, 0, 0);
    WaitForSingleObject(t, INFINITE);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    CloseHandle(t);
    out("  thread exit %lu", code);
}

NOINLINE static void throw_quiet(int code) {
    Error e = {code, "quiet"};
    throw e;
}

static void u10_loop(void) {
    out("u10 a thousand throws");
    int sum = 0;
    for (int i = 0; i < 1000; i++) {
        try {
            if (i % 3 == 0) throw_quiet(i);
            sum += 1;
        } catch (const Error &e) {
            sum += e.code;
        }
    }
    out("  sum %d", sum);   // 666 + (0 + 3 + ... + 999) = 167,499
}

// ================================================================ regs (6.5)
//
// The unwinder gives the continuation every nonvolatile register: from the slot where a frame in
// between saved it, or as it was at the throw when nobody saved it. MSVC 19.52 does not rely on that
// for its own values: r1_cpp and r2_seh store what lives across the try call to the stack and the
// continuation loads it back (see the disassembly). The registers that do pass through the unwinder
// are the caller's: r4 and r5 keep values in them across a call to a small function with a try that
// saves none of them, and the exception passes frames that save and change them (churn) or not.

extern "C" volatile unsigned long long eh_seed = 0x0123456789abcdefull;
#define seed eh_seed
static volatile double dseed = 1.25;

NOINLINE static void throw_or_raise(int code) {
    if (code < 0) raise3(0xE0000030, 0);
    throw_quiet(code);
}

// A call through a pointer, as virtual calls in the game: the recompiled caller hands every register
// over in the context before it, so the context at the throw holds churn's values, not the try's.
static void (*volatile thrower)(int) = throw_or_raise;

// Its own values live across the call, so its prologue saves the nonvolatile registers and its body
// changes them before the exception passes through.
NOINLINE static unsigned long long churn(int n, int code) {
    unsigned long long a = seed * 3, b = seed ^ 0x5555, c = seed + 7, d = seed >> 3, e = seed * 5, f = seed - 9,
                       g = seed << 2, h = seed | 1;
    double x = dseed * 3, y = dseed + 5, z = dseed - 1, w = dseed * 7, v = dseed * 9, u = dseed + 11,
           t = dseed - 13, q = dseed * 15, p = dseed + 17, o = dseed * 19;
    if (n) sink += (int)churn(n - 1, code);
    else thrower(code);
    return a + b * c + d * e + f * g + h + (unsigned long long)(x + y * z + w * v + u * t + q * p + o);
}

extern "C" unsigned long long eh_churn(int n, int code) { return churn(n, code); }
extern "C" unsigned long long c_one(int n);     // eh_c.c
extern "C" unsigned long long c_two(int n);
extern "C" unsigned long long c_four(int n);
extern "C" unsigned long long eh_asm_regs(int n, unsigned long long seed);   // eh_asm.s

static void print_regs(const char *what, unsigned long long a, unsigned long long b, unsigned long long c,
                       unsigned long long d, unsigned long long e, unsigned long long f, unsigned long long g,
                       unsigned long long h, double x, double y, double z, double w, double v, double u,
                       double t, double q, double p, double o) {
    out("  %s ints %llx %llx %llx %llx %llx %llx %llx %llx", what, a, b, c, d, e, f, g, h);
    out("  %s floats %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f", what, x, y, z, w, v, u, t, q, p, o);
}

static void r1_cpp(void) {
    out("r1 C++ catch, values live across the call");
    unsigned long long a = seed * 11, b = seed ^ 0xaaaa, c = seed + 13, d = seed >> 5, e = seed * 17,
                       f = seed - 19, g = seed << 3, h = seed | 2;
    double x = dseed * 21, y = dseed + 23, z = dseed - 25, w = dseed * 27, v = dseed * 29, u = dseed + 31,
           t = dseed - 33, q = dseed * 35, p = dseed + 37, o = dseed * 39;
    int caught = 0;
    try {
        sink += (int)churn(2, 12);
    } catch (const Error &err) {
        caught = err.code;
    }
    out("  caught %d", caught);
    print_regs("after", a, b, c, d, e, f, g, h, x, y, z, w, v, u, t, q, p, o);
}

static void r2_seh(void) {
    out("r2 __except, values live across the call");
    unsigned long long a = seed * 41, b = seed ^ 0x1234, c = seed + 43, d = seed >> 7, e = seed * 47,
                       f = seed - 53, g = seed << 4, h = seed | 4;
    double x = dseed * 59, y = dseed + 61, z = dseed - 67, w = dseed * 71, v = dseed * 73, u = dseed + 79,
           t = dseed - 83, q = dseed * 89, p = dseed + 97, o = dseed * 101;
    int caught = 0;
    __try {
        sink += (int)churn(2, -1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        caught = 1;
    }
    out("  caught %d", caught);
    print_regs("after", a, b, c, d, e, f, g, h, x, y, z, w, v, u, t, q, p, o);
}

static void r3_loop(void) {
    out("r3 the same catch a hundred times, values change between the throws");
    unsigned long long a = seed, b = seed ^ 1, c = seed + 2, d = seed >> 1;
    double x = dseed, y = dseed + 1, z = dseed * 2, w = dseed - 3;
    int caught = 0;
    for (int i = 0; i < 100; i++) {
        try {
            sink += (int)churn(i % 3, i);
        } catch (const Error &) {
            caught++;
        }
        a = a * 3 + 1; b ^= a; c += b; d = d * 5 + c;
        x = x * 0.5 + 1; y += x; z = z * 0.75 + y; w -= z * 0.125;
    }
    out("  caught %d ints %llx %llx %llx %llx floats %.4f %.4f %.4f %.4f", caught, a, b, c, d, x, y, z, w);
}

// Small enough to keep its values in volatile registers: it saves no nonvolatile one, so the values
// the caller keeps there reach the catch and the return through the unwinder alone.
NOINLINE static int catcher(int n, int code) {
    try {
        if (n) sink += (int)churn(n, code);
        else throw_quiet(code);
    } catch (const Error &e) {
        return e.code;
    }
    return 0;
}

NOINLINE static int catcher_seh(int n) {
    __try {
        if (n) sink += (int)churn(n, -1);
        else raise3(0xE0000031, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return (int)GetExceptionCode() & 0xff;
    }
    return 0;
}

static void r4_caller(void) {
    out("r4 the caller's registers through a catch in the callee");
    unsigned long long a = seed * 103, b = seed ^ 0x4321, c = seed + 107, d = seed >> 9, e = seed * 109,
                       f = seed - 113, g = seed << 5, h = seed | 8;
    double x = dseed * 127, y = dseed + 131, z = dseed - 137, w = dseed * 139, v = dseed * 149,
           u = dseed + 151, t = dseed - 157, q = dseed * 163, p = dseed + 167, o = dseed * 173;
    int c1 = catcher(2, 31);           // frames in between save and change the registers
    int c2 = catcher(0, 32);           // only the throw itself in between
    out("  caught %d %d", c1, c2);
    print_regs("after", a, b, c, d, e, f, g, h, x, y, z, w, v, u, t, q, p, o);
}

static void r5_caller_seh(void) {
    out("r5 the caller's registers through an __except in the callee");
    unsigned long long a = seed * 179, b = seed ^ 0x8765, c = seed + 181, d = seed >> 11, e = seed * 191,
                       f = seed - 193, g = seed << 6, h = seed | 16;
    double x = dseed * 197, y = dseed + 199, z = dseed - 211, w = dseed * 223, v = dseed * 227,
           u = dseed + 229, t = dseed - 233, q = dseed * 239, p = dseed + 241, o = dseed * 251;
    int c1 = catcher_seh(2);
    int c2 = catcher_seh(0);
    out("  caught %x %x", c1, c2);
    print_regs("after", a, b, c, d, e, f, g, h, x, y, z, w, v, u, t, q, p, o);
}

static void r6_c(void) {
    out("r6 C __except whose continuation reads nonvolatile registers");
    out("  one %llx %llx two %llx %llx four %llx %llx", c_one(2), c_one(0), c_two(2), c_two(0), c_four(2), c_four(0));
}

static void r7_asm(void) {
    out("r7 hand-written __except: every nonvolatile register read back in the continuation");
    out("  through churn %llx, only the raise %llx", eh_asm_regs(2, seed), eh_asm_regs(0, seed + 1));
}

// ---------------------------------------------------------------- gate 6.7

extern "C" void eh_say(const char *s) { out("%s", s); }
int fh3_catch(int code);   // eh_fh3.cpp, compiled with /d2FH4-; C++ linkage, see there

static void u11_fh3(void) {
    out("u11 __CxxFrameHandler3: destructors, then catch");
    out("  returned %d", fh3_catch(40));
}

static void u12_finally_normal(void) {
    out("u12 __finally without an exception, and __leave");
    __try {
        sink++;
    } __finally {
        out("  finally, abnormal %d", AbnormalTermination());
    }
    __try {
        if (sink >= 0) __leave;
        out("  [wrong] after __leave");
    } __finally {
        out("  finally after __leave, abnormal %d", AbnormalTermination());
    }
}

// ================================================================ unhandled

static LONG WINAPI top_filter(EXCEPTION_POINTERS *p) {
    out("top-level filter: code %08lx params %lu", p->ExceptionRecord->ExceptionCode,
        p->ExceptionRecord->NumberParameters);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    out("eh: %s", mode);
    if (!strcmp(mode, "dispatch")) {
        d1_continue();
        d2_deep();
        d3_order();
        d4_vectored();
        d5_arguments();
        d6_mxcsr();
    } else if (!strcmp(mode, "unwind")) {
        u1_catch();
        u2_destructors();
        u3_rethrow();
        u4_std();
        u5_nested();
        u6_through_library();
        u7_seh();
        u8_thread_name();
        u9_thread();
        u10_loop();
        u11_fh3();
        u12_finally_normal();
    } else if (!strcmp(mode, "regs")) {
        r1_cpp();
        r2_seh();
        r3_loop();
        r4_caller();
        r5_caller_seh();
        r6_c();
        r7_asm();
    } else if (!strcmp(mode, "unhandled")) {
        SetUnhandledExceptionFilter(top_filter);
        raise3(0xE0000020, 0);
        out("[wrong] after an unhandled exception");
    } else {
        out("usage: eh dispatch | unwind | regs | unhandled");
        return 2;
    }
    out("eh: end");
    return 0;
}
