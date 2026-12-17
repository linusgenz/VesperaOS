; user_copy.asm — Fault-safe user/kernel copy primitives with .ex_table fixups & SMAP
;
; VesperaOS - operating system for the x86_64 architecture
;
; Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
;
; This file is part of VesperaOS.
;
; VesperaOS is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.

bits 64
section .text

extern g_cpu_smap_enabled

%macro SMAP_STAC 0
    cmp byte [rel g_cpu_smap_enabled], 0
    jz %%no_smap
    stac
%%no_smap:
%endmacro

%macro SMAP_CLAC 0
    cmp byte [rel g_cpu_smap_enabled], 0
    jz %%no_smap
    clac
%%no_smap:
%endmacro

; ---------------------------------------------------------------------------
; usize arch_copy_user_raw(void* dst [rdi], const void* src [rsi], usize len [rdx])
;
; Returns 0 on full copy, or the non-zero count of uncopied bytes if a page
; fault occurred on a registered faulting instruction.
; ---------------------------------------------------------------------------
global arch_copy_user_raw
arch_copy_user_raw:
    cld
    SMAP_STAC
    mov rcx, rdx
    shr rcx, 3
    jz .tail
.copy_qwords:
    rep movsq
.tail:
    mov rcx, rdx
    and rcx, 7
    jz .done
.copy_bytes:
    rep movsb
.done:
    SMAP_CLAC
    xor eax, eax
    ret
.fault_qwords:
    SMAP_CLAC
    shl rcx, 3
    and rdx, 7
    add rcx, rdx
    mov rax, rcx
    ret
.fault_bytes:
    SMAP_CLAC
    mov rax, rcx
    ret

; ---------------------------------------------------------------------------
; i64 arch_copy_str_from_user_raw(char* dst [rdi], const char* src [rsi], usize max_len [rdx])
;
; Returns:
;   >= 0 : string length excluding NUL terminator (dst is NUL-terminated)
;   -1   : page fault reading from src (dst[0] = '\0' when max_len > 0)
;   -2   : string did not terminate within max_len bytes (dst[max_len - 1] = '\0')
; ---------------------------------------------------------------------------
global arch_copy_str_from_user_raw
arch_copy_str_from_user_raw:
    test rdx, rdx
    jz .too_long_empty
    SMAP_STAC
    xor ecx, ecx
.loop:
.load_byte:
    mov al, byte [rsi + rcx]
    mov byte [rdi + rcx], al
    test al, al
    jz .found_nul
    inc rcx
    cmp rcx, rdx
    jb .loop
    SMAP_CLAC
    mov byte [rdi + rdx - 1], 0
.too_long_empty:
    mov rax, -2
    ret
.found_nul:
    SMAP_CLAC
    mov rax, rcx
    ret
.fault:
    SMAP_CLAC
    mov byte [rdi], 0
    mov rax, -1
    ret

; ---------------------------------------------------------------------------
; bool arch_get_user_u32(const u32* src [rdi], u32* out [rsi])
;
; Atomically loads a 4-byte-aligned u32 from user space.
; Returns 1 (true) on success, 0 (false) on page fault.
; ---------------------------------------------------------------------------
global arch_get_user_u32
arch_get_user_u32:
    SMAP_STAC
.load_u32:
    mov eax, dword [rdi]
    SMAP_CLAC
    mov dword [rsi], eax
    mov eax, 1
    ret
.fault:
    SMAP_CLAC
    mov dword [rsi], 0
    xor eax, eax
    ret

; ---------------------------------------------------------------------------
; bool arch_put_user_u32(u32* dst [rdi], u32 val [esi])
;
; Atomically stores a 4-byte-aligned u32 to user space.
; Returns 1 (true) on success, 0 (false) on page fault.
; ---------------------------------------------------------------------------
global arch_put_user_u32
arch_put_user_u32:
    SMAP_STAC
.store_u32:
    mov dword [rdi], esi
    SMAP_CLAC
    mov eax, 1
    ret
.fault:
    SMAP_CLAC
    xor eax, eax
    ret

; ---------------------------------------------------------------------------
; Exception fixup table (.ex_table) — read-only, consumed by page_fault_handler
; ---------------------------------------------------------------------------
section .ex_table progbits alloc noexec nowrite align=8
    dq arch_copy_user_raw.copy_qwords,          arch_copy_user_raw.fault_qwords
    dq arch_copy_user_raw.copy_bytes,           arch_copy_user_raw.fault_bytes
    dq arch_copy_str_from_user_raw.load_byte,   arch_copy_str_from_user_raw.fault
    dq arch_get_user_u32.load_u32,              arch_get_user_u32.fault
    dq arch_put_user_u32.store_u32,             arch_put_user_u32.fault

section .note.GNU-stack noalloc noexec nowrite progbits
