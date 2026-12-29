// FidelityFX upscaling (ffx_api, amd_fidelityfx_loader_dx12.dll) on MetalFX's temporal scaler, through the
// extension of Mullion's command lists that its NGX bridge uses for DLSS (IMTLD3D12CommandListExt).
//
// host/w3win/absent.c answers the game's questions and passes it the upscale contexts: the game makes one
// when the FSR it finds is 4 or newer (0x1c64d20 in PC 5.01), otherwise it upscales with its own FSR shaders.
// The dispatch is the game's ffxDispatchDescUpscale (FidelityFX API 1.1), filled at 0x1c665b0.
#include "d3d.hpp"
#include "d3d12_interfaces.hpp"
#undef interface
#include "sharpen.hpp"
extern "C" {
#include "w3rt.h"
}
#include <algorithm>
#include <atomic>
#include <cstdio>

extern "C" void *w3dx_native(Ctx *c, u64 p, const char *what);
std::atomic<uint64_t> upscaled_from{0};  // the size that the last frame was drawn in, for the FPS HUD: width in the upper half

namespace {
enum : u32 { FFX_OK = 0, FFX_RUNTIME_ERROR = 3, FFX_PARAMETER = 6 };
enum : u32 {  // ffxCreateContextDescUpscale.flags
    HDR = 1, DISPLAY_MOTION = 2, JITTERED_MOTION = 4, DEPTH_INVERTED = 8, AUTO_EXPOSURE = 32,
};
// FfxApiResource: the resource, its description (8 words) and its state, 48 bytes with the padding
enum { RESOURCE = 48 };
// ffxDispatchDescUpscale: the header (type, next), then these
enum {
    LIST = 0x10, COLOR = 0x18, DEPTH = 0x48, MOTION = 0x78, EXPOSURE = 0xa8, REACTIVE = 0xd8, COMPOSITION = 0x108,
    OUTPUT = 0x138, JITTER = 0x168, MOTION_SCALE = 0x170, RENDER_SIZE = 0x178, UPSCALE_SIZE = 0x180, SHARPEN = 0x188, SHARPNESS = 0x18c,
    PRE_EXPOSURE = 0x194, RESET = 0x198,
};
static_assert(COLOR + 7 * RESOURCE == JITTER);

struct Upscale {
    u32 flags;
    IMTLD3D12Upscaler *scaler = nullptr;  // Mullion's, made at the first dispatch
    Sharpen sharpen{};
    f32 sharpness = -1;  // of the last frame; -1: none
};

void once(std::atomic_flag &said, const char *what) {
    if (!said.test_and_set()) fprintf(stderr, "[RED] ffx: %s\n", what);
}
f32 f(u64 at) { f32 v; memcpy(&v, (const void *)at, 4); return v; }
} // namespace

extern "C" __attribute__((visibility("default"))) void *w3dx_ffx_create(u32 flags) { return new Upscale{flags}; }

extern "C" __attribute__((visibility("default"))) void w3dx_ffx_destroy(void *context) {
    auto u = (Upscale *)context;
    if (u->scaler) u->scaler->Destroy();
    delete u;
}

extern "C" __attribute__((visibility("default"))) u32 w3dx_ffx_dispatch(void *context, u64 d) {
    auto u = (Upscale *)context;
    Ctx *c = w3_ctx();
    auto resource = [&](int at) { return (ID3D12Resource *)w3dx_native(c, P64(d + at), "ffxDispatch"); };
    auto list = (ID3D12GraphicsCommandList *)w3dx_native(c, P64(d + LIST), "ffxDispatch");
    IMTLD3D12CommandListExt *ext = nullptr;
    if (!list || list->QueryInterface(__uuidof(IMTLD3D12CommandListExt), (void **)&ext) < 0 || !ext) {
        static std::atomic_flag said;
        once(said, "a command list without Mullion's MetalFX extension: no upscaling");
        return FFX_RUNTIME_ERROR;
    }
    if (P64(d + COMPOSITION)) {
        static std::atomic_flag said;
        once(said, "the transparency and composition mask is left out: MetalFX takes none");
    }
    MTL_TEMPORAL_UPSCALE_D3D12_DESC m{};
    m.Color = resource(COLOR);
    m.Depth = resource(DEPTH);
    m.MotionVector = resource(MOTION);
    m.Output = resource(OUTPUT);
    m.ExposureTexture = resource(EXPOSURE);
    m.ReactiveMask = resource(REACTIVE);  // FSR's reactive mask: how much a pixel takes of its current color, as DLSS's
    if (!m.Color || !m.Depth || !m.MotionVector || !m.Output) {
        ext->Release();
        return FFX_PARAMETER;
    }
    const f32 sharpness = P8(d + SHARPEN) ? f(d + SHARPNESS) : -1;
    ID3D12Resource *shown = m.Output, *between = sharpness >= 0 ? u->sharpen.target(shown) : nullptr;
    if (between) m.Output = between;
    if (sharpness != u->sharpness) fprintf(stderr, sharpness < 0 ? "w3dx: no sharpening\n" : "w3dx: sharpening %.2f after MetalFX\n", sharpness);
    u->sharpness = sharpness;
    // the render size, in the top left corner of the color, depth and motion textures (dynamic resolution). In
    // the first frame after a change of quality the game gives the new size with the last frame's color, smaller
    // (1280x720 with 960x540 in PC 5.01): the content is held to the texture
    D3D12_RESOURCE_DESC color = m.Color->GetDesc();
    m.InputContentWidth = std::min<u64>(P32(d + RENDER_SIZE), color.Width);
    m.InputContentHeight = std::min(P32(d + RENDER_SIZE + 4), color.Height);
    upscaled_from.store((uint64_t)m.InputContentWidth << 32 | m.InputContentHeight, std::memory_order_relaxed);
    m.AutoExposure = !!(u->flags & AUTO_EXPOSURE);
    m.InReset = !!P8(d + RESET);
    m.DepthReversed = !!(u->flags & DEPTH_INVERTED);
    m.MotionVectorInDisplayRes = !!(u->flags & DISPLAY_MOTION);
    m.MotionVectorJittered = !!(u->flags & JITTERED_MOTION);
    // FSR's scale takes the motion vectors to pixels, as DLSS's; its jitter is in pixels, as DLSS's
    m.MotionVectorScaleX = f(d + MOTION_SCALE);
    m.MotionVectorScaleY = f(d + MOTION_SCALE + 4);
    m.JitterOffsetX = f(d + JITTER);
    m.JitterOffsetY = f(d + JITTER + 4);
    m.PreExposure = f(d + PRE_EXPOSURE) > 0 ? f(d + PRE_EXPOSURE) : 1.0f;
    HRESULT r = ext->TemporalUpscale(&m, &u->scaler);
    ext->Release();
    if (r < 0) {
        static std::atomic_flag said;
        char t[160];
        snprintf(t, sizeof t, "TemporalUpscale failed (%#x), %ux%u to %ux%u", (unsigned)r, P32(d + RENDER_SIZE),
                 P32(d + RENDER_SIZE + 4), P32(d + UPSCALE_SIZE), P32(d + UPSCALE_SIZE + 4));
        once(said, t);
        return FFX_RUNTIME_ERROR;
    }
    if (between) u->sharpen.run(list, shown, sharpness);
    return FFX_OK;
}
