global _start
extern start_main
extern init_environ
extern __stdio_init
extern exit

%define HANDLE_TYPE_DEVICE 0x7000000000000000
%define HANDLE_STDIN        (HANDLE_TYPE_DEVICE | 0)
%define HANDLE_STDOUT       (HANDLE_TYPE_DEVICE | 1)
%define HANDLE_STDERR       (HANDLE_TYPE_DEVICE | 2)

section .text

_start:
    xor rbp, rbp            ; ABI: mark deepest stack frame
    and rsp, -16            ; ensure 16-byte stack alignment

    push rdi
    push rsi
    push rdx
    sub rsp, 8              ; keep 16-byte alignment (3 pushes + 8 = 32 bytes)

    mov rdi, rdx            ; rdx = envp
    call init_environ wrt ..plt

    mov rdi, HANDLE_STDIN
    mov rsi, HANDLE_STDOUT
    mov rdx, HANDLE_STDERR
    call __stdio_init wrt ..plt

    add rsp, 8
    pop rdx
    pop rsi
    pop rdi

    call start_main

    mov  rdi, rax            ; return code
    call exit wrt ..plt

    jmp $

section .note.GNU-stack noalloc noexec nowrite progbits