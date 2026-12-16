// sys_mount.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 20.03.26.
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

#include <filesystem/vfs.h>
#include <sys/user_copy.h>
#include <uapi/vespera/limits.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_mount(u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64, u64) {
        char source_buf[PATH_MAX];
        char target_buf[PATH_MAX];
        char fstype_buf[64];

        const char* source = nullptr;
        if (arg0 != 0) {
            if (!copy_str_from_user(source_buf, reinterpret_cast<const char*>(arg0), sizeof(source_buf))) {
                return -EFAULT;
            }
            source = source_buf;
        }

        if (!copy_str_from_user(target_buf, reinterpret_cast<const char*>(arg1), sizeof(target_buf))) {
            return -EFAULT;
        }

        const char* fstype = nullptr;
        if (arg2 != 0) {
            if (!copy_str_from_user(fstype_buf, reinterpret_cast<const char*>(arg2), sizeof(fstype_buf))) {
                return -EFAULT;
            }
            fstype = fstype_buf;
        }

        return VFS::mount(source, target_buf, fstype, arg3);
    }
}  // namespace syscalls::internal