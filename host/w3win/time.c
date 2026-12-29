// Time: the system clock as FILETIME, the performance counter, Sleep.
//
// QueryPerformanceFrequency is 10 MHz, as on Windows 10 and 11 with an invariant TSC (it is what the
// game sees there). The counter is cntvct_el0 scaled to that frequency. Windows QPC counts the time the
// machine slept (measured with tests/fixtures/rt/qpcsleep.c on Windows 11 26300, Modern Standby: over
// 661 s asleep QPC, QueryInterruptTime and the wall clock moved 661402 ms, QueryUnbiasedInterruptTime
// 509 ms), and so does cntvct_el0 (it follows CLOCK_MONOTONIC_RAW). The read has no isb: like rdtsc it
// is not ordered after earlier loads, so a value another thread published just before may read up to
// about one tick later than ours; two reads on one thread stay in order.
// timeGetTime counts sleep (CLOCK_MONOTONIC), as on Windows.
#include "w3win.h"
#include <sched.h>
#include <time.h>
#include <unistd.h>

#define EPOCH_1601 116444736000000000ull  // 1970-01-01 in 100 ns since 1601-01-01
#define QPC_HZ 10000000ull

static u64 qpc_n = 1, qpc_d = 100;  // counter ticks * n / d -> 10 MHz units; set in qpc_init

static inline u64 cntvct(void) {
    u64 v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

__attribute__((constructor))
static void qpc_init(void) {
    u64 f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    if (!f) f = 24000000;  // never 0 on Apple silicon (24 MHz up to M3, 1 GHz on M4 and later)
    qpc_n = QPC_HZ;
    qpc_d = f;
    u64 a = qpc_n, b = qpc_d;
    while (b) {
        u64 t = a % b;
        a = b;
        b = t;
    }
    qpc_n /= a;
    qpc_d /= a;
}

static inline u64 qpc_ticks(void) {
    u64 t = cntvct();
    // 64-bit divide while the product fits; the 128-bit divide covers every frequency after that.
    if (!(u64)(((unsigned __int128)t * qpc_n) >> 64)) return t * qpc_n / qpc_d;
    return (u64)((unsigned __int128)t * qpc_n / qpc_d);
}

static u64 now_100ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return EPOCH_1601 + (u64)t.tv_sec * 10000000ull + (u64)t.tv_nsec / 100;
}

static void put_filetime(FILETIME *f, u64 v) { f->dwLowDateTime = (DWORD)v; f->dwHighDateTime = (DWORD)(v >> 32); }

void w3_GetSystemTimeAsFileTime(FILETIME *f) { put_filetime(f, now_100ns()); }
void w3_GetSystemTimePreciseAsFileTime(FILETIME *f) { put_filetime(f, now_100ns()); }

s32 w3_QueryPerformanceCounter(LARGE_INTEGER *out) {
    out->QuadPart = (LONGLONG)qpc_ticks();
    return TRUE;
}

s32 w3_QueryPerformanceFrequency(LARGE_INTEGER *out) {
    out->QuadPart = QPC_HZ;
    return TRUE;
}

u32 w3_timeGetTime(void) { return (u32)(clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000); }  // winmm: ms since boot

void w3_Sleep(u32 ms) {
    if (!ms) { sched_yield(); return; }
    if (ms == 0xFFFFFFFFu) for (;;) pause();
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    while (nanosleep(&t, &t)) {}
}

u32 w3_SleepEx(u32 ms, s32 alertable) { (void)alertable; w3_Sleep(ms); return 0; }  // no APCs are queued anywhere
s32 w3_SwitchToThread(void) { sched_yield(); return TRUE; }

// ---- calendar: FILETIME <-> SYSTEMTIME, in UTC (days from 1601-01-01, a Monday)
static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static const int month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

s32 w3_FileTimeToSystemTime(const FILETIME *f, SYSTEMTIME *s) {
    u64 v = (u64)f->dwHighDateTime << 32 | f->dwLowDateTime;
    if (v >> 63) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    u64 ms = v / 10000, days = ms / 86400000;
    u32 in_day = (u32)(ms % 86400000);
    s->wDayOfWeek = (WORD)((days + 1) % 7);
    int y = 1601;
    for (;;) { int n = 365 + leap(y); if (days < (u64)n) break; days -= (u64)n; y++; }
    int m = 0;
    for (;; m++) { int n = month_days[m] + (m == 1 && leap(y)); if (days < (u64)n) break; days -= (u64)n; }
    s->wYear = (WORD)y; s->wMonth = (WORD)(m + 1); s->wDay = (WORD)(days + 1);
    s->wHour = (WORD)(in_day / 3600000); s->wMinute = (WORD)(in_day / 60000 % 60);
    s->wSecond = (WORD)(in_day / 1000 % 60); s->wMilliseconds = (WORD)(in_day % 1000);
    return TRUE;
}

s32 w3_SystemTimeToFileTime(const SYSTEMTIME *s, FILETIME *f) {
    int y = s->wYear, m = s->wMonth;
    if (y < 1601 || y > 30827 || m < 1 || m > 12 || s->wDay < 1 || s->wDay > month_days[m - 1] + (m == 2 && leap(y))
        || s->wHour > 23 || s->wMinute > 59 || s->wSecond > 59 || s->wMilliseconds > 999) {
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    u64 days = 0;
    for (int k = 1601; k < y; k++) days += 365u + (u64)leap(k);
    for (int k = 0; k < m - 1; k++) days += (u64)(month_days[k] + (k == 1 && leap(y)));
    days += s->wDay - 1u;
    u64 ms = ((days * 24 + s->wHour) * 60 + s->wMinute) * 60000ull + s->wSecond * 1000ull + s->wMilliseconds;
    put_filetime(f, ms * 10000);
    return TRUE;
}

void w3_GetSystemTime(SYSTEMTIME *s) {
    FILETIME f;
    w3_GetSystemTimeAsFileTime(&f);
    w3_FileTimeToSystemTime(&f, s);
}

// Local time: the offset of the host's zone now (the game shows the clock in saves and logs)
static s64 local_offset_100ns(void) {
    time_t t = time(0);
    struct tm lt;
    localtime_r(&t, &lt);
    return (s64)lt.tm_gmtoff * 10000000;
}

void w3_GetLocalTime(SYSTEMTIME *s) {
    FILETIME f;
    put_filetime(&f, now_100ns() + (u64)local_offset_100ns());
    w3_FileTimeToSystemTime(&f, s);
}
