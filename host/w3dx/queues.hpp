// The game's copy queue is its main queue (queues.cpp)
#pragma once
#include "objects.hpp"

namespace [[gnu::visibility("hidden")]] bridge {
// a queue was made: *out is still the native one
void queue_made(ID3D12Device *device, const D3D12_COMMAND_QUEUE_DESC *desc, const GUID &iid, u64 out);
} // namespace bridge
