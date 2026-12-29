// The third opinion on a disagreement: the same run of the original code in Unicorn, an emulator with
// no memory of its own in the guest's address space. judge <image> <data lo> <data hi> <__chkstk stub> <text hi>
// Reads lines "entry run kind checkpoint our_hash their_hash owner", answers each with "status side".
// "bad address" before the place of the disagreement means that the code read memory of the runners: the run is void.
#include "common.h"
#include <unicorn/unicorn.h>

static uint64_t wild;   // where the code went when it left the game's code
static int left, ended; // it did; status set by a hook
static const int GPR[16] = {UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RBX, UC_X86_REG_RSP, UC_X86_REG_RBP, UC_X86_REG_RSI, UC_X86_REG_RDI,
                            UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11, UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15};

static void state(uc_engine *u, State *s, int load) {
    uc_err (*f)(uc_engine *, int, void *) = load ? (uc_err (*)(uc_engine *, int, void *))uc_reg_write : uc_reg_read;
    for (int i = 0; i < 16; i++) f(u, GPR[i], (uint64_t *)s + i);
    for (int i = 0; i < 16; i++) {
        uint64_t v[4] = {s->x[2 * i], s->x[2 * i + 1], s->y[2 * i], s->y[2 * i + 1]};
        f(u, UC_X86_REG_YMM0 + i, v);
        s->x[2 * i] = v[0], s->x[2 * i + 1] = v[1], s->y[2 * i] = v[2], s->y[2 * i + 1] = v[3];
    }
}

static int bring(uc_engine *u, uint64_t at) {
    uint64_t page = at & ~(PAGE - 1);
    for (int i = 0; i < page_count; i++) if (pages[i].at == page) return 1;
    sigjmp_buf here, *outer = stop_to;
    stop_to = &here;
    int ok = sigsetjmp(here, 0) ? 0 : supply(at);
    stop_to = outer;
    if (!ok) { if (!res.status) res.status = BAD; return 0; }
    return !(pages[page_count - 1].image ? uc_mem_protect(u, page, PAGE, UC_PROT_READ | UC_PROT_WRITE)
                                         : uc_mem_map_ptr(u, page, PAGE, UC_PROT_READ | UC_PROT_WRITE, (void *)page));
}

static uint64_t last;   // the instruction before that
static void code_at(uc_engine *u, uint64_t at, uint32_t size, void *user) { last = at; }

static bool memory(uc_engine *u, uc_mem_type type, uint64_t at, int size, int64_t v, void *user) {
    if (type == UC_MEM_FETCH_UNMAPPED || type == UC_MEM_FETCH_PROT) { wild = at; left = 1; return false; }
    if (bring(u, at) && bring(u, at + size - 1)) return true;
    ended = res.status;
    return false;
}

static void interrupt(uc_engine *u, uint32_t n, void *user) { ended = TRAP; uc_emu_stop(u); }

static void run(uint64_t entry, int function, uint64_t r, uint32_t owner) {
    State s;
    uc_engine *u;
    uc_hook a, b, c;
    begin(&s, entry, function, r, owner);
    uint64_t code = (text_hi - BASE + PAGE - 1) & ~(PAGE - 1), flags = 0x202 | s.cf | s.pf << 2 | s.zf << 6 | s.sf << 7 | s.of << 11;
    if (uc_open(UC_ARCH_X86, UC_MODE_64, &u)) exit(4);
    uc_mem_map_ptr(u, BASE, code, UC_PROT_READ | UC_PROT_EXEC, (void *)BASE);
    uc_mem_map_ptr(u, BASE + code, IMAGE_SIZE - code, UC_PROT_READ, (void *)(BASE + code));
    for (int i = 0; i < page_count; i++) uc_mem_map_ptr(u, pages[i].at, PAGE, UC_PROT_READ | UC_PROT_WRITE, (void *)pages[i].at);
    uc_hook_add(u, &a, UC_HOOK_MEM_UNMAPPED | UC_HOOK_MEM_PROT, memory, 0, 1, 0);
    uc_hook_add(u, &c, UC_HOOK_CODE, code_at, 0, 1, 0);
    uc_hook_add(u, &b, UC_HOOK_INTR, interrupt, 0, 1, 0);
    uc_reg_write(u, UC_X86_REG_MXCSR, &s.mxcsr);
    uc_reg_write(u, UC_X86_REG_EFLAGS, &flags);
    if (!sigsetjmp(stop_at, 0))
        for (;;) {
            state(u, &s, 1);
            left = ended = 0;
            uc_err e = uc_emu_start(u, s.rip, 0x123456789ABCDEFull, 5000000, 0);
            if (ended) stop(ended);
            if (!left) stop(e ? TRAP : HANG);
            state(u, &s, 0);
            if (wild == STUBS || (*(uint8_t *)last == 0xC3 || *(uint16_t *)last == 0xC3F3) && !after_call(wild)) { checkpoint(&s, 0); stop(DONE); }
            event(&s, wild);
            s.rip = ((uint64_t *)s.sp)[-1];
        }
    uc_close(u);
    finish();
}

int main(int argc, char **argv) {
    open_image(argv[1], argv[2], argv[3], argv[4]);
    text_hi = BASE + strtoull(argv[5], 0, 0);
    uint64_t entry, r, ours, theirs;
    uint32_t at, owner;
    char kind[16];
    while (scanf("%llx %llu %15s %u %llx %llx %x", &entry, &r, kind, &at, &ours, &theirs, &owner) == 7) {
        run(BASE + (entry & 0x7FFFFFFF), entry >> 31 & 1, r, owner);
        uint64_t h = strcmp(kind, "memory") ? at < res.calls ? res.nan_hash[at] : 0 : res.nan_memory;
        int there = strcmp(kind, "memory") ? at < res.calls : res.status == DONE || res.status == CALLS;
        printf("%u %s\n", res.status, !there ? "unreached" : h == ours ? h == theirs ? "both" : "ours" : h == theirs ? "theirs" : "neither");
        fflush(stdout);
    }
    return 0;
}
