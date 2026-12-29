// NVIDIA Streamline 2.14.1 (sl.interposer.dll of W3 PC 5.01 and 5.02). The functions keep the names of
// Streamline 1.5.6 (streamline.c, W3 PC 4.04) but return sl::Result, where 0 is eOk; they are bound
// as w3_sl2_<name> by host/sigs/6d0d6012....sigs.
//
// The port has no DLSS, Reflex or frame generation: slInit fails, so the game records Streamline
// as off (the byte at +0x16 of its Streamline object is set to "slInit returned 0" at 0x141b83134
// and 0x141b833cd) and keeps to its own path. Any value but eOk does that; ERROR is not one the
// game tells apart. The calls that need Streamline on should not come; if one does, it fails and
// logs [RED].
#include "w3win.h"

enum { OK = 0, ERROR = 1 };

s32 w3_sl2_slInit(void *pref, u64 sdk) {
    (void)pref; (void)sdk;
    return ERROR;
}

s32 w3_sl2_slShutdown(void) { return OK; }

s32 w3_sl2_slIsFeatureSupported(u32 feature, void *adapter) {
    (void)feature; (void)adapter;
    return ERROR;
}

s32 w3_sl2_slIsFeatureLoaded(u32 feature, u8 *loaded) {
    (void)feature;
    if (loaded) *loaded = 0;
    return OK;
}

// No proxy: the interface stays the one the game has.
s32 w3_sl2_slUpgradeInterface(void **base) {
    (void)base;
    return OK;
}

s32 w3_sl2_slSetFeatureLoaded(u32 feature, u8 loaded) {
    w3win_red("slSetFeatureLoaded(%u, %u) with Streamline off", feature, loaded);
    return ERROR;
}

s32 w3_sl2_slSetD3DDevice(void *device) {
    (void)device;
    w3win_red("slSetD3DDevice with Streamline off");
    return ERROR;
}

s32 w3_sl2_slGetFeatureFunction(u32 feature, const char *name, void **fn) {
    if (fn) *fn = 0;
    w3win_red("slGetFeatureFunction(%u, %s) with Streamline off", feature, name ? name : "(null)");
    return ERROR;
}

s32 w3_sl2_slGetNewFrameToken(void **token, const u32 *frame) {
    (void)frame;
    if (token) *token = 0;
    w3win_red("slGetNewFrameToken with Streamline off");
    return ERROR;
}

s32 w3_sl2_slEvaluateFeature(u32 feature, void *frame, void *inputs, u32 n, void *cmd) {
    (void)frame; (void)inputs; (void)n; (void)cmd;
    w3win_red("slEvaluateFeature(%u) with Streamline off", feature);
    return ERROR;
}

s32 w3_sl2_slSetConstants(void *values, void *frame, void *viewport) {
    (void)values; (void)frame; (void)viewport;
    w3win_red("slSetConstants with Streamline off");
    return ERROR;
}

s32 w3_sl2_slSetTagForFrame(void *frame, void *viewport, void *tags, u32 n, void *cmd) {
    (void)frame; (void)viewport; (void)tags; (void)cmd;
    w3win_red("slSetTagForFrame(%u tags) with Streamline off", n);
    return ERROR;
}
