// The constants of the game's interface, without a copy (constants.cpp). `list` and `resource` are the game's stand-ins,
// `out` is where the game gets one.
#pragma once
#include "objects.hpp"

namespace [[gnu::visibility("hidden")]] bridge {
// ---- a device made something, or a descriptor
void ring_made(u64 out);
void ring_heap(ID3D12Device *device, u64 out);
void ring_view(u64 resource, u64 at);
void ring_view_at(u64 desc, u64 at);
void ring_views_copied(u64 at, u64 n);
void ring_views_copied(u32 type, u32 n, u64 starts, u64 sizes);

// ---- a command list: before its own method does the rest
void recording_clear(u64 list);
void ring_use(u64 list, u64 resource);
void ring_use_at(u64 list, u64 va);
void ring_off(u64 list);
void ring_close(u64 list);
void ring_signature(u64 list, int compute, u64 signature);

// ---- and in the place of its method
void ring_cbv(Ctx *c, const char *what, u64 list, int compute, u32 slot, u64 va);
void ring_copy(Ctx *c, const char *what, u64 list, u64 to, u64 to_at, u64 from, u64 from_at, u64 n);
void ring_barrier(Ctx *c, const char *what, u64 list, u32 n, u64 from);
} // namespace bridge
