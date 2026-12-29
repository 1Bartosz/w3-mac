// qpcsleep.exe: does QueryPerformanceCounter advance while Windows sleeps?
// Built like win.exe (build.sh), without a CRT. Run it, put the machine to sleep for a minute or
// more, wake it. Every 500 ms the program reads five clocks; a step in the wall clock of 3 s or
// more is a sleep, and for it the program prints how far each clock moved:
//   wall      GetSystemTimePreciseAsFileTime (counts sleep)
//   qpc       QueryPerformanceCounter / QueryPerformanceFrequency
//   it        QueryInterruptTime (counts sleep; Windows 10+, from kernelbase)
//   uit       QueryUnbiasedInterruptTime (does not count sleep)
//   tick64    GetTickCount64 (counts sleep)
// Then "verdict: QPC counts sleep" when qpc moved like wall, "verdict: QPC does not count sleep"
// when it moved like uit. It stops 5 s after the first sleep, or after the minutes given as the
// only argument (default 30). Output goes to stdout, one line at a time.

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;
typedef int s32;
typedef void *HANDLE;
typedef unsigned short WCHAR;

#define WINAPI __stdcall
#define IMPORT __declspec(dllimport)

typedef struct { u32 lo, hi; } FILETIME;

IMPORT HANDLE WINAPI GetStdHandle(u32);
IMPORT s32 WINAPI WriteFile(HANDLE, const void *, u32, u32 *, void *);
IMPORT __declspec(noreturn) void WINAPI ExitProcess(u32);
IMPORT const char *WINAPI GetCommandLineA(void);
IMPORT void WINAPI GetSystemTimePreciseAsFileTime(FILETIME *);
IMPORT s32 WINAPI QueryPerformanceCounter(s64 *);
IMPORT s32 WINAPI QueryPerformanceFrequency(s64 *);
IMPORT void WINAPI Sleep(u32);
IMPORT HANDLE WINAPI GetModuleHandleW(const WCHAR *);
IMPORT void *WINAPI GetProcAddress(HANDLE, const char *);

void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }

static char buf[512];
static u32 len;

static void put(const char *s) { while (*s && len < sizeof buf) buf[len++] = *s++; }
static void put_dec(s64 v) {
    char t[24];
    int n = 0;
    u64 u = v < 0 ? 0 - (u64)v : (u64)v;
    if (v < 0) put("-");
    do t[n++] = (char)('0' + u % 10); while (u /= 10);
    while (n && len < sizeof buf) buf[len++] = t[--n];
}
static void line(void) {
    u32 n;
    put("\n");
    WriteFile(GetStdHandle((u32)-11), buf, len, &n, 0);
    len = 0;
}

typedef void(WINAPI *QIT)(u64 *);
typedef s32(WINAPI *QUIT)(u64 *);
typedef u64(WINAPI *GTC64)(void);

static QIT query_it;
static QUIT query_uit;
static GTC64 tick64;
static s64 freq;

typedef struct { s64 wall, qpc, it, uit, tick; } Sample; // wall, it, uit: 100 ns; qpc: ticks; tick: ms

static void sample(Sample *s) {
    FILETIME f;
    u64 v = 0;
    GetSystemTimePreciseAsFileTime(&f);
    s->wall = (s64)(((u64)f.hi << 32) | f.lo);
    QueryPerformanceCounter(&s->qpc);
    if (query_it) query_it(&v);
    s->it = (s64)v;
    v = 0;
    if (query_uit) query_uit(&v);
    s->uit = (s64)v;
    s->tick = tick64 ? (s64)tick64() : 0;
}

static s64 qpc_ms(s64 d) { return d / freq * 1000 + d % freq * 1000 / freq; }
static s64 abs64(s64 v) { return v < 0 ? -v : v; }

static void put_sample(const char *what, const Sample *a, const Sample *b) {
    put(what);
    put(": wall ");
    put_dec((b->wall - a->wall) / 10000);
    put(" ms, qpc ");
    put_dec(qpc_ms(b->qpc - a->qpc));
    put(" ms, it ");
    if (query_it) put_dec((b->it - a->it) / 10000); else put("-");
    put(" ms, uit ");
    if (query_uit) put_dec((b->uit - a->uit) / 10000); else put("-");
    put(" ms, tick64 ");
    if (tick64) put_dec(b->tick - a->tick); else put("-");
    put(" ms");
    line();
}

static u32 minutes_arg(void) {
    const char *s = GetCommandLineA(), *last = s;
    u32 m = 0;
    for (; *s; s++)
        if (*s == ' ' && s[1] && s[1] != ' ') last = s + 1;
    for (; *last >= '0' && *last <= '9'; last++) m = m * 10 + (u32)(*last - '0');
    return m ? m : 30;
}

void entry(void);

void entry(void) {
    static const WCHAR kernelbase[] = {'k','e','r','n','e','l','b','a','s','e','.','d','l','l',0};
    static const WCHAR kernel32[] = {'k','e','r','n','e','l','3','2','.','d','l','l',0};
    HANDLE kb = GetModuleHandleW(kernelbase), k32 = GetModuleHandleW(kernel32);
    Sample start, prev, now, gap_from, gap_to;
    u32 minutes = minutes_arg(), slept = 0, after = 0;
    s64 deadline;

    query_it = kb ? (QIT)GetProcAddress(kb, "QueryInterruptTime") : 0;
    query_uit = k32 ? (QUIT)GetProcAddress(k32, "QueryUnbiasedInterruptTime") : 0;
    tick64 = k32 ? (GTC64)GetProcAddress(k32, "GetTickCount64") : 0;
    QueryPerformanceFrequency(&freq);

    put("qpcsleep: frequency ");
    put_dec(freq);
    put(" Hz, QueryInterruptTime ");
    put(query_it ? "yes" : "no");
    put(", limit ");
    put_dec(minutes);
    put(" min; put the machine to sleep now");
    line();

    sample(&start);
    prev = start;
    deadline = start.wall + (s64)minutes * 60 * 10000000;
    for (;;) {
        Sleep(500);
        sample(&now);
        if (!slept && now.wall - prev.wall >= 30000000) {
            gap_from = prev;
            gap_to = now;
            slept = 1;
            put_sample("sleep", &gap_from, &gap_to);
        }
        if (slept && ++after >= 10) break;
        if (now.wall >= deadline) break;
        prev = now;
    }
    put_sample("whole run", &start, &now);

    if (!slept) {
        put("verdict: no sleep seen");
    } else {
        s64 wall = (gap_to.wall - gap_from.wall) / 10000, q = qpc_ms(gap_to.qpc - gap_from.qpc);
        s64 u = (gap_to.uit - gap_from.uit) / 10000;
        if (!query_uit) put("verdict: no QueryUnbiasedInterruptTime");
        else if (abs64(q - wall) < abs64(q - u)) put("verdict: QPC counts sleep");
        else put("verdict: QPC does not count sleep");
    }
    line();
    ExitProcess(0);
}
