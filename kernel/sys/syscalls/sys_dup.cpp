// sys_dup.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 24.06.26.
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

#include <vespera/realm/handles.h>
#include <vespera_errno.h>

namespace syscalls::internal {

    // sys_dup(old_hid) → new_hid
    i64 sys_dup(u64 arg0, u64, u64, u64, u64, u64) {
        const auto res = SYSCALL_TRY(kernel::realm::handles::duplicate_in_current(arg0));
        return static_cast<i64>(res);
    }

    // sys_dup2(old_hid, new_hid) → new_hid
    i64 sys_dup2(u64 arg0, u64 arg1, u64, u64, u64, u64) {
        const auto res = SYSCALL_TRY(kernel::realm::handles::duplicate_at_in_current(arg0, arg1));
        return static_cast<i64>(res);
    }

    i64 sys_dup3(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        (void)arg2;
        if (arg0 == arg1) return -EINVAL;
        const auto res = SYSCALL_TRY(kernel::realm::handles::duplicate_at_in_current(arg0, arg1));
        return static_cast<i64>(res);
    }

}  // namespace syscalls::internal
