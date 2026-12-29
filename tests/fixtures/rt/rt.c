// rt.exe: a small Win64 program for the runtime (loader, dispatcher, TEB/TLS, Win64 thunks).
//
// Built with clang-cl + lld-link and no CRT (build.sh). It checks one thing per line and writes
// deterministic text to stdout through WriteFile(GetStdHandle(STD_OUTPUT_HANDLE)); expected.txt
// holds that text. Lines end in "\n" only. What it covers:
//   __declspec(thread) with a TLS callback (process attach, thread attach of our own thread),
//   TlsAlloc/TlsGetValue/TlsSetValue, FlsAlloc with a destructor, CreateThread +
//   WaitForSingleObject, an import from w3test.dll with six mixed int/float/double arguments,
//   an import from w3test.dll that calls back into the program with five mixed arguments,
//   GetModuleHandleW(NULL) reading the program's own PE header, GetProcAddress on the program's
//   own export and on w3test.dll, the processor features cpuid and xgetbv report, and last a
//   call through a pointer to an address no image owns.
// The last step crashes on Windows, so "rt.exe --no-unknown" skips it; under the recompiled
// runtime it must end in a "[RED] " line on our side instead.

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef void *HANDLE;

#define WINAPI __stdcall
#define IMPORT __declspec(dllimport)

IMPORT HANDLE WINAPI GetStdHandle(u32);
IMPORT int WINAPI WriteFile(HANDLE, const void *, u32, u32 *, void *);
IMPORT __declspec(noreturn) void WINAPI ExitProcess(u32);
IMPORT u32 WINAPI TlsAlloc(void);
IMPORT void *WINAPI TlsGetValue(u32);
IMPORT int WINAPI TlsSetValue(u32, void *);
IMPORT int WINAPI TlsFree(u32);
IMPORT u32 WINAPI FlsAlloc(void(WINAPI *)(void *));
IMPORT void *WINAPI FlsGetValue(u32);
IMPORT int WINAPI FlsSetValue(u32, void *);
IMPORT int WINAPI FlsFree(u32);
IMPORT HANDLE WINAPI CreateThread(void *, u64, u32(WINAPI *)(void *), void *, u32, u32 *);
IMPORT u32 WINAPI ResumeThread(HANDLE);
IMPORT u32 WINAPI WaitForSingleObject(HANDLE, u32);
IMPORT int WINAPI GetExitCodeThread(HANDLE, u32 *);
IMPORT int WINAPI CloseHandle(HANDLE);
IMPORT u32 WINAPI GetCurrentThreadId(void);
IMPORT const char *WINAPI GetCommandLineA(void);
IMPORT HANDLE WINAPI GetModuleHandleW(const u16 *);
IMPORT void *WINAPI GetProcAddress(HANDLE, const char *);

IMPORT double w3_mix6(int, float, double, long long, float, double);
IMPORT long long w3_call5(long long (*)(int, double, long long, float, int), int);

int _fltused = 0;

// ---- TLS directory, normally from the CRT (tlssup.c) ----
#pragma section(".tls", read, write)
#pragma section(".tls$ZZZ", read, write)
#pragma section(".CRT$XLA", read)
#pragma section(".CRT$XLB", read)
#pragma section(".CRT$XLZ", read)
#pragma section(".rdata$T", read)

typedef void(WINAPI *TlsCallback)(void *, u32, void *);
u32 _tls_index = 0;
__declspec(allocate(".tls")) char _tls_start = 0;
__declspec(allocate(".tls$ZZZ")) char _tls_end = 0;
__declspec(allocate(".CRT$XLA")) TlsCallback __xl_a = 0;
__declspec(allocate(".CRT$XLZ")) TlsCallback __xl_z = 0;

struct TlsDirectory64 {
    void *start, *end;
    u32 *index;
    TlsCallback *callbacks;
    u32 zero_fill, characteristics;
};
__declspec(allocate(".rdata$T")) const struct TlsDirectory64 _tls_used = {
    &_tls_start, &_tls_end, &_tls_index, &__xl_a + 1, 0, 0,
};

// ---- output ----
static char buf[256];
static u32 len;

static void put(const char *s) {
    while (*s && len < sizeof buf)
        buf[len++] = *s++;
}
static void put_dec(long long v) {
    char t[24];
    int n = 0;
    u64 u = v < 0 ? 0 - (u64)v : (u64)v;
    if (v < 0)
        put("-");
    do
        t[n++] = (char)('0' + u % 10);
    while (u /= 10);
    while (n && len < sizeof buf)
        buf[len++] = t[--n];
}
static void put_hex(u64 v) {
    int i, started = 0;
    put("0x");
    for (i = 60; i >= 0; i -= 4) {
        int d = (int)(v >> i) & 15;
        if (d || started || i == 0) {
            char c[2] = {(char)(d < 10 ? '0' + d : 'a' + d - 10), 0};
            put(c);
            started = 1;
        }
    }
}
static void put_bool(int ok) { put(ok ? "ok" : "FAIL"); }
static void line(void) {
    u32 n;
    put("\n");
    WriteFile(GetStdHandle((u32)-11), buf, len, &n, 0);
    len = 0;
}
static void cpuid(u32 leaf, u32 sub, u32 r[4]) {
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static u64 xgetbv0(void) {
    u32 lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return (u64)hi << 32 | lo;
}
// The features the game and the MSVC CRT choose their paths by, as runtime/cpu.c reports them.
// On the reference PC (i7-13850HX) the line is the same.
static void cpu_line(void) {
    static const struct { u32 leaf, reg, bit; const char *name; } f[] = {
        {1, 2, 20, "sse4.2"}, {1, 2, 12, "fma"}, {1, 2, 27, "osxsave"}, {1, 2, 28, "avx"}, {1, 2, 29, "f16c"},
        {7, 1, 3, "bmi1"}, {7, 1, 5, "avx2"}, {7, 1, 8, "bmi2"}, {7, 1, 9, "erms"}, {7, 1, 16, "avx512f"},
        {0x80000001, 2, 5, "lzcnt"},
    };
    u32 r[4];
    put("cpu:");
    for (u32 i = 0; i < sizeof f / sizeof *f; i++) {
        cpuid(f[i].leaf, 0, r);
        if (r[f[i].reg] >> f[i].bit & 1) { put(" "); put(f[i].name); }
    }
    cpuid(1, 0, r);
    if (r[2] >> 27 & 1) { put(", xcr0 & 0xe7: "); put_hex(xgetbv0() & 0xe7); }
    line();
}

// ---- state the callbacks fill in ----
__declspec(thread) u32 tls_var = 0x1000;  // initialised from the .tls template in every thread
__declspec(thread) u32 tls_zero;          // zero fill

static volatile u32 worker_id;            // set before the worker is resumed
static volatile u32 cb_process_attach, cb_thread_attach, cb_thread_detach;
static volatile u32 cb_attach_saw;        // tls_var the callback saw in the worker, before it added 1
static volatile u32 fls_calls;
static volatile u64 fls_values[4];

static void WINAPI tls_callback(void *module, u32 reason, void *reserved) {
    (void)module, (void)reserved;
    if (reason == 1) {  // DLL_PROCESS_ATTACH, on the main thread before the entry point
        cb_process_attach++;
        tls_var += 1;
    } else if (reason == 2 && GetCurrentThreadId() == worker_id) {  // DLL_THREAD_ATTACH
        cb_thread_attach++;
        cb_attach_saw = tls_var;
        tls_var += 2;
    } else if (reason == 3 && GetCurrentThreadId() == worker_id) {  // DLL_THREAD_DETACH
        cb_thread_detach++;
    }
}
__declspec(allocate(".CRT$XLB")) const TlsCallback tls_callback_slot = tls_callback;

static void WINAPI fls_destructor(void *v) {
    if (fls_calls < 4)
        fls_values[fls_calls] = (u64)v;
    fls_calls++;
}

static u32 tls_slot, fls_slot;
static volatile u32 w_tls_var, w_tls_zero, w_slot_before, w_fls_before;

static u32 WINAPI worker(void *arg) {
    w_tls_var = tls_var;  // 0x1000 from the template, +2 from the thread attach callback
    w_tls_zero = tls_zero;
    tls_var = 0x2000;     // this thread's copy only
    w_slot_before = (u32)(u64)TlsGetValue(tls_slot);
    TlsSetValue(tls_slot, (void *)0xB2);
    w_fls_before = (u32)(u64)FlsGetValue(fls_slot);
    FlsSetValue(fls_slot, (void *)0xF2);
    return (u32)(u64)arg + 1;
}

// called by w3_call5 in w3test.dll
static volatile long long cb5_a, cb5_c, cb5_e;
static volatile double cb5_b;
static volatile float cb5_d;
static long long callback5(int a, double b, long long c, float d, int e) {
    cb5_a = a, cb5_b = b, cb5_c = c, cb5_d = d, cb5_e = e;
    return a + (long long)(b * 2) * 100 + c * 10000 + (long long)(d * 4) * 1000000 + e * 100000000LL;
}

__declspec(dllexport) int rt_exported(int x) { return x * 7 + 1; }

static int has_flag(const char *cmd, const char *flag) {
    for (; *cmd; cmd++) {
        int i = 0;
        while (flag[i] && cmd[i] == flag[i])
            i++;
        if (!flag[i])
            return 1;
    }
    return 0;
}

static const u16 w3test_name[] = {'w', '3', 't', 'e', 's', 't', '.', 'd', 'l', 'l', 0};

void entry(void);

void entry(void) {
    int skip_unknown = has_flag(GetCommandLineA(), "--no-unknown");
    put("rt: start");
    line();

    // 1. static TLS and the callback on process attach
    put("tls callback process attach: ");
    put_dec(cb_process_attach);
    line();
    put("tls_var main: ");
    put_hex(tls_var);  // 0x1000 + 1 from the process attach callback
    put(", tls_zero main: ");
    put_hex(tls_zero);
    line();
    tls_var = 0x3000;
    tls_zero = 5;

    // 2. TlsAlloc and FlsAlloc on the main thread
    tls_slot = TlsAlloc();
    put("TlsAlloc: ");
    put_bool(tls_slot != 0xFFFFFFFF);
    put(", initial ");
    put_hex((u64)TlsGetValue(tls_slot));
    line();
    TlsSetValue(tls_slot, (void *)0xA1);
    fls_slot = FlsAlloc(fls_destructor);
    put("FlsAlloc: ");
    put_bool(fls_slot != 0xFFFFFFFF);
    put(", initial ");
    put_hex((u64)FlsGetValue(fls_slot));
    line();
    FlsSetValue(fls_slot, (void *)0xF1);

    // 3. a thread, created suspended so that the callback knows its id first
    {
        u32 id = 0, code = 0;
        HANDLE h = CreateThread(0, 0, worker, (void *)41, 4 /* CREATE_SUSPENDED */, &id);
        worker_id = id;
        put("CreateThread: ");
        put_bool(h != 0);
        line();
        ResumeThread(h);
        put("WaitForSingleObject: ");
        put_hex(WaitForSingleObject(h, 0xFFFFFFFF));
        line();
        GetExitCodeThread(h, &code);
        put("exit code: ");
        put_dec(code);
        line();
        CloseHandle(h);
    }
    put("tls callback thread attach: ");
    put_dec(cb_thread_attach);
    put(", saw ");
    put_hex(cb_attach_saw);
    put(", thread detach: ");
    put_dec(cb_thread_detach);
    line();
    put("tls_var worker: ");
    put_hex(w_tls_var);
    put(", tls_zero worker: ");
    put_hex(w_tls_zero);
    line();
    put("tls_var main after: ");
    put_hex(tls_var);
    put(", tls_zero main after: ");
    put_dec(tls_zero);
    line();
    put("TlsGetValue worker before: ");
    put_hex(w_slot_before);
    put(", main after: ");
    put_hex((u64)TlsGetValue(tls_slot));
    line();
    put("FlsGetValue worker before: ");
    put_hex(w_fls_before);
    put(", main after: ");
    put_hex((u64)FlsGetValue(fls_slot));
    line();
    put("fls destructor after thread exit: ");
    put_dec(fls_calls);
    put(" call(s), value ");
    put_hex(fls_values[0]);
    line();
    TlsFree(tls_slot);
    FlsFree(fls_slot);  // runs the destructor for the main thread's value
    put("fls destructor after FlsFree: ");
    put_dec(fls_calls);
    put(" call(s), value ");
    put_hex(fls_values[1]);
    line();

    // 4. six mixed arguments into w3test.dll, a double back
    {
        double r = w3_mix6(7, 1.5f, 2.25, 40, 3.0f, 8.0);
        u64 bits = *(u64 *)&r;
        put("w3_mix6: ");
        put_dec((long long)(r * 2));
        put("/2, bits ");
        put_hex(bits);
        line();
    }

    // 5. w3test.dll calls back into the program with five mixed arguments
    {
        long long r = w3_call5(callback5, 10);
        put("w3_call5: ");
        put_dec(r);
        line();
        put("callback5 args: ");
        put_dec(cb5_a);
        put(" ");
        put_dec((long long)(cb5_b * 2));
        put("/2 ");
        put_dec(cb5_c);
        put(" ");
        put_dec((long long)(cb5_d * 4));
        put("/4 ");
        put_dec(cb5_e);
        line();
    }

    // 6. the program's own PE header and exports
    {
        const u8 *base = (const u8 *)GetModuleHandleW(0);
        u32 pe = *(const u32 *)(base + 0x3C);
        const u8 *nt = base + pe;
        u32 entry_rva = *(const u32 *)(nt + 24 + 16);
        int (*own)(int) = (int (*)(int))GetProcAddress((HANDLE)base, "rt_exported");
        HANDLE dll = GetModuleHandleW(w3test_name);
        double (*mix)(int, float, double, long long, float, double) =
            (double (*)(int, float, double, long long, float, double))GetProcAddress(dll, "w3_mix6");
        put("GetModuleHandleW(NULL): MZ ");
        put_bool(base[0] == 'M' && base[1] == 'Z');
        put(", PE ");
        put_bool(*(const u32 *)nt == 0x4550);
        put(", machine ");
        put_hex(*(const u16 *)(nt + 4));
        put(", optional magic ");
        put_hex(*(const u16 *)(nt + 24));
        put(", entry ");
        put_bool(base + entry_rva == (const u8 *)entry);
        line();
        put("GetProcAddress(own, rt_exported): ");
        put_bool(own == rt_exported);
        put(", returns ");
        put_dec(own ? own(6) : -1);
        line();
        put("GetProcAddress(w3test.dll, w3_mix6): ");
        put_bool(mix != 0);
        put(", returns ");
        put_dec(mix ? (long long)(mix(1, 0.5f, 0.75, 2, 1.0f, 2.0) * 4) : -1);
        put("/4");
        line();
        put("GetProcAddress(w3test.dll, missing): ");
        put_hex((u64)GetProcAddress(dll, "w3_missing"));
        line();
    }

    // 6b. cpuid and xgetbv
    cpu_line();

    // 7. a call through a pointer to an address no image owns
    if (skip_unknown) {
        put("unknown call: skipped");
        line();
    } else {
        volatile u64 where = 0x00007ff0deadbee0ULL;
        put("unknown call: ");
        put_hex(where);
        line();
        ((void (*)(void))where)();
        put("unknown call: returned");  // must not be reached
        line();
    }
    put("rt: end");
    line();
    ExitProcess(0);
}
