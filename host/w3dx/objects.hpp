// The game's D3D12 and DXGI objects. The game calls methods through tables of x86 addresses, the graphics
// library has C++ objects with arm64 tables, so for each native object the game holds a stand-in: a table of
// thunk addresses (runtime/dispatch.c) and the native pointer. The methods are generated (recomp/com.py).
//
// There is one stand-in per native address and it is never freed. So the same object always has the same
// address for the game, a pointer the game keeps after its last Release works as long as the native object
// lives (back buffers are used like that), and reference counts stay the library's business. An object made
// later at the same address takes the stand-in over, so their number is bounded by that of addresses.
#pragma once
#include "d3d.hpp"
#undef interface  // windows.h: struct
extern "C" {
#include "w3rt.h"
}
#include <atomic>
#include <cstdio>
#include <cstring>
#include <os/lock.h>

// Hidden, here and in the other files (clang wants it at each of them): the library exports what the game imports, not what its files have of each other.
namespace [[gnu::visibility("hidden")]] bridge {
struct Interface { const char *name; GUID iid; int base, start, count; };
struct StandIn {
    std::atomic<u64> table; void *native; std::atomic<int> interface;
    std::atomic<int> role = 0; u64 va = 0;  // of a buffer, and of a command list: constants.cpp
    void *recording = nullptr;
};
extern const Interface interfaces[];  // com_gen.inc, and so are the tables: what the game sees, those of all interfaces, one after another
extern const int interface_count;
constexpr int MOST_INTERFACES = 256;
extern u64 *tables, tables_end;
extern os_unfair_lock lock;  // of the maps here, in structures.cpp and in constants.cpp

__attribute__((noreturn, cold)) void stop(Ctx *c, const char *what);
__attribute__((cold)) void failed(const char *what, HRESULT r);

inline bool is_stand_in(u64 p) { u64 t = P64(p); return t >= (u64)tables && t < tables_end; }
inline bool same(const GUID &a, const GUID &b) { return !memcmp(&a, &b, sizeof a); }

// ---- native -> game
u64 wrap(void *native, int interface);
inline void wrap_result(u64 p, int interface) { if (p) Q64(p, wrap((void *)P64(p), interface)); }
int interface_of(u64 iid, u64 out, const char *what);
void private_data(u64 size, u64 data);

// ---- game -> native
template <class T> T *unwrap(Ctx *c, u64 p, const char *what) {
    if (!p) return nullptr;
    if (__builtin_expect(!is_stand_in(p), 0)) {
        char t[256];
        snprintf(t, sizeof t, "%s: %#llx is not an object of the graphics library", what, p);
        stop(c, t);
    }
    return (T *)((StandIn *)p)->native;
}

// An IUnknown may be the game's own. The caller holds the result only during the call.
struct GameObject;
struct Unknown {
    IUnknown *p;
    GameObject *own = nullptr;
    explicit Unknown(u64 g);
    ~Unknown();
};
} // namespace bridge
