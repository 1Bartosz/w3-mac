// The translation of structures (structures.hpp)
#include "structures.hpp"
#include <unordered_map>

extern "C" void *w3win_view(void *hwnd);

namespace [[gnu::visibility("hidden")]] bridge {
UINT buffers(IDXGISwapChain1 *s, UINT n) {
    DXGI_SWAP_CHAIN_DESC1 d{};
    if (!n) s->GetDesc1(&d);
    return n ? n : d.BufferCount;
}

Wide::Wide(u64 from) {
    if (!from) return;
    const char16_t *s = (const char16_t *)from;
    UINT n = 0;
    while (s[n]) n++;
    p = b.get(n + 1);
    WCHAR *o = p;
    for (UINT i = 0; i < n; i++)
        *o++ = (s[i] & 0xFC00) == 0xD800 && (s[i + 1] & 0xFC00) == 0xDC00 ? (++i, 0x10000 + ((s[i - 1] & 0x3FF) << 10 | (s[i] & 0x3FF))) : s[i];
    *o = 0;
}

// ---- windows
static std::unordered_map<void *, u64> &windows = *new std::unordered_map<void *, u64>;
HWND view_of(u64 hwnd) {
    if (!hwnd) return nullptr;
    void *v = w3win_view((void *)hwnd);
    if (!v) { fprintf(stderr, "[RED] w3dx: window %#llx has no view\n", hwnd); return nullptr; }
    os_unfair_lock_lock(&lock);
    windows[v] = hwnd;
    os_unfair_lock_unlock(&lock);
    return (HWND)v;
}
u64 window_of(HWND view) {
    os_unfair_lock_lock(&lock);
    auto w = windows.find(view);
    u64 r = w == windows.end() ? 0 : w->second;
    os_unfair_lock_unlock(&lock);
    return r;
}

// ---- structures with something to translate in them
template <> void translate(Ctx *c, D3D12_RESOURCE_BARRIER &b, const char *what) {
    switch (b.Type) {
    case D3D12_RESOURCE_BARRIER_TYPE_TRANSITION: swap_in(c, b.Transition.pResource, what); break;
    case D3D12_RESOURCE_BARRIER_TYPE_ALIASING: swap_in(c, b.Aliasing.pResourceBefore, what); swap_in(c, b.Aliasing.pResourceAfter, what); break;
    case D3D12_RESOURCE_BARRIER_TYPE_UAV: swap_in(c, b.UAV.pResource, what); break;
    default: stop(c, "ResourceBarrier: unknown type");
    }
}
template <> void translate(Ctx *c, D3D12_TEXTURE_COPY_LOCATION &l, const char *what) { swap_in(c, l.pResource, what); }
template <> void translate(Ctx *c, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d, const char *what) { swap_in(c, d.pRootSignature, what); }
template <> void translate(Ctx *c, D3D12_COMPUTE_PIPELINE_STATE_DESC &d, const char *what) {
    swap_in(c, d.pRootSignature, what);
    if (own_shader(d.CS)) d.CachedPSO = {};  // that is of the game's shader
}
template <> void translate(Ctx *, DXGI_SWAP_CHAIN_DESC &d, const char *) { d.OutputWindow = view_of((u64)d.OutputWindow); }

// ---- a pipeline stream
namespace {
struct Data { unsigned short size, align; };
template <class T> constexpr Data data() { return {sizeof(T), alignof(T)}; }
constexpr Data subobjects[] = {
    data<void *>(),                                                     // 0 ROOT_SIGNATURE
    data<D3D12_SHADER_BYTECODE>(), data<D3D12_SHADER_BYTECODE>(), data<D3D12_SHADER_BYTECODE>(), // VS PS DS
    data<D3D12_SHADER_BYTECODE>(), data<D3D12_SHADER_BYTECODE>(), data<D3D12_SHADER_BYTECODE>(), // HS GS CS
    data<D3D12_STREAM_OUTPUT_DESC>(), data<D3D12_BLEND_DESC>(), data<UINT>(),  // 7 STREAM_OUTPUT BLEND SAMPLE_MASK
    data<D3D12_RASTERIZER_DESC>(), data<D3D12_DEPTH_STENCIL_DESC>(), data<D3D12_INPUT_LAYOUT_DESC>(),  // 10
    data<D3D12_INDEX_BUFFER_STRIP_CUT_VALUE>(), data<D3D12_PRIMITIVE_TOPOLOGY_TYPE>(),  // 13
    data<D3D12_RT_FORMAT_ARRAY>(), data<DXGI_FORMAT>(), data<DXGI_SAMPLE_DESC>(), data<UINT>(),  // 15 .. NODE_MASK
    data<D3D12_CACHED_PIPELINE_STATE>(), data<D3D12_PIPELINE_STATE_FLAGS>(), data<D3D12_DEPTH_STENCIL_DESC1>(),  // 19
    data<D3D12_VIEW_INSTANCING_DESC>(), {0, 0}, data<D3D12_SHADER_BYTECODE>(), data<D3D12_SHADER_BYTECODE>(),  // 22, 23 unused, AS, MS
    {60, 4}, {44, 4}, {40, 4},                                          // 26 DEPTH_STENCIL2 RASTERIZER1 RASTERIZER2
};
} // namespace
In<D3D12_PIPELINE_STATE_STREAM_DESC>::In(Ctx *c, u64 from, UINT, const char *what) {
    if (!from) return;
    d = *(const D3D12_PIPELINE_STATE_STREAM_DESC *)from;
    char *s = (char *)b.get((UINT)(d.SizeInBytes + 7) / 8);
    memcpy(s, d.pPipelineStateSubobjectStream, d.SizeInBytes);
    bool own = false;
    D3D12_CACHED_PIPELINE_STATE *cached = nullptr;
    for (size_t at = 0; at + 4 <= d.SizeInBytes;) {
        u32 type = P32((u64)s + at);
        if (type >= sizeof subobjects / sizeof *subobjects || !subobjects[type].size) {
            char t[128];
            snprintf(t, sizeof t, "%s: pipeline subobject of type %u", what, type);
            stop(c, t);
        }
        Data k = subobjects[type];
        size_t in = (at + 4 + k.align - 1) & ~(size_t)(k.align - 1);
        if (in + k.size > d.SizeInBytes) break;  // the library refuses it
        if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE)
            Q64((u64)s + in, (u64)unwrap<ID3D12RootSignature>(c, P64((u64)s + in), what));
        if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS) own = own_shader(*(D3D12_SHADER_BYTECODE *)(s + in));
        if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO) cached = (D3D12_CACHED_PIPELINE_STATE *)(s + in);
        at = (in + k.size + 7) & ~(size_t)7;
    }
    if (own && cached) *cached = {};
    d.pPipelineStateSubobjectStream = s;
    p = &d;
}

// ---- a state object
In<D3D12_STATE_OBJECT_DESC>::In(Ctx *c, u64 from, UINT, const char *what) : c(c), what(what) {
    if (!from) return;
    d = *(const D3D12_STATE_OBJECT_DESC *)from;
    const D3D12_STATE_SUBOBJECT *old = d.pSubobjects;
    auto *s = copy<D3D12_STATE_SUBOBJECT>(old, d.NumSubobjects);
    for (UINT i = 0; i < d.NumSubobjects; i++) {
        const void *&data = s[i].pDesc;
        switch (s[i].Type) {
        case D3D12_STATE_SUBOBJECT_TYPE_STATE_OBJECT_CONFIG: case D3D12_STATE_SUBOBJECT_TYPE_NODE_MASK:
        case D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG: case D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG:
        case D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG1:
            break;  // numbers only
        case D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE: case D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE: {
            auto *o = copy<D3D12_GLOBAL_ROOT_SIGNATURE>(data);  // the local one is the same pointer
            swap_in(c, o->pGlobalRootSignature, what);
            data = o;
            break;
        }
        case D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY: {
            auto *o = copy<D3D12_DXIL_LIBRARY_DESC>(data);
            list(o->pExports, o->NumExports);
            data = o;
            break;
        }
        case D3D12_STATE_SUBOBJECT_TYPE_EXISTING_COLLECTION: {
            auto *o = copy<D3D12_EXISTING_COLLECTION_DESC>(data);
            swap_in(c, o->pExistingCollection, what);
            list(o->pExports, o->NumExports);
            data = o;
            break;
        }
        case D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION: {
            auto *o = copy<D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION>(data);
            size_t at = ((u64)o->pSubobjectToAssociate - (u64)old) / sizeof *old;
            if (at >= d.NumSubobjects) stop(c, "state object: an association with a subobject outside the description");
            o->pSubobjectToAssociate = s + at;
            list(o->pExports, o->NumExports);
            data = o;
            break;
        }
        case D3D12_STATE_SUBOBJECT_TYPE_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION: {
            auto *o = copy<D3D12_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION>(data);
            name(o->SubobjectToAssociate);
            list(o->pExports, o->NumExports);
            data = o;
            break;
        }
        case D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP: {
            auto *o = copy<D3D12_HIT_GROUP_DESC>(data);
            name(o->HitGroupExport), name(o->AnyHitShaderImport), name(o->ClosestHitShaderImport), name(o->IntersectionShaderImport);
            data = o;
            break;
        }
        default: {
            char t[128];
            snprintf(t, sizeof t, "%s: state subobject of type %d", what, (int)s[i].Type);
            stop(c, t);
        }
        }
    }
    d.pSubobjects = s;
    p = &d;
}
} // namespace bridge
