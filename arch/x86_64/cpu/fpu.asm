; fpu.asm - Fault-safe FPU/SSE/AVX state restore primitives (.ex_table)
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

; ---------------------------------------------------------------------------
; bool arch_xrstor64_safe(const void* area [rdi], u64 mask [rsi])
;
; Restores FPU/SSE/AVX state via xrstor64. Returns 1 (true) on success,
; or 0 (false) if a #GP occurred.
; ---------------------------------------------------------------------------
global arch_xrstor64_safe
arch_xrstor64_safe:
    mov     eax, esi
    mov     rdx, rsi
    shr     rdx, 32
.do_xrstor:
    xrstor64 [rdi]
    mov     eax, 1
    ret
.fault:
    xor     eax, eax
    ret

; ---------------------------------------------------------------------------
; bool arch_fxrstor64_safe(const void* area [rdi])
;
; Restores FPU/SSE state via fxrstor64. Returns 1 (true) on success,
; or 0 (false) if a #GP occurred.
; ---------------------------------------------------------------------------
global arch_fxrstor64_safe
arch_fxrstor64_safe:
.do_fxrstor:
    fxrstor64 [rdi]
    mov     eax, 1
    ret
.fault:
    xor     eax, eax
    ret

; ---------------------------------------------------------------------------
; Exception fixup table (.ex_table) — read-only, consumed by gp_fault_handler
; ---------------------------------------------------------------------------
section .ex_table progbits alloc noexec nowrite align=8
    dq arch_xrstor64_safe.do_xrstor,  arch_xrstor64_safe.fault
    dq arch_fxrstor64_safe.do_fxrstor, arch_fxrstor64_safe.fault

section .note.GNU-stack noalloc noexec nowrite progbits
