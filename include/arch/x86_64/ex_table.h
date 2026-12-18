// ex_table.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// This file is part of VesperaOS.
//
// VesperaOS is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// VesperaOS is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.

#ifndef VESPERAOS_ARCH_X86_64_EX_TABLE_H
#define VESPERAOS_ARCH_X86_64_EX_TABLE_H

#include <vespera/types.h>

namespace arch::x86_64::ex_table {
    struct Entry {
        uptr fault_rip{0u};
        uptr fixup_rip{0u};
    };

    static_assert(sizeof(Entry) == 16, "ExTable Entry must be 16 bytes");
} // namespace arch::x86_64::ex_table

extern "C" {
extern const arch::x86_64::ex_table::Entry __start_ex_table[];
extern const arch::x86_64::ex_table::Entry __stop_ex_table[];

// Fault-safe user-space copy primitives (.ex_table). Caller must validate address ranges.

// Returns 0 on success, or count of uncopied bytes on page fault.
usize arch_copy_user_raw(void* dst, const void* src, usize len);

// Returns length (excl. NUL), -1 on page fault, or -2 if truncated (always NUL-terminated).
i64 arch_copy_str_from_user_raw(char* dst, const char* src, usize max_len);

// Atomic 4-byte-aligned u32 access. Returns false on page fault.
bool arch_get_user_u32(const u32* src, u32* out);
bool arch_put_user_u32(u32* dst, u32 val);

// Fault-safe FPU/SSE/AVX state restore primitives (.ex_table). Return false on #GP.
bool arch_xrstor64_safe(const void* area, u64 mask);
bool arch_fxrstor64_safe(const void* area);
}

namespace arch::x86_64::ex_table {
    [[nodiscard]] inline uptr lookup(const uptr fault_rip) noexcept {
        for (const Entry* it = __start_ex_table; it < __stop_ex_table; ++it) {
            if (it->fault_rip == fault_rip) {
                return it->fixup_rip;
            }
        }
        return 0u;
    }
} // namespace arch::x86_64::ex_table

#endif  // VESPERAOS_ARCH_X86_64_EX_TABLE_H