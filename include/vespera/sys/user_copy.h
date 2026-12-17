// user_copy.h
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

#ifndef VESPERAOS_VESPERA_SYS_USER_COPY_H
#define VESPERAOS_VESPERA_SYS_USER_COPY_H

#include <klib/result.h>
#include <uapi/vespera/limits.h>
#include <vespera/types.h>

namespace syscalls {

    // Upper bound of the canonical user-space virtual address range (x86_64).
    static constexpr uptr USER_ADDR_MAX = 0x0000'7FFF'FFFF'FFFFull;

    // RAII owner for a NULL-terminated array of strings copied from user space
    // into a compact heap buffer (used for argv / envp).
    struct UserStringArray {
        const char** ptrs{nullptr};
        char* blob{nullptr};
        usize count{0u};
        usize total_bytes{0u};

        UserStringArray() = default;
        ~UserStringArray();

        UserStringArray(const UserStringArray&) = delete;
        UserStringArray& operator=(const UserStringArray&) = delete;

        void reset();
    };

    // Returns true if the entire range [addr, addr+len) lies within user space.
    [[nodiscard]] bool is_user_range(uptr addr, usize len);

    // Copies `len` bytes from the user-space address `src` into the kernel
    // buffer `dst`. Returns false if `src` is not a valid user-space address
    // or if the range faults during access.
    [[nodiscard]] bool copy_from_user(void* dst, const void* src, usize len);

    // Copies `len` bytes from kernel buffer `src` to user-space address `dst`.
    // Returns false if `dst` is not a valid user-space address or faults.
    [[nodiscard]] bool copy_to_user(void* dst, const void* src, usize len);

    // Reads a single pointer-sized value from user space.
    [[nodiscard]] bool copy_ptr_from_user(uptr* dst, const void* src);

    // Atomically reads/writes a 4-byte-aligned u32 from/to user space.
    [[nodiscard]] bool get_user_u32(u32* out, const u32* src);
    [[nodiscard]] bool put_user_u32(u32* dst, u32 val);

    // Copies a null-terminated string from the user-space address `src` into
    // the kernel buffer `dst` (capacity `max_len` including the null terminator).
    [[nodiscard]] bool copy_str_from_user(char* dst, const char* src, usize max_len);

    // Copies a null-terminated array of string pointers (argv / envp style)
    // from user space into `out` in a single pass.
    [[nodiscard]] VoidResult copy_argv_from_user(
        UserStringArray& out,
        const char** user_argv,
        usize max_count = EXEC_MAX_ARGS,
        usize max_str_len = EXEC_MAX_ARG_STRLEN,
        usize max_total_bytes = ARG_MAX
    );

}  // namespace syscalls

#endif  // VESPERAOS_VESPERA_SYS_USER_COPY_H
