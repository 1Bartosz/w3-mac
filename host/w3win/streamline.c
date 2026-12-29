// NVIDIA Streamline 1.5.6 (sl.interposer.dll) and the D3D debug entry points it forwards.
//
// The port has no DLSS, Reflex or frame generation: slInit says false, so the game records
// Streamline as off (the byte at +0x16 of its Streamline object, set from slInit's result at
// 0x141dd42, 0x1cfee4a and 0x1cff03f) and keeps to its own path.
// The per-frame calls should not come with Streamline off; if one does, it says false and logs [RED].
#include "w3win.h"

u8 w3_slInit(void *pref, s32 app) {
    (void)pref; (void)app;
    return 0;
}

u8 w3_slShutdown(void) { return 1; }

u8 w3_slIsFeatureSupported(u32 feature, void *adapters) {
    (void)feature; (void)adapters;   // the mask is left as the caller set it
    return 0;
}

u8 w3_slGetFeatureSettings(u32 feature, void *consts, void *settings) {
    (void)consts; (void)settings;
    w3win_red("slGetFeatureSettings(%u) with Streamline off", feature);
    return 0;
}

u8 w3_slSetFeatureConstants(u32 feature, void *consts, u32 frame, u32 id) {
    (void)consts; (void)frame; (void)id;
    w3win_red("slSetFeatureConstants(%u) with Streamline off", feature);
    return 0;
}

u8 w3_slSetConstants(void *values, u32 frame, u32 id) {
    (void)values; (void)frame; (void)id;
    w3win_red("slSetConstants with Streamline off");
    return 0;
}

u8 w3_slSetTag(void *resource, u32 tag, u32 id, void *extent) {
    (void)resource; (void)id; (void)extent;
    w3win_red("slSetTag(%u) with Streamline off", tag);
    return 0;
}

u8 w3_slEvaluateFeature(void *cmd, u32 feature, u32 frame, u32 id) {
    (void)cmd; (void)frame; (void)id;
    w3win_red("slEvaluateFeature(%u) with Streamline off", feature);
    return 0;
}

// No debug layer: the callers check the HRESULT (D3D11Mimic).
HRESULT w3_D3D12GetDebugInterface(void *riid, void **out) {
    (void)riid;
    if (out) *out = 0;
    return E_NOINTERFACE;
}

HRESULT w3_DXGIGetDebugInterface1(u32 flags, void *riid, void **out) {
    (void)flags; (void)riid;
    if (out) *out = 0;
    return E_NOINTERFACE;
}
