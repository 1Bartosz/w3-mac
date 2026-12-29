// The x64 unwinder of Windows, over a CONTEXT and an image in memory (stage 6.2).
// Self-contained: it can be built on its own, with any image base.
#pragma once
#include <stdint.h>

// Offsets in the Win64 CONTEXT (0x4d0 bytes): the general registers in x86 encoding order from Rax,
// then Rip; the 16 xmm registers inside FltSave.
#define W3_CONTEXT_SIZE 0x4d0
#define W3_CONTEXT_FLAGS 0x30
#define W3_CONTEXT_GPR(n) (0x78 + 8 * (n))
#define W3_CONTEXT_RSP W3_CONTEXT_GPR(4)
#define W3_CONTEXT_RIP 0xf8
#define W3_CONTEXT_XMM(n) (0x1a0 + 16 * (n))

// KNONVOLATILE_CONTEXT_POINTERS: 16 xmm pointers, then 16 general register pointers.
#define W3_POINTERS_XMM(n) (8 * (n))
#define W3_POINTERS_GPR(n) (0x80 + 8 * (n))

#define W3_UNW_FLAG_EHANDLER 1
#define W3_UNW_FLAG_UHANDLER 2
#define W3_UNW_FLAG_CHAININFO 4

// RtlLookupFunctionEntry over the .pdata of the image at base: the address of the RUNTIME_FUNCTION
// whose [BeginAddress, EndAddress) holds pc, or 0.
uint64_t w3_unwind_lookup(uint64_t base, uint64_t pc);

// RtlVirtualUnwind: undoes the frame of the function at pc in context, as Windows does: in an
// epilog it runs the rest of it, else it reverts the unwind codes (in a prolog only those already
// executed), follows chained entries and pops the return address. Returns the handler of the given
// type (W3_UNW_FLAG_*) or 0; sets *handler_data and *establisher. pointers may be 0.
uint64_t w3_unwind_virtual(uint32_t type, uint64_t base, uint64_t pc, uint64_t function, uint8_t *context,
                           uint64_t *handler_data, uint64_t *establisher, uint8_t *pointers);
