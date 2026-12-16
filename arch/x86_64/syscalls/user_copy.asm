; user_copy.asm — Fault-safe user/kernel copy primitives with .ex_table fixups
;
; VesperaOS - operating system for the x86_64 architecture
;
; Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
;
; This file is part of VesperaOS.
;
; VesperaOS is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
; GNU General Public License for more details.
;
; You should have received a copy of the GNU General Public License
; along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.

bits 64
section .text

; ---------------------------------------------------------------------------
; usize arch_copy_user_raw(void* dst [rdi], const void* src [rsi], usize len [rdx])
;
; Returns 0 on full copy, or the non-zero count of uncopied bytes if a page
; fault occurred on a registered faulting instruction.
; ---------------------------------------------------------------------------
global arch_copy_user_raw
arch_copy_user_raw:
    cld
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
    xor eax, eax
    ret
.fault_qwords:
    shl rcx, 3
    and rdx, 7
    add rcx, rdx
    mov rax, rcx
    ret
.fault_bytes:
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
    mov byte [rdi + rdx - 1], 0
.too_long_empty:
    mov rax, -2
    ret
.found_nul:
    mov rax, rcx
    ret
.fault:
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
.load_u32:
    mov eax, dword [rdi]
    mov dword [rsi], eax
    mov eax, 1
    ret
.fault:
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
.store_u32:
    mov dword [rdi], esi
    mov eax, 1
    ret
.fault:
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
