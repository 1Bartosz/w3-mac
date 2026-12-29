// The x64 unwinder of Windows (stage 6.2): RtlLookupFunctionEntry and RtlVirtualUnwind over x86
// state in memory. Code bytes are only read, for the epilog check; nothing here runs x86 code.
// Built two ways: in the runtime (RtlVirtualUnwind at the end, RtlLookupFunctionEntry in modules.c) and alone in a test against Windows,
// whose results are compared with the real ntdll on Windows.
#include "unwind.h"
#include <string.h>

static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)a, 8); return v; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)a, 4); return v; }
static uint16_t rd16(uint64_t a) { uint16_t v; memcpy(&v, (const void *)a, 2); return v; }
static uint8_t rd8(uint64_t a) { return *(const uint8_t *)a; }

static uint64_t gpr(uint8_t *c, unsigned n) { uint64_t v; memcpy(&v, c + W3_CONTEXT_GPR(n), 8); return v; }
static void set_gpr(uint8_t *c, unsigned n, uint64_t v) { memcpy(c + W3_CONTEXT_GPR(n), &v, 8); }

// a general register restored from memory at a
static void load_gpr(uint8_t *c, uint8_t *ptrs, unsigned n, uint64_t a) {
    set_gpr(c, n, rd64(a));
    if (ptrs) memcpy(ptrs + W3_POINTERS_GPR(n), &a, 8);
}

static void load_xmm(uint8_t *c, uint8_t *ptrs, unsigned n, uint64_t a) {
    memcpy(c + W3_CONTEXT_XMM(n), (const void *)a, 16);
    if (ptrs) memcpy(ptrs + W3_POINTERS_XMM(n), &a, 8);
}

uint64_t w3_unwind_lookup(uint64_t base, uint64_t pc) {
    if (pc < base) return 0;
    uint64_t rva = pc - base;
    uint32_t pe = rd32(base + 0x3c);
    if (rd32(base + pe) != 0x4550) return 0;
    uint64_t opt = base + pe + 24;
    if (rd32(base + pe + 24 + 56) <= rva) return 0;  // SizeOfImage
    uint64_t dir = opt + 112 + 3 * 8;                // IMAGE_DIRECTORY_ENTRY_EXCEPTION
    if (!rd32(dir)) return 0;                        // no exception directory: no entries
    uint64_t table = base + rd32(dir);
    uint32_t lo = 0, hi = rd32(dir + 4) / 12;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint64_t e = table + 12ull * mid;
        if (rva < rd32(e)) hi = mid;
        else if (rva >= rd32(e + 4)) lo = mid + 1;
        else return e;
    }
    return 0;
}

// Slots an unwind code takes, the code included.
static unsigned slots(uint8_t op, uint8_t info) {
    switch (op) {
    case 1: return info ? 3 : 2;             // ALLOC_LARGE
    case 4: case 6: case 8: return 2;        // SAVE_NONVOL, EPILOG (version 2), SAVE_XMM128
    case 5: case 9: return 3;                // the _FAR forms
    default: return 1;
    }
}

// The primary entry of a chain of .pdata fragments.
static uint64_t root(uint64_t base, uint64_t function) {
    for (int depth = 0; depth < 32; depth++) {
        uint64_t info = base + rd32(function + 8);
        if (!(rd8(info) >> 3 & W3_UNW_FLAG_CHAININFO)) break;
        function = info + 4 + 2 * ((rd8(info + 2) + 1u) & ~1u);
    }
    return function;
}

// Is at in the same function as the entry, counting all fragments chained to its primary entry.
// A jump elsewhere (another function, code without .pdata, outside the image) is a tail call.
static int in_function(uint64_t base, uint64_t function, uint64_t at) {
    uint64_t e = w3_unwind_lookup(base, at);
    return e && rd32(root(base, e)) == rd32(root(base, function));   // by BeginAddress: a chain holds a copy
}

// Is pc in an epilog that a version 2 info lists. Its UWOP_EPILOG codes come first: the first one gives
// the size of every epilog, and bit 0 of its info says that one lies at the end of the function; each
// further one gives the distance of an epilog's start from the end (12 bits, 0 is padding).
static int epilog_listed(uint64_t info, uint64_t end, uint64_t pc) {
    uint8_t count = rd8(info + 2), size = rd8(info + 4);
    for (unsigned i = 0; i < count && (rd8(info + 5 + 2 * i) & 15) == 6; i++) {
        uint8_t high = rd8(info + 5 + 2 * i) >> 4;
        uint64_t back = i ? rd8(info + 4 + 2 * i) | (uint64_t)high << 8 : high & 1 ? size : 0;
        if (back && pc >= end - back && pc < end - back + size) return 1;
    }
    return 0;
}

// Is pc in an epilog: an optional add rsp or lea rsp, pops, then ret or a jump out of the function.
// Version 2 infos list their epilogs, and Windows reads bytes only inside them (epilog_listed).
static int is_epilog(uint64_t base, uint64_t function, uint64_t pc) {
    uint64_t info = base + rd32(function + 8);
    if ((rd8(info) & 7) == 2) {
        if (!epilog_listed(info, base + rd32(function + 4), pc)) return 0;
    }
    uint8_t rex = rd8(pc);
    if ((rex & 0xf8) == 0x48) {
        uint8_t op = rd8(pc + 1), m = rd8(pc + 2);
        if (op == 0x81 && rex == 0x48 && m == 0xc4) pc += 7;
        else if (op == 0x83 && rex == 0x48 && m == 0xc4) pc += 4;
        else if (op == 0x8d) {
            if (rex & 6) return 0;                       // REX.R and REX.X clear
            if (((m >> 3) & 7) != 4 || (m & 7) == 4) return 0;  // to rsp, no SIB
            if (m >> 6 == 1) pc += 4;
            else if (m >> 6 == 2) pc += 7;
            else return 0;
        }
    }
    for (int guard = 0; guard < 64; guard++) {
        uint8_t b = rd8(pc), prefix = (b & 0xf0) == 0x40;
        if (prefix) b = rd8(++pc);
        if (b >= 0x58 && b <= 0x5f) { pc++; continue; }
        if (prefix && b != 0xff) return 0;   // a REX prefix only before pop (or jmp [rip+n])
        switch (b) {
        case 0xc2: case 0xc3: return 1;   // rep ret (f3 c3) is no epilog for Windows
        case 0xe9: case 0xeb: {   // a jump out of the function is a tail call; one inside it is no epilog
            uint64_t t = b == 0xe9 ? pc + 5 + (int64_t)(int32_t)rd32(pc + 1) : pc + 2 + (int64_t)(int8_t)rd8(pc + 1);
            return !in_function(base, function, t);
        }
        case 0xff:                                          // jmp [rip+n], a tail call through a pointer
            return rd8(pc + 1) == 0x25;
        }
        return 0;
    }
    return 0;
}

// Runs the rest of the epilog at pc.
static void run_epilog(uint64_t pc, uint8_t *c, uint8_t *ptrs) {
    for (int guard = 0; guard < 64; guard++) {
        uint8_t rex = 0, b = rd8(pc);
        if ((b & 0xf0) == 0x40) { rex = b & 15; b = rd8(++pc); }
        uint64_t sp = gpr(c, 4);
        if (b >= 0x58 && b <= 0x5f) {
            unsigned r = (b - 0x58) + (rex & 1) * 8;
            load_gpr(c, ptrs, r, sp);
            set_gpr(c, 4, (r == 4 ? gpr(c, 4) : sp) + 8);   // pop rsp: Windows adds 8 to the value popped
            pc++;
            continue;
        }
        switch (b) {
        case 0x81: set_gpr(c, 4, sp + (int64_t)(int32_t)rd32(pc + 2)); pc += 6; continue;
        case 0x83: set_gpr(c, 4, sp + (int64_t)(int8_t)rd8(pc + 2)); pc += 3; continue;
        case 0x8d: {
            uint8_t m = rd8(pc + 1);
            uint64_t r = gpr(c, (m & 7) + (rex & 1) * 8);
            if (m >> 6 == 1) { set_gpr(c, 4, r + (int64_t)(int8_t)rd8(pc + 2)); pc += 3; }
            else { set_gpr(c, 4, r + (int64_t)(int32_t)rd32(pc + 2)); pc += 6; }
            continue;
        }
        case 0xc2: case 0xc3: case 0xff:
            memcpy(c + W3_CONTEXT_RIP, (const void *)sp, 8);
            set_gpr(c, 4, sp + 8);   // Windows leaves out the bytes of ret n
            return;
        case 0xe9: case 0xeb:   // a tail call (is_epilog said so): like ret
            memcpy(c + W3_CONTEXT_RIP, (const void *)sp, 8);
            set_gpr(c, 4, sp + 8);
            return;
        }
        return;
    }
}

uint64_t w3_unwind_virtual(uint32_t type, uint64_t base, uint64_t pc, uint64_t function, uint8_t *c,
                           uint64_t *handler_data, uint64_t *establisher, uint8_t *ptrs) {
    uint64_t frame = gpr(c, 4), info = 0, data = 0;
    uint32_t prolog_offset = ~0u;
    int mach = 0;
    *establisher = frame;
    for (int depth = 0; depth < 32; depth++) {
        info = base + rd32(function + 8);
        uint8_t head = rd8(info), prolog = rd8(info + 1), count = rd8(info + 2), fr = rd8(info + 3);
        uint8_t version = head & 7;
        data = info + 4 + 2 * ((count + 1u) & ~1u);
        if (version != 1 && version != 2) return 0;
        if (fr & 15) frame = gpr(c, fr & 15) - 16ull * (fr >> 4);
        uint64_t begin = base + rd32(function);
        // Windows looks for an epilog first, also inside the prolog's range (shrink-wrapped code)
        if (count && is_epilog(base, function, pc)) {
            run_epilog(pc, c, ptrs);
            // with a frame register, Windows gives the rsp at the epilog's ret
            *establisher = fr & 15 ? gpr(c, 4) - 8 : frame;
            return 0;
        }
        prolog_offset = pc >= begin && pc < begin + prolog ? (uint32_t)(pc - begin) : ~0u;
        for (unsigned i = 0; i < count;) {
            uint8_t off = rd8(info + 4 + 2 * i), op = rd8(info + 5 + 2 * i) & 15, inf = rd8(info + 5 + 2 * i) >> 4;
            uint64_t arg = info + 6 + 2 * i, sp = gpr(c, 4);
            unsigned n = slots(op, inf);
            i += n;
            if (prolog_offset < off) continue;   // not executed yet
            switch (op) {
            case 0: load_gpr(c, ptrs, inf, sp); set_gpr(c, 4, sp + 8); break;               // PUSH_NONVOL
            case 1: set_gpr(c, 4, sp + (inf ? rd32(arg) : rd16(arg) * 8ull)); break;          // ALLOC_LARGE
            case 2: set_gpr(c, 4, sp + 8ull * inf + 8); break;                               // ALLOC_SMALL
            case 3: set_gpr(c, 4, frame); *establisher = frame; break;                       // SET_FPREG
            case 4: load_gpr(c, ptrs, inf, frame + rd16(arg) * 8ull); break;                 // SAVE_NONVOL
            case 5: load_gpr(c, 0, inf, frame + rd32(arg)); break;   // SAVE_NONVOL_FAR: Windows sets no pointer
            case 8: load_xmm(c, ptrs, inf, frame + rd16(arg) * 16ull); break;                // SAVE_XMM128
            case 9: load_xmm(c, ptrs, inf, frame + rd32(arg)); break;                        // SAVE_XMM128_FAR
            case 10:                                                                         // PUSH_MACHFRAME
                if (inf) sp += 8;
                memcpy(c + W3_CONTEXT_RIP, (const void *)sp, 8);
                set_gpr(c, 4, rd64(sp + 24));
                mach = 1;
                break;
            default: break;                                                                  // EPILOG (v2)
            }
        }
        if (!(head >> 3 & W3_UNW_FLAG_CHAININFO)) break;
        function = data;   // the chained RUNTIME_FUNCTION
    }
    if (!mach) {
        uint64_t sp = gpr(c, 4);
        memcpy(c + W3_CONTEXT_RIP, (const void *)sp, 8);
        set_gpr(c, 4, sp + 8);
    }
    if (!(rd8(info) >> 3 & type & 3) || prolog_offset != ~0u) return 0;
    *handler_data = data + 4;
    return base + rd32(data);
}

#ifndef W3_UNWIND_ALONE
#include "w3rt.h"

// PEXCEPTION_ROUTINE RtlVirtualUnwind(DWORD HandlerType, DWORD64 ImageBase, DWORD64 ControlPc,
//     PRUNTIME_FUNCTION, PCONTEXT, PVOID *HandlerData, PDWORD64 EstablisherFrame, PKNONVOLATILE_CONTEXT_POINTERS)
void *w3_RtlVirtualUnwind(u32 type, u64 base, u64 pc, void *function, void *context, void *handler_data,
                          void *establisher, void *pointers) {
    u64 data = 0, frame = 0;
    u64 h = w3_unwind_virtual(type, base, pc, (u64)function, context, &data, &frame, pointers);
    if (h) memcpy(handler_data, &data, 8);
    memcpy(establisher, &frame, 8);
    return (void *)h;
}
#endif
