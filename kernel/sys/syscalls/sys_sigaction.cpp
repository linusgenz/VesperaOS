// sys_sigaction.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 22.03.26.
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

#include <sys/user_copy.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>
#include <vespera_errno.h>

namespace syscalls::internal {

    i64 sys_sigaction(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        Unit* u = kernel::scheduling::get_current_unit();
        const auto* user_act = reinterpret_cast<const sigaction*>(arg1);
        auto* user_oldact = reinterpret_cast<sigaction*>(arg2);

        sigaction kact{};
        const sigaction* kact_ptr = nullptr;
        if (user_act) {
            if (!copy_from_user(&kact, user_act, sizeof(kact))) return -EFAULT;
            kact_ptr = &kact;
        }

        sigaction koldact{};
        sigaction* koldact_ptr = user_oldact ? &koldact : nullptr;

        const i64 ret = signal_set_action(u, static_cast<i32>(arg0), kact_ptr, koldact_ptr);
        if (ret < 0) return ret;

        if (user_oldact && !copy_to_user(user_oldact, &koldact, sizeof(koldact))) {
            return -EFAULT;
        }
        return ret;
    }

} // namespace syscalls::internal