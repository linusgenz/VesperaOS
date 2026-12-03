global syscall_entry
extern syscall_handler

section .text
bits 64

%define SAVED_USER_RSP   0x38
%define STACK_POINTER    0x18
%define TRAP_FRAME       144
%define USE_IRET_RETURN  0xE08

%define TF_R15           0x00
%define TF_R14           0x08
%define TF_R13           0x10
%define TF_R12           0x18
%define TF_R11           0x20
%define TF_R10           0x28
%define TF_R9            0x30
%define TF_R8            0x38
%define TF_RBP           0x40
%define TF_RDI           0x48
%define TF_RSI           0x50
%define TF_RDX           0x58
%define TF_RCX           0x60
%define TF_RBX           0x68
%define TF_RAX           0x70
%define TF_VECTOR        0x78
%define TF_ERROR         0x80
%define TF_RIP           0x88
%define TF_CS            0x90
%define TF_RFLAGS        0x98
%define TF_RSP           0xA0
%define TF_SS            0xA8
%define TF_FPU_STATE     0xB0

syscall_entry:
    swapgs
    cli

    mov qword [gs:16], r15
    mov r15, qword [gs:0]
    mov [r15 + SAVED_USER_RSP], rsp

    mov rsp, qword [r15 + STACK_POINTER]

    mov qword [r15 + TRAP_FRAME + TF_R14], r14
    mov r14, qword [gs:16]
    mov qword [r15 + TRAP_FRAME + TF_R15], r14
    mov qword [r15 + TRAP_FRAME + TF_R13], r13
    mov qword [r15 + TRAP_FRAME + TF_R12], r12
    mov qword [r15 + TRAP_FRAME + TF_R11], r11       ; user RFLAGS (saved by syscall)
    mov qword [r15 + TRAP_FRAME + TF_R10], r10
    mov qword [r15 + TRAP_FRAME + TF_R9],  r9
    mov qword [r15 + TRAP_FRAME + TF_R8],  r8
    mov qword [r15 + TRAP_FRAME + TF_RBP], rbp
    mov qword [r15 + TRAP_FRAME + TF_RDI], rdi
    mov qword [r15 + TRAP_FRAME + TF_RSI], rsi
    mov qword [r15 + TRAP_FRAME + TF_RDX], rdx
    mov qword [r15 + TRAP_FRAME + TF_RCX], rcx       ; user RIP (saved by syscall)
    mov qword [r15 + TRAP_FRAME + TF_RBX], rbx
    mov qword [r15 + TRAP_FRAME + TF_RAX], rax       ; syscall number

    mov qword [r15 + TRAP_FRAME + TF_VECTOR], 0
    mov qword [r15 + TRAP_FRAME + TF_ERROR],  0
    mov qword [r15 + TRAP_FRAME + TF_RIP],    rcx
    mov qword [r15 + TRAP_FRAME + TF_CS],     0x23
    mov qword [r15 + TRAP_FRAME + TF_RFLAGS], r11

    mov r14, qword [r15 + SAVED_USER_RSP]
    mov qword [r15 + TRAP_FRAME + TF_RSP],    r14
    mov qword [r15 + TRAP_FRAME + TF_SS],     0x1B
    mov qword [r15 + TRAP_FRAME + TF_FPU_STATE], 0

    ; Pass syscall arguments to syscall_handler(num, arg0, arg1, arg2, arg3, arg4, arg5)
    sub rsp, 8
    push qword [r15 + TRAP_FRAME + TF_R9]            ; arg5
    mov rdi, qword [r15 + TRAP_FRAME + TF_RAX]       ; num
    mov rsi, qword [r15 + TRAP_FRAME + TF_RDI]       ; arg0
    mov rdx, qword [r15 + TRAP_FRAME + TF_RSI]       ; arg1
    mov rcx, qword [r15 + TRAP_FRAME + TF_RDX]       ; arg2
    mov r8,  qword [r15 + TRAP_FRAME + TF_R10]       ; arg3
    mov r9,  qword [r15 + TRAP_FRAME + TF_R8]        ; arg4

    call syscall_handler

    add rsp, 16                                      ; remove arg5 + alignment padding
    mov [r15 + STACK_POINTER], rsp

    cmp qword [r15 + USE_IRET_RETURN], 0
    jne .return_via_iret

    ; Fast path: o64 sysret (rax holds syscall_handler return value)
    mov rbx, qword [r15 + TRAP_FRAME + TF_RBX]
    mov rdx, qword [r15 + TRAP_FRAME + TF_RDX]
    mov rbp, qword [r15 + TRAP_FRAME + TF_RBP]
    mov rsi, qword [r15 + TRAP_FRAME + TF_RSI]
    mov rdi, qword [r15 + TRAP_FRAME + TF_RDI]
    mov r8,  qword [r15 + TRAP_FRAME + TF_R8]
    mov r9,  qword [r15 + TRAP_FRAME + TF_R9]
    mov r10, qword [r15 + TRAP_FRAME + TF_R10]
    mov r12, qword [r15 + TRAP_FRAME + TF_R12]
    mov r13, qword [r15 + TRAP_FRAME + TF_R13]
    mov r14, qword [r15 + TRAP_FRAME + TF_R14]

    mov rcx, qword [r15 + TRAP_FRAME + TF_RIP]       ; user RIP
    mov r11, qword [r15 + TRAP_FRAME + TF_RFLAGS]    ; user RFLAGS
    or  r11, 0x200
    mov rsp, qword [r15 + TRAP_FRAME + TF_RSP]       ; user RSP
    mov r15, qword [r15 + TRAP_FRAME + TF_R15]

    swapgs
    o64 sysret

.return_via_iret:
    mov qword [r15 + USE_IRET_RETURN], 0

    ; Build iretq frame on kernel stack (STACK_POINTER already saved above)
    push qword 0x1B                                  ; SS
    push qword [r15 + TRAP_FRAME + TF_RSP]           ; RSP
    mov  rax, qword [r15 + TRAP_FRAME + TF_RFLAGS]
    or   rax, 0x200                                  ; ensure IF=1 in user mode
    push rax                                         ; RFLAGS
    push qword 0x23                                  ; CS
    push qword [r15 + TRAP_FRAME + TF_RIP]           ; RIP

    ; Restore all 16 GPRs from TrapFrame
    mov rax, qword [r15 + TRAP_FRAME + TF_RAX]
    mov rbx, qword [r15 + TRAP_FRAME + TF_RBX]
    mov rcx, qword [r15 + TRAP_FRAME + TF_RCX]
    mov rdx, qword [r15 + TRAP_FRAME + TF_RDX]
    mov rsi, qword [r15 + TRAP_FRAME + TF_RSI]
    mov rdi, qword [r15 + TRAP_FRAME + TF_RDI]
    mov rbp, qword [r15 + TRAP_FRAME + TF_RBP]
    mov r8,  qword [r15 + TRAP_FRAME + TF_R8]
    mov r9,  qword [r15 + TRAP_FRAME + TF_R9]
    mov r10, qword [r15 + TRAP_FRAME + TF_R10]
    mov r11, qword [r15 + TRAP_FRAME + TF_R11]
    mov r12, qword [r15 + TRAP_FRAME + TF_R12]
    mov r13, qword [r15 + TRAP_FRAME + TF_R13]
    mov r14, qword [r15 + TRAP_FRAME + TF_R14]
    mov r15, qword [r15 + TRAP_FRAME + TF_R15]

    swapgs
    iretq
