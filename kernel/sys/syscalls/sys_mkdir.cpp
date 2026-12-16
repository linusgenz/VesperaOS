// mkdir.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 02.08.25.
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
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_mkdir(u64 arg0, u64 arg1, u64, u64, u64, u64) {
        char path[PATH_MAX];
        if (!copy_str_from_user(path, reinterpret_cast<const char*>(arg0), sizeof(path))) return -EFAULT;
        if (path[0] == '\0') return -EINVAL;
        const auto mode = static_cast<mode_t>(arg1);

        char norm[PATH_MAX];
        SYSCALL_TRY_VOID(VFS::resolve_path(path, norm, sizeof(norm)));

        SYSCALL_TRY_VOID(VFS::mkdir(norm, mode));
        return SUCCESS_CODE;
    }

}  // namespace syscalls::internal