// Our compute shaders instead of the game's. A pipeline that names a shader of the list by the
// digest in its container gets ours, with the same bindings and thread group. The game does not notice: its
// description is copied before (recomp/com.py). gfx/shaders/compile.py makes the .inc files from the .hlsl.
#include "d3d.hpp"
#undef interface
#include "../off.h"
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
const u_int32_t reflections_end[] = {
#include "shaders/563c9f1cda5d76746b6008a3b3525730.inc"
};
const u_int32_t history_fix[] = {
#include "shaders/ea060cb41cf9d3b8f7adab1beebde2cd.inc"
};
const u_int32_t post_blur[] = {
#include "shaders/3863c891d41b9187921acd70fe2107e2.inc"
};
const u_int32_t post_blur_last[] = {
#include "shaders/3b7b52d9c658889a63b653180bf76d78.inc"
};
const u_int32_t blur[] = {
#include "shaders/6883a9913a0fc219a972131ad73fe6b3.inc"
};
struct Own { const char *game; const u_int32_t *code; size_t size; };
constexpr Own own[] = {
    {"563c9f1cda5d76746b6008a3b3525730", reflections_end, sizeof reflections_end},
    {"ad77e9bc4ca2afcc55864dab933a1d4c", reflections_end, sizeof reflections_end},  // 5.02: the same code from a newer compiler
    {"ea060cb41cf9d3b8f7adab1beebde2cd", history_fix, sizeof history_fix},
    {"3863c891d41b9187921acd70fe2107e2", post_blur, sizeof post_blur},
    {"3b7b52d9c658889a63b653180bf76d78", post_blur_last, sizeof post_blur_last},
    {"6883a9913a0fc219a972131ad73fe6b3", blur, sizeof blur},
};
std::atomic<bool> told[sizeof own / sizeof *own];
} // namespace

// Puts ours in and says so; W3_OWN_SHADERS=0 leaves every shader to the game.
bool own_shader(D3D12_SHADER_BYTECODE &shader) {
    static const bool off = w3_off("W3_OWN_SHADERS");
    const unsigned char *b = (const unsigned char *)shader.pShaderBytecode;
    if (off || !b || shader.BytecodeLength < 32 || memcmp(b, "DXBC", 4)) return false;
    char digest[33];
    for (int i = 0; i < 16; i++) snprintf(digest + 2 * i, 3, "%02x", b[4 + i]);
    for (const Own &o : own) {
        if (strcmp(o.game, digest)) continue;
        shader = {o.code, o.size};
        if (!told[&o - own].exchange(true)) fprintf(stderr, "w3dx: our shader instead of the game's %s\n", digest);
        return true;
    }
    return false;
}
