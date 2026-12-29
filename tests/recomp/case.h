#pragma once
#include <stdint.h>
#define MEM 0x10080000000ull
#define MEM_SIZE 0x10000
typedef struct {
    uint32_t test, error, at, pad;
    uint8_t state[752];  // Ctx of runtime/ctx.h
    uint8_t mem[512];    // loaded at MEM + at, as far as the memory goes, stored back after the run
} Case;
#define MEM_USED(k) (MEM_SIZE - (k).at < sizeof (k).mem ? MEM_SIZE - (k).at : sizeof (k).mem)
#define GUARD 0x4000  // the page after the memory: nobody may touch it
