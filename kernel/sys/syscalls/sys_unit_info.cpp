// sys_unit_info.cpp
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

#include <sys/user_copy.h>
#include <uapi/vespera/dev/unit_info.h>
#include <units/unit.h>
#include <vespera/scheduling.h>
#include <vespera/types.h>
#include <vespera/unit/unit_manager.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_unit_info(const u64 arg0, const u64 arg1, u64, u64, u64, u64) {
        const Unit* caller = kernel::scheduling::get_current_unit();
        if (!caller) {
            return -ESRCH;
        }

        if (arg1 == 0 || !syscalls::is_user_range(arg1, sizeof(unit_info_t))) {
            return -EFAULT;
        }

        const UnitId target_id = (arg0 == 0) ? caller->id : arg0;

        unit_info_t info{};
        const Result<usize> res = UnitManager::get_info(target_id, caller->rid, &info, sizeof(info));
        if (res.is_err()) {
            return res.to_errno();
        }

        if (!syscalls::copy_to_user(reinterpret_cast<void*>(arg1), &info, sizeof(info))) {
            return -EFAULT;
        }

        return 0;
    }
} // namespace syscalls::internal
