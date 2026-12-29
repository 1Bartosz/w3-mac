# eh_asm.s: the pattern of witcher3.exe's C __except continuations (e.g. 0xfcf51b of W3 PC 4.04):
# values kept in nonvolatile registers across the guarded call, read back from the registers in the
# continuation. MSVC 19.52 stores them to the stack instead (eh.cpp r1, r2; eh_c.c), so this is
# written by hand: unwind codes and the scope table of __C_specific_handler as MSVC lays them out.
#
# u64 eh_asm_regs(int n, u64 seed): every nonvolatile register (rbx, rbp, rsi, rdi, r12-r15,
# xmm6-15) gets a value from seed, eh_churn(n, -1) raises through frames that save and change them,
# and the continuation folds the registers into the result. Without the exception it returns 0.
#
# Assembled on the Mac (Windows has no GNU assembler), linked on Windows by build.cmd:
#   llvm-mc -triple x86_64-pc-windows-msvc -filetype=obj -o eh_asm.obj eh_asm.s
    .intel_syntax noprefix
    .text
    .globl eh_asm_regs
    .def eh_asm_regs
    .scl 2
    .type 32
    .endef
    .p2align 4
eh_asm_regs:
    .seh_proc eh_asm_regs
    .seh_handler __C_specific_handler, @unwind, @except
    push rbx
    .seh_pushreg rbx
    push rbp
    .seh_pushreg rbp
    push rsi
    .seh_pushreg rsi
    push rdi
    .seh_pushreg rdi
    push r12
    .seh_pushreg r12
    push r13
    .seh_pushreg r13
    push r14
    .seh_pushreg r14
    push r15
    .seh_pushreg r15
    sub rsp, 0xc8
    .seh_stackalloc 0xc8
    movaps [rsp + 0x20], xmm6
    .seh_savexmm xmm6, 0x20
    movaps [rsp + 0x30], xmm7
    .seh_savexmm xmm7, 0x30
    movaps [rsp + 0x40], xmm8
    .seh_savexmm xmm8, 0x40
    movaps [rsp + 0x50], xmm9
    .seh_savexmm xmm9, 0x50
    movaps [rsp + 0x60], xmm10
    .seh_savexmm xmm10, 0x60
    movaps [rsp + 0x70], xmm11
    .seh_savexmm xmm11, 0x70
    movaps [rsp + 0x80], xmm12
    .seh_savexmm xmm12, 0x80
    movaps [rsp + 0x90], xmm13
    .seh_savexmm xmm13, 0x90
    movaps [rsp + 0xa0], xmm14
    .seh_savexmm xmm14, 0xa0
    movaps [rsp + 0xb0], xmm15
    .seh_savexmm xmm15, 0xb0
    .seh_endprologue
    lea rbx, [rdx + 0x11]
    lea rbp, [rdx + 0x2222]
    lea rsi, [rdx + 0x333333]
    mov rdi, rdx
    xor rdi, 0x4444
    mov r12, rdx
    rol r12, 5
    mov r13, rdx
    ror r13, 7
    lea r14, [rdx + rdx*2]
    lea r15, [rdx + rdx*4]
    movq xmm6, rbx
    movq xmm7, rbp
    movq xmm8, rsi
    movq xmm9, rdi
    movq xmm10, r12
    movq xmm11, r13
    movq xmm12, r14
    movq xmm13, r15
    movq xmm14, rdx
    pinsrq xmm14, rbx, 1
    movq xmm15, rdx
    pinsrq xmm15, r15, 1
    mov edx, -1
.Ltry_begin:
    call eh_churn
    nop
.Ltry_end:
    xor eax, eax
    jmp .Ldone
.Lcontinue:
    mov rax, rbx
    rol rax, 3
    xor rax, rbp
    rol rax, 3
    xor rax, rsi
    rol rax, 3
    xor rax, rdi
    rol rax, 3
    xor rax, r12
    rol rax, 3
    xor rax, r13
    rol rax, 3
    xor rax, r14
    rol rax, 3
    xor rax, r15
    movq rcx, xmm6
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm7
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm8
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm9
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm10
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm11
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm12
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm13
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm14
    rol rax, 5
    xor rax, rcx
    pshufd xmm0, xmm14, 0x4e
    movq rcx, xmm0
    rol rax, 5
    xor rax, rcx
    movq rcx, xmm15
    rol rax, 5
    xor rax, rcx
    pshufd xmm0, xmm15, 0x4e
    movq rcx, xmm0
    rol rax, 5
    xor rax, rcx
.Ldone:
    movaps xmm6, [rsp + 0x20]
    movaps xmm7, [rsp + 0x30]
    movaps xmm8, [rsp + 0x40]
    movaps xmm9, [rsp + 0x50]
    movaps xmm10, [rsp + 0x60]
    movaps xmm11, [rsp + 0x70]
    movaps xmm12, [rsp + 0x80]
    movaps xmm13, [rsp + 0x90]
    movaps xmm14, [rsp + 0xa0]
    movaps xmm15, [rsp + 0xb0]
    add rsp, 0xc8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    ret
    .seh_handlerdata
    .long 1
    .long .Ltry_begin@IMGREL
    .long .Ltry_end@IMGREL
    .long 1
    .long .Lcontinue@IMGREL
    .text
    .seh_endproc
