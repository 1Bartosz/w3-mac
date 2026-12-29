# int guarded(void (*f)(u32), u32 code): a frame of the exe with a language handler of its own (two.c)
    .intel_syntax noprefix
    .text
    .globl guarded
    .seh_proc guarded
    .seh_handler frame_handler, @except
guarded:
    sub rsp, 40
    .seh_stackalloc 40
    .seh_endprologue
    mov rax, rcx
    mov ecx, edx
    call rax
    mov eax, 77
    add rsp, 40
    ret
    .seh_handlerdata
    .text
    .seh_endproc
