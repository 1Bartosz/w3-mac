// two.exe: a program and its DLL (guest.c) recompiled into one library (recomp/generate.py --module), as
// witcher3.exe with PhysX3Common_x64.dll. Built by build.sh without Windows or a CRT. One line per check,
// deterministic, no addresses; the same program runs on Windows. What it covers:
//   calls through the import table of one image to the exports of the other, with stack and float arguments, data
//   exports, relocated pointers in the DLL, calls back into the exe; TLS of both images in two threads, TLS callbacks
//   and DllMain at process attach, thread attach and detach, in their order; the module functions on both; unwind
//   data and an exception that starts in the DLL and is handled in the exe; the SList functions PhysX uses.
#include "two.h"

static char buf[256];
static u32 len;
static void put(const char *s) { while (*s && len < sizeof buf) buf[len++] = *s++; }
static void put_dec(int v) {
    char t[12];
    int n = 0;
    u32 u = v < 0 ? 0u - (u32)v : (u32)v;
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
static void say(const char *what, int v) { put(what); put(" "); put_dec(v); line(); }

static __declspec(thread) int mine = 5;
static int early = -1;   // what the DLL had seen when the first TLS callback of the exe ran
static void on_tls(void *h, u32 reason, void *reserved) { if (reason == 1) early = guest_events(1); mine += 1; }
TLS_DIRECTORY(on_tls)

static int add_hundred(int v) { return v + 100; }

// EXCEPTION_DISPOSITION handler(EXCEPTION_RECORD *, void *frame, CONTEXT *, DISPATCHER_CONTEXT *)
static int handled, right_image;
int frame_handler(u32 *record, void *frame, void *context, u64 *dc) {
    handled = (int)(record[0] & 0xFFFF);
    right_image = dc[1] == (u64)GetModuleHandleW(0);
    return 0;  // ExceptionContinueExecution
}
int guarded(void (*f)(u32), u32 code);

static u32 thread(void *p) {
    say("thread: tls of the exe", mine);
    say("thread: tls of the dll", guest_tls(1));
    say("thread: attached", guest_events(2));
    return 0;
}

static u32 nothing(void *p) { return 0; }

static int same(const u16 *a, const char *b) { while (*b && (*a | 32) == (*b | 32)) a++, b++; return !*a && !*b; }

void entry(void) {
    say("dll ready before the exe's tls callback", early);
    say("process attach", guest_events(1));
    say("tls index set", _tls_index != 7);
    say("data", guest_data);
    guest_data = 50;
    say("pointers", guest_table[0](21) + guest_table[1](1000));
    say("mix", (int)guest_mix(1, 2.0, 3.0f, 4, 5, 6.0));
    say("callback", guest_callback(add_hundred, 1));
    say("tls of the exe", mine);
    say("tls of the dll", guest_tls(10));
    WaitForSingleObject(CreateThread(0, 0, thread, 0, 0, 0), (u32)-1);
    say("detached", guest_events(3));
    HANDLE many[16];
    for (int i = 0; i < 16; i++) many[i] = CreateThread(0, 0, nothing, 0, 0, 0);
    for (int i = 0; i < 16; i++) WaitForSingleObject(many[i], (u32)-1);
    say("16 threads detached", guest_events(3));
    say("calls of DllMain at the same time", guest_overlaps());
    say("tls of the dll, unchanged", guest_tls(0));

    HANDLE exe = GetModuleHandleW(0), dll = GetModuleHandleW(u"GUEST"), from = 0;
    void *base = 0;
    static u16 path[260];
    say("handle", dll == guest_base() && dll != exe);
    say("load", LoadLibraryA("guest.dll") == dll && FreeLibrary(dll));
    say("by address", GetModuleHandleExW(4 | 2, (const u16 *)&guest_data, &from) && from == dll);
    say("header of code", RtlPcToFileHeader((void *)guest_table[0], &base) == dll && base == dll);
    say("header of the exe", RtlPcToFileHeader((void *)entry, &base) == exe && base == exe);
    say("export", GetProcAddress(dll, "guest_data") == (void *)&guest_data);
    say("no such export", GetProcAddress(dll, "guest_datum") == 0);
    u32 n = GetModuleFileNameW(dll, path, 260), k = n;
    while (k && path[k - 1] != '\\') k--;
    say("file name", same(path + k, "guest.dll"));

    say("image of the caller", guest_caller() == (u64)exe);
    say("exception: returned", guarded(guest_raise, 0xE0001234));
    say("exception: code", handled == 0x1234);
    say("exception: image", right_image);
    say("exception: the dll went on", guest_data);

    static __declspec(align(16)) u64 head[2], e[3][2];
    InitializeSListHead(head);
    say("slist: pop of nothing", InterlockedPopEntrySList(head) == 0);
    for (int i = 0; i < 3; i++) InterlockedPushEntrySList(head, e[i]);
    say("slist: pop", InterlockedPopEntrySList(head) == e[2] && (head[0] & 0xFFFF) == 2);
    say("slist: flush", InterlockedFlushSList(head) == e[1] && e[1][0] == (u64)e[0] && (head[0] & 0xFFFF) == 0);
    say("slist: empty", InterlockedFlushSList(head) == 0);
    put("end"); line();
    ExitProcess(0);
}
