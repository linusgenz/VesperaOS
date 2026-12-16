// user_copy.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 01.06.26.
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
#ifndef VESPERAOS_USER_COPY_H
#define VESPERAOS_USER_COPY_H

#include <klib/result.h>
#include <uapi/vespera/limits.h>
#include <vespera/types.h>

namespace syscalls {

    // Upper bound of canonical user-space addresses (x86_64).
    static constexpr uptr USER_ADDR_MAX = 0x0000'7FFF'FFFF'FFFFull;

    // RAII buffer for a NULL-terminated user string array (e.g. argv/envp).
    struct UserStringArray {
        const char** ptrs = nullptr;
        char* blob = nullptr;
        usize count = 0;
        usize total_bytes = 0;

        UserStringArray() = default;
        ~UserStringArray();

        UserStringArray(const UserStringArray&) = delete;
        UserStringArray& operator=(const UserStringArray&) = delete;

        void reset();
    };

    // True if [addr, addr + len) lies completely within user space.
    [[nodiscard]] bool is_user_range(uptr addr, usize len);

    // Fault-safe user/kernel copies. Return false on invalid range or page fault.
    [[nodiscard]] bool copy_from_user(void* dst, const void* src, usize len);
    [[nodiscard]] bool copy_to_user(void* dst, const void* src, usize len);
    [[nodiscard]] bool copy_ptr_from_user(uptr* dst, const void* src);

    // Atomic 4-byte-aligned u32 access. Returns false if null, unaligned, out of range, or faulting.
    [[nodiscard]] bool get_user_u32(u32* out, const u32* src);
    [[nodiscard]] bool put_user_u32(u32* dst, u32 val);

    // Copies a NUL-terminated string (max_len includes NUL). Returns false if invalid, too long, or faulting.
    [[nodiscard]] bool copy_str_from_user(char* dst, const char* src, usize max_len);

    // Copies a NULL-terminated string array (argv/envp) in a single pass.
    // Errors: Fault (invalid pointer), TooBig (limit exceeded), NoMem (allocation failed).
    [[nodiscard]] VoidResult copy_argv_from_user(
        UserStringArray& out,
        const char** user_argv,
        usize max_count = EXEC_MAX_ARGS,
        usize max_str_len = EXEC_MAX_ARG_STRLEN,
        usize max_total_bytes = ARG_MAX
    );

}  // namespace syscalls

#endif  // VESPERAOS_USER_COPY_H
