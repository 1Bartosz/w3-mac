// Unit test of host/w3win without an image: what win.exe cannot compare with
// Windows (16 KB pages, host memory in VirtualQuery, names that go with the last handle,
// many threads on one lock). Built and run by tests/test_runtime.py; prints "ok".
#include "../../host/w3win/w3win.h"
#include "../../host/w3win/sound.h"
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>

s32 w3_WSAStartup(u16, void *);
s32 w3_WSACleanup(void);
s32 w3_WSAGetLastError(void);
u64 w3_socket(s32, s32, s32);
u64 w3_WSASocketW(s32, s32, s32, void *, u32, u32);
s32 w3_closesocket(u64);
s32 w3_bind(u64, const void *, s32);
s32 w3_connect(u64, const void *, s32);
s32 w3_listen(u64, s32);
u64 w3_accept(u64, void *, s32 *);
s32 w3_getsockname(u64, void *, s32 *);
s32 w3_send(u64, const void *, s32, s32);
s32 w3_recv(u64, void *, s32, s32);
s32 w3_sendto(u64, const void *, s32, s32, const void *, s32);
s32 w3_recvfrom(u64, void *, s32, s32, void *, s32 *);
s32 w3_select(s32, void *, void *, void *, const s32 *);
s32 w3_setsockopt(u64, s32, s32, const void *, s32);
s32 w3_ioctlsocket(u64, s32, u32 *);
s32 w3_getaddrinfo(const char *, const char *, const void *, void **);
HANDLE w3_CreateThread(void *, u64, void *, void *, u32, u32 *);
s32 w3_GetExitCodeThread(HANDLE, u32 *);
void w3_ExitThread(u32);
HANDLE w3_CreateFileMappingA(HANDLE, void *, u32, u32, u32, const char *);
HANDLE w3_OpenFileMappingA(u32, s32, const char *);
void *w3_MapViewOfFile(HANDLE, u32, u32, u32, u64);
s32 w3_UnmapViewOfFile(const void *);
void *w3_CreateDialogParamA(HINSTANCE, const char *, void *, void *, s64);
s32 w3_DestroyWindow(void *);
s64 w3_SendMessageA(void *, u32, u64, s64);
s64 w3_SetWindowLongPtrA(void *, s32, s64);
s64 w3_GetWindowLongPtrA(void *, s32);
s32 w3_SetWindowPos(void *, void *, s32, s32, s32, s32, u32);
s32 w3_PeekMessageA(MSG *, void *, u32, u32, u32);
s32 w3_RegisterRawInputDevices(const void *, u32, u32);
u32 w3_GetRawInputData(HANDLE, u32, void *, u32 *, u32);
s16 w3_GetAsyncKeyState(s32);
s32 w3_ClientToScreen(void *, POINT *);
s32 w3_GetClientRect(void *, RECT *);
s32 w3_ShowWindow(void *, s32);
void *w3_SetCapture(void *);
s32 w3_ReleaseCapture(void);
void w3_input_key(void *, u32, int);
void w3_input_move(void *, int, int, int, int);
void w3_input_button(void *, u32, int, int, int);
void w3_input_wheel(void *, int, int, int);
void w3_input_release(void *);
LRESULT w3_DispatchMessageA(MSG *);
void w3_window_active(void *, int);
void w3_Sleep(u32);
u32 w3_GetWindowThreadProcessId(void *, u32 *);
u32 w3_MapVirtualKeyA(u32, u32);
u32 w3_ffxQuery(void **, void *);
u32 w3_ffxCreateContext(void **, void *, void *);
u32 w3_ffxDispatch(void **, void *);
u32 w3_ffxDestroyContext(void **, void *);
u8 w3_SystemFunction036(void *, u32);
s32 w3_XAudio2Create(void **, u32, u32);
s32 w3_CoCreateInstance(const GUID *, void *, u32, const GUID *, void **);
s32 w3_PropVariantClear(void *);
void w3_CoTaskMemFree(void *);
u32 w3_GetCurrentThreadId(void);
u32 w3_GetCurrentProcessId(void);

HANDLE w3_CreateFileA(const char *, u32, u32, void *, u32, u32, HANDLE);
s32 w3_ReadFile(HANDLE, void *, u32, u32 *, void *);
s32 w3_WriteFile(HANDLE, const void *, u32, u32 *, void *);
s32 w3_SetCurrentDirectoryA(const char *);
u32 w3_GetCurrentDirectoryA(u32, char *);
u32 w3_GetFileAttributesW(const WCHAR *);
HANDLE w3_FindFirstFileA(const char *, void *);
s32 w3_FindNextFileA(HANDLE, void *);
s32 w3_FindClose(HANDLE);

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

void w3_red(Ctx *c, u64 rva, const char *what) { (void)c; fprintf(stderr, "[RED] %#llx %s\n", rva, what); exit(3); }
const W3Function w3_functions[] = {{0x1000, 0}};
const u32 w3_function_count = 0;
const W3TryScope w3_try_scopes[1] = {{0, 0, 0}};
const u32 w3_try_scope_count = 0;
const W3Import w3_imports[] = {{"test.dll", "none", 0, 0}};
const u32 w3_import_count = 1;

// the functions under test, with the C types of their signatures
void w3_InitializeSListHead(void *);
void *w3_InterlockedPushEntrySList(void *, void *);
void *w3_InterlockedPopEntrySList(void *);
void *w3_InterlockedFlushSList(void *);
void w3_InitializeCriticalSection(void *);
void w3_EnterCriticalSection(void *);
void w3_LeaveCriticalSection(void *);
s32 w3_SleepConditionVariableCS(void *, void *, u32);
void w3_WakeAllConditionVariable(void *);
void *w3_VirtualAlloc(void *, u64, u32, u32);
s32 w3_VirtualFree(void *, u64, u32);
s32 w3_VirtualProtect(void *, u64, u32, u32 *);
u64 w3_VirtualQuery(const void *, void *, u64);
void *w3_HeapAlloc(HANDLE, u32, u64);
void *w3_HeapReAlloc(HANDLE, u32, void *, u64);
u64 w3_HeapSize(HANDLE, u32, const void *);
s32 w3_HeapFree(HANDLE, u32, void *);
HANDLE w3_GetProcessHeap(void);
HANDLE w3_CreateEventW(void *, s32, s32, const WCHAR *);
HANDLE w3_CreateMutexA(void *, s32, const char *);
s32 w3_SetEvent(HANDLE);
u32 w3_WaitForSingleObject(HANDLE, u32);
s32 w3_CloseHandle(HANDLE);
s32 w3_MultiByteToWideChar(u32, u32, const char *, s32, WCHAR *, s32);

typedef struct { u64 base, allocation_base; u32 allocation_protect; u16 partition, pad; u64 size; u32 state, protect, type, pad2; } MBI;

// a thread the host functions accept: a game thread without an image (its own id, TEB, LastError)
static void *game_thread(void *(*fn)(void *), void *arg) {
    W3Thread *t = w3_thread_new(1 << 16);
    w3_thread_attach(t, 2);
    void *r = fn(arg);
    w3_thread_detach();
    return r;
}

typedef struct { void *(*fn)(void *); void *arg; } Start;
static void *start(void *p) { Start *s = p; return game_thread(s->fn, s->arg); }

static void run(int n, void *(*fn)(void *), void *arg) {
    pthread_t t[16];
    Start s = {fn, arg};
    for (int i = 0; i < n; i++) pthread_create(&t[i], 0, start, &s);
    for (int i = 0; i < n; i++) pthread_join(t[i], 0);
}

static u8 cs[40];
static u64 cv;
static volatile u64 counter;

typedef struct { u64 next; u32 held; u32 pad; } Entry;
static _Alignas(16) u64 slist[2];
static _Alignas(16) Entry entries[16];
static void *slist_turn(void *arg) {
    (void)arg;
    for (int i = 0; i < 200000; i++) {
        Entry *e = w3_InterlockedPopEntrySList(slist);
        if (!e || __atomic_exchange_n(&e->held, 1, __ATOMIC_ACQUIRE)) { __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED); continue; }
        __atomic_store_n(&e->held, 0, __ATOMIC_RELEASE);
        w3_InterlockedPushEntrySList(slist, e);
    }
    return 0;
}

static void *cs_add(void *arg) {
    (void)arg;
    for (int i = 0; i < 100000; i++) {
        w3_EnterCriticalSection(cs);
        w3_EnterCriticalSection(cs);  // recursive
        counter++;
        w3_LeaveCriticalSection(cs);
        w3_LeaveCriticalSection(cs);
    }
    return 0;
}

static volatile int flag;
static void *waker(void *arg) {
    (void)arg;
    struct timespec t = {0, 20000000};
    nanosleep(&t, 0);
    w3_EnterCriticalSection(cs);
    flag = 1;
    w3_WakeAllConditionVariable(&cv);
    w3_LeaveCriticalSection(cs);
    return 0;
}

// Files: where the Windows paths lead on the disk, the case of names, many open files
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void touch(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    close(fd);
}

static HANDLE opened[2000];
static void *reader(void *arg) {  // reads with an OVERLAPPED on one shared handle: each at its own offset
    HANDLE h = *(HANDLE *)arg;
    s64 wrong = 0;
    for (u32 i = 0; i < 20000; i++) {
        struct { u64 status, count; u32 offset, high; HANDLE event; } o = {0, 0, (i * 7919u) % 4096 * 4, 0, 0};
        u32 v = 0, n = 0;
        wrong += !w3_ReadFile(h, &v, 4, &n, &o) || n != 4 || o.count != 4 || o.status || v != o.offset / 4;
    }
    return (void *)wrong;
}

static void files(void) {
    const char *tmp = getenv("W3_UNIT_DIR");  // a folder on another volume: one that tells case apart
    char t[512], p[HPATH], out[HPATH], cwd[300];
    WCHAR win[300], w[300];
    snprintf(t, sizeof t, "%s/w3files-XXXXXX", tmp ? tmp : "/tmp");
    CHECK(mkdtemp(t) != 0);
    char root[HPATH];
    CHECK(realpath(t, root) != 0);
    static const char *const dirs[] = {"install", "install/bin", "install/bin/x64_dx12", "install/content", "elsewhere", "data"};
    for (int i = 0; i < 6; i++) { snprintf(p, sizeof p, "%s/%s", t, dirs[i]); CHECK(!mkdir(p, 0755)); }
    snprintf(p, sizeof p, "%s/install/bin/x64_dx12/Game.exe", t); touch(p, "MZ");
    snprintf(p, sizeof p, "%s/install/content/Blob.Bundle", t); touch(p, "bundle");
    snprintf(p, sizeof p, "%s/elsewhere/Game.exe", t); touch(p, "MZ");

    #define TO_HOST(s) (w3_utf8_to_utf16(w, 300, s, strlen(s)), w3win_host_path(out, w))
    #define LEADS(s, to) do { snprintf(p, sizeof p, "%s/%s", root, to); CHECK(TO_HOST(s) && !strcmp(out, p)); } while (0)
    char data[HPATH], dir[HPATH];
    snprintf(data, sizeof data, "%s/data", t);
    w3_utf8_to_utf16(win, 300, "C:\\witcher3\\bin\\x64_dx12\\game.exe", 33);
    // the exe inside an installation: the whole installation is C:\witcher3
    snprintf(p, sizeof p, "%s/install/bin/x64_dx12/Game.exe", t);
    CHECK(!w3win_files_init(win, p, 0, data));
    LEADS("c:/Witcher3/content/Blob.Bundle", "install/content/Blob.Bundle");
    LEADS("..\\..\\content", "install/content");  // the current folder is the exe's
    LEADS("C:\\witcher3", "install");
    LEADS("C:\\witcher3x\\a", "data/drive_c/witcher3x/a");
    LEADS("C:\\", "data/drive_c");
    // no name leads out of the two folders
    LEADS("C:\\..\\..\\..\\etc\\passwd", "data/drive_c/etc/passwd");
    LEADS("C:\\witcher3\\..\\..\\x", "data/drive_c/x");
    LEADS("\\\\?\\C:\\witcher3\\a", "install/a");
    CHECK(!TO_HOST("\\\\?\\C:\\witcher3\\..\\a") && !TO_HOST("\\\\server\\share\\a") && w3_GetLastError() == ERROR_BAD_NETPATH);
    CHECK(!TO_HOST("\\\\?\\C:/witcher3/../../x"));
    // the exe elsewhere: its folder alone, or --game-dir for the whole installation
    snprintf(p, sizeof p, "%s/elsewhere/Game.exe", t);
    CHECK(!w3win_files_init(win, p, 0, data));
    LEADS("C:\\witcher3\\bin\\x64_dx12\\a", "elsewhere/a");
    LEADS("C:\\witcher3\\content", "data/drive_c/witcher3/content");
    snprintf(dir, sizeof dir, "%s/install", t);
    snprintf(p, sizeof p, "%s/elsewhere/Game.exe", t);
    CHECK(!w3win_files_init(win, p, dir, data));
    LEADS("C:\\witcher3\\content\\a", "install/content/a");
    CHECK(w3win_files_init(win, "/nonexistent/x.exe", 0, data) != 0);
    // the game's folder is found under its Windows name, other names as the disk has them
    struct { u8 data[44]; char name[276]; } found;
    HANDLE s = w3_FindFirstFileA("c:\\Witcher3", &found);
    CHECK(s != INVALID_HANDLE_VALUE && !strcmp(found.name, "Witcher3") && found.data[0] == 0x10 && !w3_FindNextFileA(s, &found) && w3_FindClose(s));
    s = w3_FindFirstFileA("C:\\WITCHER3\\content\\BLOB.bundle", &found);
    CHECK(s != INVALID_HANDLE_VALUE && !strcmp(found.name, "Blob.Bundle") && w3_FindClose(s));
    snprintf(p, sizeof p, "%s/install/content/._Blob.Bundle", t); touch(p, "x");
    s = w3_FindFirstFileA("C:\\witcher3\\content\\*.bundle", &found);
    CHECK(s != INVALID_HANDLE_VALUE && !strcmp(found.name, "Blob.Bundle") && !w3_FindNextFileA(s, &found) && w3_FindClose(s));
    // names as the disk has them, for a volume that tells case apart
    snprintf(p, sizeof p, "%s/install/CONTENT/blob.bundle", root);
    snprintf(out, sizeof out, "%s/install/content/Blob.Bundle", root);
    if (pathconf(root, _PC_CASE_SENSITIVE) == 1) CHECK(!strcmp(w3win_match_case(p, strlen(root)), out));
    CHECK(w3_SetCurrentDirectoryA("C:\\witcher3\\content\\") && w3_GetCurrentDirectoryA(300, cwd) == 19 && !strcmp(cwd, "C:\\witcher3\\content"));

    // more files open at once than the 256 descriptors a program starts with
    int n = 0;
    while (n < 2000 && (opened[n] = w3_CreateFileA("BLOB.bundle", 0x80000000u, 1, 0, 3, 0, 0)) != INVALID_HANDLE_VALUE) n++;
    CHECK(n == 2000);
    while (n) CHECK(w3_CloseHandle(opened[--n]));
    // a handle refused for sharing leaves nothing behind
    HANDLE a = w3_CreateFileA("blob.bundle", 0x80000000u, 1, 0, 3, 0, 0);
    CHECK(w3_CreateFileA("blob.bundle", 0x40000000u, 3, 0, 3, 0, 0) == INVALID_HANDLE_VALUE && w3_GetLastError() == ERROR_SHARING_VIOLATION);
    w3_CloseHandle(a);
    a = w3_CreateFileA("blob.bundle", 0x40000000u, 0, 0, 3, 0, 0);
    CHECK(a != INVALID_HANDLE_VALUE);
    w3_CloseHandle(a);
    // NUL has no sharing rules, and closing it leaves the list of open files alone
    a = w3_CreateFileA("blob.bundle", 0x80000000u, 1, 0, 3, 0, 0);
    HANDLE n1 = w3_CreateFileA("NUL", 0x40000000u, 0, 0, 3, 0, 0), n2 = w3_CreateFileA("nul", 0x40000000u, 0, 0, 3, 0, 0);
    CHECK(n1 != INVALID_HANDLE_VALUE && n2 != INVALID_HANDLE_VALUE);
    w3_CloseHandle(n1);
    w3_CloseHandle(n2);
    CHECK(w3_CreateFileA("blob.bundle", 0x40000000u, 3, 0, 3, 0, 0) == INVALID_HANDLE_VALUE);
    w3_CloseHandle(a);
    // eight threads, one overlapped handle
    a = w3_CreateFileA("C:\\numbers", 0xC0000000u, 0, 0, 2, 0x40000000u, 0);
    static u32 numbers[4096];
    for (u32 i = 0; i < 4096; i++) numbers[i] = i;
    struct { u64 status, count; u32 offset, high; HANDLE event; } o = {0};
    CHECK(w3_WriteFile(a, numbers, sizeof numbers, 0, &o) && o.count == sizeof numbers && !o.status);
    pthread_t th[8];
    for (int i = 0; i < 8; i++) pthread_create(&th[i], 0, reader, &a);
    for (int i = 0; i < 8; i++) { void *wrong; pthread_join(th[i], &wrong); CHECK(!wrong); }
    w3_CloseHandle(a);
    CHECK(strstr(t, "/w3files-") != 0);
    char cmd[HPATH];
    snprintf(cmd, sizeof cmd, "/bin/rm -rf '%s'", t);
    CHECK(!system(cmd));
}

static void address(u8 *a, u32 ip, u16 port) {
    memset(a, 0, 16);
    a[0] = 2, a[2] = (u8)(port >> 8), a[3] = (u8)port;
    for (int i = 0; i < 4; i++) a[4 + i] = (u8)(ip >> (24 - 8 * i));
}
typedef struct { u32 count; u64 s[64]; } Set;

static void sockets(void) {
    u8 a[16], from[16];
    s32 n = 16;
    u64 in = w3_socket(2, 2, 17), out = w3_WSASocketW(2, 2, 17, 0, 0, 0);
    CHECK(in != ~0ull && out != ~0ull);
    address(a, 0, 0);  // every address: only the loopback one is taken
    CHECK(w3_bind(in, a, 16) == 0 && w3_getsockname(in, a, &n) == 0 && n == 16);
    CHECK(a[0] == 2 && a[1] == 0 && a[4] == 127 && a[7] == 1 && (a[2] | a[3]));
    Set r = {1, {in}}, w = {1, {out}};
    s32 wait[2] = {0, 20000};
    CHECK(w3_select(0, &r, 0, 0, wait) == 0 && r.count == 0);
    CHECK(w3_sendto(out, "hi", 2, 0, a, 16) == 2);
    r = (Set){1, {in}};
    wait[0] = 2;
    CHECK(w3_select(0, &r, 0, 0, wait) == 1 && r.count == 1 && r.s[0] == in);
    CHECK(w3_select(0, &r, &w, 0, wait) == 2 && r.count == 1 && w.count == 1 && w.s[0] == out);
    char got[8];
    n = 16;
    CHECK(w3_recvfrom(in, got, 8, 0, from, &n) == 2 && got[0] == 'h' && n == 16 && from[0] == 2 && from[1] == 0 && from[4] == 127);
    u32 on = 1;
    CHECK(w3_ioctlsocket(in, (s32)0x8004667E, &on) == 0 && w3_recvfrom(in, got, 8, 0, 0, 0) == -1 && w3_WSAGetLastError() == 10035);
    CHECK(w3_sendto(out, "long one", 8, 0, a, 16) == 8);
    r = (Set){1, {in}};
    CHECK(w3_select(0, &r, 0, 0, wait) == 1 && w3_recvfrom(in, got, 4, 0, 0, 0) == -1 && w3_WSAGetLastError() == 10040);
    // nothing leaves this computer
    address(a, 0x08080808, 53);
    CHECK(w3_sendto(out, "x", 1, 0, a, 16) == -1 && w3_WSAGetLastError() == 10051);
    CHECK(w3_connect(out, a, 16) == -1 && w3_WSAGetLastError() == 10051);
    CHECK(w3_bind(out, a, 16) == -1 && w3_WSAGetLastError() == 10051);
    void *info;
    CHECK(w3_getaddrinfo("example.com", "80", 0, &info) == 11001 && !info);
    CHECK(w3_getaddrinfo("localhost", "80", 0, &info) == 0 && P32((u64)info + 4) == 2 && P64((u64)info + 16) == 16);
    u8 *addr = (u8 *)P64((u64)info + 32);
    CHECK(addr[0] == 2 && addr[3] == 80 && addr[4] == 127);
    // sending binds a socket: to the loopback address, or it would take datagrams from outside
    n = 16;
    CHECK(w3_getsockname(out, from, &n) == 0 && from[4] == 127 && (from[2] | from[3]));
    u8 six[28];
    u64 l6 = w3_socket(23, 1, 6);
    n = 28;
    CHECK(w3_listen(l6, 1) == 0 && w3_getsockname(l6, six, &n) == 0 && six[0] == 23 && six[23] == 1);
    w3_closesocket(l6);
    CHECK(w3_closesocket(in) == 0 && w3_closesocket(out) == 0);
    r = (Set){1, {in}};
    CHECK(w3_select(0, &r, 0, 0, wait) == -1 && w3_WSAGetLastError() == 10038);
    // a connection, with a listening socket that was never bound
    u64 l = w3_socket(2, 1, 6), c = w3_socket(2, 1, 6);
    s32 v = 1;
    CHECK(w3_setsockopt(c, 6, 1, &v, 4) == 0 && w3_setsockopt(c, 0xFFFF, 0x7777, &v, 4) == -1 && w3_WSAGetLastError() == 10042);
    struct linger wait5 = {0};
    socklen_t size = sizeof wait5;
    CHECK(w3_setsockopt(c, 0xFFFF, 0x80, &(u16[]){1, 5}, 4) == 0 && getsockopt((int)c, SOL_SOCKET, SO_LINGER_SEC, &wait5, &size) == 0);
    CHECK(wait5.l_onoff && wait5.l_linger == 5);  // seconds
    n = 16;
    CHECK(w3_listen(l, 0x7FFFFFFF) == 0 && w3_getsockname(l, a, &n) == 0 && a[4] == 127);
    CHECK(w3_connect(c, a, 16) == 0);
    n = 16;
    u64 s = w3_accept(l, from, &n);
    CHECK(s != ~0ull && from[4] == 127 && w3_send(s, "ok", 2, 0) == 2 && w3_recv(c, got, 8, 0) == 2 && got[1] == 'k');
    w3_closesocket(s);
    CHECK(w3_recv(c, got, 8, 0) == 0);
    w3_closesocket(c);
    w3_closesocket(l);
}

// ---- code the host calls as the game's: thunks with a body here
static void ends_itself(Ctx *c) { w3_ExitThread((u32)G(cx) + 1); }
static void threads(void) {
    HANDLE t = w3_CreateThread(0, 0, (void *)w3_thunk_new(ends_itself, "ends_itself"), (void *)41, 0, 0);
    u32 code = 0;
    CHECK(t && w3_WaitForSingleObject(t, 5000) == 0 && w3_GetExitCodeThread(t, &code) && code == 42);
    w3_CloseHandle(t);
}

static void sections(void) {
    HANDLE m = w3_CreateFileMappingA(~0ull, 0, 4, 0, 100000, "Local\\w3 unit");
    CHECK(m && w3_GetLastError() == 0);
    HANDLE o = w3_OpenFileMappingA(6, 0, "Local\\w3 unit");
    u8 *a = w3_MapViewOfFile(m, 6, 0, 0, 0), *b = o ? w3_MapViewOfFile(o, 6, 0, 0, 0) : 0;
    CHECK(a && b && a[99999] == 0);
    if (a && b) { a[99999] = 7; CHECK(b[99999] == 7); }
    w3_CloseHandle(m);
    w3_CloseHandle(o);
    CHECK(w3_UnmapViewOfFile(a) && (!b || b[99999] == 7));  // the view outlives the handles
    CHECK(w3_UnmapViewOfFile(b));  // the second view: one address here, but counted
    CHECK(!w3_OpenFileMappingA(6, 0, "Local\\w3 unit"));
}

// A window without an NSWindow (a dialog): its procedure notes the messages and the thread it runs on
static u32 seen[32], seen_count, seen_thread;
static void procedure(Ctx *c) {  // a DLGPROC: FALSE leaves the message to DefWindowProc
    u32 m = (u32)G(dx);
    seen_thread = w3_GetCurrentThreadId();
    if (seen_count < 32) seen[seen_count++] = m;
    if (m == 0x8001) w3_SetWindowLongPtrA((void *)G(cx), 0, (s64)(c->r8 + c->r9));
    G(ax) = m == 0x8001;
    c->sp += 8;
}
static void *window;
static s64 answer;
static void sends(Ctx *c) { answer = w3_SendMessageA(window, 0x8001, 40, 2); G(ax) = 0; c->sp += 8; }
static void messages(void) {
    window = w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(procedure, "procedure"), 5);
    CHECK(window && seen_count >= 1 && seen[0] == 0x110);
    u32 pid = 0;
    CHECK(w3_GetWindowThreadProcessId(window, &pid) == w3_GetCurrentThreadId() && pid == w3_GetCurrentProcessId());
    CHECK(w3_SetWindowLongPtrA(window, -21, 77) == 0 && w3_GetWindowLongPtrA(window, -21) == 77);
    CHECK(w3_GetWindowLongPtrA(window, 4096) == 0 && w3_GetLastError() == 1413);
    CHECK(w3_SendMessageA(window, 0x8001, 1, 2) == 3);
    // from another thread: it runs here, while this thread waits for messages
    HANDLE t = w3_CreateThread(0, 0, (void *)w3_thunk_new(sends, "sends"), 0, 0, 0);
    seen_thread = 0;
    MSG m;
    for (int i = 0; i < 5000 && w3_WaitForSingleObject(t, 1); i++) w3_PeekMessageA(&m, 0, 0, 0, 1);
    CHECK(w3_WaitForSingleObject(t, 0) == 0 && answer == 42 && seen_thread == w3_GetCurrentThreadId());
    w3_CloseHandle(t);
    // a new size: asked, told, then WM_SIZE without WM_MOVE; the same size again says only "asked"
    seen_count = 0;
    CHECK(w3_SetWindowPos(window, 0, 9, 9, 300, 200, 2) && seen_count == 3 && seen[0] == 0x46 && seen[1] == 0x47 && seen[2] == 5);
    seen_count = 0;
    CHECK(w3_SetWindowPos(window, 0, 0, 0, 300, 200, 2) && seen_count == 1 && seen[0] == 0x46);
    CHECK(w3_DestroyWindow(window) && !w3_GetWindowThreadProcessId(window, 0));
}

// The focus goes with the activation and comes back with it
static void focus(void) {
    void *h = w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(procedure, "procedure"), 0);
    MSG m;
    for (int round = 0; round < 2; round++) {
        seen_count = 0;
        w3_window_active(h, 1);
        while (w3_PeekMessageA(&m, h, 0, 0, 1)) w3_DispatchMessageA(&m);
        CHECK(seen_count == 3 && seen[2] == 7);  // ACTIVATEAPP, ACTIVATE, SETFOCUS
        seen_count = 0;
        w3_window_active(h, 0);
        while (w3_PeekMessageA(&m, h, 0, 0, 1)) w3_DispatchMessageA(&m);
        CHECK(seen_count == 3 && seen[2] == 8);  // KILLFOCUS
    }
    w3_DestroyWindow(h);
}

// Keys, buttons, movement and the wheel: WM_INPUT with its RAWINPUT, then the old message; nothing is left held
// when the window loses the keyboard
static u32 next(void *h, u8 *raw, MSG *m) {  // the next message; the RAWINPUT of a WM_INPUT
    memset(raw, 0, 48);
    if (!w3_PeekMessageA(m, h, 0, 0, 1)) return 0;
    u32 size = 48;
    if (m->message == 0xFF && w3_GetRawInputData(m->lParam, 0x10000003, raw, &size, 24) != P32((u64)raw + 4)) return 0xBAD;
    return m->message;
}
static void input(void) {
    void *h = w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(procedure, "procedure"), 0);
    CHECK(w3_SetWindowPos(h, 0, 100, 100, 400, 300, 0));
    MSG m;
    while (w3_PeekMessageA(&m, h, 0, 0, 1)) {}
    POINT o = {10, 20};
    CHECK(w3_ClientToScreen(h, &o));
    u8 raw[48];
    u64 r = (u64)raw;
    u32 size = 0;

    // not registered: the old message alone
    w3_input_key(h, 13, 1);                                             // W
    CHECK(next(h, raw, &m) == 0x100 && m.wParam == 'W' && m.lParam == (0x11 << 16 | 1) && !next(h, raw, &m));
    w3_input_key(h, 13, 2);
    CHECK(next(h, raw, &m) == 0x100 && m.lParam == (1 << 30 | 0x11 << 16 | 1));
    w3_input_key(h, 13, 0);
    CHECK(next(h, raw, &m) == 0x101 && (u32)m.lParam == 0xC0110001);
    w3_input_key(h, 13, 0);                                             // already up
    CHECK(!next(h, raw, &m));

    struct { u16 page, usage; u32 flags; u64 hwnd; } d[2] = {{1, 6, 0, 0}, {1, 2, 0, 0}};
    CHECK(!w3_RegisterRawInputDevices(d, 2, 12) && w3_RegisterRawInputDevices(d, 2, 16));
    w3_input_key(h, 124, 1);                                            // right arrow: an extended key
    CHECK(next(h, raw, &m) == 0xFF && P32(r) == 1 && P32(r + 4) == 40 && P16(r + 24) == 0x4D && P16(r + 26) == 2 && P16(r + 30) == 0x27 && P32(r + 32) == 0x100);
    HANDLE key = m.lParam;
    CHECK(next(h, raw, &m) == 0x100 && m.wParam == 0x27 && m.lParam == (0x14D << 16 | 1));
    CHECK(w3_GetRawInputData(key, 0x10000003, 0, &size, 24) == 0 && size == 40);
    size = 39;
    CHECK(w3_GetRawInputData(key, 0x10000003, raw, &size, 24) == (u32)-1 && w3_GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    CHECK(w3_GetRawInputData(key + 1, 0x10000003, raw, &size, 24) == (u32)-1 && w3_GetLastError() == ERROR_INVALID_HANDLE);
    CHECK((u16)w3_GetAsyncKeyState(0x27) == 0x8001 && (u16)w3_GetAsyncKeyState(0x27) == 0x8000);

    w3_input_key(h, 60, 1);                                             // right shift: raw input does not tell the side
    CHECK(next(h, raw, &m) == 0xFF && P16(r + 24) == 0x36 && P16(r + 30) == 0x10 && next(h, raw, &m) == 0x100);
    CHECK(w3_GetAsyncKeyState(0xA1) < 0 && w3_GetAsyncKeyState(0x10) < 0 && w3_GetAsyncKeyState(0xA0) == 0);

    for (u32 code = 54; code <= 55; code++) {                           // Command, right and left: Alt
        w3_input_key(h, code, 1);
        CHECK(next(h, raw, &m) == 0xFF && P16(r + 24) == 0x38 && P16(r + 26) == (code == 54 ? 2 : 0) && P16(r + 30) == 0x12 && P32(r + 32) == 0x104);
        CHECK(next(h, raw, &m) == 0x104 && m.wParam == 0x12 && w3_GetAsyncKeyState(code == 54 ? 0xA5 : 0xA4) < 0);
        w3_input_key(h, 13, 1);                                         // W with it
        CHECK(next(h, raw, &m) == 0xFF && P16(r + 30) == 'W' && next(h, raw, &m) == 0x104 && m.wParam == 'W');
        w3_input_key(h, 13, 0);
        CHECK(next(h, raw, &m) == 0xFF && next(h, raw, &m) == 0x105);
        w3_input_key(h, code, 0);
        CHECK(next(h, raw, &m) == 0xFF && P32(r + 32) == 0x105 && next(h, raw, &m) == 0x105 && w3_GetAsyncKeyState(0x12) >= 0);
    }

    w3_input_button(h, 0, 1, o.x, o.y);
    CHECK(next(h, raw, &m) == 0xFF && P32(r) == 0 && P32(r + 4) == 48 && P32(r + 28) == 1);
    CHECK(next(h, raw, &m) == 0x201 && m.wParam == (4 | 1) && m.lParam == (20 << 16 | 10));
    w3_input_move(h, -3, 7, o.x, o.y);
    CHECK(next(h, raw, &m) == 0xFF && (s32)P32(r + 36) == -3 && P32(r + 40) == 7 && P32(r + 28) == 0 && next(h, raw, &m) == 0x200);
    w3_input_wheel(h, -2, o.x, o.y);
    CHECK(next(h, raw, &m) == 0xFF && P32(r + 28) == (0x400 | (u32)(u16)-240 << 16) && next(h, raw, &m) == 0x20A && (s16)(m.wParam >> 16) == -240);
    w3_input_button(h, 0, 0, o.x - 500, o.y);                           // released outside: the game must hear it
    CHECK(next(h, raw, &m) == 0xFF && P32(r + 28) == 2 && !next(h, raw, &m));
    w3_input_button(h, 1, 1, o.x - 500, o.y);                           // pressed outside
    CHECK(!next(h, raw, &m));
    w3_SetCapture(h);
    w3_input_button(h, 1, 1, o.x - 500, o.y);
    CHECK(next(h, raw, &m) == 0xFF && P32(r + 28) == 4 && next(h, raw, &m) == 0x204 && (s16)m.lParam == -490);
    w3_ReleaseCapture();

    w3_input_release(h);                                                // arrow, shift and the right button
    int ups = 0, left = 0;
    for (u32 n; (n = next(h, raw, &m)); left++) ups += n == 0xFF && (P32(r) ? P16(r + 26) & 1 : P32(r + 28) == 8);
    CHECK(ups == 3 && left == 3 && w3_GetAsyncKeyState(0x27) >= 0 && w3_GetAsyncKeyState(0x10) >= 0 && w3_GetAsyncKeyState(2) >= 0);

    d[0].flags = 0x30; d[1].flags = 1;                                  // no old messages; no mouse
    CHECK(w3_RegisterRawInputDevices(d, 2, 16));
    w3_input_key(h, 0, 1);
    CHECK(next(h, raw, &m) == 0xFF && !next(h, raw, &m));
    w3_input_move(h, 1, 1, o.x, o.y);
    CHECK(next(h, raw, &m) == 0x200 && !next(h, raw, &m));
    w3_input_release(h);
    w3_window_active(h, 1);
    while (next(h, raw, &m)) {}
    w3_input_key(h, 13, 1);
    CHECK(next(h, raw, &m) == 0xFF);
    w3_window_active(h, 0);                                             // the key goes up before the window hears it is inactive
    CHECK(next(h, raw, &m) == 0xFF && P16(r + 26) == 1 && next(h, raw, &m) == 0x1C);
    while (next(h, raw, &m)) {}
    w3_input_key(h, 13, 1);
    w3_window_active(h, 0);                                             // also when it was inactive already
    CHECK(next(h, raw, &m) == 0xFF && next(h, raw, &m) == 0xFF && P16(r + 26) == 1 && !next(h, raw, &m));
    d[0].flags = 1;
    CHECK(w3_RegisterRawInputDevices(d, 1, 16));
    w3_DestroyWindow(h);
}

// A picture twice as wide as its window: bars above and below, and the pointer goes by the picture
static void bars(void) {
    void *h = w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(procedure, "procedure"), 0);
    CHECK(w3_SetWindowPos(h, 0, 100, 100, 440, 440, 0));
    w3_ShowWindow(h, 5);
    MSG m;
    while (w3_PeekMessageA(&m, h, 0, 0, 1)) {}
    POINT o = {0, 0};
    RECT c;
    CHECK(w3_ClientToScreen(h, &o) && w3_GetClientRect(h, &c));
    int w = c.right, t = c.bottom, x = o.x + w / 2, y = o.y + t / 2;
    w3win_picture(h, 1920, 1920 * t / w);                               // the shape of the window
    w3win_pointer_to_game(&x, &y);
    CHECK(x == o.x + w / 2 && y == o.y + t / 2);
    w3win_picture(h, 2 * w, t);                                         // it takes the middle half of the height
    y = o.y + t / 4 + t / 8;
    w3win_pointer_to_game(&x, &y);
    CHECK(x == o.x + w / 2 && abs(y - (o.y + t / 4)) <= 2);
    w3win_pointer_from_game(&x, &y);
    CHECK(x == o.x + w / 2 && abs(y - (o.y + t / 4 + t / 8)) <= 1);
    y = o.y + t - 1;                                                    // on a bar: the edge of the picture
    w3win_pointer_to_game(&x, &y);
    CHECK(y == o.y + t - 1);
    y = o.y + 1;
    w3win_pointer_to_game(&x, &y);
    CHECK(y == o.y);
    x = o.x + w, y = o.y + t;                                           // the corner of the rectangle for ClipCursor
    w3win_pointer_from_game(&x, &y);
    CHECK(x == o.x + w && abs(y - (o.y + t / 4 + t / 2)) <= 1);
    x = o.x - 5, y = o.y + 1;                                           // outside
    w3win_pointer_to_game(&x, &y);
    CHECK(x == o.x - 5 && y == o.y + 1);
    w3_input_move(h, 0, 0, o.x + 10, o.y + t / 4 + t / 8);
    CHECK(w3_PeekMessageA(&m, h, 0x200, 0x200, 1) && (m.lParam & 0xFFFF) == 10 && abs((int)(m.lParam >> 16) - t / 4) <= 2);
    w3win_picture(h, 0, 0);
    y = o.y + 1;
    w3win_pointer_to_game(&x, &y);
    CHECK(y == o.y + 1);
    w3_DestroyWindow(h);
}

// A thread ends without reading its messages: who sent to its window gets 0, before the end and after it
static void owner(Ctx *c) {
    __atomic_store_n(&window, w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(procedure, "procedure"), 0), __ATOMIC_RELEASE);
    w3_Sleep(200);
    G(ax) = 0; c->sp += 8;
}
static void orphans(void) {
    window = 0;
    HANDLE o = w3_CreateThread(0, 0, (void *)w3_thunk_new(owner, "owner"), 0, 0, 0);
    while (!__atomic_load_n(&window, __ATOMIC_ACQUIRE)) w3_Sleep(1);
    for (int i = 0; i < 2; i++) {
        answer = 5;
        HANDLE t = w3_CreateThread(0, 0, (void *)w3_thunk_new(sends, "sends"), 0, 0, 0);
        CHECK(w3_WaitForSingleObject(t, 3000) == 0 && answer == 0);
        w3_CloseHandle(t);
        CHECK(w3_WaitForSingleObject(o, 3000) == 0);
    }
    w3_CloseHandle(o);
}

// A dialog that ends itself in WM_INITDIALOG leaves no handle
static void quitter(Ctx *c) {
    if ((u32)G(dx) == 0x110) w3_DestroyWindow((void *)G(cx));
    G(ax) = 0; c->sp += 8;
}
static void gone(void) { CHECK(!w3_CreateDialogParamA(0, 0, 0, (void *)w3_thunk_new(quitter, "quitter"), 0)); }

// XAudio2 (xaudio.c) without an output: it takes buffers at the speed they would play at
static u64 stack[16];  // [5] and [6]: the fifth and the sixth argument
static u64 method(void *object, int slot, u64 a, u64 b, u64 d) {  // a method called as the game does
    Ctx c = {0};
    c.sp = (u64)&stack[0];
    c.cx = (u64)object; c.dx = a; c.r8 = b; c.r9 = d;
    u64 address = (*(u64 **)object)[slot];
    w3_thunk[(address - w3_thunk_base) / 16].fn(&c);
    CHECK(c.sp == (u64)&stack[1]);
    return c.ax;
}
static void film_sound(void) {
    w3win_sound_off = 1;
    struct __attribute__((packed)) { u16 tag, channels; u32 rate, bytes; u16 block, bits, extra; } format = {3, 6, 48000, 48000 * 24, 24, 32, 0};
    struct __attribute__((packed)) { u32 flags, bytes; u64 data; u32 begin, length, loop_begin, loop_length, loops; u64 context; } buffer = {0};
    struct __attribute__((packed)) { u64 context; u32 queued; u64 played; } state;
    static float sound[2400 * 6];  // 50 ms
    void *x = 0, *master = 0, *voice = 0;
    CHECK(sizeof buffer == 44 && sizeof state == 20);
    CHECK(w3_XAudio2Create(&x, 0, 1) == S_OK && x);
    CHECK((s32)method(x, 5, (u64)&voice, (u64)&format, 0) < 0 && !voice);  // no mastering voice yet
    CHECK(method(x, 7, (u64)&master, 0, 48000) == 0 && master);
    CHECK(method(x, 5, (u64)&voice, (u64)&format, 0) == 0 && voice);
    buffer.bytes = sizeof sound; buffer.data = (u64)sound;
    for (int i = 1; i <= 3; i++) { buffer.context = (u64)i; CHECK(method(voice, 21, (u64)&buffer, 0, 0) == 0); }
    buffer.bytes = 25;  // not whole frames
    CHECK((s32)method(voice, 21, (u64)&buffer, 0, 0) < 0);
    w3_Sleep(20);
    method(voice, 25, (u64)&state, 0, 0);
    CHECK(state.queued == 3 && state.played == 0 && state.context == 1);  // not started
    struct timespec t0, t1;
    clock_gettime(CLOCK_UPTIME_RAW, &t0);
    CHECK(method(voice, 19, 0, 0, 0) == 0);
    w3_Sleep(70);
    method(voice, 25, (u64)&state, 0, 0);
    clock_gettime(CLOCK_UPTIME_RAW, &t1);
    s64 most = ((t1.tv_sec - t0.tv_sec) * 1000000000 + t1.tv_nsec - t0.tv_nsec) * 48 / 1000000 + 1;
    CHECK(state.played >= 69 * 48 && (s64)state.played <= most);
    CHECK(state.queued == 3 - state.played / 2400);
    CHECK(method(voice, 20, 0, 0, 0) == 0);
    method(voice, 25, (u64)&state, 0, 0);
    u64 stopped = state.played;
    w3_Sleep(20);
    method(voice, 25, (u64)&state, 0, 0);
    CHECK(state.played == stopped);
    CHECK(method(voice, 19, 0, 0, 0) == 0);
    w3_Sleep(200);
    method(voice, 25, (u64)&state, 0, 0);
    CHECK(state.queued == 0 && state.played == 7200 && state.context == 0);
    // the time without buffers is not taken from the next one
    buffer.bytes = sizeof sound;
    CHECK(method(voice, 21, (u64)&buffer, 0, 0) == 0);
    method(voice, 25, (u64)&state, 0, 0);
    CHECK(state.queued == 1 && state.played < 9600);
    CHECK(method(voice, 20, 0, 0, 0) == 0 && method(voice, 22, 0, 0, 0) == 0);
    method(voice, 25, (u64)&state, 0, 0);
    CHECK(state.queued == 0);
    for (int i = 0; i < 64; i++) CHECK(method(voice, 21, (u64)&buffer, 0, 0) == 0);
    CHECK((s32)method(voice, 21, (u64)&buffer, 0, 0) < 0);  // the queue is full
    method(voice, 18, 0, 0, 0);
    method(master, 18, 0, 0, 0);
    CHECK(method(x, 1, 0, 0, 0) == 2 && method(x, 2, 0, 0, 0) == 1 && method(x, 2, 0, 0, 0) == 0);
}

// An output whose device stops and comes back, as when macOS moves to another one: the frames of the gap are dropped,
// so that what follows is in time (sound.c). The clock is ours: nothing here depends on the load of the machine
static u64 heard, dropped;
static void count(void *user, float *stereo, u32 frames) { (void)user; *(stereo ? &heard : &dropped) += frames; }
static void sound_gap(void) {
    enum { BLOCK = 480 };
    const u64 ms = 1000000, start = 5000 * ms;
    static float stereo[2 * BLOCK];
    w3win_sound_off = 1;
    w3win_sound_clock = start;
    SoundOut *o = w3win_sound_open(48000, count, 0);
    CHECK(o != 0);
    w3win_sound_clock += 40 * ms;
    w3win_sound_catch_up(o);
    CHECK(dropped == 0);                                                  // not started
    w3win_sound_start(o);
    w3win_sound_clock += 40 * ms;
    w3win_sound_catch_up(o);
    CHECK(dropped == 40 * 48 && heard == 0);                              // no device yet
    // a request comes 12 ms before its frames sound, and the game looks after each
#define DEVICE(n) for (int d = 0; d < (n); d++) { w3win_sound_take(o, stereo, BLOCK, w3win_sound_clock + 12 * ms); w3win_sound_clock += 10 * ms; w3win_sound_catch_up(o); }
#define DROPPED(t) CHECK(dropped + 2 >= (t) * 48 && dropped <= (t) * 48); dropped = 0
    dropped = 0;
    DEVICE(100)
    DROPPED(12);                                                          // to the first frame of the device
    CHECK(heard == 100 * BLOCK);
    for (int i = 0; i < 10; i++) { w3win_sound_clock += 15 * ms; DEVICE(3) }  // short gaps add up
    DROPPED(150);
    for (int i = 0; i < 1000; i++) { w3win_sound_clock += ms / 100; DEVICE(1) }  // a slower device is not a gap
    DROPPED(0);
    w3win_sound_clock += 300 * ms;                                        // nobody looks before the device is back
    DEVICE(10)
    DROPPED(300);
    for (int i = 0; i < 30; i++) { w3win_sound_clock += 10 * ms; w3win_sound_catch_up(o); }  // the game looks meanwhile
    CHECK(dropped > 250 * 48);
    DEVICE(10)
    DROPPED(300);
    heard = 0;
    for (int i = 0; i < 4; i++) w3win_sound_take(o, stereo, BLOCK, w3win_sound_clock + (12 + 10 * i) * ms);  // several requests at once
    w3win_sound_clock += 40 * ms;
    DEVICE(10)
    DROPPED(0);
    CHECK(heard == 14 * BLOCK);
    w3win_sound_stop(o);
    w3win_sound_clock += 1000 * ms;
    w3win_sound_catch_up(o);
    CHECK(dropped == 0);
    w3win_sound_start(o);                                                 // the pause is not a gap
    w3win_sound_catch_up(o);
    CHECK(dropped == 0);
    w3win_sound_close(o);
    w3win_sound_clock = 0;
}

// WASAPI (wasapi.c) the way Wwise uses it, without an output: the buffer empties in time and the event comes
static void game_sound(void) {
    w3win_sound_off = 1;
    static const u32 devices_class[4] = {0xBCDE0395}, devices[4] = {0xA95664D2}, client_id[4] = {0x1CB9AD4C}, render_id[4] = {0xF294ACFC}, spatial[4] = {0xBBF8E066};
    static const u32 format_key[5] = {0xF19F064D, 0, 0, 0, 0}, name_key[5] = {0xA45C254E, 0, 0, 0, 14};
    void *all = 0, *list = 0, *device = 0, *store = 0, *client = 0, *render = 0;
    u32 n = 9, size = 0, queued = 9;
    CHECK(w3_CoCreateInstance((const GUID *)devices_class, 0, 0x17, (const GUID *)devices, &all) == S_OK && all);
    CHECK(method(all, 3, 1, 1, (u64)&list) == 0 && method(list, 3, (u64)&n, 0, 0) == 0 && n == 0);  // nothing records
    CHECK(method(all, 3, 0, 1, (u64)&list) == 0 && method(list, 3, (u64)&n, 0, 0) == 0 && n == 1);
    CHECK(method(list, 4, 0, (u64)&device, 0) == 0 && device && (s32)method(list, 4, 1, (u64)&store, 0) < 0 && !store);
    void *same = 0;
    CHECK(method(all, 4, 0, 1, (u64)&same) == 0 && same == device);

    struct { u16 type, pad[3]; u64 a, b; } v;
    CHECK(method(device, 4, 0, (u64)&store, 0) == 0 && store);
    CHECK(method(store, 5, (u64)format_key, (u64)&v, 0) == 0 && v.type == 65 && (u32)v.a == 40 && P16(v.b) == 0xFFFE && P16(v.b + 2) == 2 && P32(v.b + 24) == 3);
    w3_PropVariantClear(&v);
    CHECK(method(store, 5, (u64)name_key, (u64)&v, 0) == 0 && v.type == 31 && P16(v.a) == 'm');
    w3_PropVariantClear(&v);

    stack[5] = (u64)&client;
    CHECK((s32)method(device, 3, (u64)spatial, 1, 0) == E_NOINTERFACE && !client);
    CHECK(method(device, 3, (u64)client_id, 0x17, 0) == 0 && client);
    CHECK((u32)method(client, 4, (u64)&size, 0, 0) == 0x88890001);                  // not initialised
    void *format = 0;
    CHECK(method(client, 8, (u64)&format, 0, 0) == 0 && P32((u64)format + 4) == 48000);
    stack[5] = 0; stack[6] = (u64)format;
    CHECK(method(client, 3, 0, 0x40000, 426667) == 0);                              // 42.67 ms, with an event
    CHECK((u32)method(client, 3, 0, 0x40000, 426667) == 0x88890002);
    CHECK(method(client, 4, (u64)&size, 0, 0) == 0 && size == 2049);
    CHECK((u32)method(client, 10, 0, 0, 0) == 0x88890014);                          // no event yet
    HANDLE event = w3_CreateEventW(0, 0, 0, 0);
    CHECK(method(client, 13, event, 0, 0) == 0);
    CHECK(method(client, 14, (u64)render_id, (u64)&render, 0) == 0 && render);

    u64 data = 0;
    CHECK(method(render, 3, 2000, (u64)&data, 0) == 0 && data);
    CHECK((u32)method(render, 3, 1, (u64)&data, 0) == 0x88890007);                  // one at a time
    CHECK(method(render, 4, 2000, 2, 0) == 0);
    CHECK((u32)method(render, 3, 50, (u64)&data, 0) == 0x88890006 && !data);        // 49 frames are free
    w3_Sleep(20);
    CHECK(method(client, 6, (u64)&queued, 0, 0) == 0 && queued == 2000);            // not started
    CHECK(method(client, 10, 0, 0, 0) == 0);
    for (int i = 0; i < 5; i++) CHECK(w3_WaitForSingleObject(event, 1000) == 0);
    method(client, 6, (u64)&queued, 0, 0);
    CHECK(queued < 2000);
    for (int i = 0; i < 300 && queued; i++) { w3_Sleep(2); method(client, 6, (u64)&queued, 0, 0); }
    CHECK(queued == 0);                                                             // and never below
    CHECK(method(render, 3, 2049, (u64)&data, 0) == 0 && method(render, 4, 2049, 0, 0) == 0);  // around the end of the ring
    CHECK(method(client, 11, 0, 0, 0) == 0 && method(client, 11, 0, 0, 0) == 1);
    CHECK(method(client, 12, 0, 0, 0) == 0 && method(client, 6, (u64)&queued, 0, 0) == 0 && queued == 0);
    CHECK(method(render, 2, 0, 0, 0) == 1 && method(client, 2, 0, 0, 0) == 0);      // one object, two counts in one
    w3_CoTaskMemFree(format);
    w3_CloseHandle(event);

    // the mix of 5.1 to stereo: the LFE left out
    SoundFormat f = {48000, 6, 24, 1};
    float six[6] = {0.5f, 0.25f, 0.1f, 1, 0.2f, 0.4f}, two[2] = {0, 0};
    w3win_sound_mix(two, six, 1, &f, 0);
    CHECK(two[0] > 0.711f && two[0] < 0.713f && two[1] > 0.603f && two[1] < 0.605f);
    s16 mono = -16384;
    SoundFormat g = {48000, 1, 2, 0};
    w3win_sound_mix(two, &mono, 1, &g, &(float){0.5f});
    CHECK(two[0] > 0.461f && two[0] < 0.463f);
}

static void answers(void) {
    CHECK(w3_MapVirtualKeyA('W', 0) == 0x11 && w3_MapVirtualKeyA(0x11, 1) == 'W' && w3_MapVirtualKeyA(0x36, 3) == 0xA1);
    CHECK(w3_MapVirtualKeyA(0x1C, 1) == 0x0D && w3_MapVirtualKeyA(0x39, 1) == ' ' && w3_MapVirtualKeyA(0x3B, 1) == 0x70 && w3_MapVirtualKeyA(0x58, 1) == 0x7B);
    CHECK(w3_MapVirtualKeyA(0x48, 1) == 0x26 && w3_MapVirtualKeyA(0x50, 1) == 0x28 && w3_MapVirtualKeyA(0x4B, 1) == 0x25 && w3_MapVirtualKeyA(0x4D, 1) == 0x27);
    u32 r[2][8] = {0};
    CHECK(w3_SystemFunction036(r[0], 32) == 1 && w3_SystemFunction036(r[1], 32) == 1 && memcmp(r[0], r[1], 32));
    // FSR: one version, and the jitter of a 3/2 scale: 18 offsets inside a pixel
    u64 count = 0, ids[2] = {0, 5}, names[2] = {0, 5}, q[7] = {4, 0, 0x10000, 0, (u64)&count, 0, 0};
    CHECK(w3_ffxQuery(0, q) == 0 && count == 1);
    q[5] = (u64)ids, q[6] = (u64)names;
    CHECK(w3_ffxQuery(0, q) == 0 && count == 1 && ids[0] && ids[1] == 5 && *(char *)names[0] == '3' && names[1] == 5);
    s32 phases = 0;
    u64 j[4] = {0x10004, 0, 1280 | 1920ull << 32, (u64)&phases};
    CHECK(w3_ffxQuery(0, j) == 0 && phases == 18);
    f32 x = 9, y = 9;
    u64 o[5] = {0x10005, 0, 0 | 18ull << 32, (u64)&x, (u64)&y};
    CHECK(w3_ffxQuery(0, o) == 0 && x == 0 && y > -0.17f && y < -0.16f);
    // the render size of a quality mode, as FSR's: quality is 3/2, ultra performance 3, none past it
    u32 w = 0, h = 0;
    u64 rq[6] = {0x10003, 0, 1920 | 1080ull << 32, 1, (u64)&w, (u64)&h};
    CHECK(w3_ffxQuery(0, rq) == 0 && w == 1280 && h == 720);
    rq[3] = 4;
    CHECK(w3_ffxQuery(0, rq) == 0 && w == 640 && h == 360);
    rq[3] = 5;
    CHECK(w3_ffxQuery(0, rq) == 6);
    f32 ratio = 0;
    u64 rr[4] = {0x10002, 0, 2, (u64)&ratio};
    CHECK(w3_ffxQuery(0, rr) == 0 && ratio == 1.7f);
    // without the graphics library (this test has none) no upscale context, and none to use or free
    void *context = (void *)1;
    u64 create[6] = {0x10000, 0, 0x28 | 1280ull << 32, 720 | 1920ull << 32, 1080, 0}, dispatch[2] = {0x10001, 0};
    CHECK(w3_ffxCreateContext(&context, create, 0) == 4 && !context);
    // nor frame generation or a swap chain for it
    create[0] = 0x20001;
    CHECK(w3_ffxCreateContext(&context, create, 0) == 4 && !context);
    create[0] = 0x30006;
    CHECK(w3_ffxCreateContext(&context, create, 0) == 4 && !context);
    CHECK(w3_ffxDispatch(&context, dispatch) == 6 && w3_ffxDestroyContext(&context, 0) == 6);
}

static void *body(void *arg) {
    (void)arg;
    // SLists: 8 threads take entries off and put them back; none is lost, none is held by two at once
    w3_InitializeSListHead(slist);
    for (int i = 0; i < 16; i++) w3_InterlockedPushEntrySList(slist, &entries[i]);
    counter = 0;
    run(8, slist_turn, 0);
    CHECK(counter == 0 && (slist[0] & 0xFFFF) == 16);
    u64 count = 0, taken = 0;
    for (Entry *e = w3_InterlockedFlushSList(slist); e; e = (Entry *)e->next) count++, taken |= 1ull << (e - entries);
    CHECK(count == 16 && taken == 0xFFFF && !w3_InterlockedPopEntrySList(slist));

    // critical sections: 8 threads, recursion inside; a condition wait restores a recursive hold
    w3_InitializeCriticalSection(cs);
    counter = 0;
    run(8, cs_add, 0);
    CHECK(counter == 800000);
    CHECK(P32((u64)cs + 8) == 0xFFFFFFFFu && P32((u64)cs + 12) == 0);  // LockCount -1, RecursionCount 0
    w3_EnterCriticalSection(cs);
    w3_EnterCriticalSection(cs);
    pthread_t t;
    Start s = {waker, 0};
    pthread_create(&t, 0, start, &s);
    while (!flag) CHECK(w3_SleepConditionVariableCS(&cv, cs, 5000));
    CHECK(P32((u64)cs + 12) == 2 && P64((u64)cs + 16) == w3_thread_id());
    w3_LeaveCriticalSection(cs);
    w3_LeaveCriticalSection(cs);
    pthread_join(t, 0);

    // virtual memory with 16 KB pages: a commit of 1 byte is a whole page, a protection of part of a
    // page leaves it as it is, a decommit gives zeros on the next commit
    u8 *r = w3_VirtualAlloc(0, 0x40000, 0x2000, 1);
    CHECK(r && ((u64)r & 0xFFFF) == 0);
    u8 *c = w3_VirtualAlloc(r + 0x4001, 1, 0x1000, 4);
    MBI m;
    CHECK(c == r + 0x4000 && w3_VirtualQuery(c, &m, sizeof m) == 48 && m.size == 0x4000 && m.state == 0x1000);
    c[0x3FFF] = 1;
    u32 old;
    CHECK(w3_VirtualProtect(c + 0x100, 0x40, 2, &old) && old == 4);
    c[0x100] = 2;  // still writable
    CHECK(w3_VirtualQuery(c, &m, sizeof m) && m.protect == 4);
    CHECK(w3_VirtualFree(c, 0x4000, 0x4000));
    CHECK(w3_VirtualAlloc(c, 0x4000, 0x1000, 4) == c && c[0x3FFF] == 0 && c[0x100] == 0);
    CHECK(w3_VirtualFree(r, 0, 0x8000));

    // VirtualQuery outside reservations: the malloc heap is committed, the zero page is free
    void *h = malloc(1000);
    CHECK(w3_VirtualQuery(h, &m, sizeof m) && m.state == 0x1000 && m.protect == 4);
    CHECK(w3_VirtualQuery((void *)0x2000, &m, sizeof m) && m.state == 0x10000);
    free(h);

    // heap: growing far keeps the contents and the size asked for
    HANDLE heap = w3_GetProcessHeap();
    u8 *p = w3_HeapAlloc(heap, 0, 5);
    memcpy(p, "abcde", 5);
    p = w3_HeapReAlloc(heap, 8, p, 1 << 20);
    CHECK(!memcmp(p, "abcde", 5) && p[(1 << 20) - 1] == 0 && w3_HeapSize(heap, 0, p) == 1u << 20);
    CHECK(w3_HeapFree(heap, 0, p));

    // a name goes with its last handle
    static const WCHAR name[] = {'n', 0};
    HANDLE a = w3_CreateEventW(0, 1, 0, name), b = w3_CreateEventW(0, 1, 0, name);
    CHECK(w3_GetLastError() == ERROR_ALREADY_EXISTS);
    w3_CloseHandle(a);
    w3_CloseHandle(b);
    HANDLE n = w3_CreateEventW(0, 1, 0, name);
    CHECK(w3_GetLastError() == 0 && w3_WaitForSingleObject(n, 0) == WAIT_TIMEOUT_);
    w3_CloseHandle(n);
    // a timed wait takes about as long as asked
    struct timespec t0, t1;
    HANDLE e = w3_CreateEventW(0, 0, 0, 0);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK(w3_WaitForSingleObject(e, 30) == WAIT_TIMEOUT_);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    s64 ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(ms >= 29 && ms < 500);
    w3_CloseHandle(e);
    // a mutex is not taken by a second CreateMutexA with owned set
    HANDLE m1 = w3_CreateMutexA(0, 1, "m");
    CHECK(w3_GetLastError() == 0);
    HANDLE m2 = w3_CreateMutexA(0, 1, "m");
    CHECK(w3_GetLastError() == ERROR_ALREADY_EXISTS && m2 && m2 != m1);
    w3_CloseHandle(m1);
    w3_CloseHandle(m2);
    // Winsock: WSAStartup succeeds and caps the version at 2.2; sockets stay on this computer
    u8 wsa[408];
    CHECK(w3_WSAStartup(0x0002, wsa) == 0 && wsa[0] == 2 && wsa[1] == 0 && wsa[2] == 2 && wsa[3] == 2);
    CHECK(w3_WSAStartup(0x0303, wsa) == 0 && wsa[0] == 2 && wsa[1] == 2);
    CHECK(w3_WSAStartup(0x0101, wsa) == 0 && wsa[0] == 1 && wsa[1] == 1);
    CHECK(w3_WSAStartup(0x0100, wsa) == 10092);
    sockets();
    CHECK(w3_WSACleanup() == 0 && w3_WSACleanup() == 0 && w3_WSACleanup() == 0 && w3_WSACleanup() == -1 && w3_WSAGetLastError() == 10093);
    files();
    threads();
    sections();
    messages();
    focus();
    input();
    bars();
    orphans();
    gone();
    answers();
    film_sound();
    sound_gap();
    game_sound();
    // text: a 4-byte UTF-8 sequence cut short is one replacement per byte
    WCHAR w[8];
    CHECK(w3_MultiByteToWideChar(65001, 0, "\xf0\x9f\x98", 3, w, 8) == 3 && w[0] == 0xFFFD && w[2] == 0xFFFD);
    return 0;
}

// What CreateThread and calls of thunks need of an image: the stack size in its header, the thunk area
static void image(void) {
    u8 *h = mmap((void *)IMG, 1 << 14, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
    if (h != (u8 *)IMG) { perror("mmap"); exit(1); }
    Q32(IMG + 0x3C, 0x80);
    Q64(IMG + 0x80 + 24 + 72, 1 << 20);
    w3_thunk_base = (u64)mmap(0, 16 * W3_THUNKS, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
}

int main(void) {
    image();
    game_thread(body, 0);
    if (failures) return 1;
    puts("ok");
    return 0;
}
