// sys_itimer.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 06.12.26.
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

#include <uapi/vespera/time.h>
#include <vespera/scheduling.h>
#include <vespera/time/itimer.h>
#include <vespera/types.h>
#include <vespera_errno.h>

#include "sys/user_copy.h"

namespace syscalls::internal {

    i64 sys_getitimer(u64 arg0, u64 arg1, u64, u64, u64, u64) {
        const int which = static_cast<int>(arg0);
        auto* user_curr = reinterpret_cast<itimerval_t*>(arg1);

        if (!user_curr || !syscalls::is_user_range(arg1, sizeof(itimerval_t))) {
            return -EFAULT;
        }

        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return -ESRCH;

        itimerval_t curr{};
        const i64 ret = kernel::time::itimer::get(realm, which, &curr);
        if (ret < 0) return ret;

        if (!syscalls::copy_to_user(user_curr, &curr, sizeof(itimerval_t))) {
            return -EFAULT;
        }

        return 0;
    }

    i64 sys_setitimer(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const int which = static_cast<int>(arg0);
        const auto* user_new = reinterpret_cast<const itimerval_t*>(arg1);
        auto* user_old = reinterpret_cast<itimerval_t*>(arg2);

        if (!user_new) return -EFAULT;

        if (user_old && !syscalls::is_user_range(arg2, sizeof(itimerval_t))) {
            return -EFAULT;
        }

        itimerval_t new_val{};
        if (!syscalls::copy_from_user(&new_val, user_new, sizeof(itimerval_t))) {
            return -EFAULT;
        }

        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return -ESRCH;

        itimerval_t old_val{};
        const i64 ret = kernel::time::itimer::set(realm, which, new_val, user_old ? &old_val : nullptr);
        if (ret < 0) return ret;

        if (user_old && !syscalls::copy_to_user(user_old, &old_val, sizeof(itimerval_t))) {
            return -EFAULT;
        }

        return 0;
    }

}  // namespace syscalls::internal
