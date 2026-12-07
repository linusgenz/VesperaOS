// sys_wait.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 23.09.25.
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

#include <uapi/vespera/wait.h>
#include <vespera/realm/realm_ops.h>
#include <vespera_errno.h>

#include "sys/user_copy.h"

namespace syscalls::internal {
    i64 sys_wait(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const i64 pid = static_cast<i64>(arg0);
        auto* user_status = reinterpret_cast<int*>(arg1);
        const u32 options = static_cast<u32>(arg2);

        constexpr u32 VALID_OPTIONS = WNOHANG | WUNTRACED | WCONTINUED;
        if (options & ~VALID_OPTIONS) {
            return -EINVAL;
        }

        if (user_status && !syscalls::is_user_range(arg1, sizeof(int))) {
            return -EFAULT;
        }

        const auto result = kernel::realm::wait(pid, options);
        if (result.is_err()) {
            return result.to_errno();
        }

        const auto [ready, reaped_id, exit_code] = result.unwrap();
        if (!ready) {
            return 0;
        }

        if (user_status && !syscalls::copy_to_user(user_status, &exit_code, sizeof(int))) {
            return -EFAULT;
        }

        return static_cast<i64>(reaped_id);
    }
} // namespace syscalls::internal
