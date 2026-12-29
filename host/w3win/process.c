// The process: ids, pseudo-handles, the command line, the environment, startup information, exit,
// and the switches the CRT reads at start (debugger, processor features, pointer encoding).
#include "w3win.h"
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

u32 w3_GetCurrentProcessId(void) { return (u32)getpid(); }
u32 w3_GetCurrentThreadId(void) { return w3_thread_id(); }
HANDLE w3_GetCurrentProcess(void) { return PSEUDO_PROCESS; }
HANDLE w3_GetCurrentThread(void) { return PSEUDO_THREAD; }

u32 w3_GetProcessId(HANDLE h) {
    if (h == PSEUDO_PROCESS) return w3_GetCurrentProcessId();
    w3_SetLastError(ERROR_INVALID_HANDLE);
    return 0;
}

void w3_ExitProcess(u32 code) {
    fflush(stdout);
    fflush(stderr);
    _exit((int)code);
}

s32 w3_TerminateProcess(HANDLE h, u32 code) {
    if (h != PSEUDO_PROCESS) { w3win_red("TerminateProcess of another process"); w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    w3_ExitProcess(code);
    return TRUE;
}

// ---- the command line: the buffer of the process parameters in the PEB, as Windows hands it out
WCHAR *w3_GetCommandLineW(void) { return (WCHAR *)P64(P64(w3_peb() + 0x20) + 0x78); }

static char *narrow_line;  // in the ANSI code page (UTF-8), made once like Windows does at start
static pthread_once_t narrow_once = PTHREAD_ONCE_INIT;

static void make_narrow_line(void) {
    const WCHAR *w = w3_GetCommandLineW();
    size_t n = w3_wcslen(w);
    narrow_line = malloc(3 * n + 1);
    w3_utf16_to_utf8(narrow_line, 3 * n + 1, w, n);
}

char *w3_GetCommandLineA(void) {
    pthread_once(&narrow_once, make_narrow_line);
    return narrow_line;
}

// ---- the environment: one block of "NAME=value\0" ... "\0" in UTF-16, from the host's environment.
// The game reads it through the CRT (getenv), which copies the block once at start.
extern char **environ;
static pthread_mutex_t env_lock = PTHREAD_MUTEX_INITIALIZER;

WCHAR *w3_GetEnvironmentStringsW(void) {
    pthread_mutex_lock(&env_lock);
    size_t n = 1;
    for (char **e = environ; *e; e++) n += strlen(*e) * 2 + 1;  // UTF-16 never has more units than UTF-8 bytes
    WCHAR *b = malloc(n * 2), *p = b;
    for (char **e = environ; *e; e++) {
        if (**e == '=') continue;
        size_t k = w3_utf8_to_utf16(p, n - (size_t)(p - b), *e, strlen(*e));
        p += k + 1;
    }
    *p = 0;
    pthread_mutex_unlock(&env_lock);
    return b;
}

s32 w3_FreeEnvironmentStringsW(WCHAR *b) { free(b); return TRUE; }

s32 w3_SetEnvironmentVariableW(const WCHAR *name, const WCHAR *value) {
    char n[512], v[4096];
    if (!name || !name[0]) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    w3_utf16_to_utf8(n, sizeof n, name, w3_wcslen(name));
    if (strchr(n, '=')) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    pthread_mutex_lock(&env_lock);
    int e;
    if (value) { w3_utf16_to_utf8(v, sizeof v, value, w3_wcslen(value)); e = setenv(n, v, 1); }
    else e = unsetenv(n);
    pthread_mutex_unlock(&env_lock);
    return e == 0;
}

// ---- STARTUPINFOW: 104 bytes, all zero but its size: no window placement, no inherited handles
void w3_GetStartupInfoW(void *info) {
    memset(info, 0, 104);
    Q32((u64)info, 104);
}

// ---- switches the CRT reads
s32 w3_IsDebuggerPresent(void) { return FALSE; }

// PF_*: the processor of runtime/cpu.c (SSE4.2, no AVX, no XSAVE) under Windows 10:
// CMPXCHG8B 2, MMX 3, SSE 6, RDTSC 8, PAE 9, SSE2 10, NX 12, SSE3 13, CMPXCHG16B 14, __fastfail 23,
// SSSE3 36, SSE4.1 37, SSE4.2 38.
s32 w3_IsProcessorFeaturePresent(u32 f) {
    switch (f) {
    case 2: case 3: case 6: case 8: case 9: case 10: case 12: case 13: case 14: case 23: case 36: case 37: case 38:
        return TRUE;
    default:
        return FALSE;
    }
}

// The pointer encoding of the CRT: Windows XORs with a per-process secret and rotates; the game only
// needs Decode(Encode(p)) == p and an encoded null that is not null.
static u64 cookie;
static pthread_once_t cookie_once = PTHREAD_ONCE_INIT;
static void make_cookie(void) { arc4random_buf(&cookie, sizeof cookie); cookie |= 1; }
static u64 rotr(u64 v, unsigned k) { k &= 63; return k ? v >> k | v << (64 - k) : v; }

void *w3_EncodePointer(void *p) {
    pthread_once(&cookie_once, make_cookie);
    return (void *)rotr((u64)p ^ cookie, (unsigned)(cookie & 63));
}

void *w3_DecodePointer(void *p) {
    pthread_once(&cookie_once, make_cookie);
    unsigned k = (unsigned)(cookie & 63);
    return (void *)(rotr((u64)p, 64 - k) ^ cookie);
}

u32 w3_SetErrorMode(u32 mode) {
    static u32 current;
    return __atomic_exchange_n(&current, mode, __ATOMIC_RELAXED);
}
