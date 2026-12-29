// Arguments and results that differ between the game and the library: arrays and structures with stand-ins, windows or
// names in them. An argument is copied and translated for the time of the call (In), a result after it (Out).
#pragma once
#include "objects.hpp"
#include <deque>
#include <memory>
#include <type_traits>

namespace [[gnu::visibility("hidden")]] bridge {
template <class T, int N = 16> struct Buffer {  // N on the stack, more from the heap
    alignas(T) char few[N * sizeof(T)];
    std::unique_ptr<char[]> many;
    T *get(UINT n) {
        if (n <= N) return (T *)few;
        many.reset(new char[n * sizeof(T)]);
        return (T *)many.get();
    }
};

template <class T> struct Unwrapped {
    Buffer<T *> b;
    T **p = nullptr;
    Unwrapped(Ctx *c, u64 from, UINT n, const char *what) {
        if (!from) return;
        p = b.get(n);
        for (UINT i = 0; i < n; i++) p[i] = unwrap<T>(c, P64(from + 8 * i), what);
    }
};

struct Wide {  // UTF-16 -> the library's 4-byte WCHAR
    Buffer<WCHAR, 128> b;
    WCHAR *p = nullptr;
    explicit Wide(u64 from);
};

template <class T> T by_value(u64 raw) {
    if constexpr (sizeof(T) > 8) return *(const T *)raw;  // Win64: a pointer to a copy
    else {
        static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8, "passed by pointer on Win64");
        T v;
        memcpy(&v, &raw, sizeof v);
        return v;
    }
}
template <class T> u64 to_rax(T v) {
    if constexpr (std::is_pointer_v<T>) return (u64)v;
    else return (u64)(std::make_unsigned_t<std::conditional_t<std::is_enum_v<T>, int, T>>)v;
}

// how many buffers the swap chain has when the game asks for n of them
UINT buffers(IDXGISwapChain1 *s, UINT n);

// Windows of the game and their views, for descriptions that name the window
HWND view_of(u64 hwnd);
u64 window_of(HWND view);

// ---- structures with something to translate in them
template <class T> void translate(Ctx *, T &, const char *);
template <class T> struct In {
    Buffer<T, 32> b;
    T *p = nullptr;
    In(Ctx *c, u64 from, UINT n, const char *what) {
        if (!from) return;
        p = b.get(n);
        memcpy(p, (const void *)from, n * sizeof(T));
        for (UINT i = 0; i < n; i++) translate(c, p[i], what);
    }
};
template <class T> void swap_in(Ctx *c, T *&p, const char *what) { p = unwrap<T>(c, (u64)p, what); }

template <> void translate(Ctx *c, D3D12_RESOURCE_BARRIER &d, const char *what);
template <> void translate(Ctx *c, D3D12_TEXTURE_COPY_LOCATION &d, const char *what);
template <> void translate(Ctx *c, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d, const char *what);
template <> void translate(Ctx *c, D3D12_COMPUTE_PIPELINE_STATE_DESC &d, const char *what);
template <> void translate(Ctx *c, DXGI_SWAP_CHAIN_DESC &d, const char *what);

// A pipeline stream: subobjects at multiples of 8, each a type and then its data at the data's alignment.
template <> struct In<D3D12_PIPELINE_STATE_STREAM_DESC> {
    Buffer<u64, 256> b;
    D3D12_PIPELINE_STATE_STREAM_DESC d, *p = nullptr;
    In(Ctx *c, u64 from, UINT, const char *what);
};

// A state object (ray tracing pipeline): an array of subobjects, each a type and a pointer to its data.
// What is translated is copied; the copies live as long as the call. An association points at a subobject
// of the same array, so that pointer moves to the copy.
template <> struct In<D3D12_STATE_OBJECT_DESC> {
    Ctx *c;
    const char *what;
    std::deque<Wide> names;
    std::deque<std::unique_ptr<u64[]>> copies;
    D3D12_STATE_OBJECT_DESC d, *p = nullptr;

    template <class T> T *room(size_t n) {
        static_assert(alignof(T) <= 8);
        copies.push_back(std::make_unique<u64[]>((n * sizeof(T) + 7) / 8 + 1));
        return (T *)copies.back().get();
    }
    template <class T> T *copy(const void *from, size_t n = 1) { return (T *)memcpy(room<T>(n), from, n * sizeof(T)); }
    void name(LPCWSTR &n) { if (n) n = names.emplace_back((u64)n).p; }
    void list(D3D12_EXPORT_DESC *&e, UINT n) {
        if (!e || !n) return;
        auto *o = copy<D3D12_EXPORT_DESC>(e, n);
        for (UINT i = 0; i < n; i++) name(o[i].Name), name(o[i].ExportToRename);
        e = o;
    }
    void list(LPCWSTR *&e, UINT n) {
        if (!e || !n) return;
        auto *o = copy<LPCWSTR>(e, n);
        for (UINT i = 0; i < n; i++) name(o[i]);
        e = o;
    }
    In(Ctx *c, u64 from, UINT, const char *what);
};

// Descriptions that start with a name: WCHAR[n] is twice as long here, what follows it is the same.
template <class T> struct Out {
    T v{};
    u64 to;
    T *p;
    explicit Out(u64 to) : to(to), p(to ? &v : nullptr) {}
    void give() {
        if (!to) return;
        WCHAR *name;
        size_t n;
        if constexpr (requires { v.Description; }) name = v.Description, n = sizeof v.Description / sizeof(WCHAR);
        else name = v.DeviceName, n = sizeof v.DeviceName / sizeof(WCHAR);
        for (size_t i = 0; i < n; i++) Q16(to + 2 * i, name[i] < 0x10000 ? (u16)name[i] : '?');
        memcpy((void *)(to + 2 * n), name + n, sizeof(T) - n * sizeof(WCHAR));
    }
};
template <> struct Out<DXGI_SWAP_CHAIN_DESC> {
    DXGI_SWAP_CHAIN_DESC *p;
    explicit Out(u64 to) : p((DXGI_SWAP_CHAIN_DESC *)to) {}
    void give() { if (p) p->OutputWindow = (HWND)window_of(p->OutputWindow); }
};
} // namespace bridge
