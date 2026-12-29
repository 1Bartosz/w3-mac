// The game's copy queue is its main queue. CreateCommandQueue calls this (recomp/com.py).
//
// Once per frame PC 5.01 copies a few buffers on a copy queue of high priority. That copy waits on the GPU for the
// whole frame before it, and the frame after it waits for the copy (0x1f155b0, 0x1f18e80), so nothing ever runs
// beside it, on Windows neither. On the Mac both waits are events between queues, and the GPU stands still for
// 0.3 ms per frame for a copy of 0.02 ms. In the main queue the same order needs no event: Mullion passes a Wait for
// what the queue itself has signaled. The order of the work does not change: the game's render thread submits to both.
// W3_COPY_ON_MAIN=0 gives the game its own copy queue, to compare.
#include "queues.hpp"
#include "../off.h"
#include <os/lock.h>

namespace [[gnu::visibility("hidden")]] bridge {
static struct MainQueue {
    os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    ID3D12Device *device = nullptr;
    ID3D12CommandQueue *queue = nullptr;  // holds a reference: the game's own may be gone when it asks for a copy queue
} main_queue;

void queue_made(ID3D12Device *device, const D3D12_COMMAND_QUEUE_DESC *desc, const GUID &iid, u64 out) {
    static const bool on = !w3_off("W3_COPY_ON_MAIN");
    if (!on || !out || !P64(out)) return;
    auto made = (IUnknown *)P64(out);
    os_unfair_lock_lock(&main_queue.lock);
    if (desc->Type == D3D12_COMMAND_LIST_TYPE_DIRECT && !main_queue.queue) {
        if (made->QueryInterface(__uuidof(ID3D12CommandQueue), (void **)&main_queue.queue) >= 0) main_queue.device = device;
    } else if (desc->Type == D3D12_COMMAND_LIST_TYPE_COPY && desc->Priority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH &&
               main_queue.queue && main_queue.device == device) {
        void *same = nullptr;
        if (main_queue.queue->QueryInterface(iid, &same) >= 0) made->Release(), Q64(out, (u64)same);
    }
    os_unfair_lock_unlock(&main_queue.lock);
}
} // namespace bridge
