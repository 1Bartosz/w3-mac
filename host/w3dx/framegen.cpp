// Frame generation of FidelityFX (ffx_api) on MetalFX's frame interpolation, through the extension of Mullion's command
// lists that its NGX bridge uses for DLSS Frame Generation (IMTLD3D12CommandListExt::FrameInterpolate).
//
// With the option on, the game (PC 5.01) has the library make its swap chain (0x1c645e0, 0x1ec61fb), and each frame
// tells it the picture without the interface (ffxConfigure, 0x1c650ff) and the depth, motion vectors and camera
// (ffxDispatch, 0x1c65487), then presents. host/w3win/absent.c passes these here. The layouts below are what the game
// writes there. It does not look at the results: a swap chain refused would be a null pointer it calls, so it always
// gets one.
//
// The frame between the last two is made at Present, when the picture is whole, and given to be shown before it
// (IMTLDXGISwapChain::PresentBetween). Mullion shows copies of both from a thread of its own, so that the wait for the
// screen does not hold up the game's. For how long each stays, and when there is none, is in pacer.hpp.
//   W3_FRAMEGEN=0     none
//   W3_FRAMEGEN=1     made and thrown away: what it costs
//   W3_FRAMEGEN=show  shown in place of the game's frame: how it looks
//   W3_FRAMEGEN=12.5  each picture for that many milliseconds, whatever the game and the screen do
// With or without it, Present waits while too many pictures are on their way to the screen (backlog.hpp):
//   W3_BACKLOG=3      that many may be; 0: no limit
// And the option "Smooth" of the menu is seen to there (sixty.hpp).
#include "d3d.hpp"
#include "d3d12_interfaces.hpp"
#include "../dxgi/dxgi_interfaces.h"
#undef interface
extern "C" {
#include "w3rt.h"
void w3win_screen(double *shortest, double *step);  // window_appkit.m
long w3win_pictures(void);
void w3win_hud(int on, double now, int w, int h, int generation);  // hud.m
}
#include "backlog.hpp"
#include "pacer.hpp"
#include "hdr.hpp"
#include "hud.hpp"
#include "sixty.hpp"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <mutex>
#include <time.h>

extern "C" void *w3dx_native(Ctx *c, u64 p, const char *what);
extern std::atomic<uint64_t> upscaled_from;  // upscale.cpp
u32 swapchain_for_ffx(u64 factory, u64 queue, u64 hwnd, u64 desc, u64 fullscreen, u64 out, IUnknown **made);  // com.cpp

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {
enum : u32 { FFX_OK = 0, FFX_RUNTIME_ERROR = 3, FFX_UNKNOWN_DESCTYPE = 2, FFX_PARAMETER = 6 };
enum : u32 { DEPTH_INVERTED = 8 };  // ffxCreateContextDescFrameGeneration.flags
// Each after the header (type, next). A resource is 48 bytes: the pointer, 8 words of description, the state at 0x28.
enum { SWAPCHAIN_OUT = 0x10, SWAPCHAIN_HWND = 0x18, SWAPCHAIN_DESC = 0x20, SWAPCHAIN_FULLSCREEN = 0x28, SWAPCHAIN_FACTORY = 0x30, SWAPCHAIN_QUEUE = 0x38 };
enum { CREATE_FLAGS = 0x10 };
enum { CONFIG_SWAPCHAIN = 0x10, CONFIG_ENABLED = 0x38, CONFIG_HUDLESS = 0x40, CONFIG_FRAME = 0x88 };
enum {  // ffxDispatchDescFrameGenerationPrepareV2
    FRAME = 0x10, LIST = 0x20, RENDER_SIZE = 0x28, JITTER = 0x30, MOTION_SCALE = 0x38, FRAME_TIME = 0x40, RESET = 0x44, NEAR_PLANE = 0x48,
    FAR_PLANE = 0x4c, FOV = 0x50, DEPTH = 0x58, MOTION = 0x88, CAMERA_POSITION = 0xb8, CAMERA_UP = 0xc4, CAMERA_RIGHT = 0xd0, CAMERA_FORWARD = 0xdc,
};
enum { RESOURCE_STATE = 0x28 };

enum class Mode { off, make, show, between };
Mode mode() {
    static const Mode m = [] {
        const char *e = getenv("W3_FRAMEGEN");
        return !e || atof(e) > 1 ? Mode::between : !strcmp(e, "0") ? Mode::off : !strcmp(e, "show") ? Mode::show : Mode::make;
    }();
    return m;
}
double fixed() {  // the time of a picture from W3_FRAMEGEN, seconds; 0: the pacer's
    static const double t = [] { const char *e = getenv("W3_FRAMEGEN"); return e && atof(e) > 1 ? atof(e) / 1000 : 0; }();
    return t;
}
f32 f(u64 at) { f32 v; memcpy(&v, (const void *)at, 4); return v; }
void red(std::atomic_flag &said, const char *what, HRESULT r = 0) {
    if (!said.test_and_set()) fprintf(stderr, "[RED] frame generation: %s (%#x)\n", what, (unsigned)r);
}
#define RED_ONCE(...) ([&] { static std::atomic_flag said; red(said, __VA_ARGS__); }())  // once from each place
template <class T> void drop(T *&p) { if (p) p->Release(), p = nullptr; }

// FfxApiResourceState to D3D12's
D3D12_RESOURCE_STATES state_of(u64 resource) {
    const u32 s = P32(resource + RESOURCE_STATE);
    u32 d = 0;
    if (s & 2) return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (s & 0x100) return D3D12_RESOURCE_STATE_RENDER_TARGET;
    if (s & 4) d |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (s & 8) d |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (s & 0x10) d |= D3D12_RESOURCE_STATE_COPY_SOURCE;
    return (D3D12_RESOURCE_STATES)d;
}
void barrier(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    if (before == after) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    l->ResourceBarrier(1, &b);
}

constexpr auto READ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr int LISTS = 4;  // more than the frames on their way to the GPU

struct Generator {
    std::mutex lock;
    // of the swap chain's context
    IUnknown *chain = nullptr;  // the game's, no reference: it lives between the context's creation and destruction
    ID3D12CommandQueue *queue = nullptr;
    ID3D12Device *device = nullptr;
    // of the frame generation context
    u32 flags = 0;
    bool enabled = false;
    u64 hudless = 0, configured = 0;
    ID3D12Resource *picture = nullptr;
    D3D12_RESOURCE_STATES picture_state{};
    // of the last prepared frame: ours, as the game may draw over its own before Present
    ID3D12Resource *depth = nullptr, *motion = nullptr;
    MTL_FRAME_INTERPOLATE_D3D12_DESC frame{};
    u64 prepared = ~0ull, last_made = ~0ull;
    u32 presents = 0, made = 0, resets = 0;  // since the last line about them
    Pacer pacer;
    // of the work at Present
    ID3D12CommandAllocator *allocators[LISTS] = {};
    ID3D12GraphicsCommandList *lists[LISTS] = {};
    u64 done[LISTS] = {};
    ID3D12Fence *fence = nullptr;
    u64 submitted = 0;
    ID3D12Resource *output = nullptr;
    IMTLD3D12Upscaler *interpolator = nullptr;

    void finish() {
        if (fence && fence->GetCompletedValue() < submitted) fence->SetEventOnCompletion(submitted, nullptr);
    }
    void forget() {
        finish();
        drop(depth), drop(motion), drop(output);
        if (interpolator) interpolator->Destroy(), interpolator = nullptr;
        prepared = last_made = ~0ull, enabled = false, picture = nullptr;
    }
    bool same(ID3D12Resource *mine, const D3D12_RESOURCE_DESC &d) {
        if (!mine) return false;
        const D3D12_RESOURCE_DESC m = mine->GetDesc();
        return m.Width == d.Width && m.Height == d.Height && m.Format == d.Format;
    }
    ID3D12Resource *texture(D3D12_RESOURCE_DESC d, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ID3D12Resource *r = nullptr;
        d.Alignment = 0;
        if (HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), (void **)&r); hr < 0) RED_ONCE("no texture", hr);
        return r;
    }
    bool keep(ID3D12GraphicsCommandList *l, ID3D12Resource *from, D3D12_RESOURCE_STATES state, ID3D12Resource *&to) {
        const D3D12_RESOURCE_DESC d = from->GetDesc();
        if (!same(to, d)) {
            finish();
            drop(to);
            if (!(to = texture(d, READ))) return false;
        }
        barrier(l, from, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barrier(l, to, READ, D3D12_RESOURCE_STATE_COPY_DEST);
        l->CopyResource(to, from);
        barrier(l, to, D3D12_RESOURCE_STATE_COPY_DEST, READ);
        barrier(l, from, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        return true;
    }
    ID3D12GraphicsCommandList *begin() {
        const int i = submitted % LISTS;
        if (!fence && device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void **)&fence) < 0) return nullptr;
        if (!lists[i]) {
            if (device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void **)&allocators[i]) < 0) return nullptr;
            if (device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[i], nullptr, __uuidof(ID3D12GraphicsCommandList), (void **)&lists[i]) < 0) return nullptr;
            return lists[i];
        }
        if (fence->GetCompletedValue() < done[i]) fence->SetEventOnCompletion(done[i], nullptr);
        if (allocators[i]->Reset() < 0 || lists[i]->Reset(allocators[i], nullptr) < 0) return nullptr;
        return lists[i];
    }
    void submit(ID3D12GraphicsCommandList *l) {
        const int i = submitted % LISTS;
        l->Close();
        ID3D12CommandList *one = l;
        queue->ExecuteCommandLists(1, &one);
        queue->Signal(fence, done[i] = ++submitted);
    }
} g;

// The camera as MetalFX takes it: row-major, of row vectors. The game gives its place and axes; the projection is
// that of its field of view and planes, with the jitter left out.
void camera(MTL_FRAME_INTERPOLATE_D3D12_DESC &m, u64 d) {
    const u64 axes[3] = {d + CAMERA_RIGHT, d + CAMERA_UP, d + CAMERA_FORWARD};
    memset(m.WorldToView, 0, sizeof m.WorldToView);
    memset(m.ViewToClip, 0, sizeof m.ViewToClip);
    for (int column = 0; column < 3; column++)
        for (int row = 0; row < 3; row++) {
            const f32 a = f(axes[column] + 4 * row);
            m.WorldToView[4 * row + column] = a;
            m.WorldToView[12 + column] -= a * f(d + CAMERA_POSITION + 4 * row);
        }
    m.WorldToView[15] = 1;
    const f32 y = 1 / tanf(m.FieldOfView * (f32)M_PI / 360), n = m.Near, z = m.Far;
    m.ViewToClip[0] = y / m.AspectRatio, m.ViewToClip[5] = y, m.ViewToClip[11] = 1;
    m.ViewToClip[10] = m.DepthReversed ? -n / (z - n) : z / (z - n);
    m.ViewToClip[14] = m.DepthReversed ? n * z / (z - n) : -n * z / (z - n);
}

u32 prepare(u64 d) {
    std::lock_guard hold(g.lock);
    if (mode() == Mode::off || !g.enabled || !g.device) return FFX_OK;
    Ctx *c = w3_ctx();
    auto list = (ID3D12GraphicsCommandList *)w3dx_native(c, P64(d + LIST), "ffxDispatch");
    auto depth = (ID3D12Resource *)w3dx_native(c, P64(d + DEPTH), "ffxDispatch"), motion = (ID3D12Resource *)w3dx_native(c, P64(d + MOTION), "ffxDispatch");
    if (!list || !depth || !motion) return FFX_PARAMETER;
    if (!g.keep(list, depth, state_of(d + DEPTH), g.depth) || !g.keep(list, motion, state_of(d + MOTION), g.motion)) return FFX_RUNTIME_ERROR;
    MTL_FRAME_INTERPOLATE_D3D12_DESC m{};
    m.InReset = P8(d + RESET) || g.prepared + 1 != P64(d + FRAME);
    m.DepthReversed = !!(g.flags & DEPTH_INVERTED);
    m.MotionVectorScaleX = f(d + MOTION_SCALE), m.MotionVectorScaleY = f(d + MOTION_SCALE + 4);
    m.JitterOffsetX = f(d + JITTER), m.JitterOffsetY = f(d + JITTER + 4);
    m.DeltaTime = f(d + FRAME_TIME) / 1000;
    if (!(m.DeltaTime > 0 && m.DeltaTime < 0.25f)) m.DeltaTime = 1 / 60.f;
    m.Near = fminf(f(d + NEAR_PLANE), f(d + FAR_PLANE)), m.Far = fmaxf(f(d + NEAR_PLANE), f(d + FAR_PLANE));
    m.FieldOfView = f(d + FOV) * 180 / (f32)M_PI;
    m.ContentWidth = P32(d + RENDER_SIZE), m.ContentHeight = P32(d + RENDER_SIZE + 4);
    const D3D12_RESOURCE_DESC shape = g.picture ? g.picture->GetDesc() : D3D12_RESOURCE_DESC{};
    m.AspectRatio = shape.Height ? (f32)shape.Width / (f32)shape.Height : 16 / 9.f;
    camera(m, d);
    g.frame = m, g.prepared = P64(d + FRAME);
    static std::atomic_flag said;
    if (!said.test_and_set()) {
        const D3D12_RESOURCE_DESC z = depth->GetDesc(), v = motion->GetDesc();
        fprintf(stderr, "w3dx: frame generation: picture %ux%u format %u state %#x, depth %ux%u format %u state %#x, motion %ux%u format %u state %#x, "
                "content %ux%u, flags %#x\n", (u32)shape.Width, shape.Height, shape.Format, g.picture_state, (u32)z.Width, z.Height, z.Format,
                state_of(d + DEPTH), (u32)v.Width, v.Height, v.Format, state_of(d + MOTION), m.ContentWidth, m.ContentHeight, g.flags);
        fprintf(stderr, "w3dx: frame generation: motion scale %g %g, jitter %g %g, %g ms, planes %g %g, field of view %g, camera at %g %g %g, right %g %g %g, up %g %g %g, forward %g %g %g\n",
                m.MotionVectorScaleX, m.MotionVectorScaleY, m.JitterOffsetX, m.JitterOffsetY, f(d + FRAME_TIME), f(d + NEAR_PLANE), f(d + FAR_PLANE), m.FieldOfView,
                f(d + CAMERA_POSITION), f(d + CAMERA_POSITION + 4), f(d + CAMERA_POSITION + 8), f(d + CAMERA_RIGHT), f(d + CAMERA_RIGHT + 4), f(d + CAMERA_RIGHT + 8),
                f(d + CAMERA_UP), f(d + CAMERA_UP + 4), f(d + CAMERA_UP + 8), f(d + CAMERA_FORWARD), f(d + CAMERA_FORWARD + 4), f(d + CAMERA_FORWARD + 8));
    }
    return FFX_OK;
}

// The frame between the one interpolated last and the one in the back buffer, which has the interface over the picture.
// Is there one in g.output now?
bool make(IDXGISwapChain3 *chain) {
    ID3D12Resource *shown = nullptr;
    bool there = false;
    if (HRESULT hr = chain->GetBuffer(chain->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), (void **)&shown); hr < 0) return RED_ONCE("no back buffer", hr), false;
    const D3D12_RESOURCE_DESC d = shown->GetDesc();
    if (!g.same(g.output, d)) {
        g.finish();
        drop(g.output);
        D3D12_RESOURCE_DESC o = d;
        o.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        g.output = g.texture(o, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    ID3D12GraphicsCommandList *l = g.output ? g.begin() : nullptr;
    IMTLD3D12CommandListExt *ext = nullptr;
    if (l && (l->QueryInterface(__uuidof(IMTLD3D12CommandListExt), (void **)&ext) < 0 || !ext->SupportsFrameInterpolation())) RED_ONCE("MetalFX has none here: it needs macOS 27");
    else if (l) {
        MTL_FRAME_INTERPOLATE_D3D12_DESC m = g.frame;
        m.InReset |= g.last_made + 1 != g.prepared;
        m.Color = g.picture, m.UI = shown, m.UIComposited = TRUE, m.Depth = g.depth, m.MotionVector = g.motion, m.Output = g.output;
        barrier(l, g.picture, g.picture_state, READ);
        barrier(l, shown, D3D12_RESOURCE_STATE_PRESENT, READ);
        const HRESULT hr = ext->FrameInterpolate(&m, &g.interpolator);
        if (hr < 0) RED_ONCE("FrameInterpolate failed", hr);
        else g.last_made = g.prepared, m.InReset ? g.resets++ : g.made++;
        barrier(l, g.picture, READ, g.picture_state);
        // after a reset there is no frame before this one to go between
        there = hr >= 0 && !m.InReset;
        if (there && mode() == Mode::show) {
            barrier(l, shown, READ, D3D12_RESOURCE_STATE_COPY_DEST);
            barrier(l, g.output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            l->CopyResource(shown, g.output);
            barrier(l, g.output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barrier(l, shown, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
        } else {
            barrier(l, shown, READ, D3D12_RESOURCE_STATE_PRESENT);
        }
    }
    if (ext) ext->Release();
    if (l) g.submit(l);
    shown->Release();
    return there;
}
// the next Present's picture stays for this long
void stay(IDXGISwapChain *s, double seconds) {
    IMTLDXGISwapChain *chain;
    if (s->QueryInterface(__uuidof(IMTLDXGISwapChain), (void **)&chain) < 0) return RED_ONCE("not a swap chain of Mullion's");
    if (HRESULT hr = chain->PresentBetween(nullptr, seconds); hr < 0) RED_ONCE("PresentBetween failed", hr);
    chain->Release();
}
double seconds() { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

// for how long each picture stays, by the pacer; 0: no picture between
double paced() {
    double shortest, step;
    w3win_screen(&shortest, &step);
    g.pacer.screen(shortest, step);
    const double before = g.pacer.target, each = g.pacer.frame(seconds());
    if (each != before) {
        static std::atomic<int> said{0};
        if (said++ < 40) fprintf(stderr, each ? "w3dx: frame generation: a picture stays %.2f ms\n" : "w3dx: frame generation: the frames are too slow for it\n", each * 1000);
    }
    return each;
}
// the picture before the game's own, where there is one: whether it was sent to the screen
bool between(IDXGISwapChain *s) {
    if (mode() == Mode::off) return false;
    std::lock_guard hold(g.lock);
    if (++g.presents == 1000) {
        fprintf(stderr, "w3dx: frame generation: of 1000 frames %u with one between, %u started anew; a picture stays %.2f ms\n", g.made, g.resets, g.pacer.target * 1000);
        g.presents = g.made = g.resets = 0;
    }
    if (!g.enabled || !g.picture || (void *)s != (void *)g.chain || g.prepared != g.configured || g.prepared == g.last_made) return false;
    double each = fixed();
    if (mode() == Mode::between && !each && !(each = paced())) return false;
    IMTLDXGISwapChain *chain;
    if (s->QueryInterface(__uuidof(IMTLDXGISwapChain), (void **)&chain) < 0) return RED_ONCE("not a swap chain of Mullion's"), false;
    bool there = make(chain);
    if (mode() != Mode::between) there = false;
    else if (HRESULT hr = chain->PresentBetween(there ? g.output : nullptr, each); hr < 0) RED_ONCE("PresentBetween failed", hr), there = false;
    chain->Release();
    return there;
}

// ---- the options of the menu that are the game's own settings
// looked for once, in the game's data; [RED] when they are not there, but not in a test's program
template <class Option> bool find(Option &option, const char *name) {
    const u32 size = w3_image_size(IMG);
    const bool there = option.find((const u8 *)IMG, size);
    if (!there && size > 64u << 20) fprintf(stderr, "[RED] w3dx: %s: not all of the game's settings for it are there\n", name);
    return there;
}
bool generating() {
    if (mode() == Mode::off) return false;
    std::lock_guard hold(g.lock);
    return g.enabled;
}
// once a frame: "Smooth". For how long this one is to be shown, 0: no matter
double smooth() {
    static Sixty sixty;
    [[maybe_unused]] static const bool found = find(sixty, "Smooth");
    double shortest, step;
    w3win_screen(&shortest, &step);
    bool changed;
    const double shown = sixty.frame(changed, generating(), shortest, step);
    if (changed) fprintf(stderr, shown ? "w3dx: Smooth: %d FPS\n" : "w3dx: Smooth: off\n", sixty.on);
    return shown;
}
// once a frame: "HDR"
void hdr_choice() {
    static Hdr hdr;
    static const bool found = find(hdr, "HDR");
    if (found && hdr.frame()) fprintf(stderr, "w3dx: HDR: changed in the menu\n");
}
// once a frame: "FPS HUD". added: with a picture between this one and the last
void hud_choice(bool added) {
    static Hud hud;
    static const bool found = find(hud, "FPS HUD");
    const uint64_t size = found ? upscaled_from.exchange(0, std::memory_order_relaxed) : 0;
    w3win_hud(hud.on(), seconds(), (int)(size >> 32), (int)(uint32_t)size, added ? 2 : generating());
}

// the pictures on their way to the screen
Backlog &backlog() {
    static Backlog b([] { const char *e = getenv("W3_BACKLOG"); return e ? atoi(e) : 3; }());
    return b;
}
} // namespace

// com.cpp: the game presents (recomp/com.py)
void framegen_present(IDXGISwapChain *s, UINT flags) {
    if (flags & DXGI_PRESENT_TEST) return;
    static std::mutex one;  // not g.lock: the next frame is being recorded while this one waits
    std::lock_guard alone(one);
    backlog().wait(w3win_pictures, seconds, [] { usleep(300); });
    const double shown = smooth();
    hdr_choice();
    if (shown) stay(s, shown);
    const bool added = between(s);  // a time of its own for the picture between goes before that one
    backlog().add(1 + added);
    hud_choice(added);
}

// ---- for absent.c. `d` is the game's description
EXPORT u32 w3dx_framegen_swapchain(u64 d) {
    IUnknown *made = nullptr;
    if (u32 r = swapchain_for_ffx(P64(d + SWAPCHAIN_FACTORY), P64(d + SWAPCHAIN_QUEUE), P64(d + SWAPCHAIN_HWND), P64(d + SWAPCHAIN_DESC), P64(d + SWAPCHAIN_FULLSCREEN), P64(d + SWAPCHAIN_OUT), &made)) return r;
    std::lock_guard hold(g.lock);
    g.chain = made;
    auto queue = (IUnknown *)w3dx_native(w3_ctx(), P64(d + SWAPCHAIN_QUEUE), "ffxCreateContext");
    if (queue->QueryInterface(__uuidof(ID3D12CommandQueue), (void **)&g.queue) < 0 || g.queue->GetDevice(__uuidof(ID3D12Device), (void **)&g.device) < 0) RED_ONCE("a queue without its device");
    fprintf(stderr, "w3dx: frame generation: the game's swap chain is made; W3_FRAMEGEN: %s\n", mode() == Mode::off ? "off" : mode() == Mode::show ? "show" : mode() == Mode::make ? "made, not shown" : "on");
    return FFX_OK;
}
EXPORT void w3dx_framegen_swapchain_gone(void) {
    std::lock_guard hold(g.lock);
    g.forget();
    for (int i = 0; i < LISTS; i++) drop(g.lists[i]), drop(g.allocators[i]), g.done[i] = 0;
    drop(g.fence), drop(g.queue), drop(g.device);
    g.submitted = 0, g.chain = nullptr;
}
EXPORT void w3dx_framegen_create(u64 d) {
    std::lock_guard hold(g.lock);
    g.flags = P32(d + CREATE_FLAGS);
}
EXPORT void w3dx_framegen_destroy(void) {
    std::lock_guard hold(g.lock);
    g.forget();
}
EXPORT u32 w3dx_framegen_configure(u64 d) {
    Ctx *c = w3_ctx();
    std::lock_guard hold(g.lock);
    g.enabled = P8(d + CONFIG_ENABLED);
    g.picture = g.enabled ? (ID3D12Resource *)w3dx_native(c, P64(d + CONFIG_HUDLESS), "ffxConfigure") : nullptr;
    g.picture_state = g.picture ? state_of(d + CONFIG_HUDLESS) : D3D12_RESOURCE_STATE_COMMON;
    g.configured = P64(d + CONFIG_FRAME);
    return FFX_OK;
}
EXPORT u32 w3dx_framegen_dispatch(u64 d) { return prepare(d); }
