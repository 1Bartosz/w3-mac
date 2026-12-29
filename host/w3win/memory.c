// Memory: heaps on malloc, virtual memory on mmap, and what the game asks about the machine's memory.
//
// Pages: the game sees 16 KB pages, the host's, and a 64 KB allocation
// granularity, to which red::memory rounds every reservation and commit. A reservation is
// PROT_NONE; commit is mprotect (fresh anonymous pages are zero); decommit maps fresh pages over the
// range, so that a commit after it gives zeros again, as Windows promises.
#include "w3win.h"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <malloc/malloc.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define PAGE 0x4000ull
#define GRANULARITY 0x10000ull
u32 w3win_cpus(void);

// ---- heaps: one process heap on malloc. Each block has a 16-byte header with the size asked for,
// which HeapSize gives back as Windows does (malloc_size would give the rounded size); blocks stay
// 16-byte aligned like those of the Windows heap.
#define HEAP_NO_SERIALIZE 1
#define HEAP_GENERATE_EXCEPTIONS 4
#define HEAP_ZERO_MEMORY 8
#define HEAP_REALLOC_IN_PLACE_ONLY 0x10
#define HEADER 16
static u64 process_heap[8];  // the handle points here; nothing reads it

HANDLE w3_GetProcessHeap(void) { return (HANDLE)process_heap; }

static void *heap_alloc(u32 flags, u64 n) {
    u8 *b = n > ~0ull - HEADER ? 0 : flags & HEAP_ZERO_MEMORY ? calloc(1, HEADER + n) : malloc(HEADER + n);
    if (!b) {
        if (flags & HEAP_GENERATE_EXCEPTIONS) w3win_red("HeapAlloc of %llu bytes failed (STATUS_NO_MEMORY is not raised)", n);
        w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    Q64((u64)b, n);
    return b + HEADER;
}

static void heap_free(void *p) { if (p) free((u8 *)p - HEADER); }

void *w3_HeapAlloc(HANDLE heap, u32 flags, u64 n) { (void)heap; return heap_alloc(flags, n); }
s32 w3_HeapFree(HANDLE heap, u32 flags, void *p) { (void)heap; (void)flags; heap_free(p); return TRUE; }

u64 w3_HeapSize(HANDLE heap, u32 flags, const void *p) {
    (void)heap; (void)flags;
    if (!p) { w3_SetLastError(ERROR_INVALID_PARAMETER); return (u64)-1; }
    return P64((u64)p - HEADER);
}

void *w3_HeapReAlloc(HANDLE heap, u32 flags, void *p, u64 n) {
    (void)heap;
    if (!p || n > ~0ull - HEADER) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    u8 *b = (u8 *)p - HEADER;
    u64 old = P64((u64)b);
    if (flags & HEAP_REALLOC_IN_PLACE_ONLY || HEADER + n <= malloc_size(b)) {
        if (HEADER + n > malloc_size(b)) { w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    } else {
        b = realloc(b, HEADER + n);
        if (!b) { w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    }
    Q64((u64)b, n);
    if (flags & HEAP_ZERO_MEMORY && n > old) memset(b + HEADER + old, 0, n - old);
    return b + HEADER;
}

s32 w3_HeapQueryInformation(HANDLE heap, s32 cls, void *info, u64 size, u64 *needed) {
    if (cls != 0) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }  // HeapCompatibilityInformation
    if (needed) *needed = 4;
    if (size < 4) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    Q32((u64)info, 2);  // the low-fragmentation heap
    return TRUE;
}

// Local and global memory: blocks of the process heap, as on Windows; fixed only (LMEM_FIXED,
// GMEM_FIXED), so a handle is the pointer
#define LMEM_MOVEABLE 2
#define LMEM_ZEROINIT 0x40

static void *local_alloc(u32 flags, u64 n, const char *what) {
    if (flags & LMEM_MOVEABLE) w3win_red("%s with a moveable block: given a fixed one", what);
    return heap_alloc(flags & LMEM_ZEROINIT ? HEAP_ZERO_MEMORY : 0, n);
}

void *w3_LocalAlloc(u32 flags, u64 n) { return local_alloc(flags, n, "LocalAlloc"); }
void *w3_LocalFree(void *p) { heap_free(p); return 0; }
void *w3_GlobalAlloc(u32 flags, u64 n) { return local_alloc(flags, n, "GlobalAlloc"); }
void *w3_GlobalFree(void *p) { heap_free(p); return 0; }
void *w3_GlobalLock(void *h) { return h; }
s32 w3_GlobalUnlock(void *h) { (void)h; w3_SetLastError(ERROR_SUCCESS); return FALSE; }  // no lock count left

// ---- virtual memory
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE 0x8000u
#define MEM_FREE 0x10000u
#define MEM_PRIVATE 0x20000u
#define MEM_RESET 0x80000u
#define MEM_TOP_DOWN 0x100000u
#define MEM_LARGE_PAGES 0x20000000u
#define MEM_IMAGE 0x1000000u
#define PAGE_NOACCESS 1u
#define PAGE_READONLY 2u
#define PAGE_READWRITE 4u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u
#define PAGE_GUARD 0x100u
#define ERROR_INVALID_ADDRESS 487

// A reservation and the protection of each of its pages (0: reserved, not committed)
typedef struct { u64 base, size; u32 protect; u8 *pages; } Region;
static Region *regions;
static u32 region_count, region_cap;
static pthread_mutex_t vm = PTHREAD_MUTEX_INITIALIZER;

static Region *region_of(u64 a) {  // under vm
    u32 lo = 0, hi = region_count;
    while (lo < hi) { u32 mid = (lo + hi) / 2; if (regions[mid].base <= a) lo = mid + 1; else hi = mid; }
    return lo && a - regions[lo - 1].base < regions[lo - 1].size ? &regions[lo - 1] : 0;
}

static int host_prot(u32 p) {
    switch (p & 0xFF) {
    case PAGE_NOACCESS: return PROT_NONE;
    case PAGE_READONLY: case PAGE_EXECUTE_READ: case 0x10: return PROT_READ;  // execute: the recompiled code never runs it
    case PAGE_READWRITE: case PAGE_EXECUTE_READWRITE: case 8: case 0x80: return PROT_READ | PROT_WRITE;
    default: return -1;
    }
}

static void *reserve(u64 at, u64 size, u32 protect) {
    u64 got;
    if (at) {
        void *m = mmap((void *)at, size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (m == MAP_FAILED) return 0;
        if ((u64)m != at) { munmap(m, size); return 0; }
        got = at;
    } else {  // aligned to the granularity: map more, cut off both ends
        u8 *m = mmap(0, size + GRANULARITY, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (m == MAP_FAILED) return 0;
        got = ((u64)m + GRANULARITY - 1) & ~(GRANULARITY - 1);
        if (got > (u64)m) munmap(m, got - (u64)m);
        if ((u64)m + size + GRANULARITY > got + size) munmap((void *)(got + size), (u64)m + size + GRANULARITY - got - size);
    }
    if (region_count == region_cap) regions = realloc(regions, (region_cap = region_cap ? region_cap * 2 : 256) * sizeof *regions);
    u32 i = region_count;
    while (i && regions[i - 1].base > got) { regions[i] = regions[i - 1]; i--; }
    regions[i] = (Region){got, size, protect, calloc(size / PAGE, 1)};
    region_count++;
    return (void *)got;
}

static int commit(Region *r, u64 a, u64 size, u32 protect) {
    int prot = host_prot(protect);
    if (prot < 0) return 0;
    if (mprotect((void *)a, size, prot)) return 0;
    memset(r->pages + (a - r->base) / PAGE, (int)(protect & 0xFF), size / PAGE);
    return 1;
}

void *w3_VirtualAlloc(void *at, u64 size, u32 type, u32 protect) {
    if (!size || !(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET)) || host_prot(protect) < 0) {
        w3_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (protect & PAGE_GUARD) w3win_red("VirtualAlloc with PAGE_GUARD: an ordinary page");
    if (type & MEM_LARGE_PAGES) w3win_red("VirtualAlloc with MEM_LARGE_PAGES: ordinary pages");
    if (type & MEM_RESET) return at;  // the contents may go; keeping them is allowed
    pthread_mutex_lock(&vm);
    void *out = 0;
    if (type & MEM_RESERVE) {
        u64 base = (u64)at & ~(GRANULARITY - 1), end = ((u64)at + size + PAGE - 1) & ~(PAGE - 1);
        u64 n = at ? end - base : (size + PAGE - 1) & ~(PAGE - 1);
        out = reserve(base, n, protect);
        if (!out) w3_SetLastError(at ? ERROR_INVALID_ADDRESS : ERROR_NOT_ENOUGH_MEMORY);
        else if (type & MEM_COMMIT && !commit(region_of((u64)out), (u64)out, n, protect)) w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY), out = 0;
    } else {  // commit inside a reservation
        u64 a = (u64)at & ~(PAGE - 1), end = ((u64)at + size + PAGE - 1) & ~(PAGE - 1);
        Region *r = at ? region_of(a) : 0;
        if (!r || end - r->base > r->size) w3_SetLastError(ERROR_INVALID_ADDRESS);
        else if (commit(r, a, end - a, protect)) out = (void *)a;
        else w3_SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    }
    pthread_mutex_unlock(&vm);
    return out;
}

s32 w3_VirtualFree(void *at, u64 size, u32 type) {
    pthread_mutex_lock(&vm);
    Region *r = region_of((u64)at);
    int ok = 0;
    if (type == MEM_RELEASE) {
        ok = r && r->base == (u64)at && !size;
        if (ok) {
            munmap((void *)r->base, r->size);
            free(r->pages);
            u32 i = (u32)(r - regions);
            memmove(r, r + 1, (region_count - i - 1) * sizeof *r);
            region_count--;
        }
    } else if (type == MEM_DECOMMIT) {
        u64 a = (u64)at & ~(PAGE - 1), end = size ? ((u64)at + size + PAGE - 1) & ~(PAGE - 1) : r ? r->base + r->size : 0;
        if (!size && r && r->base != (u64)at) r = 0;
        ok = r && end - r->base <= r->size;
        if (ok) {
            ok = mmap((void *)a, end - a, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != MAP_FAILED;
            memset(r->pages + (a - r->base) / PAGE, 0, (end - a) / PAGE);
        }
    }
    pthread_mutex_unlock(&vm);
    if (!ok) w3_SetLastError(r ? ERROR_INVALID_PARAMETER : ERROR_INVALID_ADDRESS);
    return ok;
}

s32 w3_VirtualProtect(void *at, u64 size, u32 protect, u32 *old) {
    u64 a = (u64)at & ~(PAGE - 1), end = ((u64)at + size + PAGE - 1) & ~(PAGE - 1);
    u64 image = w3_image_at((u64)at);
    if (image && size <= image + w3_image_size(image) - (u64)at && host_prot(protect) >= 0) {
        // the image stays as VirtualQuery shows it, one read-write region: the CRT makes a part of
        // .rdata read-only after its start (MSVC 19.52), and the recompiled code never needs that.
        // The end is checked unrounded: SizeOfImage is in 4 KB pages, so the last 16 KB page of the
        // image may run past it (eh.exe at ea1420f protects 0x100 bytes at its last 4 KB page).
        if (old) *old = PAGE_READWRITE;
        return TRUE;
    }
    pthread_mutex_lock(&vm);
    Region *r = region_of(a);
    int ok = r && end - r->base <= r->size && host_prot(protect) >= 0;
    if (ok) {
        if (old) *old = r->pages[(a - r->base) / PAGE];
        for (u64 p = a; p < end && ok; p += PAGE) ok = r->pages[(p - r->base) / PAGE] != 0;  // all committed
        if (!ok) w3_SetLastError(ERROR_INVALID_ADDRESS);
        else if ((u64)at != a || ((u64)at + size) & (PAGE - 1))
            w3win_red("VirtualProtect of %#llx bytes inside a 16 KB page: left as it is", size);
        else ok = commit(r, a, end - a, protect);
    } else w3_SetLastError(r ? ERROR_INVALID_PARAMETER : ERROR_INVALID_ADDRESS);
    pthread_mutex_unlock(&vm);
    return ok;
}

s32 w3_VirtualLock(void *at, u64 size) { (void)at; (void)size; return TRUE; }
s32 w3_VirtualUnlock(void *at, u64 size) { (void)at; (void)size; return TRUE; }

// MEMORY_BASIC_INFORMATION (48 bytes)
typedef struct { u64 base, allocation_base; u32 allocation_protect; u16 partition, pad; u64 size; u32 state, protect, type, pad2; } MBI;
_Static_assert(sizeof(MBI) == 48, "MEMORY_BASIC_INFORMATION");

u64 w3_VirtualQuery(const void *at, MBI *out, u64 size) {
    if (size < sizeof *out) { w3_SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    u64 a = (u64)at & ~(PAGE - 1);
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&vm);
    Region *r = region_of(a);
    if (r) {
        u64 i = (a - r->base) / PAGE, n = r->size / PAGE, k = i;
        while (k < n && r->pages[k] == r->pages[i]) k++;
        *out = (MBI){a, r->base, r->protect, 0, 0, (k - i) * PAGE, r->pages[i] ? MEM_COMMIT : MEM_RESERVE, r->pages[i], MEM_PRIVATE, 0};
    }
    pthread_mutex_unlock(&vm);
    if (r) return sizeof *out;
    u64 image = w3_image_at(a);
    if (image) {  // an image: one committed region (the recompiled code never needs its protections)
        *out = (MBI){a, image, PAGE_EXECUTE_READWRITE, 0, 0, image + w3_image_size(image) - a, MEM_COMMIT, PAGE_READWRITE, MEM_IMAGE, 0};
        return sizeof *out;
    }
    // elsewhere: what the host has mapped there (stacks, the malloc heap, other images)
    mach_vm_address_t addr = a;
    mach_vm_size_t len = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object;
    kern_return_t k = mach_vm_region(mach_task_self(), &addr, &len, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &object);
    if (k != KERN_SUCCESS || addr > a) {  // free up to the next mapping
        if (a >= 0x7FFFFFFF0000ull) { w3_SetLastError(ERROR_INVALID_PARAMETER); return 0; }
        *out = (MBI){a, 0, 0, 0, 0, (k == KERN_SUCCESS ? addr : 0x7FFFFFFF0000ull) - a, MEM_FREE, PAGE_NOACCESS, 0, 0};
        return sizeof *out;
    }
    u32 p = info.protection & VM_PROT_WRITE ? PAGE_READWRITE : info.protection & VM_PROT_READ ? PAGE_READONLY : PAGE_NOACCESS;
    *out = (MBI){a, addr, p, 0, 0, addr + len - a, MEM_COMMIT, p, MEM_PRIVATE, 0};
    return sizeof *out;
}

// ---- the machine
// SYSTEM_INFO (48 bytes): AMD64, the pages above, the processors of thread.c, the CPU of runtime/cpu.c
void w3_GetSystemInfo(void *si) {
    u64 s = (u64)si;
    memset(si, 0, 48);
    Q16(s, 9);  // PROCESSOR_ARCHITECTURE_AMD64
    Q32(s + 4, (u32)PAGE);
    Q64(s + 8, 0x10000);
    Q64(s + 16, 0x7FFFFFFEFFFFull);
    u32 n = w3win_cpus();
    Q64(s + 24, n == 64 ? ~0ull : (1ull << n) - 1);
    Q32(s + 32, n);
    Q32(s + 36, 8664);  // PROCESSOR_AMD_X8664
    Q32(s + 40, (u32)GRANULARITY);
    Q16(s + 44, 6);       // family
    Q16(s + 46, 0x1A05);  // model 0x1A, stepping 5
}

void w3_GetNativeSystemInfo(void *si) { w3_GetSystemInfo(si); }

static u64 physical(void) {
    u64 v = 0;
    size_t n = sizeof v;
    sysctlbyname("hw.memsize", &v, &n, 0, 0);
    return v;
}

static u64 available(void) {
    vm_statistics64_data_t s;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&s, &count) != KERN_SUCCESS) return physical() / 2;
    return ((u64)s.free_count + s.inactive_count + s.purgeable_count) * (u64)vm_kernel_page_size;
}

#define USER_SPACE 0x7FFFFFFE0000ull  // 128 TB, as Windows 8.1 and later give a 64-bit process

// MEMORYSTATUSEX (64 bytes)
s32 w3_GlobalMemoryStatusEx(void *ms) {
    u64 m = (u64)ms;
    if (P32(m) != 64) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    u64 total = physical(), free_ = available();
    Q32(m + 4, (u32)(total ? 100 - free_ * 100 / total : 0));
    Q64(m + 8, total); Q64(m + 16, free_);
    Q64(m + 24, total * 2); Q64(m + 32, free_ + total);  // commit limit: memory plus a swap file of its size
    Q64(m + 40, USER_SPACE); Q64(m + 48, USER_SPACE - 0x100000000ull);
    Q64(m + 56, 0);
    return TRUE;
}

// MEMORYSTATUS (56 bytes on Win64)
void w3_GlobalMemoryStatus(void *ms) {
    u8 ex[64];
    Q32((u64)ex, 64);
    w3_GlobalMemoryStatusEx(ex);
    u64 m = (u64)ms;
    Q32(m, 56); Q32(m + 4, P32((u64)ex + 4));
    for (int i = 0; i < 6; i++) Q64(m + 8 + 8u * (u64)i, P64((u64)ex + 8 + 8u * (u64)i));
}

s32 w3_GetPhysicallyInstalledSystemMemory(u64 *kb) {
    if (!kb) { w3_SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *kb = physical() / 1024;
    return TRUE;
}

s32 w3_SetProcessWorkingSetSize(HANDLE h, u64 min, u64 max) { (void)h; (void)min; (void)max; return TRUE; }
