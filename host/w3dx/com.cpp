// What the game calls in D3D12 and DXGI: the methods of the objects, which recomp/com.py generates, and the functions it
// imports. The objects are in objects.hpp, what is translated for a call in structures.hpp.
#include "objects.hpp"
#include "structures.hpp"
#include "constants.hpp"
#include "queues.hpp"
#include <cstdlib>
#include <time.h>

extern "C" void w3win_picture(void *hwnd, int w, int h);
extern "C" void w3dx_use_game_handles(void);

namespace [[gnu::visibility("hidden")]] bridge {
// A swap chain was made or got other buffers: its picture keeps its shape in the window (w3win/window.c)
static void sized(IUnknown *u) {
    IDXGISwapChain1 *s;
    if (!u || FAILED(u->QueryInterface(__uuidof(IDXGISwapChain1), (void **)&s))) return;
    DXGI_SWAP_CHAIN_DESC1 d{};
    HWND view = nullptr;
    if (SUCCEEDED(s->GetDesc1(&d)) && SUCCEEDED(s->GetHwnd(&view)))
        if (u64 hwnd = window_of(view)) d.Scaling == DXGI_SCALING_NONE ? w3win_picture((void *)hwnd, 0, 0) : w3win_picture((void *)hwnd, (int)d.Width, (int)d.Height);
    s->Release();
}

// W3_FRAME_LOG=<file>: when the game presents each frame, in seconds since 1970.
static void presented(UINT flags) {
    static FILE *const f = [] { const char *e = getenv("W3_FRAME_LOG"); FILE *o = e ? fopen(e, "w") : nullptr; if (o) setvbuf(o, nullptr, _IOLBF, 64); return o; }();
    if (!f || flags & DXGI_PRESENT_TEST) return;
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    fprintf(f, "%lld.%06ld\n", (long long)t.tv_sec, t.tv_nsec / 1000);
}

#include "com_gen.inc"

const int interface_count = INTERFACES;
static_assert(INTERFACES <= MOST_INTERFACES);

static void setup() {
    static const bool once = [] {
        w3dx_use_game_handles();
        constexpr size_t n = sizeof methods / sizeof *methods, all = sizeof entries / sizeof *entries;
        static u64 address[n], table[all];
        for (size_t i = 0; i < n; i++) address[i] = w3_thunk_new(methods[i].fn, methods[i].name);
        for (size_t i = 0; i < all; i++) table[i] = address[entries[i]];
        tables_end = (u64)(table + all);
        __atomic_store_n(&tables, table, __ATOMIC_RELEASE);
        return true;
    }();
    (void)once;
}
} // namespace bridge
using namespace bridge;

// ---- the functions the game imports (host/win32.sigs)
#define IMPORT extern "C" __attribute__((visibility("default"))) s32

template <class F> static s32 create(const char *what, u64 iid, u64 out, F &&f) {
    setup();
    int i = interface_of(iid, out, what);
    if (i < 0) return E_NOINTERFACE;
    HRESULT r = f(*(const GUID *)iid, (void **)out);
    if (r >= 0) wrap_result(out, i);
    else failed(what, r);
    return r;
}
IMPORT w3_CreateDXGIFactory(u64 iid, u64 out) {
    return create("CreateDXGIFactory", iid, out, [](REFIID i, void **o) { return CreateDXGIFactory(i, o); });
}
IMPORT w3_CreateDXGIFactory1(u64 iid, u64 out) {
    return create("CreateDXGIFactory1", iid, out, [](REFIID i, void **o) { return CreateDXGIFactory1(i, o); });
}
IMPORT w3_CreateDXGIFactory2(u32 flags, u64 iid, u64 out) {
    return create("CreateDXGIFactory2", iid, out, [=](REFIID i, void **o) { return CreateDXGIFactory2(flags, i, o); });
}
IMPORT w3_D3D12CreateDevice(u64 adapter, s32 level, u64 iid, u64 out) {
    return create("D3D12CreateDevice", iid, out, [=](REFIID i, void **o) {
        return D3D12CreateDevice(unwrap<IUnknown>(w3_ctx(), adapter, "D3D12CreateDevice"), (D3D_FEATURE_LEVEL)level, i, o); });
}
static s32 blobs(const char *what, HRESULT r, u64 blob, u64 error) {
    if (r >= 0) wrap_result(blob, I_ID3D10Blob);
    else failed(what, r);
    wrap_result(error, I_ID3D10Blob);  // the messages come with a failure
    return r;
}
IMPORT w3_D3D12SerializeRootSignature(u64 desc, s32 version, u64 blob, u64 error) {
    setup();
    if (error) Q64(error, 0);
    return blobs("D3D12SerializeRootSignature", D3D12SerializeRootSignature((const D3D12_ROOT_SIGNATURE_DESC *)desc,
                 (D3D_ROOT_SIGNATURE_VERSION)version, (ID3DBlob **)blob, (ID3DBlob **)error), blob, error);
}
IMPORT w3_D3D12SerializeVersionedRootSignature(u64 desc, u64 blob, u64 error) {
    setup();
    if (error) Q64(error, 0);
    return blobs("D3D12SerializeVersionedRootSignature", D3D12SerializeVersionedRootSignature(
                 (const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *)desc, (ID3DBlob **)blob, (ID3DBlob **)error), blob, error);
}
// No debug layers: what Windows answers without the SDK (the game goes on)
IMPORT w3_D3D12GetDebugInterface(u64 iid, u64 out) { (void)iid; if (out) Q64(out, 0); return DXGI_ERROR_SDK_COMPONENT_MISSING; }
IMPORT w3_DXGIGetDebugInterface1(u32 flags, u64 iid, u64 out) { (void)flags; (void)iid; if (out) Q64(out, 0); return E_NOINTERFACE; }

// framegen.cpp: the swap chain the game has FidelityFX make, as IDXGIFactory2::CreateSwapChainForHwnd would
u32 swapchain_for_ffx(u64 factory, u64 queue, u64 hwnd, u64 desc, u64 fullscreen, u64 out, IUnknown **made) {
    Ctx *c = w3_ctx();
    const char *what = "ffxCreateContext";
    IDXGISwapChain1 *s = nullptr;
    IDXGISwapChain4 *newest = nullptr;
    HRESULT r = unwrap<IDXGIFactory2>(c, factory, what)->CreateSwapChainForHwnd(unwrap<IUnknown>(c, queue, what), view_of(hwnd),
        (const DXGI_SWAP_CHAIN_DESC1 *)desc, (const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *)fullscreen, nullptr, &s);
    if (r >= 0) r = s->QueryInterface(__uuidof(IDXGISwapChain4), (void **)&newest), s->Release();
    if (r < 0) { fprintf(stderr, "[RED] ffxCreateContext: no swap chain (%#x)\n", (unsigned)r); return 3; }
    sized(newest);
    *made = newest;
    Q64(out, (u64)newest);
    wrap_result(out, I_IDXGISwapChain4);
    return 0;
}

// The native object behind a stand-in, for the other files of the library (upscale.cpp, framegen.cpp)
extern "C" void *w3dx_native(Ctx *c, u64 p, const char *what) { return unwrap<IUnknown>(c, p, what); }
