// Litmus tests for x86 memory order (TSO). One function per thread of a test, Win64
// convention: rcx = the cell (x at +0, y at +64, another cache line), rdx = where the thread writes
// what it read. No stack, no rip-relative data: every access goes through a register, the class the
// recompiler orders (Semantics.kind "ptr").
//
// The same file becomes the recompiled code (tests/test_litmus.py lifts it) and the reference: built
// for x86_64 and run under Rosetta, which has the hardware TSO of the M-series cores.
.intel_syntax noprefix
#ifdef __APPLE__
#define F(n) .globl _##n; .p2align 4; _##n:
#else
#define F(n) .globl n; .p2align 4; n:
#endif
.text

// MP, message passing: x=1; y=1 || r0=y; r1=x. Forbidden: r0=1, r1=0.
F(mp_0)
    mov dword ptr [rcx], 1
    mov dword ptr [rcx + 64], 1
    ret
F(mp_1)
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret

// LB, load buffering: r0=x; y=1 || r1=y; x=1. Forbidden: r0=1, r1=1.
F(lb_0)
    mov eax, dword ptr [rcx]
    mov dword ptr [rcx + 64], 1
    mov dword ptr [rdx], eax
    ret
F(lb_1)
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rcx], 1
    mov dword ptr [rdx], eax
    ret

// SB, store buffering: x=1; r0=y || y=1; r1=x. Allowed on x86: r0=0, r1=0. The test must see it,
// or it cannot see a reordering at all.
F(sb_0)
    mov dword ptr [rcx], 1
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret
F(sb_1)
    mov dword ptr [rcx + 64], 1
    mov eax, dword ptr [rcx]
    mov dword ptr [rdx], eax
    ret

// SB with xchg as the store (a locked instruction is a full barrier). Forbidden: r0=0, r1=0.
F(sbx_0)
    mov eax, 1
    xchg dword ptr [rcx], eax
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret
F(sbx_1)
    mov eax, 1
    xchg dword ptr [rcx + 64], eax
    mov eax, dword ptr [rcx]
    mov dword ptr [rdx], eax
    ret

// SB with lock add between the store and the load. Forbidden: r0=0, r1=0.
F(sbl_0)
    mov dword ptr [rcx], 1
    lock add dword ptr [rcx + 128], 0
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret
F(sbl_1)
    mov dword ptr [rcx + 64], 1
    lock add dword ptr [rcx + 192], 0
    mov eax, dword ptr [rcx]
    mov dword ptr [rdx], eax
    ret

// SB with a failing lock cmpxchg between: it is still a full barrier on x86. Forbidden: 0, 0.
F(sbc_0)
    mov dword ptr [rcx], 1
    mov eax, 7
    mov r8d, 1
    lock cmpxchg dword ptr [rcx + 128], r8d
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret
F(sbc_1)
    mov dword ptr [rcx + 64], 1
    mov eax, 7
    mov r8d, 1
    lock cmpxchg dword ptr [rcx + 192], r8d
    mov eax, dword ptr [rcx]
    mov dword ptr [rdx], eax
    ret

// 2+2W: x=1; y=2 || y=1; x=2. Forbidden at the end: x=1, y=1. The threads write nothing to rdx.
F(w22_0)
    mov dword ptr [rcx], 1
    mov dword ptr [rcx + 64], 2
    ret
F(w22_1)
    mov dword ptr [rcx + 64], 1
    mov dword ptr [rcx], 2
    ret

// IRIW: x=1 || y=1 || r0=x; r1=y || r2=y; r3=x. Forbidden: r0=1, r1=0, r2=1, r3=0 (the two readers
// see the two writes in different orders).
F(iriw_0)
    mov dword ptr [rcx], 1
    ret
F(iriw_1)
    mov dword ptr [rcx + 64], 1
    ret
F(iriw_2)
    mov eax, dword ptr [rcx]
    mov r8d, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret
F(iriw_3)
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret

// A spinlock as MSVC code has it: take with lock cmpxchg, give back with a plain mov. r8 times
// counter += 1 under the lock (lock at +0, counter at +64). Forbidden: a final count below the sum.
F(lock_n)
    mov r9, r8
1:  test r9, r9
    jz 4f
2:  xor eax, eax
    mov r10d, 1
    lock cmpxchg dword ptr [rcx], r10d
    jz 3f
    pause
    jmp 2b
3:  mov eax, dword ptr [rcx + 64]
    add eax, 1
    mov dword ptr [rcx + 64], eax
    mov dword ptr [rcx], 0
    dec r9
    jmp 1b
4:  ret

// The W3 job-queue lock: xchg [lock],1 with no pause, then a full barrier (lock or [rsp],0).
// Same counter contract as lock_n. The recompiler yields when xchg leaves the cell unchanged.
F(lock_x)
    mov r9, r8
1:  test r9, r9
    jz 4f
2:  mov eax, 1
    xchg dword ptr [rcx], eax
    lock or dword ptr [rsp], 0
    test eax, eax
    jz 3f
    jmp 2b
3:  mov eax, dword ptr [rcx + 64]
    add eax, 1
    mov dword ptr [rcx + 64], eax
    mov dword ptr [rcx], 0
    dec r9
    jmp 1b
4:  ret

// Functions lifted with weak order (Lifter.weak; tests/test_litmus.py takes every weak_*): plain loads and
// stores inside, but the order of x86 towards everything outside. First the pieces, then MP with the
// border of such a function between the two accesses of each thread.
F(weak_set_x)
70: mov dword ptr [rcx], 1
    ret
F(weak_set_y)
71: mov dword ptr [rcx + 64], 1
    ret
F(weak_get_x)
72: mov r8d, dword ptr [rcx]
    mov dword ptr [rdx + 4], r8d
    ret
F(weak_get_y)
73: mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret

// MP, the first access inside: W3_WEAK_OUT. Forbidden: r0=1, r1=0.
F(mpo_0)
    call 70b
    mov dword ptr [rcx + 64], 1
    ret
F(mpo_1)
    call 73b
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx + 4], r8d
    ret

// MP, the second access inside: W3_WEAK_IN. Forbidden: r0=1, r1=0.
F(mpi_0)
    mov dword ptr [rcx], 1
    call 71b
    ret
F(mpi_1)
    mov eax, dword ptr [rcx + 64]
    call 72b
    mov dword ptr [rdx], eax
    ret

// MP, each access in a weak function of its own. Forbidden: r0=1, r1=0.
F(mpw_0)
    call 70b
    call 71b
    ret
F(mpw_1)
    call 73b
    call 72b
    ret

// MP with the same stores and loads inside one weak function: the order is gone, and the test must see it.
F(weak_mpn_0)
    mov dword ptr [rcx], 1
    mov dword ptr [rcx + 64], 1
    ret
F(weak_mpn_1)
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret

// The volatile metadata of MSVC (recomp/volatile_metadata.py). It covers the functions named meta_*; in them
// only the instructions at the labels listed_* keep x86 order, as a volatile or an atomic of the source does.
// MP with the flag listed and the data not. Forbidden: r0=1, r1=0.
F(meta_mpm_0)
    mov dword ptr [rcx], 1
listed_mpm_0:
    mov dword ptr [rcx + 64], 1
    ret
F(meta_mpm_1)
listed_mpm_1:
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret
// MP with nothing listed: must show the outcome x86 forbids, or mpm proves nothing.
F(meta_mpu_0)
    mov dword ptr [rcx], 1
    mov dword ptr [rcx + 64], 1
    ret
F(meta_mpu_1)
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret
// MP where the flag goes up with xchg, the job queue's way. Forbidden: r0=1, r1=0.
F(meta_mpq_0)
    mov eax, 1
    mov dword ptr [rcx], 1
listed_mpq_0:
    xchg dword ptr [rcx + 64], eax
    ret
F(meta_mpq_1)
listed_mpq_1:
    mov eax, dword ptr [rcx + 64]
    mov r8d, dword ptr [rcx]
    mov dword ptr [rdx], eax
    mov dword ptr [rdx + 4], r8d
    ret
// SB with lock add between unlisted accesses: a full barrier for them too. Forbidden: r0=0, r1=0.
F(meta_sbm_0)
    mov dword ptr [rcx], 1
listed_sbm_0:
    lock add dword ptr [rcx + 128], 0
    mov eax, dword ptr [rcx + 64]
    mov dword ptr [rdx], eax
    ret
F(meta_sbm_1)
    mov dword ptr [rcx + 64], 1
listed_sbm_1:
    lock add dword ptr [rcx + 192], 0
    mov eax, dword ptr [rcx]
    mov dword ptr [rdx], eax
    ret
// The spinlock of lock_n with the lock listed and the counter not.
F(meta_lock)
    mov r9, r8
1:  test r9, r9
    jz 4f
2:  xor eax, eax
    mov r10d, 1
listed_lock_0:
    lock cmpxchg dword ptr [rcx], r10d
    jz 3f
    pause
    jmp 2b
3:  mov eax, dword ptr [rcx + 64]
    add eax, 1
    mov dword ptr [rcx + 64], eax
listed_lock_1:
    mov dword ptr [rcx], 0
    dec r9
    jmp 1b
4:  ret
