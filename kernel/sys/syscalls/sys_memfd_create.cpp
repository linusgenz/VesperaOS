// sys_memfd_create.cpp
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

#include <vespera/mm/shm.h>
#include <vespera/scheduling.h>
#include <vespera_errno.h>

#include "../user_copy.h"

namespace syscalls::internal {

    i64 sys_memfd_create(u64 arg0, u64 arg1, u64, u64, u64, u64) {
        if (!arg0) return -EFAULT;

        // Linux limits memfd names to 249 bytes (NAME_MAX - strlen("memfd:")).
        constexpr usize prefix_len = sizeof("memfd:") - 1;
        char name[NAME_MAX - prefix_len + 1];
        if (!copy_str_from_user(name, reinterpret_cast<const char*>(arg0), sizeof(name))) {
            return -EFAULT;
        }

        return kernel::shm::memfd_create(
            name, static_cast<u32>(arg1), kernel::scheduling::get_current_realm()
        );
    }

}  // namespace syscalls::internal