// Libraries and services the port does not have. Each function answers what it answers on a Windows PC
// without that hardware, driver or network; the callers were read first.
// Calls that only make sense after a success that never comes log [RED].
#include "../off.h"
#include "w3win.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

s32 w3_ReadProcessMemory(HANDLE, const void *, void *, u64, u64 *);
#define NEVER(name) w3win_red("%s without a context", name)

// ---- dbghelp: the runtime prints its own backtrace; the game's crash handler
// finds no symbols and writes no dump
u32 w3_SymSetOptions(u32 o) { return o; }
s32 w3_SymInitialize(HANDLE h, const char *path, s32 invade) { (void)h; (void)path; (void)invade; return TRUE; }
s32 w3_SymCleanup(HANDLE h) { (void)h; return TRUE; }
s32 w3_SymRefreshModuleList(HANDLE h) { (void)h; return TRUE; }
static s32 no_symbol(void) { w3_SetLastError(487 /* ERROR_INVALID_ADDRESS */); return FALSE; }
s32 w3_SymFromAddr(HANDLE h, s64 at, void *off, void *sym) { (void)h; (void)at; (void)off; (void)sym; return no_symbol(); }
s32 w3_SymGetLineFromAddr64(HANDLE h, s64 at, void *off, void *line) { (void)h; (void)at; (void)off; (void)line; return no_symbol(); }
void *w3_SymFunctionTableAccess64(HANDLE h, s64 at) { (void)h; (void)at; no_symbol(); return 0; }
s64 w3_SymGetModuleBase64(HANDLE h, s64 at) { (void)h; (void)at; return no_symbol(); }
s32 w3_EnumerateLoadedModules64(HANDLE h, void *fn, void *user) { (void)h; (void)fn; (void)user; return TRUE; }  // none but the exe
s32 w3_StackWalk64(u32 machine, HANDLE p, HANDLE t, void *frame, void *context, void *r, void *f, void *b, void *a) {
    (void)machine; (void)p; (void)t; (void)frame; (void)context; (void)r; (void)f; (void)b; (void)a;
    return FALSE;
}
s32 w3_MiniDumpWriteDump(HANDLE p, u32 pid, HANDLE file, s32 type, void *e, void *u, void *cb) {
    (void)p; (void)pid; (void)file; (void)type; (void)u; (void)cb;
    w3win_red("MiniDumpWriteDump: the game wants to write a crash dump");
    // MINIDUMP_EXCEPTION_INFORMATION is packed: the thread at 0, EXCEPTION_POINTERS * at 4
    u64 pointers = e ? P64((u64)e + 4) : 0, r = pointers ? P64(pointers) : 0, c = pointers ? P64(pointers + 8) : 0;
    if (r) {
        u32 n = P32(r + 24);
        fprintf(stderr, "[RED]   exception 0x%x at 0x%llx (image 0x%llx), thread %u", P32(r), (unsigned long long)P64(r + 16),
                (unsigned long long)(P64(r + 16) - IMG), P32((u64)e));
        for (u32 i = 0; i < n && i < 4; i++) fprintf(stderr, ", %llx", (unsigned long long)P64(r + 32 + 8 * i));
        fprintf(stderr, "\n");
    }
    if (c) {  // the stack of the CONTEXT: addresses inside an image, most of them returns
        u64 sp = P64(c + 0x98), shown = 0;
        for (u64 a = sp; sp && a < sp + 0x1000 && shown < 24; a += 8) {
            u64 v;
            if (!w3_ReadProcessMemory(PSEUDO_PROCESS, (const void *)a, &v, 8, 0)) break;  // past the end of the stack
            if (w3_image_at(v)) fprintf(stderr, "[RED]   x86 stack +0x%llx: image 0x%llx\n", (unsigned long long)(a - sp), (unsigned long long)(v - IMG)), shown++;
        }
    }
    w3_SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

// No frames: the return addresses on the x86 stack are there, but not the unwinding the function promises
u16 w3_RtlCaptureStackBackTrace(u32 skip, u32 n, void **frames, u32 *hash) {
    (void)skip; (void)n; (void)frames;
    if (hash) *hash = 0;
    return 0;
}

// ---- registry and services: no key exists. The open key goes back as 0, since the callers
// (0x1f424da in PC 5.01) pass it on without looking at the result.
s32 w3_RegOpenKeyExA(HANDLE key, const char *sub, u32 options, u32 access, u64 *out) {
    (void)key; (void)sub; (void)options; (void)access;
    if (out) *out = 0;
    return ERROR_FILE_NOT_FOUND;
}
s32 w3_RegQueryValueExA(HANDLE key, const char *name, u32 *reserved, u32 *type, void *data, u32 *size) {
    (void)name; (void)reserved; (void)type; (void)data; (void)size;
    return key ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_HANDLE;
}
s32 w3_RegCloseKey(HANDLE key) { return key ? ERROR_SUCCESS : ERROR_INVALID_HANDLE; }

s32 w3_CallNtPowerInformation(s32 level, void *in, u32 in_size, void *out, u32 out_size) {
    (void)level; (void)in; (void)in_size; (void)out; (void)out_size;
    return (s32)0xC00000BB;  // STATUS_NOT_SUPPORTED
}

// ---- network: offline
s32 w3_InternetGetConnectedState(u32 *flags, u32 reserved) {
    (void)reserved;
    if (flags) *flags = 0x20;  // INTERNET_CONNECTION_OFFLINE
    w3_SetLastError(2250);     // ERROR_NOT_CONNECTED
    return FALSE;
}

static s32 no_http(void) { w3_SetLastError(12029 /* ERROR_WINHTTP_CANNOT_CONNECT */); return FALSE; }
void *w3_WinHttpOpen(const WCHAR *a, u32 t, const WCHAR *p, const WCHAR *b, u32 f) { (void)a; (void)t; (void)p; (void)b; (void)f; no_http(); return 0; }
void *w3_WinHttpConnect(void *s, const WCHAR *n, u16 p, u32 r) { (void)s; (void)n; (void)p; (void)r; no_http(); return 0; }
void *w3_WinHttpOpenRequest(void *c, void *v, void *o, void *ver, void *ref, void *t, u32 f) {
    (void)c; (void)v; (void)o; (void)ver; (void)ref; (void)t; (void)f;
    no_http();
    return 0;
}
s32 w3_WinHttpCloseHandle(void *h) { (void)h; w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
s32 w3_WinHttpAddRequestHeaders(void *r, void *h, u32 n, u32 m) { (void)r; (void)h; (void)n; (void)m; return no_http(); }
s32 w3_WinHttpQueryDataAvailable(void *r, u32 *n) { (void)r; if (n) *n = 0; return no_http(); }
s32 w3_WinHttpQueryHeaders(void *r, u32 l, void *n, void *b, u32 *s, void *i) { (void)r; (void)l; (void)n; (void)b; (void)s; (void)i; return no_http(); }
s32 w3_WinHttpReadData(void *r, void *b, u32 n, u32 *got) { (void)r; (void)b; (void)n; if (got) *got = 0; return no_http(); }
s32 w3_WinHttpWriteData(void *r, void *b, u32 n, u32 *got) { (void)r; (void)b; (void)n; if (got) *got = 0; return no_http(); }
s32 w3_WinHttpReceiveResponse(void *r, void *x) { (void)r; (void)x; return no_http(); }
s32 w3_WinHttpSendRequest(void *r, void *h, u32 hn, void *o, u32 on, u32 total, s64 x) {
    (void)r; (void)h; (void)hn; (void)o; (void)on; (void)total; (void)x;
    return no_http();
}
s32 w3_WinHttpSetOption(void *h, u32 o, void *b, u32 n) { (void)h; (void)o; (void)b; (void)n; return no_http(); }
void *w3_WinHttpSetStatusCallback(void *h, void *cb, u32 f, s64 r) { (void)h; (void)cb; (void)f; (void)r; no_http(); return (void *)-1; }
s32 w3_WinHttpSetTimeouts(void *h, s32 a, s32 b, s32 c, s32 d) { (void)h; (void)a; (void)b; (void)c; (void)d; return no_http(); }

// ---- libcurl: telemetry. No handle is ever made, so nothing is sent.
#define CURLE_FAILED_INIT 2
s32 w3_curl_global_init_mem(s32 flags, void *m, void *f, void *r, void *s, void *c) {
    (void)flags; (void)m; (void)f; (void)r; (void)s; (void)c;
    return CURLE_FAILED_INIT;
}
void w3_curl_global_cleanup(void) {}
void *w3_curl_easy_init(void) { return 0; }
void w3_curl_easy_cleanup(void *c) { (void)c; }
void *w3_curl_easy_escape(void *c, const char *s, s32 n) { (void)c; (void)s; (void)n; return 0; }
void w3_curl_free(void *p) { (void)p; }
const char *w3_curl_easy_strerror(s32 e) { (void)e; return "no network in this port"; }
void *w3_curl_multi_init(void) { return 0; }
s32 w3_curl_multi_cleanup(void *m) { (void)m; return 1; }  // CURLM_BAD_HANDLE
s32 w3_curl_multi_add_handle(void *m, void *c) { (void)m; (void)c; return 1; }
s32 w3_curl_multi_remove_handle(void *m, void *c) { (void)m; (void)c; return 1; }
s32 w3_curl_multi_perform(void *m, s32 *running) { (void)m; if (running) *running = 0; return 1; }
void *w3_curl_multi_info_read(void *m, s32 *left) { (void)m; if (left) *left = 0; return 0; }
void *w3_curl_slist_append(void *l, const char *s) { (void)l; (void)s; return 0; }
void w3_curl_slist_free_all(void *l) { (void)l; }

// ---- HID and setupapi: Sony's pad library looks for its devices and finds none
void w3_HidD_GetHidGuid(GUID *g) { *g = (GUID){0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}}; }
static u8 no_hid(void) { w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
u8 w3_HidD_FreePreparsedData(void *d) { (void)d; return no_hid(); }
u8 w3_HidD_GetAttributes(HANDLE h, void *a) { (void)h; (void)a; return no_hid(); }
u8 w3_HidD_GetFeature(HANDLE h, void *b, u32 n) { (void)h; (void)b; (void)n; return no_hid(); }
u8 w3_HidD_SetFeature(HANDLE h, void *b, u32 n) { (void)h; (void)b; (void)n; return no_hid(); }
u8 w3_HidD_GetManufacturerString(HANDLE h, void *b, u32 n) { (void)h; (void)b; (void)n; return no_hid(); }
u8 w3_HidD_GetProductString(HANDLE h, void *b, u32 n) { (void)h; (void)b; (void)n; return no_hid(); }
u8 w3_HidD_GetSerialNumberString(HANDLE h, void *b, u32 n) { (void)h; (void)b; (void)n; return no_hid(); }
u8 w3_HidD_GetPreparsedData(HANDLE h, void **d) { (void)h; if (d) *d = 0; return no_hid(); }
#define HIDP_STATUS_INVALID_PREPARSED_DATA ((s32)0xC0110001)
s32 w3_HidP_GetCaps(void *d, void *caps) { (void)d; (void)caps; return HIDP_STATUS_INVALID_PREPARSED_DATA; }
s32 w3_HidP_GetValueCaps(s32 t, void *c, u16 *n, void *d) { (void)t; (void)c; (void)d; if (n) *n = 0; return HIDP_STATUS_INVALID_PREPARSED_DATA; }

static s32 no_device(void) { w3_SetLastError(259 /* ERROR_NO_MORE_ITEMS */); return FALSE; }
HANDLE w3_SetupDiGetClassDevsW(void *g, void *e, HWND w, u32 f) { (void)g; (void)e; (void)w; (void)f; w3_SetLastError(ERROR_INVALID_DATA); return INVALID_HANDLE_VALUE; }
s32 w3_SetupDiDestroyDeviceInfoList(HANDLE s) { (void)s; w3_SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
s32 w3_SetupDiEnumDeviceInfo(HANDLE s, u32 i, void *d) { (void)s; (void)i; (void)d; return no_device(); }
s32 w3_SetupDiEnumDeviceInterfaces(HANDLE s, void *d, void *g, u32 i, void *o) { (void)s; (void)d; (void)g; (void)i; (void)o; return no_device(); }
s32 w3_SetupDiGetDeviceInterfaceDetailW(HANDLE s, void *d, void *o, u32 n, void *need, void *i) { (void)s; (void)d; (void)o; (void)n; (void)need; (void)i; return no_device(); }
s32 w3_SetupDiGetDeviceRegistryPropertyW(HANDLE s, void *d, u32 p, void *t, void *b, u32 n, void *need) {
    (void)s; (void)d; (void)p; (void)t; (void)b; (void)n; (void)need;
    return no_device();
}

// ---- AMD GPU Services: no AMD driver. On a failure the engine makes the device with D3D12CreateDevice.
#define AGS_NO_AMD_DRIVER_INSTALLED 6
s32 w3_agsGetVersionNumber(void) { return 0x1803000; }  // 6.3.0, the version the game asks agsInitialize for (0x1f27190)
s32 w3_agsInitialize(s32 v, void *config, void **context, void *info) { (void)v; (void)config; (void)info; if (context) *context = 0; return AGS_NO_AMD_DRIVER_INSTALLED; }
s32 w3_agsDeInitialize(void *c) { (void)c; return 0; }
s32 w3_agsDriverExtensionsDX12_CreateDevice(void *c, void *p, void *e, void *r) { (void)c; (void)p; (void)e; (void)r; NEVER("agsDriverExtensionsDX12_CreateDevice"); return 1; }
s32 w3_agsDriverExtensionsDX12_DestroyDevice(void *c, void *d, void *n) { (void)c; (void)d; (void)n; NEVER("agsDriverExtensionsDX12_DestroyDevice"); return 1; }
s32 w3_agsDriverExtensionsDX12_PushMarker(void *c, void *l, const char *s) { (void)c; (void)l; (void)s; return 1; }
s32 w3_agsDriverExtensionsDX12_PopMarker(void *c, void *l) { (void)c; (void)l; return 1; }

// ---- FidelityFX. Upscaling and frame generation run on MetalFX through the graphics library (host/w3dx/upscale.cpp,
// framegen.cpp). The game makes an upscale context only for an FSR of 4 or newer (0x1cd4579 in
// PC 5.01); for an older one it upscales with FSR shaders of its own. So the version it is told is "4.1.1",
// one of those amd_fidelityfx_upscaler_dx12.dll has, where the library is there, and "3.1.0" where it is not
// or W3_FFX=0 asks for the game's FSR (to compare the two). The questions about the jitter and the render
// size are plain arithmetic that the library answers without a context, as FSR does.
enum { FFX_OK = 0, FFX_UNKNOWN_DESCTYPE = 2, FFX_NO_PROVIDER = 4, FFX_MEMORY = 5, FFX_PARAMETER = 6 };
static struct {  // the graphics library's, looked up once: a program without it (a test) has none
    void *(*create)(u32 flags);
    void (*destroy)(void *context);
    u32 (*dispatch)(void *context, u64 desc);
    u32 (*fg_swapchain)(u64 desc);
    void (*fg_swapchain_gone)(void);
    void (*fg_create)(u64 desc);
    void (*fg_destroy)(void);
    u32 (*fg_configure)(u64 desc), (*fg_dispatch)(u64 desc);
} ffx;

static int library(void) {
    static _Atomic int on = -1;
    if (on < 0) {
        ffx.create = (void *(*)(u32))dlsym(RTLD_DEFAULT, "w3dx_ffx_create");
        ffx.destroy = (void (*)(void *))dlsym(RTLD_DEFAULT, "w3dx_ffx_destroy");
        ffx.dispatch = (u32 (*)(void *, u64))dlsym(RTLD_DEFAULT, "w3dx_ffx_dispatch");
        ffx.fg_swapchain = (u32 (*)(u64))dlsym(RTLD_DEFAULT, "w3dx_framegen_swapchain");
        ffx.fg_swapchain_gone = (void (*)(void))dlsym(RTLD_DEFAULT, "w3dx_framegen_swapchain_gone");
        ffx.fg_create = (void (*)(u64))dlsym(RTLD_DEFAULT, "w3dx_framegen_create");
        ffx.fg_destroy = (void (*)(void))dlsym(RTLD_DEFAULT, "w3dx_framegen_destroy");
        ffx.fg_configure = (u32 (*)(u64))dlsym(RTLD_DEFAULT, "w3dx_framegen_configure");
        ffx.fg_dispatch = (u32 (*)(u64))dlsym(RTLD_DEFAULT, "w3dx_framegen_dispatch");
        on = ffx.create && ffx.destroy && ffx.dispatch && ffx.fg_swapchain && ffx.fg_swapchain_gone && ffx.fg_create && ffx.fg_destroy && ffx.fg_configure && ffx.fg_dispatch;
    }
    return on;
}
static int metalfx(void) {
    static _Atomic int on = -1;
    if (on < 0) on = library() && !w3_off("W3_FFX");
    return on;
}

static f32 halton(s32 i, s32 base) {
    f32 f = 1, r = 0;
    for (; i > 0; i /= base) { f /= (f32)base; r += f * (f32)(i % base); }
    return r;
}

// FfxApiUpscaleQualityMode: native AA, quality, balanced, performance, ultra performance
static f32 ratio(u32 mode) {
    static const f32 r[] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
    return mode < 5 ? r[mode] : 0;
}

u32 w3_ffxQuery(void **context, void *desc) {
    (void)context;
    u64 d = (u64)desc, type = P64(d);
    if (type == 0x10002) {  // ffxQueryDescUpscaleGetUpscaleRatioFromQualityMode: mode, float *ratio
        f32 r = ratio(P32(d + 16));
        if (!r || !P64(d + 24)) return FFX_PARAMETER;
        *(f32 *)P64(d + 24) = r;
        return FFX_OK;
    }
    if (type == 0x10003) {  // ffxQueryDescUpscaleGetRenderResolutionFromQualityMode: width, height, mode, u32 *w, *h
        f32 r = ratio(P32(d + 24));
        if (!r) return FFX_PARAMETER;
        if (P64(d + 32)) Q32(P64(d + 32), (u32)((f32)P32(d + 16) / r));
        if (P64(d + 40)) Q32(P64(d + 40), (u32)((f32)P32(d + 20) / r));
        return FFX_OK;
    }
    if (type == 0x10004) {  // ffxQueryDescUpscaleGetJitterPhaseCount: renderWidth, displayWidth, int *count
        u32 render = P32(d + 16), display = P32(d + 20);
        if (!render) return FFX_PARAMETER;
        f32 scale = (f32)display / (f32)render;
        *(s32 *)P64(d + 24) = (s32)(8 * scale * scale);
        return FFX_OK;
    }
    if (type == 0x10005) {  // ffxQueryDescUpscaleGetJitterOffset: index, phaseCount, float *x, float *y
        s32 count = (s32)P32(d + 20);
        if (count <= 0) return FFX_PARAMETER;
        s32 i = (s32)P32(d + 16) % count + 1;
        *(f32 *)P64(d + 24) = halton(i, 2) - 0.5f;
        *(f32 *)P64(d + 32) = halton(i, 3) - 0.5f;
        return FFX_OK;
    }
    if (type == 4) {  // ffxQueryDescGetVersions: createDescType, device, u64 *count (in and out), ids, names
        // One version: the game reads the first name without looking at the count (0x1cd4544 in PC 5.01)
        u64 n = P64(d + 32), ids = P64(d + 40), names = P64(d + 48);
        if (!n) return FFX_PARAMETER;
        if ((ids || names) && P64(n)) {
            if (ids) Q64(ids, 1);
            if (names) Q64(names, (u64)(metalfx() ? "4.1.1" : "3.1.0"));
        }
        Q64(n, 1);
        return FFX_OK;
    }
    w3win_red("ffxQuery: type 0x%llx", (unsigned long long)type);
    return FFX_UNKNOWN_DESCTYPE;
}

// A context, behind a tag that tells it from what else the game might hold: the library's upscaler, or one of the
// two of frame generation, which the library has once
typedef struct { u64 tag; enum { UPSCALE, FRAMEGEN, SWAPCHAIN } kind; void *upscale; } FfxContext;
#define FFX_TAG 0x7866667833777733ull
static FfxContext *ffx_context(void **context) {
    FfxContext *c = context ? (FfxContext *)*context : 0;
    return c && c->tag == FFX_TAG ? c : 0;
}

u32 w3_ffxCreateContext(void **context, void *desc, void *memory) {
    (void)memory;
    u64 d = (u64)desc, type = P64(d);
    *context = 0;
    // ffxCreateContextDescUpscale (flags, max render size, max upscale size), ...FrameGeneration,
    // ...FrameGenerationSwapChainForHwndDX12
    if (type == 0x10000 ? metalfx() : (type == 0x20001 || type == 0x30006) && library()) {
        FfxContext *c = malloc(sizeof *c);
        if (!c) return FFX_MEMORY;
        *c = (FfxContext){FFX_TAG, type == 0x10000 ? UPSCALE : type == 0x20001 ? FRAMEGEN : SWAPCHAIN, 0};
        u32 r = FFX_OK;
        if (c->kind == UPSCALE) c->upscale = ffx.create(P32(d + 16));
        else if (c->kind == FRAMEGEN) ffx.fg_create(d);
        else r = ffx.fg_swapchain(d);
        if (r) { free(c); return r; }
        *context = c;
        return FFX_OK;
    }
    w3win_red("ffxCreateContext: type 0x%llx refused", (unsigned long long)type);
    return FFX_NO_PROVIDER;
}
u32 w3_ffxDestroyContext(void **context, void *memory) {
    (void)memory;
    FfxContext *c = ffx_context(context);
    if (!c) return FFX_PARAMETER;
    if (c->kind == UPSCALE) ffx.destroy(c->upscale);
    else if (c->kind == FRAMEGEN) ffx.fg_destroy();
    else ffx.fg_swapchain_gone();
    c->tag = 0;
    free(c);
    *context = 0;
    return FFX_OK;
}
u32 w3_ffxConfigure(void **context, void *desc) {
    FfxContext *c = ffx_context(context);
    if (!c) return FFX_PARAMETER;
    if (c->kind == FRAMEGEN && P64((u64)desc) == 0x20002) return ffx.fg_configure((u64)desc);  // ffxConfigureDescFrameGeneration
    w3win_red("ffxConfigure: type 0x%llx", (unsigned long long)P64((u64)desc));
    return FFX_UNKNOWN_DESCTYPE;
}
u32 w3_ffxDispatch(void **context, void *desc) {
    FfxContext *c = ffx_context(context);
    if (!c) return FFX_PARAMETER;
    u64 type = P64((u64)desc);
    if (c->kind == FRAMEGEN && type == 0x2000c) return ffx.fg_dispatch((u64)desc);  // ...FrameGenerationPrepareV2
    if (c->kind == SWAPCHAIN && type == 0x30007) return FFX_OK;  // ...WaitForPresents: none is left behind at Present
    if (c->kind != UPSCALE || type != 0x10001) {
        w3win_red("ffxDispatch: type 0x%llx", (unsigned long long)type);
        return FFX_UNKNOWN_DESCTYPE;
    }
    return ffx.dispatch(c->upscale, (u64)desc);
}

// ---- Intel XeSS, XeLL and XeSS frame generation: "unsupported device" (-1 in all three), as on a GPU
// they do not run on. The versions are 0.0.0: the game stores them without looking at the result.
#define XE_UNSUPPORTED (-1)
static s32 xe_version(void *v) { memset(v, 0, 8); return 0; }  // u16 major, minor, patch, reserved
static s32 xe_create(void **h) { if (h) *h = 0; return XE_UNSUPPORTED; }
s32 w3_xessGetVersion(void *v) { return xe_version(v); }
s32 w3_xellGetVersion(void *v) { return xe_version(v); }
s32 w3_xefgSwapChainGetVersion(void *v) { return xe_version(v); }
s32 w3_xessD3D12CreateContext(void *d, void **h) { (void)d; return xe_create(h); }
s32 w3_xellD3D12CreateContext(void *d, void **h) { (void)d; return xe_create(h); }
s32 w3_xefgSwapChainD3D12CreateContext(void *d, void **h) { (void)d; return xe_create(h); }
s32 w3_xessD3D12Init(void *h, void *p) { (void)h; (void)p; return XE_UNSUPPORTED; }
s32 w3_xessD3D12Execute(void *h, void *l, void *p) { (void)h; (void)l; (void)p; NEVER("xessD3D12Execute"); return XE_UNSUPPORTED; }
s32 w3_xessDestroyContext(void *h) { (void)h; return XE_UNSUPPORTED; }
s32 w3_xessGetInputResolution(void *h, const u32 *out, s32 quality, u32 *in) {
    (void)h; (void)quality;
    if (in && out) { in[0] = out[0]; in[1] = out[1]; }  // no upscaling
    return XE_UNSUPPORTED;
}
s32 w3_xessSetVelocityScale(void *h, f32 x, f32 y) { (void)h; (void)x; (void)y; return XE_UNSUPPORTED; }
s32 w3_xellAddMarkerData(void *h, u32 frame, s32 marker) { (void)h; (void)frame; (void)marker; return XE_UNSUPPORTED; }
s32 w3_xellDestroyContext(void *h) { (void)h; return XE_UNSUPPORTED; }
s32 w3_xellSetSleepMode(void *h, void *p) { (void)h; (void)p; return XE_UNSUPPORTED; }
s32 w3_xellSleep(void *h, u32 frame) { (void)h; (void)frame; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainD3D12GetSwapChainPtr(void *h, void *iid, void **out) { (void)h; (void)iid; return xe_create(out); }
s32 w3_xefgSwapChainD3D12InitFromSwapChain(void *h, void *q, void *p) { (void)h; (void)q; (void)p; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainD3D12TagFrameResource(void *h, void *l, u32 id, void *r) { (void)h; (void)l; (void)id; (void)r; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainDestroy(void *h) { (void)h; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainGetLastPresentStatus(void *h, void *s) { (void)h; (void)s; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainSetEnabled(void *h, u32 on) { (void)h; (void)on; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainSetLatencyReduction(void *h, void *l) { (void)h; (void)l; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainSetPresentId(void *h, u32 id) { (void)h; (void)id; return XE_UNSUPPORTED; }
s32 w3_xefgSwapChainTagFrameConstants(void *h, u32 id, void *c) { (void)h; (void)id; (void)c; return XE_UNSUPPORTED; }

// ---- NVIDIA Aftermath: not an NVIDIA GPU. The game tests for 0xBADxxxxx (0x1ec73db).
#define AFTERMATH_FAIL ((s32)0xBAD00003)  // FAIL_InvalidAdapter
s32 w3_GFSDK_Aftermath_EnableGpuCrashDumps(s32 v, u32 api, u32 f, void *a, void *b, void *c, void *d, void *u) {
    (void)v; (void)api; (void)f; (void)a; (void)b; (void)c; (void)d; (void)u;
    return AFTERMATH_FAIL;
}
s32 w3_GFSDK_Aftermath_DisableGpuCrashDumps(void) { return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_DX12_Initialize(s32 v, u32 f, void *d) { (void)v; (void)f; (void)d; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_DX12_CreateContextHandle(void *l, void **h) { (void)l; if (h) *h = 0; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_ReleaseContextHandle(void *h) { (void)h; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_DX12_RegisterResource(void *r, void **h) { (void)r; if (h) *h = 0; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_DX12_UnregisterResource(void *h) { (void)h; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_SetEventMarker(void *h, void *d, u32 n) { (void)h; (void)d; (void)n; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GetData(u32 n, void *h, void *o) { (void)n; (void)h; (void)o; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GetDeviceStatus(void *o) { (void)o; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GetPageFaultInformation(void *o) { (void)o; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GetCrashDumpStatus(s32 *s) { if (s) *s = 0; return AFTERMATH_FAIL; }  // NotStarted
s32 w3_GFSDK_Aftermath_GetShaderDebugInfoIdentifier(s32 v, void *i, u32 n, void *o) { (void)v; (void)i; (void)n; (void)o; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GpuCrashDump_CreateDecoder(s32 v, void *p, u32 n, void **o) { (void)v; (void)p; (void)n; if (o) *o = 0; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(void *d) { (void)d; return AFTERMATH_FAIL; }
s32 w3_GFSDK_Aftermath_GpuCrashDump_GenerateJSON(void *d, u32 a, u32 b, void *c, void *e, void *f, void *g, void *h) {
    (void)d; (void)a; (void)b; (void)c; (void)e; (void)f; (void)g; (void)h;
    return AFTERMATH_FAIL;
}
s32 w3_GFSDK_Aftermath_GpuCrashDump_GetJSON(void *d, u32 n, char *o) { (void)d; (void)n; (void)o; return AFTERMATH_FAIL; }

// ---- sound goes over WASAPI (wasapi.c); the films take DirectSound only when there is no XAudio2 (xaudio.c)
s32 w3_DirectSoundCreate8(void *guid, void **out, void *outer) {
    (void)guid; (void)outer;
    if (out) *out = 0;
    return (s32)0x88780078;  // DSERR_NODRIVER
}

// ---- winmm timers: 1 ms, which is what the host's waits give anyway
u32 w3_timeBeginPeriod(u32 ms) { return ms ? 0 : 97; }  // TIMERR_NOCANDO
u32 w3_timeEndPeriod(u32 ms) { return ms ? 0 : 97; }
u32 w3_timeGetDevCaps(u32 *caps, u32 size) {
    if (!caps || size < 8) return 97;
    caps[0] = 1; caps[1] = 1000000;
    return 0;
}
u32 w3_timeSetEvent(u32 delay, u32 resolution, void *fn, s64 user, u32 flags) {
    (void)delay; (void)resolution; (void)fn; (void)user; (void)flags;
    w3win_red("timeSetEvent: no timers");
    return 0;
}
u32 w3_timeKillEvent(u32 id) { (void)id; return 97; }

// ---- DXC: shaders compiled at run time, which the cache makes unnecessary
s32 w3_DxcCreateInstance(void *clsid, void *iid, void **out) {
    (void)clsid; (void)iid;
    if (out) *out = 0;
    w3win_red("DxcCreateInstance: no shader compiler");
    return (s32)0x80040154;  // REGDB_E_CLASSNOTREG
}
