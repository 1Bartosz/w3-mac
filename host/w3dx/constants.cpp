// The constants of the game's interface, without a copy. The methods of command lists and devices call this (recomp/com.py).
//
// Before each draw of the interface PC 5.01 copies 15 360 bytes from an upload heap to the next of 8 buffers and
// draws with that buffer as a root CBV. A copy and its barriers end the render
// pass, so on a tile based GPU each draw loaded and stored the whole screen. The upload heap still has the bytes
// when the list runs, so the draw gets their address there and the copy waits: `Held`. The last copy to each buffer
// goes in when the list closes, or before the list uses the buffer in another way, with the barriers held back
// since. So the buffer has the bytes and the state the game expects whenever something else can look at it.
//
// The game gives each buffer a descriptor as well, in a heap no shader sees, and never uses it. A buffer whose
// descriptor a shader could see (it is in such a heap, or is copied) is left alone from then on, with [RED].
// Not looked for, as no frame has it: such a buffer as a vertex or index buffer. W3_DIRECT_CONSTANTS=0 turns
// all of it off, to compare.
#include "constants.hpp"
#include "structures.hpp"
#include "../off.h"
#include <algorithm>
#include <unordered_map>

namespace [[gnu::visibility("hidden")]] bridge {
namespace {
constexpr u64 RING_BYTES = 15360;  // the size tells the buffers from the others; no other of the game's has this use
enum : int { PLAIN, RING, UPLOAD };

struct Held {
    StandIn *ring;
    ID3D12Resource *from;
    u64 at, va;  // the bytes in the upload heap: offset and address
    bool moved;  // barriers of the buffer were held back: from the state it is in, to the one the game has it in
    D3D12_RESOURCE_STATES is, now;
};
struct Recording {  // of a command list, which one thread at a time records
    int held_count = 0;
    bool off = false;
    Held held[16];
    struct { u64 signature = 0, slots = 0, va[64]; } root[2];  // graphics, compute: the root CBVs in a ring buffer
};

struct Rings {
    std::atomic<u64> low = ~0ull, high = 0;
    std::atomic<int> count = 0;
    std::atomic<StandIn *> all[64];
} rings;
} // namespace

static bool direct_constants() {
    static const bool on = !w3_off("W3_DIRECT_CONSTANTS");
    return on;
}

static StandIn *ring_at(u64 va) {
    if (va >= rings.high.load(std::memory_order_acquire) || va < rings.low.load(std::memory_order_relaxed)) return nullptr;
    for (int i = rings.count.load(std::memory_order_acquire); i--;)
        if (StandIn *r = rings.all[i].load(std::memory_order_relaxed); va - r->va < RING_BYTES && r->role == RING) return r;
    return nullptr;
}

// a resource was made: the stand-in may have been another's
void ring_made(u64 out) {
    if (!out || !P64(out) || !direct_constants()) return;
    auto s = (StandIn *)P64(out);
    auto native = (ID3D12Resource *)s->native;
    s->role = PLAIN;
    D3D12_RESOURCE_DESC d = native->GetDesc();
    D3D12_HEAP_PROPERTIES heap{};
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || native->GetHeapProperties(&heap, nullptr) < 0) return;
    s->va = native->GetGPUVirtualAddress();
    if (heap.Type == D3D12_HEAP_TYPE_UPLOAD) s->role = UPLOAD;
    if (heap.Type != D3D12_HEAP_TYPE_DEFAULT || d.Width != RING_BYTES || !s->va) return;
    os_unfair_lock_lock(&lock);
    int n = rings.count, i = 0;
    while (i < n && rings.all[i] != s) i++;
    if (i < (int)(sizeof rings.all / sizeof *rings.all)) {
        s->role = RING;
        rings.all[i] = s;
        if (i == n) rings.count.store(n + 1, std::memory_order_release);
        rings.low = std::min<u64>(rings.low, s->va);
        rings.high.store(std::max<u64>(rings.high, s->va + RING_BYTES), std::memory_order_release);
    }
    os_unfair_lock_unlock(&lock);
}

static void ring_described(StandIn *r) {
    if (r->role.exchange(PLAIN) == RING)
        fprintf(stderr, "[RED] w3dx: a shader can see a descriptor of a buffer of the interface's constants: its copies are made as asked\n");
}
// Descriptors of the buffers in heaps no shader sees, and the heaps shaders see. Both are few; under `lock`
static struct Views {
    std::atomic<u64> low = ~0ull, high = 0;  // of the descriptors
    std::unordered_map<u64, StandIn *> of;
    std::unordered_map<void *, std::pair<u64, u64>> visible;  // heap -> its descriptors
    u64 step = 0;
} &views = *new Views;

void ring_heap(ID3D12Device *device, u64 out) {
    if (!out || !P64(out) || !direct_constants()) return;
    auto heap = (ID3D12DescriptorHeap *)((StandIn *)P64(out))->native;
    D3D12_DESCRIPTOR_HEAP_DESC d = heap->GetDesc();
    if (d.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) return;
    u64 step = device->GetDescriptorHandleIncrementSize(d.Type), start = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    os_unfair_lock_lock(&lock);
    views.step = step;
    if (d.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) views.visible[heap] = {start, start + d.NumDescriptors * step};
    else views.visible.erase(heap);  // another heap was at this address
    os_unfair_lock_unlock(&lock);
}
static void ring_viewed(StandIn *r, u64 at) {
    bool seen = false;
    os_unfair_lock_lock(&lock);
    for (auto &[heap, range] : views.visible) seen |= at >= range.first && at < range.second;
    if (!seen) {
        views.of[at] = r;
        views.low = std::min<u64>(views.low, at);
        views.high.store(std::max<u64>(views.high, at + 1), std::memory_order_release);
    }
    os_unfair_lock_unlock(&lock);
    if (seen) ring_described(r);
}
void ring_view(u64 resource, u64 at) {
    if (resource && is_stand_in(resource) && ((StandIn *)resource)->role == RING) ring_viewed((StandIn *)resource, at);
}
void ring_view_at(u64 desc, u64 at) {
    if (StandIn *r = desc ? ring_at(P64(desc)) : nullptr) ring_viewed(r, at);
}
void ring_views_copied(u64 at, u64 n) {
    if (at >= views.high.load(std::memory_order_acquire) || at + n * views.step <= views.low) return;
    StandIn *found[64];
    int count = 0;
    os_unfair_lock_lock(&lock);
    for (auto &[view, r] : views.of) if (view >= at && view < at + n * views.step && count < 64) found[count++] = r;
    os_unfair_lock_unlock(&lock);
    while (count--) ring_described(found[count]);
}
void ring_views_copied(u32 type, u32 n, u64 starts, u64 sizes) {
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && views.high.load(std::memory_order_acquire))
        for (u32 i = 0; i < n; i++) ring_views_copied(P64(starts + 8 * i), sizes ? P32(sizes + 4 * i) : 1);
}

static Recording *recording(u64 list) { return (Recording *)((StandIn *)list)->recording; }
static Recording *recording_made(u64 list) {
    void *&r = ((StandIn *)list)->recording;
    if (!r) r = new Recording;
    return (Recording *)r;
}
void recording_clear(u64 list) { if (Recording *r = recording(list)) *r = Recording{}; }

static Held *held(Recording *r, StandIn *ring) {
    for (int i = 0; i < r->held_count; i++) if (r->held[i].ring == ring) return &r->held[i];
    return nullptr;
}

static void set_cbv(ID3D12GraphicsCommandList *l, int compute, UINT slot, u64 va) {
    compute ? l->SetComputeRootConstantBufferView(slot, va) : l->SetGraphicsRootConstantBufferView(slot, va);
}
// the root CBVs the list has in the buffer read it at `base`
static void ring_bind(ID3D12GraphicsCommandList *l, Recording *r, StandIn *ring, u64 base) {
    for (int k = 0; k < 2; k++)
        for (u64 left = r->root[k].slots; left; left &= left - 1) {
            int slot = __builtin_ctzll(left);
            if (u64 in = r->root[k].va[slot] - ring->va; in < RING_BYTES) set_cbv(l, k, slot, base + in);
        }
}

// the copy held back for a buffer goes in, and the barriers after it
static void ring_flush(u64 list, Recording *r, Held *h, bool bind = true) {
    auto l = (ID3D12GraphicsCommandList *)((StandIn *)list)->native;
    auto to = (ID3D12Resource *)h->ring->native;
    l->CopyBufferRegion(to, 0, h->from, h->at, RING_BYTES);
    if (h->moved && h->is != h->now) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {to, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, h->is, h->now};
        l->ResourceBarrier(1, &b);
    }
    if (bind) ring_bind(l, r, h->ring, h->ring->va);
    *h = r->held[--r->held_count];
}
static void ring_flush_all(u64 list, bool bind) {
    if (Recording *r = recording(list)) while (r->held_count) ring_flush(list, r, &r->held[r->held_count - 1], bind);
}
// before the list uses a resource in some way of its own
void ring_use(u64 list, u64 resource) {
    Recording *r = recording(list);
    if (r && r->held_count && resource && is_stand_in(resource))
        if (Held *h = held(r, (StandIn *)resource)) ring_flush(list, r, h);
}
void ring_use_at(u64 list, u64 va) {
    if (StandIn *s = ring_at(va)) ring_use(list, (u64)s);
}
// what follows may skip copies or change the root arguments: this list makes its copies as asked from here on
void ring_off(u64 list) {
    ring_flush_all(list, true);
    recording_made(list)->off = true;
}
void ring_close(u64 list) { ring_flush_all(list, false); }

void ring_signature(u64 list, int compute, u64 signature) {
    auto &root = recording_made(list)->root[compute];
    if (root.signature != signature) root.signature = signature, root.slots = 0;  // the same one keeps the arguments
}

// ---- the methods
void ring_cbv(Ctx *c, const char *what, u64 list, int compute, u32 slot, u64 va) {
    auto l = unwrap<ID3D12GraphicsCommandList>(c, list, what);
    StandIn *ring = slot < 64 ? ring_at(va) : nullptr;
    if (!ring) {
        if (Recording *r = recording(list); r && slot < 64) r->root[compute].slots &= ~(1ull << slot);
        return set_cbv(l, compute, slot, va);
    }
    Recording *r = recording_made(list);
    r->root[compute].slots |= 1ull << slot;
    r->root[compute].va[slot] = va;
    Held *h = held(r, ring);
    set_cbv(l, compute, slot, h ? h->va + (va - ring->va) : va);
}

void ring_copy(Ctx *c, const char *what, u64 list, u64 to, u64 to_at, u64 from, u64 from_at, u64 n) {
    auto l = unwrap<ID3D12GraphicsCommandList>(c, list, what);
    auto t = unwrap<ID3D12Resource>(c, to, what), f = unwrap<ID3D12Resource>(c, from, what);
    if (t && f && n == RING_BYTES && !to_at && !(from_at & 255) && ((StandIn *)to)->role == RING && ((StandIn *)from)->role == UPLOAD) {
        Recording *r = recording_made(list);
        Held *h = held(r, (StandIn *)to);
        if (!h && !r->off && r->held_count < (int)(sizeof r->held / sizeof *r->held)) {
            h = &r->held[r->held_count++];
            *h = {.ring = (StandIn *)to};
        }
        if (h) {
            h->from = f, h->at = from_at, h->va = ((StandIn *)from)->va + from_at;
            return ring_bind(l, r, h->ring, h->va);  // a draw after the copy reads the new bytes without a new root CBV
        }
    }
    ring_use(list, to), ring_use(list, from);
    l->CopyBufferRegion(t, to_at, f, from_at, n);
}

void ring_barrier(Ctx *c, const char *what, u64 list, u32 n, u64 from) {
    auto l = unwrap<ID3D12GraphicsCommandList>(c, list, what);
    In<D3D12_RESOURCE_BARRIER> b(c, from, n, what);
    Recording *r = recording(list);
    if (!r || !r->held_count) return l->ResourceBarrier(n, b.p);
    UINT kept = 0;
    for (UINT i = 0; i < n; i++) {
        const auto &game = ((const D3D12_RESOURCE_BARRIER *)from)[i];  // with the stand-ins
        if (game.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) ring_flush_all(list, true);
        else if (game.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV) ring_use(list, (u64)game.UAV.pResource);
        else if (Held *h = held(r, (StandIn *)game.Transition.pResource)) {
            if (game.Flags == D3D12_RESOURCE_BARRIER_FLAG_NONE) {
                if (!h->moved) h->moved = true, h->is = game.Transition.StateBefore;
                h->now = game.Transition.StateAfter;
                continue;
            }
            ring_flush(list, r, h);
        }
        b.p[kept++] = b.p[i];
    }
    if (kept) l->ResourceBarrier(kept, b.p);
}
} // namespace bridge
