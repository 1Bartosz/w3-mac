// The rest of the system the game asks: known folders, disks, message texts, the time zone, results of
// overlapped IO, and the parts of COM that need no component.
#include "w3win.h"
#include <errno.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>

static s32 no(u32 e) { w3_SetLastError(e); return FALSE; }
void *w3_LocalAlloc(u32 flags, u64 n);
s32 w3_CreateDirectoryW(const WCHAR *, void *);
u32 w3_GetFileAttributesW(const WCHAR *);

// ---- folders of drive C
#define E_INVALIDARG ((s32)0x80070057)

// Makes every missing folder of an absolute path; a Windows error
static u32 make_folders(const WCHAR *path) {
    WCHAR p[WPATH];
    size_t n = w3win_full_path(p, path);
    if (!n) return w3_GetLastError();
    for (size_t i = 3; i <= n; i++) {
        if (i < n && p[i] != '\\') continue;
        if (p[i - 1] == '\\') continue;
        WCHAR c = p[i];
        p[i] = 0;
        s32 ok = w3_CreateDirectoryW(p, 0);
        u32 e = ok ? 0 : w3_GetLastError();
        if (!ok && e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) return e;
        p[i] = c;
    }
    return 0;
}

static s32 folder(s32 csidl, WCHAR out[260]) {
    const char *s;
    switch (csidl & 0xFF) {
        case 0x05: s = "C:\\Users\\w3\\Documents"; break;               // PERSONAL
        case 0x1A: s = "C:\\Users\\w3\\AppData\\Roaming"; break;        // APPDATA
        case 0x1C: s = "C:\\Users\\w3\\AppData\\Local"; break;          // LOCAL_APPDATA
        case 0x23: s = "C:\\ProgramData"; break;                        // COMMON_APPDATA
        case 0x24: s = "C:\\Windows"; break;
        case 0x25: s = "C:\\Windows\\System32"; break;
        case 0x27: s = "C:\\Users\\w3\\Pictures"; break;                // MYPICTURES
        case 0x28: s = "C:\\Users\\w3"; break;                          // PROFILE
        case 0x2E: s = "C:\\Users\\Public\\Documents"; break;           // COMMON_DOCUMENTS
        default: w3win_red("known folder: CSIDL 0x%x", csidl); return E_INVALIDARG;
    }
    w3_utf8_to_utf16(out, 260, s, strlen(s));
    make_folders(out);  // they exist on every Windows
    return S_OK;
}

s32 w3_SHGetFolderPathW(HWND w, s32 csidl, HANDLE token, u32 flags, WCHAR *out) {
    (void)w; (void)token; (void)flags;
    out[0] = 0;
    return folder(csidl, out);
}
s32 w3_SHGetFolderPathA(HWND w, s32 csidl, HANDLE token, u32 flags, char *out) {
    (void)w; (void)token; (void)flags;
    WCHAR p[260] = {0};
    s32 r = folder(csidl, p);
    w3_utf16_to_utf8(out, 260, p, w3_wcslen(p));
    return r;
}

void *w3_CoTaskMemAlloc(u64 n) { return malloc(n ? n : 1); }
void w3_CoTaskMemFree(void *p) { free(p); }

s32 w3_SHGetKnownFolderPath(const GUID *id, u32 flags, HANDLE token, WCHAR **out) {
    (void)flags; (void)token;
    static const struct { u32 d; u16 a, b; s32 csidl; } known[] = {
        {0xFDD39AD0, 0x238F, 0x46AF, 0x05}, {0x3EB685DB, 0x65F9, 0x4CF6, 0x1A}, {0xF1B32785, 0x6FBA, 0x4FCF, 0x1C},
        {0x62AB5D82, 0xFDC1, 0x4DC3, 0x23}, {0x33E28130, 0x4E1E, 0x4676, 0x27}, {0x5E6C858F, 0x0E22, 0x4760, 0x28},
        {0xED4824AF, 0xDCE4, 0x45A8, 0x2E}};
    *out = 0;
    static const struct { u32 d; u16 a, b; const char *path; } own[] = {  // folders without a CSIDL
        {0x4C5C32FF, 0xBB9D, 0x43B0, "C:\\Users\\w3\\Saved Games"}, {0xDFDF76A2, 0xC82A, 0x4D63, "C:\\Users\\Public"}};
    WCHAR p[260] = {0};
    int found = 0;
    for (size_t i = 0; i < sizeof known / sizeof *known && !found; i++)
        if (id->Data1 == known[i].d && id->Data2 == known[i].a && id->Data3 == known[i].b) found = folder(known[i].csidl, p) == S_OK;
    for (size_t i = 0; i < sizeof own / sizeof *own && !found; i++)
        if (id->Data1 == own[i].d && id->Data2 == own[i].a && id->Data3 == own[i].b) {
            w3_utf8_to_utf16(p, 260, own[i].path, strlen(own[i].path));
            make_folders(p);
            found = 1;
        }
    if (!found) { w3win_red("SHGetKnownFolderPath: folder %08X", id->Data1); return (s32)0x80070002; }
    size_t n = w3_wcslen(p) + 1;
    *out = w3_CoTaskMemAlloc(2 * n);
    memcpy(*out, p, 2 * n);
    return S_OK;
}

s32 w3_SHCreateDirectoryExW(HWND w, const WCHAR *path, void *security) {
    (void)w; (void)security;
    u32 a = w3_GetFileAttributesW(path);
    if (a != 0xFFFFFFFF) return a & FILE_ATTRIBUTE_DIRECTORY ? ERROR_ALREADY_EXISTS : ERROR_FILE_EXISTS;
    return (s32)make_folders(path);
}

s32 w3_SHFileOperationA(void *op) { (void)op; w3win_red("SHFileOperationA"); return 0x78; }  // DE_ACCESSDENIEDSRC
void *w3_ShellExecuteA(HWND w, const char *verb, const char *file, const char *args, const char *dir, s32 show) {
    (void)w; (void)args; (void)dir; (void)show;
    w3win_red("ShellExecuteA refused: %s %s", verb ? verb : "", file ? file : "");
    return (void *)5;  // SE_ERR_ACCESSDENIED
}

s32 w3_PathFileExistsA(const char *path) {
    if (!path) return FALSE;
    WCHAR *w = w3win_wide(path);
    u32 a = w3_GetFileAttributesW(w);
    free(w);
    return a != 0xFFFFFFFF;
}
// "C:\a\b" -> "C:\a" -> "C:\"
s32 w3_PathRemoveFileSpecA(char *path) {
    if (!path) return FALSE;
    char *cut = 0;
    for (char *p = path; *p; p++) if (*p == '\\' || *p == '/') cut = p;
    if (!cut) cut = path[0] && path[1] == ':' ? path + 2 : path;
    else if (cut == path || cut[-1] == ':') cut++;
    s32 changed = *cut != 0;
    *cut = 0;
    return changed;
}

u32 w3_GetSystemDirectoryW(WCHAR *out, u32 size) {
    static const WCHAR d[] = u"C:\\Windows\\System32";
    u32 n = sizeof d / 2 - 1;
    if (size <= n) return n + 1;
    memcpy(out, d, sizeof d);
    return n;
}

// ---- disks
s32 w3_GetDiskFreeSpaceExW(const WCHAR *path, u64 *mine, u64 *total, u64 *all) {
    char host[HPATH];
    struct statfs s;
    if (!w3win_host_path(host, path ? path : u".")) return FALSE;
    if (statfs(host, &s)) return no(errno == ENOENT ? ERROR_PATH_NOT_FOUND : w3win_error_of(errno));
    if (mine) *mine = (u64)s.f_bavail * s.f_bsize;
    if (total) *total = (u64)s.f_blocks * s.f_bsize;
    if (all) *all = (u64)s.f_bfree * s.f_bsize;
    return TRUE;
}
u32 w3_GetDriveTypeW(const WCHAR *root) {
    return !root || ((root[0] | 32) == 'c' && root[1] == ':') ? 3 : 1;  // DRIVE_FIXED, DRIVE_NO_ROOT_DIR
}
s32 w3_DeviceIoControl(HANDLE h, u32 code, void *in, u32 ni, void *out, u32 no_, u32 *got, void *overlapped) {
    (void)h; (void)in; (void)ni; (void)out; (void)no_; (void)overlapped;
    if (got) *got = 0;
    if (w3_trace_imports) fprintf(stderr, "DeviceIoControl 0x%x: not supported\n", code);
    return no(1);  // ERROR_INVALID_FUNCTION: the callers (disk kind, pads) then take the usual path
}

// ---- overlapped IO: every transfer is over before ReadFile and WriteFile return (file.c)
typedef struct { u64 status, count; } Done;
s32 w3_GetOverlappedResult(HANDLE h, void *overlapped, u32 *n, s32 wait) {
    (void)h; (void)wait;
    Done *o = overlapped;
    u64 status = __atomic_load_n(&o->status, __ATOMIC_ACQUIRE);
    *n = (u32)o->count;
    if (!status) return TRUE;
    return no(status == 0xC0000011 ? ERROR_HANDLE_EOF : status == 0x103 ? 996 /* ERROR_IO_INCOMPLETE */ : ERROR_IO_DEVICE);
}
s32 w3_GetOverlappedResultEx(HANDLE h, void *overlapped, u32 *n, u32 ms, s32 alertable) { (void)ms; (void)alertable; return w3_GetOverlappedResult(h, overlapped, n, 0); }
s32 w3_CancelIoEx(HANDLE h, void *overlapped) { (void)h; (void)overlapped; return no(1168); }  // ERROR_NOT_FOUND: nothing is running

s32 w3_PeekNamedPipe(HANDLE h, void *buf, u32 size, u32 *got, u32 *available, u32 *left) {
    (void)h; (void)buf; (void)size;
    if (got) *got = 0;
    if (available) *available = 0;
    if (left) *left = 0;
    return no(ERROR_BROKEN_PIPE);  // no pipe is made anywhere; the CRT asks for standard handles
}
s32 w3_ReadConsoleW(HANDLE h, void *buf, u32 n, u32 *got, void *control) { (void)h; (void)buf; (void)n; (void)control; if (got) *got = 0; return no(ERROR_INVALID_HANDLE); }

// ---- FormatMessageA of a system error: its number, since Windows' texts are not the port's to carry
u32 w3_FormatMessageA(u32 flags, const void *source, u32 id, u32 language, void *out, u32 size, void *args) {
    (void)source; (void)language; (void)args;
    if (!(flags & 0x1000)) { w3win_red("FormatMessageA: flags 0x%x", flags); no(ERROR_INVALID_PARAMETER); return 0; }  // FROM_SYSTEM
    char s[64];
    u32 n = (u32)snprintf(s, sizeof s, "Windows error %u (0x%08X).\r\n", id, id);
    if (flags & 0x100) {  // ALLOCATE_BUFFER
        u32 room = size > n + 1 ? size : n + 1;
        char *p = w3_LocalAlloc(0x40, room);
        if (!p) return 0;
        memcpy(p, s, n + 1);
        *(char **)out = p;
        return n;
    }
    if (size <= n) { no(ERROR_INSUFFICIENT_BUFFER); return 0; }
    memcpy(out, s, n + 1);
    return n;
}

// ---- time zone: the host's, with its offset now
static s32 bias(time_t at) {  // UTC = local time + bias, in minutes
    struct tm t;
    localtime_r(&at, &t);
    return (s32)(-t.tm_gmtoff / 60);
}
u32 w3_GetTimeZoneInformation(void *info) {
    u64 p = (u64)info;  // TIME_ZONE_INFORMATION, 172 bytes
    memset(info, 0, 172);
    time_t now = time(0);
    Q32(p, (u32)bias(now));
    struct tm t;
    localtime_r(&now, &t);
    for (u32 k = 0; k < 2; k++)
        for (u32 i = 0; i < 31 && t.tm_zone[i]; i++) Q16(p + 4 + 84 * k + 2 * i, (u8)t.tm_zone[i]);
    return 0;  // TIME_ZONE_ID_UNKNOWN: no change of the offset is described
}

s32 w3_SystemTimeToFileTime(const SYSTEMTIME *, FILETIME *);
s32 w3_FileTimeToSystemTime(const FILETIME *, SYSTEMTIME *);
s32 w3_SystemTimeToTzSpecificLocalTime(const void *zone, const SYSTEMTIME *utc, SYSTEMTIME *local) {
    FILETIME f;
    if (!w3_SystemTimeToFileTime(utc, &f)) return FALSE;
    s64 v = (s64)((u64)f.dwHighDateTime << 32 | f.dwLowDateTime);
    s32 b = zone ? (s32)P32((u64)zone) : bias((time_t)((v - 116444736000000000ll) / 10000000));
    v -= (s64)b * 600000000;
    f.dwLowDateTime = (u32)v; f.dwHighDateTime = (u32)((u64)v >> 32);
    return w3_FileTimeToSystemTime(&f, local);
}

// ---- COM without components
static _Thread_local int com_count;
static _Thread_local u32 com_mode;
s32 w3_CoInitializeEx(void *reserved, u32 mode) {
    (void)reserved;
    if (com_count && (mode & 2) != (com_mode & 2)) return (s32)0x80010106;  // RPC_E_CHANGED_MODE: apartment or not
    com_mode = mode;
    return com_count++ ? 1 : S_OK;  // S_FALSE: already initialised on this thread
}
s32 w3_CoInitialize(void *reserved) { return w3_CoInitializeEx(reserved, 2); }
void w3_CoUninitialize(void) { if (com_count) com_count--; }
s32 w3_CoInitializeSecurity(void *d, s32 n, void *s, void *r1, u32 a, u32 i, void *l, u32 c, void *r3) {
    (void)d; (void)n; (void)s; (void)r1; (void)a; (void)i; (void)l; (void)c; (void)r3;
    return S_OK;
}
s32 w3_CoSetProxyBlanket(void *p, u32 n, u32 z, void *s, u32 a, u32 i, void *id, u32 c) {
    (void)p; (void)n; (void)z; (void)s; (void)a; (void)i; (void)id; (void)c;
    return S_OK;
}
s32 w3_CoCreateGuid(GUID *g) {
    arc4random_buf(g, sizeof *g);
    g->Data3 = (WORD)((g->Data3 & 0x0FFF) | 0x4000);  // version 4, variant 1
    g->Data4[0] = (BYTE)((g->Data4[0] & 0x3F) | 0x80);
    return S_OK;
}
static void guid_text(char s[39], const GUID *g) {
    snprintf(s, 39, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1],
             g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}
s32 w3_StringFromGUID2(const GUID *g, WCHAR *out, s32 size) {
    char s[39];
    if (size < 39) return 0;
    guid_text(s, g);
    for (int i = 0; i < 39; i++) out[i] = (u8)s[i];
    return 39;
}
// The sound devices are the only class (wasapi.c). The others
// (WMI, DirectInput, WIC) have a way around them.
void *w3win_sound_devices(void);
s32 w3_CoCreateInstance(const GUID *cls, void *outer, u32 context, const GUID *iid, void **out) {
    (void)outer; (void)context;
    if (out) *out = 0;
    if (out && cls->Data1 == 0xBCDE0395 && (iid->Data1 == 0xA95664D2 || !iid->Data1)) { *out = w3win_sound_devices(); return S_OK; }
    char s[39];
    guid_text(s, cls);
    if (w3_trace_imports) fprintf(stderr, "CoCreateInstance %s: not registered\n", s);
    return (s32)0x80040154;  // REGDB_E_CLASSNOTREG
}

// ---- BSTR and VARIANT: the length in bytes stands before the text
WCHAR *w3_SysAllocString(const WCHAR *s) {
    if (!s) return 0;
    size_t n = 2 * w3_wcslen(s);
    u8 *p = malloc(8 + n + 2);
    if (!p) return 0;
    *(u32 *)(p + 4) = (u32)n;
    memcpy(p + 8, s, n + 2);
    return (WCHAR *)(p + 8);
}
void w3_SysFreeString(WCHAR *s) { if (s) free((u8 *)s - 8); }

static s32 clear(void *v, int prop) {
    u64 p = (u64)v;
    u16 type = P16(p);
    if (type == 8) w3_SysFreeString((WCHAR *)P64(p + 8));                                  // VT_BSTR
    else if (prop && (type == 30 || type == 31 || type == 72)) w3_CoTaskMemFree((void *)P64(p + 8));  // VT_LPSTR, _LPWSTR, _CLSID
    else if (prop && type == 65) w3_CoTaskMemFree((void *)P64(p + 16));                    // VT_BLOB
    else if (type > 23 && type != 64) w3win_red("%s: type %u leaks", prop ? "PropVariantClear" : "VariantClear", type);
    else if (type == 9 || type == 13) w3win_red("VariantClear: an interface is not released");
    memset(v, 0, 24);
    return S_OK;
}
s32 w3_VariantClear(void *v) { return clear(v, 0); }
s32 w3_PropVariantClear(void *v) { return clear(v, 1); }

s32 w3_GetScaleFactorForMonitor(HMONITOR m, s32 *scale) { (void)m; *scale = 100; return S_OK; }

// rand_s of the CRT ends the program without this one (0x1acee97 in PC 5.01). BOOLEAN RtlGenRandom
u8 w3_SystemFunction036(void *out, u32 n) { arc4random_buf(out, n); return TRUE; }
s32 w3_AreFileApisANSI(void) { return TRUE; }  // the A functions take the ANSI code page, which is UTF-8 here
