// win.exe: the w3win functions, one property per line, with the same text on Windows
// and under the recompiled runtime (expected-win.txt). Built like rt.exe (build.sh), without a CRT.
//
// Only what both systems answer alike is printed: no addresses, no times, no page size (Windows 4 KB,
// w3win 16 KB) and no ANSI code page. Values that depend on the machine appear as a comparison
// ("ok") or not at all. Run it with stdout redirected to a file and stdin from NUL (/dev/null).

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
typedef struct { u16 year, month, dow, day, hour, minute, second, ms; } SYSTEMTIME;
typedef struct { void *debug; s32 lock_count, recursion; HANDLE owner, sem; u64 spin; } CRITICAL_SECTION;
typedef struct { void *p; } SRWLOCK, CONDITION_VARIABLE, INIT_ONCE;
typedef struct { u64 base, allocation_base; u32 allocation_protect; u16 partition, pad; u64 size; u32 state, protect, type, pad2; } MBI;

IMPORT HANDLE WINAPI GetStdHandle(u32);
IMPORT s32 WINAPI SetStdHandle(u32, HANDLE);
IMPORT s32 WINAPI WriteFile(HANDLE, const void *, u32, u32 *, void *);
IMPORT s32 WINAPI ReadFile(HANDLE, void *, u32, u32 *, void *);
IMPORT u32 WINAPI GetFileType(HANDLE);
IMPORT s32 WINAPI FlushFileBuffers(HANDLE);
IMPORT s32 WINAPI GetConsoleMode(HANDLE, u32 *);
IMPORT s32 WINAPI WriteConsoleW(HANDLE, const WCHAR *, u32, u32 *, void *);
IMPORT __declspec(noreturn) void WINAPI ExitProcess(u32);
IMPORT u32 WINAPI GetLastError(void);
IMPORT void WINAPI SetLastError(u32);
IMPORT const char *WINAPI GetCommandLineA(void);
IMPORT const WCHAR *WINAPI GetCommandLineW(void);
IMPORT void WINAPI GetSystemTimeAsFileTime(FILETIME *);
IMPORT void WINAPI GetSystemTimePreciseAsFileTime(FILETIME *);
IMPORT void WINAPI GetSystemTime(SYSTEMTIME *);
IMPORT void WINAPI GetLocalTime(SYSTEMTIME *);
IMPORT s32 WINAPI FileTimeToSystemTime(const FILETIME *, SYSTEMTIME *);
IMPORT s32 WINAPI SystemTimeToFileTime(const SYSTEMTIME *, FILETIME *);
IMPORT s32 WINAPI QueryPerformanceCounter(s64 *);
IMPORT s32 WINAPI QueryPerformanceFrequency(s64 *);
IMPORT void WINAPI Sleep(u32);
IMPORT u32 WINAPI SleepEx(u32, s32);
IMPORT s32 WINAPI SwitchToThread(void);
IMPORT u32 WINAPI GetCurrentProcessId(void);
IMPORT u32 WINAPI GetCurrentThreadId(void);
IMPORT HANDLE WINAPI GetCurrentProcess(void);
IMPORT HANDLE WINAPI GetCurrentThread(void);
IMPORT u32 WINAPI GetProcessId(HANDLE);
IMPORT u32 WINAPI GetThreadId(HANDLE);
IMPORT void WINAPI GetStartupInfoW(void *);
IMPORT WCHAR *WINAPI GetEnvironmentStringsW(void);
IMPORT s32 WINAPI FreeEnvironmentStringsW(WCHAR *);
IMPORT s32 WINAPI SetEnvironmentVariableW(const WCHAR *, const WCHAR *);
IMPORT s32 WINAPI IsDebuggerPresent(void);
IMPORT s32 WINAPI IsProcessorFeaturePresent(u32);
IMPORT void *WINAPI EncodePointer(void *);
IMPORT void *WINAPI DecodePointer(void *);
IMPORT u32 WINAPI SetErrorMode(u32);
IMPORT s32 WINAPI MultiByteToWideChar(u32, u32, const char *, s32, WCHAR *, s32);
IMPORT s32 WINAPI WideCharToMultiByte(u32, u32, const WCHAR *, s32, char *, s32, const char *, s32 *);
IMPORT s32 WINAPI GetCPInfo(u32, u8 *);
IMPORT s32 WINAPI IsValidCodePage(u32);
IMPORT HANDLE WINAPI GetProcessHeap(void);
IMPORT void *WINAPI HeapAlloc(HANDLE, u32, u64);
IMPORT s32 WINAPI HeapFree(HANDLE, u32, void *);
IMPORT u64 WINAPI HeapSize(HANDLE, u32, const void *);
IMPORT void *WINAPI HeapReAlloc(HANDLE, u32, void *, u64);
IMPORT s32 WINAPI HeapQueryInformation(HANDLE, s32, void *, u64, u64 *);
IMPORT void *WINAPI LocalAlloc(u32, u64);
IMPORT void *WINAPI LocalFree(void *);
IMPORT void *WINAPI GlobalAlloc(u32, u64);
IMPORT void *WINAPI GlobalFree(void *);
IMPORT void *WINAPI GlobalLock(void *);
IMPORT void *WINAPI VirtualAlloc(void *, u64, u32, u32);
IMPORT s32 WINAPI VirtualFree(void *, u64, u32);
IMPORT u64 WINAPI VirtualQuery(const void *, MBI *, u64);
IMPORT s32 WINAPI VirtualProtect(void *, u64, u32, u32 *);
IMPORT void WINAPI GetSystemInfo(void *);
IMPORT void WINAPI GetNativeSystemInfo(void *);
IMPORT s32 WINAPI GlobalMemoryStatusEx(void *);
IMPORT void WINAPI GlobalMemoryStatus(void *);
IMPORT s32 WINAPI GetPhysicallyInstalledSystemMemory(u64 *);
IMPORT void WINAPI InitializeCriticalSection(CRITICAL_SECTION *);
IMPORT s32 WINAPI InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION *, u32);
IMPORT s32 WINAPI InitializeCriticalSectionEx(CRITICAL_SECTION *, u32, u32);
IMPORT void WINAPI EnterCriticalSection(CRITICAL_SECTION *);
IMPORT void WINAPI LeaveCriticalSection(CRITICAL_SECTION *);
IMPORT s32 WINAPI TryEnterCriticalSection(CRITICAL_SECTION *);
IMPORT void WINAPI DeleteCriticalSection(CRITICAL_SECTION *);
IMPORT u32 WINAPI SetCriticalSectionSpinCount(CRITICAL_SECTION *, u32);
IMPORT void WINAPI InitializeSRWLock(SRWLOCK *);
IMPORT void WINAPI AcquireSRWLockExclusive(SRWLOCK *);
IMPORT void WINAPI ReleaseSRWLockExclusive(SRWLOCK *);
IMPORT void WINAPI AcquireSRWLockShared(SRWLOCK *);
IMPORT void WINAPI ReleaseSRWLockShared(SRWLOCK *);
IMPORT u8 WINAPI TryAcquireSRWLockExclusive(SRWLOCK *);
IMPORT void WINAPI InitializeConditionVariable(CONDITION_VARIABLE *);
IMPORT s32 WINAPI SleepConditionVariableCS(CONDITION_VARIABLE *, CRITICAL_SECTION *, u32);
IMPORT void WINAPI WakeConditionVariable(CONDITION_VARIABLE *);
IMPORT void WINAPI WakeAllConditionVariable(CONDITION_VARIABLE *);
IMPORT s32 WINAPI InitOnceExecuteOnce(INIT_ONCE *, s32(WINAPI *)(INIT_ONCE *, void *, void **), void *, void **);
IMPORT HANDLE WINAPI CreateEventW(void *, s32, s32, const WCHAR *);
IMPORT HANDLE WINAPI CreateEventA(void *, s32, s32, const char *);
IMPORT s32 WINAPI SetEvent(HANDLE);
IMPORT s32 WINAPI ResetEvent(HANDLE);
IMPORT HANDLE WINAPI CreateMutexA(void *, s32, const char *);
IMPORT s32 WINAPI ReleaseMutex(HANDLE);
IMPORT HANDLE WINAPI CreateSemaphoreW(void *, s32, s32, const WCHAR *);
IMPORT HANDLE WINAPI CreateSemaphoreA(void *, s32, s32, const char *);
IMPORT s32 WINAPI ReleaseSemaphore(HANDLE, s32, s32 *);
IMPORT u32 WINAPI WaitForSingleObject(HANDLE, u32);
IMPORT u32 WINAPI WaitForSingleObjectEx(HANDLE, u32, s32);
IMPORT u32 WINAPI WaitForMultipleObjects(u32, const HANDLE *, s32, u32);
IMPORT u32 WINAPI WaitForMultipleObjectsEx(u32, const HANDLE *, s32, u32, s32);
IMPORT s32 WINAPI CloseHandle(HANDLE);
IMPORT void WINAPI InitializeSListHead(void *);
IMPORT void *WINAPI InterlockedPushEntrySList(void *, void *);
IMPORT HANDLE WINAPI CreateThread(void *, u64, u32(WINAPI *)(void *), void *, u32, u32 *);
IMPORT u32 WINAPI ResumeThread(HANDLE);
IMPORT s32 WINAPI GetExitCodeThread(HANDLE, u32 *);
IMPORT s32 WINAPI SetThreadPriority(HANDLE, s32);
IMPORT s32 WINAPI GetThreadPriority(HANDLE);
IMPORT s32 WINAPI GetProcessAffinityMask(HANDLE, u64 *, u64 *);
IMPORT u64 WINAPI SetThreadAffinityMask(HANDLE, u64);
IMPORT s32 WINAPI SetThreadDescription(HANDLE, const WCHAR *);
IMPORT u32 WINAPI timeGetTime(void);

typedef struct { s32 left, top, right, bottom; } WINRECT;
typedef struct { void *hwnd; u32 message; s64 wParam, lParam; u32 time; s32 x, y; u32 priv; } WINMSG;
typedef s64 (WINAPI *WNDPROC)(void *, u32, s64, s64);
typedef struct {
    u32 cbSize, style;
    WNDPROC lpfnWndProc;
    s32 cbClsExtra, cbWndExtra;
    void *hInstance;
    void *hIcon, *hCursor, *hbrBackground;
    const WCHAR *lpszMenuName;
    const WCHAR *lpszClassName;
    void *hIconSm;
} WNDCLASSEXW;

IMPORT u16 WINAPI RegisterClassExW(WNDCLASSEXW *);
IMPORT void *WINAPI CreateWindowExW(u32, const WCHAR *, const WCHAR *, u32, s32, s32, s32, s32, void *, void *, void *, void *);
IMPORT s32 WINAPI DestroyWindow(void *);
IMPORT s32 WINAPI PeekMessageW(WINMSG *, void *, u32, u32, u32);
IMPORT s32 WINAPI PostMessageW(void *, u32, s64, s64);
IMPORT s32 WINAPI GetClientRect(void *, WINRECT *);
IMPORT s32 WINAPI AdjustWindowRect(WINRECT *, u32, s32);
IMPORT s32 WINAPI GetSystemMetrics(s32);
IMPORT void *WINAPI GetDesktopWindow(void);
IMPORT s32 WINAPI GetWindowRect(void *, WINRECT *);
IMPORT s64 WINAPI DefWindowProcW(void *, u32, s64, s64);
IMPORT void WINAPI PostQuitMessage(s32);

typedef struct { u64 status, count; u32 offset, offset_high; HANDLE event; } OVERLAPPED;
typedef struct { u32 attributes; FILETIME made, read, written; u32 size_high, size_low; } FILEDATA;
typedef struct { FILEDATA d; u32 reserved[2]; WCHAR name[260], short_name[14]; } FINDW;
typedef struct { FILEDATA d; u32 reserved[2]; char name[260], short_name[14]; } FINDA;
typedef struct { u32 attributes; FILETIME made, read, written; u32 volume, size_high, size_low, links, index_high, index_low; } BYHANDLE;
IMPORT HANDLE WINAPI CreateFileW(const WCHAR *, u32, u32, void *, u32, u32, HANDLE);
IMPORT HANDLE WINAPI CreateFileA(const char *, u32, u32, void *, u32, u32, HANDLE);
IMPORT HANDLE WINAPI CreateFile2(const WCHAR *, u32, u32, u32, void *);
IMPORT s32 WINAPI SetFilePointerEx(HANDLE, s64, s64 *, u32);
IMPORT u32 WINAPI SetFilePointer(HANDLE, s32, s32 *, u32);
IMPORT s32 WINAPI SetEndOfFile(HANDLE);
IMPORT s32 WINAPI GetFileSizeEx(HANDLE, s64 *);
IMPORT u32 WINAPI GetFileSize(HANDLE, u32 *);
IMPORT s32 WINAPI GetFileTime(HANDLE, FILETIME *, FILETIME *, FILETIME *);
IMPORT s32 WINAPI GetFileInformationByHandle(HANDLE, BYHANDLE *);
IMPORT s32 WINAPI SetFileInformationByHandle(HANDLE, s32, void *, u32);
IMPORT u32 WINAPI GetFileAttributesW(const WCHAR *);
IMPORT s32 WINAPI GetFileAttributesExW(const WCHAR *, s32, FILEDATA *);
IMPORT s32 WINAPI SetFileAttributesW(const WCHAR *, u32);
IMPORT HANDLE WINAPI FindFirstFileW(const WCHAR *, FINDW *);
IMPORT HANDLE WINAPI FindFirstFileExW(const WCHAR *, s32, FINDW *, s32, void *, u32);
IMPORT HANDLE WINAPI FindFirstFileA(const char *, FINDA *);
IMPORT s32 WINAPI FindNextFileW(HANDLE, FINDW *);
IMPORT s32 WINAPI FindNextFileA(HANDLE, FINDA *);
IMPORT s32 WINAPI FindClose(HANDLE);
IMPORT s32 WINAPI CreateDirectoryW(const WCHAR *, void *);
IMPORT s32 WINAPI CreateDirectoryExW(const WCHAR *, const WCHAR *, void *);
IMPORT s32 WINAPI RemoveDirectoryW(const WCHAR *);
IMPORT s32 WINAPI DeleteFileW(const WCHAR *);
IMPORT s32 WINAPI CopyFileW(const WCHAR *, const WCHAR *, s32);
IMPORT s32 WINAPI CopyFileA(const char *, const char *, s32);
IMPORT s32 WINAPI MoveFileExW(const WCHAR *, const WCHAR *, u32);
IMPORT s32 WINAPI ReplaceFileW(const WCHAR *, const WCHAR *, const WCHAR *, u32, void *, void *);
IMPORT u32 WINAPI GetFullPathNameW(const WCHAR *, u32, WCHAR *, WCHAR **);
IMPORT u32 WINAPI GetFullPathNameA(const char *, u32, char *, char **);
IMPORT u32 WINAPI GetCurrentDirectoryW(u32, WCHAR *);
IMPORT u32 WINAPI GetCurrentDirectoryA(u32, char *);
IMPORT s32 WINAPI SetCurrentDirectoryW(const WCHAR *);
IMPORT s32 WINAPI SetCurrentDirectoryA(const char *);
IMPORT u32 WINAPI GetTempPathW(u32, WCHAR *);
IMPORT u32 WINAPI GetTempPathA(u32, char *);

int _fltused = 0;

// clang may turn loops and struct copies into these; there is no CRT
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
u64 wcslen(const WCHAR *s) { const WCHAR *p = s; while (*p) p++; return (u64)(p - s); }

// ---- output, as in rt.c
static char buf[2048];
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
static void put_err(void) { put(" err "); put_dec(GetLastError()); }
static void line(void) {
    u32 n;
    if (len == sizeof buf) len--;  // a line that does not fit still ends
    put("\n");
    WriteFile(GetStdHandle((u32)-11), buf, len, &n, 0);
    len = 0;
}
static void put_time(const SYSTEMTIME *s) {
    put_dec(s->year); put("-"); put_dec(s->month); put("-"); put_dec(s->day); put(" dow "); put_dec(s->dow); put(" ");
    put_dec(s->hour); put(":"); put_dec(s->minute); put(":"); put_dec(s->second); put("."); put_dec(s->ms);
}

#define wlen wcslen
static int wends(const WCHAR *s, const char *tail) {
    u64 n = wlen(s), k = 0;
    while (tail[k]) k++;
    if (k > n) return 0;
    for (u64 i = 0; i < k; i++) if (s[n - k + i] != (WCHAR)tail[i]) return 0;
    return 1;
}

static u64 ft(FILETIME f) { return (u64)f.hi << 32 | f.lo; }

// ---- 1. time
static void time_steps(void) {
    static const u64 fixed[] = {0, 133536384000000000ull /* 2024-02-29 */, 134116991999990000ull /* 2025-12-31 23:59:59.999 */};
    for (int i = 0; i < 3; i++) {
        FILETIME f = {(u32)fixed[i], (u32)(fixed[i] >> 32)};
        SYSTEMTIME s;
        put("FileTimeToSystemTime ");
        put_dec(i);
        put(": ");
        put_bool(FileTimeToSystemTime(&f, &s));
        put(" ");
        put_time(&s);
        FILETIME back;
        put(", back ");
        put_bool(SystemTimeToFileTime(&s, &back) && ft(back) == fixed[i]);
        line();
    }
    {
        SYSTEMTIME bad = {2023, 2, 0, 29, 0, 0, 0, 0};
        FILETIME f;
        SetLastError(0);
        put("SystemTimeToFileTime 2023-02-29: ");
        put_dec(SystemTimeToFileTime(&bad, &f));
        put_err();
        line();
    }
    {
        FILETIME a, p;
        SYSTEMTIME s, u, l;
        GetSystemTimeAsFileTime(&a);
        GetSystemTimePreciseAsFileTime(&p);
        GetSystemTime(&u);
        GetLocalTime(&l);
        FileTimeToSystemTime(&a, &s);
        u64 d = ft(p) - ft(a);
        put("system time: year ok ");
        put_bool(s.year >= 2026 && s.year < 2100);
        put(", precise after plain ");
        put_bool(ft(p) >= ft(a) && d < 20000000);
        put(", GetSystemTime same day ");
        put_bool(u.year == s.year && u.month == s.month && (u.day == s.day || u.hour == 0));
        put(", local time valid ");
        put_bool(l.month >= 1 && l.month <= 12 && l.day >= 1 && l.hour < 24 && l.dow < 7);
        line();
    }
    {
        s64 f = 0, a = 0, b = 0;
        put("QueryPerformanceFrequency: ");
        put_dec(QueryPerformanceFrequency(&f));
        put(" ");
        put_dec(f);
        line();
        u32 t0 = timeGetTime();
        QueryPerformanceCounter(&a);
        Sleep(50);
        QueryPerformanceCounter(&b);
        u32 t1 = timeGetTime();
        s64 ms = (b - a) * 1000 / f;
        put("Sleep(50): counter ");
        put_bool(ms >= 45 && ms < 1000);
        put(", timeGetTime ");
        put_bool(t1 - t0 >= 40 && t1 - t0 < 1000);
        put(", SleepEx(0) ");
        put_dec(SleepEx(0, 0));
        line();
        SwitchToThread();
    }
}

// ---- 2. process
static s32 env_has(const char *entry) {
    WCHAR *b = GetEnvironmentStringsW(), *p = b;
    s32 found = 0;
    while (*p) {
        u64 i = 0;
        while (entry[i] && p[i] == (WCHAR)entry[i]) i++;
        if (!entry[i] && !p[i]) found = 1;
        p += wlen(p) + 1;
    }
    FreeEnvironmentStringsW(b);
    return found;
}

static void process_steps(void) {
    put("ids: process ");
    put_bool(GetProcessId(GetCurrentProcess()) == GetCurrentProcessId());
    put(", thread ");
    put_bool(GetThreadId(GetCurrentThread()) == GetCurrentThreadId());
    put(", pseudo-handles ");
    put_hex((u64)GetCurrentProcess());
    put(" ");
    put_hex((u64)GetCurrentThread());
    line();
    {
        const WCHAR *w = GetCommandLineW();
        const char *a = GetCommandLineA();
        u64 n = wlen(w), same = 1;
        for (u64 i = 0; i <= n; i++) same &= (WCHAR)(u8)a[i] == w[i];
        put("GetCommandLineW ends in --check: ");
        put_bool(wends(w, " --check"));
        put(", GetCommandLineA same ");
        put_bool((int)same);
        line();
    }
    {
        u32 si[26];
        for (int i = 0; i < 26; i++) si[i] = 0xCCCCCCCC;
        GetStartupInfoW(si);
        put("GetStartupInfoW: cb ");
        put_dec(si[0]);
        line();
    }
    {
        static const WCHAR name[] = {'W', '3', 'R', 'T', '_', 'E', 'N', 'V', 0}, value[] = {'o', 'k', 0};
        s32 before = env_has("W3RT_ENV=ok");
        s32 set = SetEnvironmentVariableW(name, value);
        s32 after = env_has("W3RT_ENV=ok");
        s32 removed = SetEnvironmentVariableW(name, 0);
        put("environment: before ");
        put_dec(before);
        put(", set ");
        put_dec(set);
        put(", after ");
        put_dec(after);
        put(", removed ");
        put_dec(removed);
        put(", gone ");
        put_dec(!env_has("W3RT_ENV=ok"));
        line();
    }
    {
        void *p = (void *)0x123456789abcull;
        put("EncodePointer: round trip ");
        put_bool(DecodePointer(EncodePointer(p)) == p && DecodePointer(EncodePointer(0)) == 0);
        put(", hides null ");
        put_bool(EncodePointer(0) != 0);
        line();
    }
    {
        u32 old = SetErrorMode(1);
        u32 mine = SetErrorMode(old);
        put("IsDebuggerPresent: ");
        put_dec(IsDebuggerPresent());
        put(", SSE2 ");
        put_dec(IsProcessorFeaturePresent(10));
        put(", __fastfail ");
        put_dec(IsProcessorFeaturePresent(23));
        put(", SetErrorMode back ");
        put_dec(mine);
        line();
    }
}

// ---- 3. text (UTF-8 explicitly: the ANSI code page differs)
static void text_steps(void) {
    static const char utf8[] = "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87 \xf0\x9f\x98\x80";  // zażółć U+1F600
    WCHAR w[32];
    char back[32];
    s32 need = MultiByteToWideChar(65001, 0, utf8, -1, 0, 0);
    s32 n = MultiByteToWideChar(65001, 0, utf8, -1, w, 32);
    put("MultiByteToWideChar: need ");
    put_dec(need);
    put(", wrote ");
    put_dec(n);
    put(", units ");
    put_hex(w[2]);
    put(" ");
    put_hex(w[7]);
    put(" ");
    put_hex(w[8]);
    line();
    s32 bneed = WideCharToMultiByte(65001, 0, w, -1, 0, 0, 0, 0);
    s32 bn = WideCharToMultiByte(65001, 0, w, -1, back, 32, 0, 0);
    int same = bn == (s32)sizeof utf8;
    for (int i = 0; same && i < bn; i++) same = back[i] == utf8[i];
    put("WideCharToMultiByte: need ");
    put_dec(bneed);
    put(", wrote ");
    put_dec(bn);
    put(", same ");
    put_bool(same);
    line();
    SetLastError(0);
    put("short buffer: ");
    put_dec(MultiByteToWideChar(65001, 0, utf8, -1, w, 3));
    put_err();
    SetLastError(0);
    put(", invalid strict: ");
    put_dec(MultiByteToWideChar(65001, 8, "a\xff", 2, w, 32));
    put_err();
    put(", invalid lax: ");
    put_dec(MultiByteToWideChar(65001, 0, "a\xff", 2, w, 32));
    put(" ");
    put_hex(w[1]);
    line();
    {
        static const WCHAR lone[] = {'a', 0xD800, 'b'};
        SetLastError(0);
        put("lone surrogate: ");
        put_dec(WideCharToMultiByte(65001, 0, lone, 3, back, 32, 0, 0));
        put(" ");
        put_hex((u8)back[1]);
        put(", strict ");
        put_dec(WideCharToMultiByte(65001, 0x80, lone, 3, back, 32, 0, 0));
        put_err();
        s32 used = 0;
        SetLastError(0);
        put(", with used ");
        put_dec(WideCharToMultiByte(65001, 0, lone, 3, back, 32, 0, &used));
        put_err();
        line();
    }
    {
        u8 info[20];
        put("GetCPInfo(65001): ");
        put_dec(GetCPInfo(65001, info));
        put(" max ");
        put_dec(*(u32 *)info);
        put(" default ");
        put_hex(info[4]);
        put(", IsValidCodePage(65001) ");
        put_dec(IsValidCodePage(65001));
        line();
    }
}

// ---- 4. memory
static void memory_steps(void) {
    HANDLE heap = GetProcessHeap();
    u8 *p = HeapAlloc(heap, 8 /* HEAP_ZERO_MEMORY */, 13);
    int zero = 1;
    for (int i = 0; i < 13; i++) zero &= p[i] == 0, p[i] = (u8)(i + 1);
    put("HeapAlloc: zero ");
    put_bool(zero);
    put(", aligned ");
    put_bool(((u64)p & 15) == 0);
    put(", HeapSize ");
    put_dec((s64)HeapSize(heap, 0, p));
    line();
    p = HeapReAlloc(heap, 8, p, 100);
    int kept = 1;
    zero = 1;
    for (int i = 0; i < 13; i++) kept &= p[i] == (u8)(i + 1);
    for (int i = 13; i < 100; i++) zero &= p[i] == 0;
    put("HeapReAlloc: kept ");
    put_bool(kept);
    put(", rest zero ");
    put_bool(zero);
    put(", HeapSize ");
    put_dec((s64)HeapSize(heap, 0, p));
    u8 *q = HeapReAlloc(heap, 0x10 /* IN_PLACE_ONLY */, p, 40);
    put(", in place smaller ");
    put_bool(q == p);
    put(" ");
    put_dec((s64)HeapSize(heap, 0, q));
    put(", HeapFree ");
    put_dec(HeapFree(heap, 0, q));
    put(", HeapFree(NULL) ");
    put_dec(HeapFree(heap, 0, 0));
    line();
    {
        u32 info = 0;
        u64 got = 0;
        put("HeapQueryInformation: ");
        put_dec(HeapQueryInformation(heap, 0, &info, 4, &got));
        put(" ");
        put_dec(info);
        put(" ");
        put_dec((s64)got);
        line();
    }
    {
        u8 *l = LocalAlloc(0x40 /* LMEM_ZEROINIT */, 32), *g = GlobalAlloc(0, 32);
        put("LocalAlloc: zero ");
        put_bool(l[0] == 0 && l[31] == 0);
        put(", LocalFree ");
        put_hex((u64)LocalFree(l));
        put(", GlobalLock fixed ");
        put_bool(GlobalLock(g) == g);
        put(", GlobalFree ");
        put_hex((u64)GlobalFree(g));
        line();
    }
    {
        u8 si[48];
        GetSystemInfo(si);
        u32 page = *(u32 *)(si + 4);
        put("GetSystemInfo: arch ");
        put_dec(*(u16 *)si);
        put(", granularity ");
        put_hex(*(u32 *)(si + 40));
        put(", page divides it ");
        put_bool(page >= 4096 && 0x10000 % page == 0);
        put(", processors ");
        put_bool(*(u32 *)(si + 32) >= 1 && *(u64 *)(si + 24) != 0);
        u8 ni[48];
        GetNativeSystemInfo(ni);
        put(", native same ");
        int same = 1;
        for (int i = 0; i < 48; i++) same &= si[i] == ni[i];
        put_bool(same);
        line();
    }
    {
        u8 *r = VirtualAlloc(0, 0x100000, 0x2000 /* MEM_RESERVE */, 1 /* PAGE_NOACCESS */);
        MBI m;
        put("VirtualAlloc reserve: aligned ");
        put_bool(r && ((u64)r & 0xFFFF) == 0);
        VirtualQuery(r, &m, sizeof m);
        put(", state ");
        put_hex(m.state);
        put(" size ");
        put_hex(m.size);
        put(" type ");
        put_hex(m.type);
        put(" protect ");
        put_dec(m.protect);
        put(" allocation protect ");
        put_dec(m.allocation_protect);
        line();
        u8 *c = VirtualAlloc(r + 0x10000, 0x8000, 0x1000 /* MEM_COMMIT */, 4);
        put("VirtualAlloc commit: at ");
        put_bool(c == r + 0x10000);
        u64 got = VirtualQuery(r + 0x10004, &m, sizeof m);
        put(", query ");
        put_dec((s64)got);
        put(" base ");
        put_bool(m.base == (u64)c && m.allocation_base == (u64)r);
        put(" state ");
        put_hex(m.state);
        put(" size ");
        put_hex(m.size);
        put(" protect ");
        put_dec(m.protect);
        int zero = 1;
        for (int i = 0; i < 0x8000; i++) zero &= c[i] == 0;
        c[5] = 7;
        put(", zero ");
        put_bool(zero);
        VirtualQuery(r + 0x18000, &m, sizeof m);
        put(", after it ");
        put_hex(m.state);
        put(" ");
        put_hex(m.size);
        line();
        u32 old = 0;
        put("VirtualProtect: ");
        put_dec(VirtualProtect(c, 0x8000, 2 /* PAGE_READONLY */, &old));
        put(" old ");
        put_dec(old);
        VirtualQuery(c, &m, sizeof m);
        put(" now ");
        put_dec(m.protect);
        VirtualProtect(c, 0x8000, 4, &old);
        SetLastError(0);
        put(", on reserved ");
        put_dec(VirtualProtect(r, 0x4000, 4, &old));
        put_err();
        line();
        put("VirtualFree decommit: ");
        put_dec(VirtualFree(c, 0x8000, 0x4000));
        VirtualQuery(c, &m, sizeof m);
        put(" state ");
        put_hex(m.state);
        c = VirtualAlloc(c, 0x8000, 0x1000, 4);
        put(", commit again zero ");
        put_bool(c && c[5] == 0);
        SetLastError(0);
        put(", release with size ");
        put_dec(VirtualFree(r, 0x100000, 0x8000));
        put_err();
        put(", release ");
        put_dec(VirtualFree(r, 0, 0x8000));
        VirtualQuery(r, &m, sizeof m);
        put(" state ");
        put_hex(m.state);
        line();
        u8 *a = VirtualAlloc(0, 100, 0x3000, 4);
        VirtualQuery(a, &m, sizeof m);
        a[99] = 1;
        put("VirtualAlloc reserve+commit 100: ");
        put_bool(a != 0);
        put(", one page or more ");
        put_bool(m.size >= 4096 && m.size % 4096 == 0 && m.state == 0x1000);
        put(", release ");
        put_dec(VirtualFree(a, 0, 0x8000));
        SetLastError(0);
        put(", commit outside ");
        put_bool(VirtualAlloc((void *)0x10000, 0x4000, 0x1000, 4) == 0);
        put_err();
        line();
    }
    {
        u8 ex[64], st[56];
        u64 kb = 0;
        *(u32 *)ex = 64;
        put("GlobalMemoryStatusEx: ");
        put_dec(GlobalMemoryStatusEx(ex));
        u64 total = *(u64 *)(ex + 8), avail = *(u64 *)(ex + 16);
        put(", sane ");
        put_bool(total > avail && avail > 0 && *(u32 *)(ex + 4) <= 100 && *(u64 *)(ex + 40) == 0x7FFFFFFE0000ull);
        *(u32 *)ex = 60;
        SetLastError(0);
        put(", bad length ");
        put_dec(GlobalMemoryStatusEx(ex));
        put_err();
        GlobalMemoryStatus(st);
        put(", GlobalMemoryStatus length ");
        put_dec(*(u32 *)st);
        put(", installed ");
        put_bool(GetPhysicallyInstalledSystemMemory(&kb) && kb >= total / 1024);
        line();
    }
}

// ---- 5. locks
static CRITICAL_SECTION cs;
static SRWLOCK srw;
static CONDITION_VARIABLE cv;
static volatile u32 counter, ready, items, worker_saw;
static INIT_ONCE once;
static volatile u32 once_calls;

static u32 WINAPI try_cs(void *arg) { (void)arg; worker_saw = (u32)TryEnterCriticalSection(&cs); return 0; }
static u32 WINAPI try_srw(void *arg) { (void)arg; worker_saw = TryAcquireSRWLockExclusive(&srw); return 0; }

static u32 WINAPI add_cs(void *arg) {
    for (u32 i = 0; i < 100000; i++) { EnterCriticalSection(&cs); counter = counter + 1; LeaveCriticalSection(&cs); }
    return (u32)(u64)arg;
}

static u32 WINAPI add_srw(void *arg) {
    for (u32 i = 0; i < 100000; i++) { AcquireSRWLockExclusive(&srw); counter = counter + 1; ReleaseSRWLockExclusive(&srw); }
    return (u32)(u64)arg;
}

static u32 WINAPI producer(void *arg) {
    (void)arg;
    for (u32 i = 0; i < 1000; i++) {
        EnterCriticalSection(&cs);
        items++;
        WakeConditionVariable(&cv);
        LeaveCriticalSection(&cs);
    }
    return 0;
}

static s32 WINAPI once_fn(INIT_ONCE *o, void *param, void **ctx) {
    (void)o;
    once_calls++;
    *ctx = (void *)((u64)param << 4);
    return 1;
}

static void run2(u32(WINAPI *fn)(void *)) {
    HANDLE a = CreateThread(0, 0, fn, (void *)1, 0, 0), b = CreateThread(0, 0, fn, (void *)2, 0, 0);
    HANDLE both[2] = {a, b};
    WaitForMultipleObjects(2, both, 1, 0xFFFFFFFF);
    CloseHandle(a);
    CloseHandle(b);
}

static void run1(u32(WINAPI *fn)(void *)) {
    HANDLE t = CreateThread(0, 0, fn, 0, 0, 0);
    WaitForSingleObject(t, 0xFFFFFFFF);
    CloseHandle(t);
}

static void lock_steps(void) {
    InitializeCriticalSectionAndSpinCount(&cs, 4000);
    put("critical section: try ");
    put_dec(TryEnterCriticalSection(&cs));
    put(", again ");
    put_dec(TryEnterCriticalSection(&cs));
    EnterCriticalSection(&cs);
    put(", recursion ");
    put_dec(cs.recursion);
    put(", owner ");
    put_bool((u64)cs.owner == GetCurrentThreadId());
    run1(try_cs);
    put(", other thread try ");
    put_dec(worker_saw);
    LeaveCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    put(", after leave recursion ");
    put_dec(cs.recursion);
    put(" owner ");
    put_hex((u64)cs.owner);
    run1(try_cs);
    put(", other thread try now ");
    put_dec(worker_saw);
    line();
    DeleteCriticalSection(&cs);
    InitializeCriticalSection(&cs);
    counter = 0;
    run2(add_cs);
    put("critical section, two threads: ");
    put_dec(counter);
    put(", spin count was ");
    put_dec(SetCriticalSectionSpinCount(&cs, 100) & 0xFFFFFF);
    DeleteCriticalSection(&cs);
    put(", Ex ");
    put_dec(InitializeCriticalSectionEx(&cs, 10, 0));
    line();

    InitializeSRWLock(&srw);
    AcquireSRWLockShared(&srw);
    AcquireSRWLockShared(&srw);
    run1(try_srw);
    put("SRW: shared twice, other try exclusive ");
    put_dec(worker_saw);
    ReleaseSRWLockShared(&srw);
    ReleaseSRWLockShared(&srw);
    put(", released, own try ");
    put_dec(TryAcquireSRWLockExclusive(&srw));
    put(", again ");
    put_dec(TryAcquireSRWLockExclusive(&srw));
    ReleaseSRWLockExclusive(&srw);
    counter = 0;
    run2(add_srw);
    put(", two threads ");
    put_dec(counter);
    line();

    InitializeConditionVariable(&cv);
    items = 0;
    {
        HANDLE t = CreateThread(0, 0, producer, 0, 0, 0);
        u32 taken = 0, waits_ok = 1;
        EnterCriticalSection(&cs);
        while (taken < 1000) {
            while (!items) waits_ok &= SleepConditionVariableCS(&cv, &cs, 0xFFFFFFFF) != 0;
            items--;
            taken++;
        }
        SetLastError(0);
        s32 r = SleepConditionVariableCS(&cv, &cs, 10);
        put("condition variable: taken ");
        put_dec(taken);
        put(", waits ");
        put_bool((int)waits_ok);
        put(", timeout ");
        put_dec(r);
        put_err();
        put(", still owner ");
        put_bool((u64)cs.owner == GetCurrentThreadId() && cs.recursion == 1);
        LeaveCriticalSection(&cs);
        WakeAllConditionVariable(&cv);
        WaitForSingleObject(t, 0xFFFFFFFF);
        CloseHandle(t);
        line();
    }
    {
        void *c1 = 0, *c2 = 0;
        s32 a = InitOnceExecuteOnce(&once, once_fn, (void *)0x5, &c1);
        s32 b = InitOnceExecuteOnce(&once, once_fn, (void *)0x6, &c2);
        put("InitOnceExecuteOnce: ");
        put_dec(a);
        put(" ");
        put_dec(b);
        put(", calls ");
        put_dec(once_calls);
        put(", context ");
        put_hex((u64)c1);
        put(" ");
        put_hex((u64)c2);
        line();
    }
}

// ---- 6. kernel objects and waits
static HANDLE ev_wait;
static volatile u32 waited;
static u32 WINAPI wait_ev(void *arg) { (void)arg; waited = WaitForSingleObjectEx(ev_wait, 5000, 0); return 7; }

static void object_steps(void) {
    static const WCHAR name[] = {'w', '3', 'r', 't', '-', 'e', 'v', 0};
    SetLastError(5);
    HANDLE m = CreateEventW(0, 1, 0, 0);
    put("CreateEventW manual: ");
    put_bool(m != 0);
    put_err();
    put(", wait ");
    put_hex(WaitForSingleObject(m, 0));
    SetEvent(m);
    put(", set ");
    put_hex(WaitForSingleObject(m, 0));
    put(" ");
    put_hex(WaitForSingleObject(m, 0));
    ResetEvent(m);
    put(", reset ");
    put_hex(WaitForSingleObject(m, 0));
    line();
    HANDLE a = CreateEventA(0, 0, 1, 0);
    put("CreateEventA auto, signaled: ");
    put_hex(WaitForSingleObject(a, 0));
    put(" ");
    put_hex(WaitForSingleObject(a, 0));
    line();
    {
        HANDLE n1 = CreateEventW(0, 0, 0, name);
        u32 e1 = GetLastError();
        HANDLE n2 = CreateEventW(0, 0, 0, name);
        u32 e2 = GetLastError();
        SetEvent(n2);
        put("named event: errors ");
        put_dec(e1);
        put(" ");
        put_dec(e2);
        put(", other handle ");
        put_bool(n1 != n2);
        put(", same object ");
        put_hex(WaitForSingleObject(n1, 0));
        SetLastError(0);
        HANDLE clash = CreateMutexA(0, 0, "w3rt-ev");
        put(", mutex of that name ");
        put_hex((u64)clash);
        put_err();
        CloseHandle(n1);
        CloseHandle(n2);
        line();
    }
    {
        HANDLE mx = CreateMutexA(0, 1, 0);
        put("mutex owned: wait ");
        put_hex(WaitForSingleObject(mx, 0));
        put(", release ");
        put_dec(ReleaseMutex(mx));
        put(" ");
        put_dec(ReleaseMutex(mx));
        SetLastError(0);
        put(" ");
        put_dec(ReleaseMutex(mx));
        put_err();
        line();
        CloseHandle(mx);
    }
    {
        static const WCHAR sname[] = {'w', '3', 'r', 't', '-', 's', 'e', 'm', 0};
        HANDLE s = CreateSemaphoreW(0, 1, 2, sname);
        s32 prev = -1;
        put("semaphore: release ");
        put_dec(ReleaseSemaphore(s, 1, &prev));
        put(" prev ");
        put_dec(prev);
        SetLastError(0);
        put(", over max ");
        put_dec(ReleaseSemaphore(s, 1, &prev));
        put_err();
        put(", waits ");
        put_hex(WaitForSingleObject(s, 0));
        put(" ");
        put_hex(WaitForSingleObject(s, 0));
        put(" ");
        put_hex(WaitForSingleObject(s, 0));
        SetLastError(0);
        HANDLE s2 = CreateSemaphoreA(0, 0, 1, "w3rt-sem");
        put(", by name ");
        put_dec(GetLastError());
        ReleaseSemaphore(s2, 1, 0);
        put(" ");
        put_hex(WaitForSingleObject(s, 0));
        SetLastError(0);
        put(", bad max ");
        put_hex((u64)CreateSemaphoreW(0, 3, 2, 0));
        put_err();
        CloseHandle(s);
        CloseHandle(s2);
        line();
    }
    {
        HANDLE e0 = CreateEventW(0, 1, 0, 0), e1 = CreateEventW(0, 1, 1, 0);
        HANDLE hs[2] = {e0, e1};
        put("WaitForMultipleObjects: any ");
        put_hex(WaitForMultipleObjects(2, hs, 0, 0));
        put(", all ");
        put_hex(WaitForMultipleObjects(2, hs, 1, 0));
        SetEvent(e0);
        put(", all set ");
        put_hex(WaitForMultipleObjectsEx(2, hs, 1, 0, 0));
        put(", any first ");
        put_hex(WaitForMultipleObjects(2, hs, 0, 0));
        line();
        ResetEvent(e0);
        ev_wait = e0;
        HANDLE t = CreateThread(0, 0, wait_ev, 0, 0, 0);
        HANDLE ht[2] = {t, e1};
        ResetEvent(e1);
        Sleep(20);
        SetEvent(e0);
        put("wait for a thread: ");
        put_hex(WaitForMultipleObjects(2, ht, 0, 5000));
        put(", it waited ");
        put_hex(waited);
        u32 code = 0;
        GetExitCodeThread(t, &code);
        put(", exit ");
        put_dec(code);
        CloseHandle(t);
        CloseHandle(e1);
        SetLastError(0);
        put(", closed handle ");
        put_hex(WaitForSingleObject(e1, 0));
        put_err();
        SetLastError(0);
        put(", close again ");
        put_dec(CloseHandle(e1));
        put_err();
        CloseHandle(e0);
        line();
    }
    {
        static __declspec(align(16)) u64 head[2];
        static __declspec(align(16)) u64 entries[3][2];
        InitializeSListHead(head);
        void *r0 = InterlockedPushEntrySList(head, entries[0]);
        void *r1 = InterlockedPushEntrySList(head, entries[1]);
        void *r2 = InterlockedPushEntrySList(head, entries[2]);
        put("SList: previous ");
        put_bool(r0 == 0 && r1 == entries[0] && r2 == entries[1]);
        put(", depth ");
        put_dec(head[0] & 0xFFFF);
        put(", first ");
        put_bool((head[1] & ~0xFull) == (u64)entries[2]);
        put(", chain ");
        put_bool(entries[2][0] == (u64)entries[1] && entries[1][0] == (u64)entries[0] && entries[0][0] == 0);
        line();
    }
}

// ---- 7. threads
static u32 WINAPI idle(void *arg) { return (u32)(u64)arg; }

static void thread_steps(void) {
    u32 tid = 0, code = 0;
    HANDLE t = CreateThread(0, 0x10000, idle, (void *)9, 4 /* CREATE_SUSPENDED */, &tid);
    GetExitCodeThread(t, &code);
    put("suspended thread: exit code ");
    put_dec(code);
    put(", GetThreadId ");
    put_bool(GetThreadId(t) == tid);
    put(", priority ");
    put_dec(SetThreadPriority(t, 2));
    put(" ");
    put_dec(GetThreadPriority(t));
    SetLastError(0);
    put(", bad priority ");
    put_dec(SetThreadPriority(t, 7));
    put_err();
    put(", resume ");
    put_dec(ResumeThread(t));
    WaitForSingleObject(t, 0xFFFFFFFF);
    put(" ");
    put_dec(ResumeThread(t));
    GetExitCodeThread(t, &code);
    put(", exit ");
    put_dec(code);
    CloseHandle(t);
    line();
    u64 pm = 0, sm = 0;
    put("own thread: priority ");
    put_dec(GetThreadPriority(GetCurrentThread()));
    SetThreadPriority(GetCurrentThread(), -1);
    put(" ");
    put_dec(GetThreadPriority(GetCurrentThread()));
    SetThreadPriority(GetCurrentThread(), 0);
    put(", affinity ");
    put_bool(GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm) && pm == sm && pm);
    put(" ");
    put_bool(SetThreadAffinityMask(GetCurrentThread(), pm) == pm);
    static const WCHAR desc[] = {'w', 'i', 'n', ' ', 'm', 'a', 'i', 'n', 0};
    put(", SetThreadDescription ");
    put_hex((u32)SetThreadDescription(GetCurrentThread(), desc));
    line();
}

// What the window procedure saw: the order of the creation and destruction messages, and the
// lpCreateParams that WM_NCCREATE and WM_CREATE carry in their CREATESTRUCTW.
static char seen[64];
static u32 nseen;
static void *create_param;
static s32 created_x, created_cx;
static void note(char c) { if (nseen < sizeof seen - 1) seen[nseen++] = c; }

static s64 WINAPI test_wndproc(void *hwnd, u32 msg, s64 wp, s64 lp) {
    switch (msg) {
    case 0x0081:                                   // WM_NCCREATE: lParam is a CREATESTRUCTW
        note('N');
        create_param = lp ? *(void **)lp : (void *)1;
        created_x = lp ? *(s32 *)((u8 *)lp + 44) : -1;
        created_cx = lp ? *(s32 *)((u8 *)lp + 36) : -1;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case 0x0001: note(lp && *(void **)lp == create_param ? 'C' : 'c'); return 0;   // WM_CREATE
    case 0x0002: note('D'); return 0;              // WM_DESTROY
    case 0x0082: note('X'); return 0;              // WM_NCDESTROY
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static s64 WINAPI refuse_wndproc(void *hwnd, u32 msg, s64 wp, s64 lp) {
    if (msg == 0x0081) { note('n'); return 0; }    // WM_NCCREATE refused: the window is not made
    if (msg == 0x0082) note('x');
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void put_msg(s32 got, const WINMSG *m) {
    put(" "); put_dec(got);
    if (got) { put(" "); put_hex(m->message); put(" "); put_dec(m->wParam); }
}

static void put_rect(const WINRECT *r) {
    put(" "); put_dec(r->left); put(" "); put_dec(r->top); put(" "); put_dec(r->right); put(" "); put_dec(r->bottom);
}

// ---- 8. window and message queue (user32)
static void window_steps(void) {
    static const WCHAR cls[] = {'w', '3', 'w', 'i', 'n', 't', 'e', 's', 't', 0};
    static const WCHAR cls2[] = {'w', '3', 'r', 'e', 'f', 'u', 's', 'e', 0};
    static int param;
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = test_wndproc;
    wc.lpszClassName = cls;
    u16 atom = RegisterClassExW(&wc);
    put("RegisterClassExW: ");
    put_bool(atom != 0);
    line();
    void *hwnd = CreateWindowExW(0, cls, cls, 0x00cf0000u, 10, 20, 640, 480, 0, 0, 0, &param);
    put("CreateWindowExW: ");
    put_bool(hwnd != 0);
    put(", lpCreateParams ");
    put_bool(create_param == &param);
    put(", x "); put_dec(created_x); put(", cx "); put_dec(created_cx);
    put(", messages "); seen[nseen] = 0; put(seen);
    line();
    WINRECT rc = {0, 0, 0, 0};
    put("GetWindowRect: ");
    put_bool(GetWindowRect(hwnd, &rc));
    put_rect(&rc);
    line();
    put("GetClientRect: ");
    put_bool(GetClientRect(hwnd, &rc));
    put_rect(&rc);
    line();
    WINRECT ar = {0, 0, 640, 480};
    put("AdjustWindowRect: overlapped");
    AdjustWindowRect(&ar, 0x00cf0000u, 0);
    put_rect(&ar);
    WINRECT pr = {0, 0, 640, 480};
    put(", popup");
    AdjustWindowRect(&pr, 0x80000000u, 0);
    put_rect(&pr);
    WINRECT mr = {0, 0, 640, 480};
    put(", overlapped with menu");
    AdjustWindowRect(&mr, 0x00cf0000u, 1);
    put_rect(&mr);
    line();
    WINMSG msg;
    // What the system queued for the new window before the program posts anything
    put("PeekMessage after CreateWindowExW:");
    for (int k = 0; k < 8 && PeekMessageW(&msg, 0, 0, 0, 1); k++) { put(" "); put_hex(msg.message); }
    line();
    const u32 user = 0x0400u + 7u;
    put("PostMessage: ");
    put_bool(PostMessageW(hwnd, user, 11, 22));
    line();
    put("PeekMessage posted: ");
    put_bool(PeekMessageW(&msg, 0, 0, 0, 1) && msg.message == user && msg.wParam == 11 && msg.lParam == 22);
    line();
    // WM_QUIT: is it held back by a posted message that the filter leaves out, and does a range or a
    // window filter keep it out?
    PostMessageW(hwnd, user, 1, 0);
    PostQuitMessage(3);
    put("PostQuitMessage: range filter");
    put_msg(PeekMessageW(&msg, 0, user + 1, user + 1, 1), &msg);
    put(", window filter");
    put_msg(PeekMessageW(&msg, hwnd, 0, 0, 1), &msg);
    put(", again");
    put_msg(PeekMessageW(&msg, hwnd, 0, 0, 1), &msg);
    put(", unfiltered");
    put_msg(PeekMessageW(&msg, 0, 0, 0, 1), &msg);
    line();
    put("GetSystemMetrics screen: ");
    put_bool(GetSystemMetrics(0) > 0 && GetSystemMetrics(1) > 0);
    put(", buttons swapped "); put_dec(GetSystemMetrics(23));
    put(", monitors "); put_bool(GetSystemMetrics(80) >= 1);
    line();
    put("GetDesktopWindow: ");
    put_bool(GetDesktopWindow() != 0);
    line();
    nseen = 0;
    put("DestroyWindow: ");
    put_bool(DestroyWindow(hwnd));
    put(", messages "); seen[nseen] = 0; put(seen);
    SetLastError(0);
    put(", then GetClientRect ");
    put_dec(GetClientRect(hwnd, &rc));
    put_err();
    line();
    WNDCLASSEXW wr = {0};
    wr.cbSize = sizeof wr;
    wr.lpfnWndProc = refuse_wndproc;
    wr.lpszClassName = cls2;
    RegisterClassExW(&wr);
    nseen = 0;
    put("WM_NCCREATE refused: CreateWindowExW ");
    put_bool(CreateWindowExW(0, cls2, cls2, 0x00cf0000u, 0, 0, 100, 100, 0, 0, 0, 0) == 0);
    put(", messages "); seen[nseen] = 0; put(seen);
    line();
}

// ---- 9. files, all inside a new folder of the temporary folder, which is the current folder meanwhile
#define W(s) ((const WCHAR *)L##s)
#define GR 0x80000000u
#define GW 0x40000000u
#define NONE ((HANDLE)(s64)-1)
#define EACH(n, array) for (u32 n = 0; n < sizeof(array) / sizeof *(array); n++)

static WCHAR base[300];       // the folder, without "\" at the end
static u32 base_len;

// Path text without the folder's name, which is different on every machine: <T>
static void put_w(const WCHAR *s) {
    u32 i = 0;
    while (i < base_len && s[i] == base[i]) i++;
    if (i == base_len) { put("<T>"); s += i; }
    for (; *s; s++) {
        char c[2] = {(char)*s, 0};
        if (*s < 128) put(c); else { put("{"); put_hex(*s); put("}"); }
    }
}
static const WCHAR *in_base(const WCHAR *prefix, const WCHAR *tail, int slashes) {  // prefix + base + tail
    static WCHAR t[700];
    WCHAR *p = t;
    while (*prefix) *p++ = *prefix++;
    for (u32 i = 0; i < base_len; i++) *p++ = slashes && base[i] == '\\' ? '/' : base[i];
    while (*tail) *p++ = *tail++;
    *p = 0;
    return t;
}
static void put_ok(s32 r) { put_dec(r); if (!r) put_err(); }
static HANDLE open_(const WCHAR *name, u32 access, u32 share, u32 how, u32 flags) {
    SetLastError(77);
    return CreateFileW(name, access, share, 0, how, flags, 0);
}
static void put_open(HANDLE h) { put(h == NONE ? "no" : "yes"); put_err(); if (h != NONE) CloseHandle(h); }
static void make(const WCHAR *name, const char *text) {
    u32 n = 0, k = 0;
    HANDLE h = CreateFileW(name, GW, 0, 0, 2, 0x80, 0);
    while (text[k]) k++;
    if (h == NONE || !WriteFile(h, text, k, &n, 0) || n != k) { put("cannot make "); put_w(name); put_err(); line(); }
    if (h != NONE) CloseHandle(h);
}
static void put_file(const WCHAR *name) {  // the contents
    u8 b[64];
    u32 n = 0;
    HANDLE h = CreateFileW(name, GR, 7, 0, 3, 0, 0);
    if (h == NONE) { put("none"); put_err(); return; }
    ReadFile(h, b, 63, &n, 0);
    b[n] = 0;
    put("'"); put((char *)b); put("'");
    CloseHandle(h);
}
static void put_attributes(u32 a) { if (a == 0xffffffff) { put("none"); put_err(); } else put_hex(a & ~0x2000u); }  // not NOT_CONTENT_INDEXED

static void path_steps(void) {
    static const WCHAR *const abs_[] = {W("c:\\a\\.\\b\\..\\c"), W("C:/a//b/"), W("c:\\..\\..\\x"), W("c:\\a\\x. . "), W("c:\\a.\\b"), W("c:\\a \\b"),
                                        W("c:\\a\\.."), W("c:\\a\\."), W("c:\\"), W("\\\\?\\C:\\a\\..\\b"), W("//?/C:/a/../b"), W("\\\\.\\C:\\a/b"),
                                        W("\\\\server\\share\\a\\..\\b"), W("nul"), W("c:\\a\\...\\b"), W("c:\\a\\*."), W("C:\\a\\nul.txt")};
    static const WCHAR *const rel[] = {W("f"), W("sub\\..\\g.txt"), W(".\\sub/"), W("."), W(".."), W("..\\")};
    WCHAR b[400], *part;
    char a[400];
    EACH(i, abs_) {
        SetLastError(0);
        u32 n = GetFullPathNameW(abs_[i], 400, b, &part);
        put("GetFullPathNameW "); put_w(abs_[i]); put(" -> "); put_dec(n); put(" "); put_w(n ? b : W("")); put(" part ");
        if (part) put_w(part); else put("none");
        put_err();
        line();
    }
    put("relative:");
    EACH(i, rel) {
        GetFullPathNameW(rel[i], 400, b, 0);
        put(" ");
        if (i < 4) put_w(b);  // ".." is the temporary folder, whose name is the machine's
        else { u64 n = wlen(b); put(n < base_len && (b[n - 1] == '\\') == (i == 5) ? "up" : "FAIL"); }
    }
    line();
    SetLastError(0);
    put("GetFullPathNameW sizes: small "); put_dec(GetFullPathNameW(W("c:\\abc"), 6, b, 0)); put(", exact "); put_dec(GetFullPathNameW(W("c:\\abc"), 7, b, 0));
    put(", empty "); put_dec(GetFullPathNameW(W(""), 400, b, 0)); put_err();
    char *pa;
    put(", A "); put_dec(GetFullPathNameA("c:/x/y.z", 400, a, &pa)); put(" "); put(a); put(" "); put(pa);
    line();
    u32 n = GetCurrentDirectoryW(0, 0);
    put("current folder: needs one more "); put_bool(n == base_len + 1); put(", is "); GetCurrentDirectoryW(400, b); put_w(b);
    put(", A same length "); put_bool(GetCurrentDirectoryA(400, a) == base_len);
    SetLastError(0);
    put(", missing "); put_ok(SetCurrentDirectoryW(W("nodir"))); put(", under missing "); put_ok(SetCurrentDirectoryW(W("nodir\\x")));
    put(", a file "); put_ok(SetCurrentDirectoryW(W("a.txt"))); put(", sub\\ "); put_ok(SetCurrentDirectoryW(W("sub\\")));
    GetCurrentDirectoryW(400, b); put(" "); put_w(b); put(", .. "); put_ok(SetCurrentDirectoryA("..")); GetCurrentDirectoryW(400, b); put(" "); put_w(b);
    line();
    n = GetTempPathW(0, 0);
    put("GetTempPathW: needs one more "); put_bool(GetTempPathW(400, b) == n - 1); put(", ends in \\ "); put_bool(b[n - 2] == '\\');
    put(", A same length "); put_bool(GetTempPathA(400, a) == n - 1);
    line();
}

static void open_steps(void) {
    static const WCHAR *const forms[] = {W("A.TXT"), W(".\\sub/../a.txt"), W("a.txt. "), W("a.txt\\"), W("sub\\a.txt"), W("nodir\\a.txt"), W("a.txt\\x"), W("a?.txt"),
                                         W("a|b"), W(""), W("sub"), W("Q:\\a.txt"), W("\\\\.\\w3nodevice"), W("nul")};
    EACH(i, forms) {
        put("open "); put_w(forms[i]); put(": ");
        put_open(open_(forms[i], GR, 1, 3, 0));
        line();
    }
    put("\\\\?\\ as it is "); put_open(open_(in_base(W("\\\\?\\"), W("\\a.txt"), 0), GR, 1, 3, 0));
    put(", with / inside "); put_open(open_(in_base(W("\\\\?\\"), W("/a.txt"), 0), GR, 1, 3, 0));
    put(", with .. "); put_open(open_(in_base(W("\\\\?\\"), W("\\sub\\..\\a.txt"), 0), GR, 1, 3, 0));
    put(", //?/ "); put_open(open_(in_base(W("//?/"), W("/a.txt"), 1), GR, 1, 3, 0));
    put(", //?/ with .. "); put_open(open_(in_base(W("//?/"), W("/sub/../a.txt"), 1), GR, 1, 3, 0));
    line();
    for (u32 how = 0; how <= 6; how++) {
        DeleteFileW(W("new.txt"));
        put("disposition "); put_dec(how); put(": missing "); put_open(open_(W("new.txt"), GR | GW, 0, how, 0x80));
        make(W("new.txt"), "old");
        put(", existing "); put_open(open_(W("new.txt"), GR | GW, 0, how, 0x80));
        put(" "); put_file(W("new.txt"));
        line();
    }
    put("truncate without write "); put_open(open_(W("new.txt"), GR, 0, 5, 0));
    put(", create under missing "); put_open(open_(W("nodir\\n"), GW, 0, 2, 0)); put(" "); put_open(open_(W("nodir\\n"), GW, 0, 1, 0));
    put(", create over a folder "); put_open(open_(W("sub"), GW, 0, 2, 0)); put(" "); put_open(open_(W("sub"), GW, 0, 1, 0));
    put(", create x\\ "); put_open(open_(W("x\\"), GW, 0, 2, 0));
    line();
    put("folder with backup semantics "); put_open(open_(W("sub"), 0x80, 7, 3, 0x02000000));
    put(", CreateFileA "); put_open(CreateFileA("a.txt", GR, 1, 0, 3, 0, 0)); put(", CreateFile2 "); put_open(CreateFile2(W("a.txt"), GR, 1, 3, 0));
    line();
    static const u32 pairs[][4] = {{GR, 1, GR, 1}, {GR, 1, GR, 0}, {GR, 1, GW, 1}, {GR, 3, GW, 3}, {GR, 3, GW, 1}, {GW, 1, GR, 1}, {GW, 1, GR, 3}, {GW, 0, 0x80, 0}, {0, 0, GW, 0}, {GR, 1, 0x10000, 7}, {GR, 5, 0x10000, 7}};
    put("sharing:");
    EACH(i, pairs) {
        HANDLE a = open_(W("a.txt"), pairs[i][0], pairs[i][1], 3, 0);
        put(" "); put_open(open_(W("a.txt"), pairs[i][2], pairs[i][3], 3, 0));
        CloseHandle(a);
    }
    line();
    HANDLE h = open_(W("a.txt"), GR, 1, 3, 0);
    SetLastError(0);
    put("open without delete sharing: delete "); put_ok(DeleteFileW(W("a.txt"))); put(", move "); put_ok(MoveFileExW(W("a.txt"), W("m.txt"), 0));
    put(", copy over "); put_ok(CopyFileW(W("new.txt"), W("a.txt"), 0)); put(", move over "); put_ok(MoveFileExW(W("new.txt"), W("a.txt"), 1));
    put(", copy from "); put_ok(CopyFileW(W("a.txt"), W("c.txt"), 0));
    CloseHandle(h);
    line();
    h = open_(W("gone.txt"), GW | 0x10000, 7, 2, 0);
    u8 yes = 1;
    put("FileDispositionInfo "); put_ok(SetFileInformationByHandle(h, 4, &yes, 1)); CloseHandle(h); put(", after close "); put_attributes(GetFileAttributesW(W("gone.txt")));
    h = open_(W("gone.txt"), GW, 7, 2, 0);
    put(", without DELETE "); put_ok(SetFileInformationByHandle(h, 4, &yes, 1)); CloseHandle(h);
    h = open_(W("gone.txt"), GW, 7, 3, 0x04000000); CloseHandle(h);
    put(", FILE_FLAG_DELETE_ON_CLOSE "); put_attributes(GetFileAttributesW(W("gone.txt")));
    line();
}

static void transfer_steps(void) {
    u8 b[32];
    u32 n = 9, high = 9;
    s64 at = -1;
    HANDLE h = open_(W("t.bin"), GR | GW, 0, 2, 0x80);
    put("write "); put_dec(WriteFile(h, "0123456789", 10, &n, 0)); put(" "); put_dec(n);
    put(", seek "); put_dec(SetFilePointerEx(h, -3, &at, 2)); put(" "); put_dec(at);
    put(", read "); put_dec(ReadFile(h, b, 8, &n, 0)); put(" "); put_dec(n); put(", at the end "); put_dec(ReadFile(h, b, 8, &n, 0)); put(" "); put_dec(n);
    SetLastError(0);
    put(", negative "); put_ok(SetFilePointerEx(h, -11, 0, 2)); put(", bad origin "); put_ok(SetFilePointerEx(h, 0, 0, 3));
    SetFilePointerEx(h, 0, &at, 1); put(", still at "); put_dec(at);
    put(", past the end "); put_dec(SetFilePointerEx(h, 20, 0, 0)); put(" read "); put_dec(ReadFile(h, b, 8, &n, 0)); put(" "); put_dec(n);
    GetFileSizeEx(h, &at); put(", size "); put_dec(at);
    line();
    put("SetFilePointer "); put_dec(SetFilePointer(h, 4, 0, 0)); SetLastError(0); put(", negative "); put_hex(SetFilePointer(h, -1, 0, 0)); put_err();
    s32 hi = 1;
    put(", 4 GB "); put_dec(SetFilePointer(h, 5, &hi, 0)); put(" "); put_dec(hi); SetFilePointerEx(h, 4, 0, 0);
    put(", SetEndOfFile "); put_dec(SetEndOfFile(h)); put(" "); put_dec(GetFileSize(h, &high)); put(" "); put_dec(high);
    SetFilePointerEx(h, 8, 0, 0); SetEndOfFile(h); SetFilePointerEx(h, 0, 0, 0); ReadFile(h, b, 32, &n, 0);
    put(", grown "); put_dec(n); put(" zero "); put_bool(n == 8 && b[3] == '3' && !b[4] && !b[7]);
    at = 6; put(", FileEndOfFileInfo "); put_ok(SetFileInformationByHandle(h, 6, &at, 8)); put(" "); put_dec(GetFileSize(h, 0));
    CloseHandle(h);
    line();
    make(W("t.bin"), "0123456789");
    h = open_(W("t.bin"), GR, 1, 3, 0);
    SetLastError(0);
    put("read only: write "); put_ok(WriteFile(h, b, 1, &n, 0)); put(", SetEndOfFile "); put_ok(SetEndOfFile(h)); put(", flush "); put_ok(FlushFileBuffers(h)); CloseHandle(h);
    h = open_(W("t.bin"), GW, 1, 3, 0);
    put(", write only: read "); put_ok(ReadFile(h, b, 1, &n, 0)); CloseHandle(h);
    h = open_(W("t.bin"), 4, 1, 4, 0);
    SetFilePointerEx(h, 2, 0, 0);
    put(", append only "); put_ok(WriteFile(h, "A", 1, &n, 0)); CloseHandle(h); put(" "); put_file(W("t.bin"));
    put(", closed handle "); put_ok(ReadFile(h, b, 1, &n, 0));
    line();
}

// An operation with an OVERLAPPED: Windows may end it at once or later, so the outcome is read the
// same way in both cases: the error, or the status once the event is set.
static void put_overlapped(const char *what, s32 r, OVERLAPPED *o, HANDLE e, u32 n) {
    u32 err = r ? 0 : GetLastError();
    put(what);
    if (r || err == 997) {
        put_hex(WaitForSingleObject(e, 5000)); put(" status "); put_hex((u32)o->status); put(" count "); put_dec((s64)o->count);
        if (r) n = n == (u32)o->count ? 0 : 1; else n = 0;
        if (n) put(" FAIL count");
    } else if (err == 38) put("0x0 status 0xc0000011 count 0");  // the end of the file, found at once
    else { put("err "); put_dec(err); }
}

static void overlapped_steps(void) {
    u8 b[32];
    u32 n;
    s64 at;
    HANDLE e = CreateEventW(0, 1, 0, 0);
    for (int async = 0; async < 2; async++) {
        make(W("o.bin"), "abcdefghij");
        HANDLE h = open_(W("o.bin"), GR | GW, 3, 3, async ? 0x40000000 : 0);
        OVERLAPPED o = {0};
        o.event = e;
        put(async ? "overlapped handle: " : "OVERLAPPED on a plain handle: ");
        o.offset = 4; SetEvent(e);
        s32 r = ReadFile(h, b, 3, &n, &o);
        put_overlapped("read ", r, &o, e, n); put(" "); put_bool(b[0] == 'e' && b[2] == 'g');
        o.offset = 8; r = ReadFile(h, b, 8, &n, &o); put_overlapped(", across the end ", r, &o, e, n);
        o.offset = 10; r = ReadFile(h, b, 8, &n, &o); put_overlapped(", at the end ", r, &o, e, n);
        o.offset = 50; r = ReadFile(h, b, 8, &n, &o); put_overlapped(", past it ", r, &o, e, n);
        line();
        put("  ");
        o.offset = 2; r = WriteFile(h, "XY", 2, &n, &o); put_overlapped("write ", r, &o, e, n);
        o.offset = 12; r = WriteFile(h, "Z", 1, &n, &o); put_overlapped(", past the end ", r, &o, e, n);
        o.offset = o.offset_high = 0xffffffff; r = WriteFile(h, "!", 1, &n, &o); put_overlapped(", offset -1 ", r, &o, e, n);
        GetFileSizeEx(h, &at); put(", size "); put_dec(at);
        o.event = 0; o.offset = 0; o.offset_high = 1; r = ReadFile(h, b, 1, 0, &o); put(", offset 4 GB "); put_bool(!r && (GetLastError() == 38 || GetLastError() == 997));
        Sleep(20);
        SetLastError(0);
        if (async) { put(", NULL "); put_ok(ReadFile(h, b, 1, &n, 0)); }
        else { o.offset = 1; o.offset_high = 0; ReadFile(h, b, 2, &n, &o); SetFilePointerEx(h, 0, &at, 1); put(", position after a read "); put_dec(at); }
        CloseHandle(h);
        h = open_(W("o.bin"), GR, 1, 3, 0); ReadFile(h, b, 32, &n, 0); CloseHandle(h);
        put(", file "); put_dec(n); put(" ");
        for (u32 i = 0; i < n; i++) { char c[2] = {b[i] ? (char)b[i] : '0', 0}; put(c); }
        line();
    }
    CloseHandle(e);
}

static void find_steps(void) {
    static const WCHAR *const names[] = {W("f\\b.txt"), W("f\\A.TXT"), W("f\\c.dat"), W("f\\_x"), W("f\\noext"), W("f\\two.dots.txt"), W("f\\za\x017c\x00f3.txt"), W("f\\Z1")};
    static const WCHAR *const patterns[] = {W("f\\*"), W("f\\*.*"), W("f\\*.txt"), W("f\\?.*"), W("f\\*."), W("f\\???????"), W("f\\a.txt"), W("F\\*.DAT"), W("f/b*"),
                                            W("f\\q*"), W("f\\"), W("f"), W("nodir\\*"), W("nodir\\f"), W("f\\q"), W("f\\c.dat\\*"), W("f\\*t.*"), W("f\\a?.txt")};
    static FINDW d;
    static FINDA da;
    CreateDirectoryW(W("f"), 0);
    CreateDirectoryW(W("f\\m.dir"), 0);
    EACH(i, names) make(names[i], "12345");
    EACH(i, patterns) {
        put("find "); put_w(patterns[i]); put(":");
        SetLastError(0);
        HANDLE h = FindFirstFileW(patterns[i], &d);
        if (h == NONE) { put_err(); line(); continue; }
        do {
            put(" "); put_w(d.name);
            if (d.d.attributes & 0x10) put("/");
            else if (d.d.size_low != 5 || d.d.size_high) put("=FAIL");
        } while (FindNextFileW(h, &d));
        put_err(); put(" "); put_dec(FindClose(h));
        line();
    }
    HANDLE h = FindFirstFileA("f\\c*", &da);
    put("A: "); put(da.name); put(", next "); SetLastError(0); put_ok(FindNextFileA(h, &da)); FindClose(h);
    SetLastError(0); put(", closed "); put_ok(FindNextFileW(NONE, &d)); put(" "); put_ok(FindClose(NONE));
    h = FindFirstFileExW(W("f\\*"), 1, &d, 0, 0, 2); put(", Ex basic "); put_w(d.name); put_bool(h != NONE && !d.short_name[0]); FindClose(h);
    line();
}

static void name_steps(void) {
    FILEDATA d, d2;
    BYHANDLE bh;
    FILETIME t[3], now;
    SetLastError(0);
    put("attributes: file "); put_attributes(GetFileAttributesW(W("a.txt"))); put(", folder "); put_attributes(GetFileAttributesW(W("sub"))); put(" "); put_attributes(GetFileAttributesW(W("sub\\")));
    put(", missing "); put_attributes(GetFileAttributesW(W("q"))); put(" "); put_attributes(GetFileAttributesW(W("nodir\\q"))); put(" "); put_attributes(GetFileAttributesW(W("a.txt\\")));
    put(" "); put_attributes(GetFileAttributesW(W("a.txt\\q"))); put(" "); put_attributes(GetFileAttributesW(W("a*"))); put(" "); put_attributes(GetFileAttributesW(W("")));
    line();
    put("read only: set "); put_ok(SetFileAttributesW(W("a.txt"), 0x21)); put(" "); put_attributes(GetFileAttributesW(W("a.txt")));
    put(", open to write "); put_open(open_(W("a.txt"), GW, 0, 3, 0)); put(", CREATE_ALWAYS "); put_open(open_(W("a.txt"), GW, 0, 2, 0));
    put(", delete "); put_ok(DeleteFileW(W("a.txt"))); put(", copy over "); put_ok(CopyFileW(W("new.txt"), W("a.txt"), 0)); put(", move over "); put_ok(MoveFileExW(W("new.txt"), W("a.txt"), 1));
    put(", a copy keeps it "); put_ok(CopyFileW(W("a.txt"), W("c.txt"), 0)); put(" "); put_attributes(GetFileAttributesW(W("c.txt")));
    SetFileAttributesW(W("c.txt"), 0x20); put(", hidden "); SetFileAttributesW(W("a.txt"), 0x22); put_attributes(GetFileAttributesW(W("a.txt"))); put(", CREATE_ALWAYS "); put_open(open_(W("a.txt"), GW, 0, 2, 0x80));
    SetFileAttributesW(W("a.txt"), 0x20); put(", back "); put_attributes(GetFileAttributesW(W("a.txt")));
    line();
    HANDLE h = open_(W("a.txt"), GR, 1, 3, 0);
    GetSystemTimeAsFileTime(&now);
    put("GetFileAttributesExW "); put_ok(GetFileAttributesExW(W("a.txt"), 0, &d)); put(" size "); put_dec(d.size_low);
    put(", GetFileTime same "); put_bool(GetFileTime(h, &t[0], &t[1], &t[2]) && ft(t[0]) == ft(d.made) && ft(t[2]) == ft(d.written));
    put(", recent "); put_bool(ft(now) - ft(d.written) + 600000000 < 1200000000);
    put(", by handle "); put_ok(GetFileInformationByHandle(h, &bh)); put_bool(bh.size_low == d.size_low && ft(bh.written) == ft(d.written) && (bh.index_low || bh.index_high)); put(" links "); put_dec(bh.links);
    SetLastError(0); put(", bad level "); put_ok(GetFileAttributesExW(W("a.txt"), 1, &d)); put(", missing "); put_ok(GetFileAttributesExW(W("nodir\\q"), 0, &d));
    CloseHandle(h);
    line();
    put("folders: make "); put_ok(CreateDirectoryW(W("d\\"), 0)); put(", again "); put_ok(CreateDirectoryW(W("d"), 0)); put(", over a file "); put_ok(CreateDirectoryW(W("a.txt"), 0));
    put(", under missing "); put_ok(CreateDirectoryW(W("nodir\\d"), 0)); put(", Ex "); put_ok(CreateDirectoryExW(W("sub"), W("d\\e"), 0)); put(" "); put_ok(CreateDirectoryExW(W("nodir"), W("d\\g"), 0));
    put(", remove full "); put_ok(RemoveDirectoryW(W("d"))); put(", missing "); put_ok(RemoveDirectoryW(W("q"))); put(", a file "); put_ok(RemoveDirectoryW(W("a.txt")));
    put(", DeleteFileW on it "); put_ok(DeleteFileW(W("d\\e"))); put(", remove "); put_ok(RemoveDirectoryW(W("d\\e"))); put(" "); put_ok(RemoveDirectoryW(W("d")));
    line();
    make(W("1"), "one"); make(W("2"), "two");
    put("copy: "); put_ok(CopyFileW(W("1"), W("3"), 1)); put(" "); put_file(W("3")); put(", again "); put_ok(CopyFileW(W("2"), W("3"), 1)); put(" "); put_ok(CopyFileA("2", "3", 0)); put(" "); put_file(W("3"));
    GetFileAttributesExW(W("2"), 0, &d); GetFileAttributesExW(W("3"), 0, &d2); put(", same time "); put_bool(ft(d.written) == ft(d2.written));
    put(", missing "); put_ok(CopyFileW(W("q"), W("3"), 0)); put(", to missing "); put_ok(CopyFileW(W("1"), W("nodir\\3"), 0)); put(", to a folder "); put_ok(CopyFileW(W("1"), W("sub"), 0)); put(", from one "); put_ok(CopyFileW(W("sub"), W("4"), 0));
    line();
    put("move: "); put_ok(MoveFileExW(W("3"), W("2"), 0)); put(", replace "); put_ok(MoveFileExW(W("1"), W("2"), 1)); put(" "); put_file(W("2")); put(" "); put_file(W("1"));
    put(", missing "); put_ok(MoveFileExW(W("q"), W("r"), 0)); put(", to missing "); put_ok(MoveFileExW(W("2"), W("nodir\\r"), 0)); put(", over a folder "); put_ok(MoveFileExW(W("2"), W("sub"), 1));
    put(", a folder "); put_ok(MoveFileExW(W("sub"), W("Sub2"), 0)); put(" "); put_ok(MoveFileExW(W("Sub2"), W("sub2"), 0)); put(" "); put_attributes(GetFileAttributesW(W("SUB2")));
    line();
    make(W("new"), "new"); make(W("old"), "old");
    put("ReplaceFileW: "); put_ok(ReplaceFileW(W("old"), W("new"), W("bak"), 0, 0, 0)); put(" "); put_file(W("old")); put(" "); put_file(W("bak")); put(" "); put_file(W("new"));
    put(", missing new "); put_ok(ReplaceFileW(W("old"), W("q"), 0, 0, 0, 0)); put(", missing old "); put_ok(ReplaceFileW(W("q"), W("old"), 0, 0, 0, 0)); put(", no backup "); put_ok(ReplaceFileW(W("old"), W("bak"), 0, 0, 0, 0)); put(" "); put_file(W("old"));
    line();
}

static void sweep(void) {  // deletes what is in the current folder, one level of folders included
    static FINDW d, s;
    HANDLE h = FindFirstFileW(W("*"), &d);
    if (h == NONE) return;
    do {
        if (d.name[0] == '.') continue;
        SetFileAttributesW(d.name, 0x80);
        if (!(d.d.attributes & 0x10)) { DeleteFileW(d.name); continue; }
        if (SetCurrentDirectoryW(d.name)) {
            HANDLE g = FindFirstFileW(W("*"), &s);
            if (g != NONE) { do if (s.name[0] != '.' && !DeleteFileW(s.name)) RemoveDirectoryW(s.name); while (FindNextFileW(g, &s)); FindClose(g); }
            SetCurrentDirectoryW(W(".."));
        }
        RemoveDirectoryW(d.name);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

static void file_steps(void) {
    static WCHAR before[400];
    static const char tail[] = "w3files-";
    WCHAR t[300], f[300];
    u32 id = GetCurrentProcessId();
    GetCurrentDirectoryW(400, before);
    u32 n = GetTempPathW(260, t);
    for (u32 i = 0; i < 8; i++) t[n++] = (WCHAR)tail[i];
    for (int i = 28; i >= 0; i -= 4) t[n++] = (WCHAR)"0123456789abcdef"[id >> i & 15];
    t[n] = 0;
    CreateDirectoryW(t, 0);
    if (!SetCurrentDirectoryW(t)) { put("cannot make the folder for files"); put_err(); line(); return; }
    base_len = GetCurrentDirectoryW(300, base);
    GetFullPathNameW(W("."), 300, f, 0);
    CreateDirectoryW(W("sub"), 0);
    make(W("a.txt"), "hello");
    path_steps();
    open_steps();
    transfer_steps();
    overlapped_steps();
    find_steps();
    name_steps();
    sweep();
    SetCurrentDirectoryW(before);
    put("folder removed: "); put_ok(RemoveDirectoryW(base));
    line();
}

// ---- 10. standard handles (stdout a file, stdin NUL)
static void std_steps(void) {
    HANDLE out = GetStdHandle((u32)-11), in = GetStdHandle((u32)-10);
    u32 mode = 7, got = 9;
    u8 b[4];
    put("GetFileType: stdout ");
    put_dec(GetFileType(out));
    put(", stdin ");
    put_dec(GetFileType(in));
    SetLastError(0);
    put(", GetConsoleMode(stdout) ");
    put_dec(GetConsoleMode(out, &mode));
    put_err();
    SetLastError(0);
    put(", WriteConsoleW ");
    put_dec(WriteConsoleW(out, (const WCHAR *)L"x", 1, &got, 0));
    put_err();
    line();
    put("ReadFile(stdin): ");
    put_dec(ReadFile(in, b, 4, &got, 0));
    put(" got ");
    put_dec(got);
    put(", FlushFileBuffers ");
    put_dec(FlushFileBuffers(out));
    SetLastError(0);
    put(", GetStdHandle(5) ");
    put_hex((u64)GetStdHandle(5));
    put_err();
    put(", SetStdHandle ");
    put_dec(SetStdHandle((u32)-12, out));
    put(" ");
    put_bool(GetStdHandle((u32)-12) == out);
    line();
}

void entry(void);

void entry(void) {
    put("win: start");
    line();
    time_steps();
    process_steps();
    text_steps();
    memory_steps();
    lock_steps();
    object_steps();
    thread_steps();
    window_steps();
    file_steps();
    std_steps();
    put("win: end");
    line();
    ExitProcess(0);
}
