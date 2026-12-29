// What guest.dll exports to two.exe (two.c says what is checked), and the Windows functions both use.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef void *HANDLE;
#define IMPORT __declspec(dllimport)

IMPORT HANDLE GetStdHandle(u32);
IMPORT int WriteFile(HANDLE, const void *, u32, u32 *, void *);
IMPORT __declspec(noreturn) void ExitProcess(u32);
IMPORT HANDLE CreateThread(void *, u64, u32 (*)(void *), void *, u32, u32 *);
IMPORT u32 WaitForSingleObject(HANDLE, u32);
IMPORT void Sleep(u32);
IMPORT u32 GetCurrentThreadId(void);
IMPORT HANDLE GetModuleHandleW(const u16 *);
IMPORT int GetModuleHandleExW(u32, const u16 *, HANDLE *);
IMPORT u32 GetModuleFileNameW(HANDLE, u16 *, u32);
IMPORT HANDLE LoadLibraryA(const char *);
IMPORT int FreeLibrary(HANDLE);
IMPORT void *GetProcAddress(HANDLE, const char *);
IMPORT void RaiseException(u32, u32, u32, const u64 *);
IMPORT void *RtlPcToFileHeader(void *, void **);
IMPORT void *RtlLookupFunctionEntry(u64, u64 *, void *);
IMPORT void InitializeSListHead(void *);
IMPORT void *InterlockedPushEntrySList(void *, void *);
IMPORT void *InterlockedPopEntrySList(void *);
IMPORT void *InterlockedFlushSList(void *);

#ifdef GUEST
#define GUEST_API __declspec(dllexport)
#else
#define GUEST_API __declspec(dllimport)
#endif
GUEST_API extern int guest_data;             // data, not a function: the import slot is its address
GUEST_API extern int (*const guest_table[2])(int);  // pointers that the relocations of the DLL fix
GUEST_API double guest_mix(int, double, float, long long, int, double);
GUEST_API int guest_callback(int (*)(int), int);
GUEST_API int guest_tls(int add);            // a __declspec(thread) variable of the DLL: adds, gives the sum
GUEST_API int guest_events(int reason);      // how often DllMain got the reason, and the TLS callback times 100
GUEST_API int guest_overlaps(void);          // calls of DllMain that met another one
GUEST_API void *guest_base(void);            // what DllMain got
GUEST_API void guest_raise(u32 code);        // RaiseException with a frame of the DLL above the caller
GUEST_API u64 guest_caller(void);            // the image Windows finds for the return address

// In the TLS directory of the exe and of the DLL, as the CRT (tlssup.c) makes it
#pragma section(".tls", read, write)
#pragma section(".tls$ZZZ", read, write)
#pragma section(".CRT$XLA", read)
#pragma section(".CRT$XLB", read)
#pragma section(".CRT$XLZ", read)
#pragma section(".rdata$T", read)
typedef void (*TlsCallback)(void *, u32, void *);
extern u32 _tls_index;
#define TLS_DIRECTORY(callback) \
    int _fltused = 0; \
    u32 _tls_index = 7; \
    __declspec(allocate(".tls")) char _tls_start = 0; \
    __declspec(allocate(".tls$ZZZ")) char _tls_end = 0; \
    __declspec(allocate(".CRT$XLA")) TlsCallback __xl_a = 0; \
    __declspec(allocate(".CRT$XLB")) TlsCallback tls_callback_slot = callback; \
    __declspec(allocate(".CRT$XLZ")) TlsCallback __xl_z = 0; \
    __declspec(allocate(".rdata$T")) const struct { void *start, *end; u32 *index; TlsCallback *callbacks; u32 zero, flags; } \
        _tls_used = {&_tls_start, &_tls_end, &_tls_index, &__xl_a + 1, 0, 0};
