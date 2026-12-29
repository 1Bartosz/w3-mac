// Small MSVC-ABI test image for tools/pe_survey.py.
//
// Built with clang-cl + lld-link and no CRT (build.sh), it carries the parts of a real
// MSVC game binary the survey has to read: polymorphic classes (RTTI type descriptors,
// complete object locators, vtables, including a class with two vtables), C++ EH and
// SEH handlers in .xdata imported from a DLL (like vcruntime140), and a Control Flow
// Guard function table in the load config. It is never run; it only has to link.

extern "C" {
int _fltused = 0;

// type_info's vftable, normally from vcruntime; RTTI type descriptors point at it.
extern const void *fake_type_info_vft[1] = {nullptr};

// Control Flow Guard hooks, normally from the CRT. Never called: the image is not run.
static void cfg_nop(void *) {}
void *__guard_check_icall_fptr = (void *)&cfg_nop;
void *__guard_dispatch_icall_fptr = (void *)&cfg_nop;

// Symbols lld-link defines when linking with /guard:cf.
extern void *__guard_fids_table;
extern unsigned long __guard_fids_count;
extern unsigned long __guard_flags;

// IMAGE_LOAD_CONFIG_DIRECTORY64 up to GuardFlags.
struct LoadConfig64 {
    unsigned int Size, TimeDateStamp;
    unsigned short MajorVersion, MinorVersion;
    unsigned int GlobalFlagsClear, GlobalFlagsSet, CriticalSectionDefaultTimeout;
    unsigned long long DeCommitFreeBlockThreshold, DeCommitTotalFreeThreshold, LockPrefixTable,
        MaximumAllocationSize, VirtualMemoryThreshold, ProcessAffinityMask;
    unsigned int ProcessHeapFlags;
    unsigned short CSDVersion, DependentLoadFlags;
    const void *EditList, *SecurityCookie, *SEHandlerTable;
    unsigned long long SEHandlerCount;
    const void *GuardCFCheckFunctionPointer, *GuardCFDispatchFunctionPointer, *GuardCFFunctionTable;
    const void *GuardCFFunctionCount;  // an absolute symbol whose address is the count
    unsigned int GuardFlags;
};

// GuardFlags: CF_INSTRUMENTED | CF_FUNCTION_TABLE_PRESENT; lld's table has no extra bytes per entry.
extern const LoadConfig64 _load_config_used = {
    sizeof(LoadConfig64), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, 0,
    &__guard_check_icall_fptr, &__guard_dispatch_icall_fptr, &__guard_fids_table, &__guard_fids_count,
    0x500,
};

void _CxxThrowException(void *, void *);
}

void operator delete(void *) noexcept {}
void operator delete(void *, unsigned long long) noexcept {}

struct Base {
    virtual ~Base() {}
    virtual int f(int) = 0;
    virtual int g() { return 1; }
};
struct A : Base {
    int f(int x) override { return x + 1; }
};
struct B : Base {
    int f(int x) override { return x * 2; }
    int g() override { return 2; }
};
namespace ns {
struct C : A {
    int f(int x) override { return x - 1; }
};
}  // namespace ns
struct M1 {
    virtual int m1() { return 3; }
};
struct M2 {
    virtual int m2() { return 4; }
};
struct D : M1, M2 {  // two vtables, two complete object locators
    int m1() override { return 5; }
    int m2() override { return 6; }
};

struct Guard {  // a destructor that runs on unwind gives its caller an EH handler
    int *p;
    ~Guard() { *p += 1; }
};

__declspec(noinline) int use(Base &b, int x) { return b.f(x) + b.g(); }
__declspec(noinline) int use_mi(M1 &a, M2 &b) { return a.m1() + b.m2(); }

__declspec(noinline) int may_throw(int x) {
    if (x > 100) throw x;
    return x;
}

__declspec(noinline) int cxx_eh(int x) {
    int n = 0;
    try {
        Guard g{&n};
        n += may_throw(x);
    } catch (int e) {
        n = e;
    }
    return n;
}

__declspec(noinline) int load(int *p) { return *p; }

__declspec(noinline) int seh(int *p) {
    int r = 0;
    __try {
        r = load(p);  // a call keeps the __try region (and __C_specific_handler) alive
    } __except (1) {
        r = -1;
    }
    return r;
}

typedef int (*fn_t)(int);
__declspec(noinline) int call_ptr(fn_t f, int x) { return f(x); }  // CFG-checked indirect call

extern "C" int mainCRTStartup() {
    A a;
    B b;
    ns::C c;
    D d;
    volatile int v = 7;
    int r = use(a, v) + use(b, v) + use(c, v) + use_mi(d, d);
    r += cxx_eh(v) + seh((int *)&v) + call_ptr(&may_throw, v);
    return r;
}
