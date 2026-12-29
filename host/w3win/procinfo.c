// What the game asks about processes and the processor: its memory report (0x27f49a0 in PC 5.01 lists the
// running programs), and the topology the engine and its libraries size their thread pools by.
//
// The port shows the game one process, itself: other programs of the Mac are none of its business.
#include "w3win.h"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <unistd.h>

HMODULE w3_GetModuleHandleW(const WCHAR *);
u32 w3_GetModuleFileNameA(HMODULE, char *, u32);
u32 w3win_cpus(void);  // thread.c

static s32 bad(u32 e) { w3_SetLastError(e); return FALSE; }
static int own(HANDLE h) { if (h == PSEUDO_PROCESS) return 1; w3_SetLastError(ERROR_INVALID_HANDLE); return 0; }

s32 w3_K32EnumProcesses(u32 *ids, u32 size, u32 *needed) {
    if (size >= 4) ids[0] = (u32)getpid();
    *needed = size >= 4 ? 4 : 0;  // what was written, not what there is (EnumProcesses, Remarks)
    return TRUE;
}

HANDLE w3_OpenProcess(u32 access, s32 inherit, u32 id) {
    (void)access; (void)inherit;
    if (id == (u32)getpid()) return PSEUDO_PROCESS;
    w3_SetLastError(ERROR_INVALID_PARAMETER);  // no such process
    return 0;
}

s32 w3_K32EnumProcessModules(HANDLE h, HMODULE *modules, u32 size, u32 *needed) {
    if (!own(h)) return FALSE;
    if (size >= 8) modules[0] = w3_GetModuleHandleW(0);
    *needed = 8;  // the exe: the other modules are host code
    return TRUE;
}

u32 w3_K32GetModuleBaseNameA(HANDLE h, HMODULE m, char *name, u32 size) {
    if (!own(h)) return 0;
    char path[WPATH];
    u32 n = w3_GetModuleFileNameA(m, path, sizeof path);
    if (!n || !size) return 0;
    const char *base = strrchr(path, '\\');
    base = base ? base + 1 : path;
    snprintf(name, size, "%s", base);
    return (u32)strlen(name);
}

// PROCESS_MEMORY_COUNTERS (72 bytes) and _EX (80, with PrivateUsage)
s32 w3_K32GetProcessMemoryInfo(HANDLE h, void *out, u32 size) {
    if (!own(h)) return FALSE;
    if (size < 72) return bad(ERROR_INSUFFICIENT_BUFFER);
    task_vm_info_data_t t;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&t, &n) != KERN_SUCCESS) return bad(ERROR_ACCESS_DENIED);
    u64 p = (u64)out;
    memset(out, 0, size < 80 ? 72 : 80);
    Q32(p, size < 80 ? 72 : 80);
    Q64(p + 8, t.resident_size_peak);
    Q64(p + 16, t.resident_size);
    Q64(p + 56, t.phys_footprint);                // PagefileUsage: the private memory
    Q64(p + 64, (u64)t.ledger_phys_footprint_peak);
    if (size >= 80) Q64(p + 72, t.phys_footprint);
    return TRUE;
}

// A read that can fail: the caller asks this way because the address may be bad
s32 w3_ReadProcessMemory(HANDLE h, const void *from, void *to, u64 n, u64 *got) {
    if (got) *got = 0;
    if (!own(h)) return FALSE;
    mach_vm_size_t k = 0;
    if (mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)from, n, (mach_vm_address_t)to, &k) != KERN_SUCCESS || k != n)
        return bad(299 /* ERROR_PARTIAL_COPY */);
    if (got) *got = k;
    return TRUE;
}

s32 w3_NtQueryInformationProcess(HANDLE h, s32 class_, void *out, u32 size, u32 *needed) {
    if (h != PSEUDO_PROCESS) return (s32)0xC0000008;  // STATUS_INVALID_HANDLE
    if (class_ != 0) { w3win_red("NtQueryInformationProcess: class %d", class_); return (s32)0xC0000003; }  // STATUS_INVALID_INFO_CLASS
    if (needed) *needed = 48;
    if (size != 48) return (s32)0xC0000004;  // STATUS_INFO_LENGTH_MISMATCH
    u64 p = (u64)out;  // PROCESS_BASIC_INFORMATION
    memset(out, 0, 48);
    Q32(p, 259);  // STILL_ACTIVE
    Q64(p + 8, w3_peb());
    Q64(p + 16, (1ull << w3win_cpus()) - 1);
    Q32(p + 24, 8);  // normal base priority
    Q64(p + 32, (u64)getpid());
    Q64(p + 40, (u64)getppid());
    return 0;
}

// ---- the processors: a core per logical processor, in one group and one NUMA node. The performance
// cores come first, with efficiency class 1, the others have class 0, as Windows tells hybrid CPUs.
static u32 fast_cpus(void) {
    int v = 0;
    size_t n = sizeof v;
    u32 all = w3win_cpus();
    return sysctlbyname("hw.perflevel0.logicalcpu", &v, &n, 0, 0) || v <= 0 || (u32)v > all ? all : (u32)v;
}
static u8 class_of(u32 cpu) { return fast_cpus() < w3win_cpus() && cpu < fast_cpus(); }

#define RelationProcessorCore 0
#define RelationAll 0xFFFF
#define CORE_RECORD 48u  // the header and a PROCESSOR_RELATIONSHIP with one GROUP_AFFINITY
s32 w3_GetLogicalProcessorInformationEx(s32 relation, void *out, u32 *size) {
    if (relation != RelationProcessorCore && relation != RelationAll) {
        w3win_red("GetLogicalProcessorInformationEx: relation %d", relation);
        return bad(ERROR_INVALID_PARAMETER);
    }
    // for RelationAll Windows adds caches, packages and nodes; the only caller (0x2801840 in PC 5.01)
    // counts the cores and passes over the rest
    u32 n = w3win_cpus(), need = n * CORE_RECORD, room = *size;
    *size = need;
    if (!out || room < need) return bad(ERROR_INSUFFICIENT_BUFFER);
    memset(out, 0, need);
    for (u32 i = 0; i < n; i++) {
        u64 r = (u64)out + i * CORE_RECORD;
        Q32(r, RelationProcessorCore);
        Q32(r + 4, CORE_RECORD);
        Q8(r + 9, class_of(i));
        Q16(r + 30, 1);             // GroupCount
        Q64(r + 32, 1ull << i);     // GroupMask[0].Mask
    }
    return TRUE;
}

// SYSTEM_CPU_SET_INFORMATION, 32 bytes each; the ids start at 0x100 as on Windows
s32 w3_GetSystemCpuSetInformation(void *out, u32 room, u32 *size, HANDLE process, u32 flags) {
    (void)process; (void)flags;
    u32 n = w3win_cpus();
    *size = n * 32;
    if (!out || room < n * 32) return bad(ERROR_INSUFFICIENT_BUFFER);
    memset(out, 0, n * 32);
    for (u32 i = 0; i < n; i++) {
        u64 r = (u64)out + i * 32;
        Q32(r, 32);
        Q32(r + 8, 0x100 + i);
        Q8(r + 14, (u8)i);          // LogicalProcessorIndex
        Q8(r + 15, (u8)i);          // CoreIndex
        Q8(r + 18, class_of(i));
    }
    return TRUE;
}

// macOS places threads itself: the wishes are accepted and change nothing
s32 w3_SetThreadSelectedCpuSets(HANDLE t, const u32 *ids, u32 n) { (void)t; (void)ids; (void)n; return TRUE; }
s32 w3_SetThreadInformation(HANDLE t, s32 class_, void *info, u32 size) { (void)t; (void)class_; (void)info; (void)size; return TRUE; }
u32 w3_SetThreadIdealProcessor(HANDLE t, u32 cpu) { (void)t; (void)cpu; return 0; }
s32 w3_SetProcessAffinityMask(HANDLE h, s64 mask) { (void)mask; return own(h); }

// ---- Windows 11 24H2, 10.0.26100
enum { MAJOR = 10, MINOR = 0, BUILD = 26100 };

s32 w3_GetVersionExA(void *info) {
    u64 p = (u64)info;
    u32 size = P32(p);
    if (size != 148 && size != 156) return bad(ERROR_INSUFFICIENT_BUFFER);
    memset((u8 *)info + 4, 0, size - 4);
    Q32(p + 4, MAJOR); Q32(p + 8, MINOR); Q32(p + 12, BUILD);
    Q32(p + 16, 2);                       // VER_PLATFORM_WIN32_NT
    if (size == 156) Q8(p + 154, 1);      // VER_NT_WORKSTATION
    return TRUE;
}

void w3_RtlGetDeviceFamilyInfoEnum(u64 *version, u32 *family, u32 *form) {
    if (version) *version = (u64)MAJOR << 48 | (u64)MINOR << 32 | (u64)BUILD << 16;
    if (family) *family = 3;  // DEVICEFAMILYINFOENUM_DESKTOP
    if (form) *form = 0;
}

// Three bits of condition for each bit of the type mask, the lowest type first
s64 w3_VerSetConditionMask(s64 mask, u32 type, u8 condition) {
    if (!type) return mask;
    int i = 31 - __builtin_clz(type);
    return (s64)((u64)mask | (u64)(condition & 7) << (3 * i));
}

s32 w3_VerifyVersionInfoW(void *info, u32 types, s64 mask) {
    u64 p = (u64)info;
    enum { EQUAL = 1, GREATER, GREATER_EQUAL, LESS, LESS_EQUAL };
    // the version is one number over major, minor and service pack; each of the rest stands alone
    static const struct { u32 type; int level; } part[] = {{2, 1}, {1, 2}, {32, 3}, {16, 4}, {4, 0}, {8, 0}, {128, 0}, {64, 0}};
    int decided = 0;
    for (int k = 0; k < 8; k++) {
        u32 t = part[k].type;
        if (!(types & t) || (part[k].level && decided)) continue;
        u32 have = t == 2 ? MAJOR : t == 1 ? MINOR : t == 4 ? BUILD : t == 8 ? 2 : t == 128 ? 1 : 0;
        u32 want = t == 2 ? P32(p + 4) : t == 1 ? P32(p + 8) : t == 4 ? P32(p + 12) : t == 8 ? P32(p + 16)
                 : t == 32 ? P16(p + 276) : t == 16 ? P16(p + 278) : t == 64 ? P16(p + 280) : P8(p + 282);
        int c = (int)((u64)mask >> (3 * (31 - __builtin_clz(t))) & 7);
        int ok = t == 64 ? (have & want) == want
               : c == EQUAL ? have == want : c == GREATER ? have > want : c == GREATER_EQUAL ? have >= want : c == LESS ? have < want : c == LESS_EQUAL ? have <= want : 0;
        if (part[k].level && have != want) {  // a higher part that differs decides for the lower ones
            if (c == EQUAL) return bad(1150);
            ok = c == GREATER || c == GREATER_EQUAL ? have > want : have < want;
            decided = 1;
        } else if (part[k].level) {
            // equal here: a strict condition needs a lower part to decide it
            int lower = 0;
            for (int j = k + 1; j < 4; j++) lower |= types & part[j].type;
            if (lower) continue;
        }
        if (!ok) return bad(1150);  // ERROR_OLD_WIN_VERSION
    }
    return TRUE;
}

// ---- names: fixed ones, nothing of the Mac's user
static s32 name_a(const char *s, char *out, u32 *size, u32 with_end, u32 error) {
    u32 n = (u32)strlen(s);
    if (*size <= n) { *size = n + 1; return bad(error); }
    memcpy(out, s, n + 1);
    *size = n + with_end;
    return TRUE;
}
static s32 name_w(const char *s, WCHAR *out, u32 *size, u32 with_end, u32 error) {
    u32 n = (u32)strlen(s);
    if (*size <= n) { *size = n + 1; return bad(error); }
    for (u32 i = 0; i <= n; i++) out[i] = (u8)s[i];
    *size = n + with_end;
    return TRUE;
}
#define ERROR_BUFFER_OVERFLOW 111
s32 w3_GetUserNameA(char *out, u32 *size) { return name_a("w3", out, size, 1, ERROR_INSUFFICIENT_BUFFER); }
s32 w3_GetUserNameW(WCHAR *out, u32 *size) { return name_w("w3", out, size, 1, ERROR_INSUFFICIENT_BUFFER); }
s32 w3_GetComputerNameA(char *out, u32 *size) { return name_a("W3-MAC", out, size, 0, ERROR_BUFFER_OVERFLOW); }
s32 w3_GetComputerNameW(WCHAR *out, u32 *size) { return name_w("W3-MAC", out, size, 0, ERROR_BUFFER_OVERFLOW); }

// ---- other threads: only the crash handler looks at them, and the runtime's own report replaces it
HANDLE w3_OpenThread(u32 access, s32 inherit, u32 id) { (void)access; (void)inherit; (void)id; bad(ERROR_ACCESS_DENIED); return 0; }
s32 w3_GetThreadContext(HANDLE t, void *context) { (void)t; (void)context; return bad(ERROR_NOT_SUPPORTED); }
s32 w3_TerminateThread(HANDLE t, u32 code) { (void)t; (void)code; w3win_red("TerminateThread"); return bad(ERROR_ACCESS_DENIED); }
HANDLE w3_CreateToolhelp32Snapshot(u32 flags, u32 id) { (void)flags; (void)id; bad(ERROR_NOT_SUPPORTED); return INVALID_HANDLE_VALUE; }
s32 w3_Thread32First(HANDLE h, void *e) { (void)h; (void)e; return bad(ERROR_NO_MORE_FILES); }
s32 w3_Thread32Next(HANDLE h, void *e) { (void)h; (void)e; return bad(ERROR_NO_MORE_FILES); }
void w3_DebugBreak(void) { w3win_red("DebugBreak"); abort(); }

s32 w3_CreateProcessA(const char *app, char *line, void *pa, void *ta, s32 inherit, u32 flags, void *env, const char *dir, void *si, void *pi) {
    (void)pa; (void)ta; (void)inherit; (void)flags; (void)env; (void)dir; (void)si; (void)pi;
    w3win_red("CreateProcessA refused: %s", line ? line : app ? app : "");
    return bad(ERROR_ACCESS_DENIED);
}

s32 w3_SetConsoleCtrlHandler(void *fn, s32 add) { (void)fn; (void)add; return TRUE; }  // no console, no Ctrl+C

s32 w3_GetHandleInformation(HANDLE h, u32 *flags) {
    if (h != PSEUDO_PROCESS && h != PSEUDO_THREAD) {
        Object *o = w3h_get(h, H_NONE);
        if (!o) return FALSE;
        w3h_put(o);
    }
    *flags = 0;
    return TRUE;
}
