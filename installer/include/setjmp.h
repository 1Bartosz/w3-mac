#pragma once
typedef int jmp_buf[(14 + 8 + 2) * 2];  // arm64 macOS
int _setjmp(jmp_buf) __attribute__((returns_twice));
void _longjmp(jmp_buf, int) __attribute__((noreturn));
