// sys_stat.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 15.03.26.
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

#include <uapi/vespera/stat.h>
#include <filesystem/vfs.h>
#include <vespera/scheduling.h>
#include <vespera_errno.h>

#include <tty/tty_device.h>
#include <filesystem/vfs_node.h>

namespace syscalls::internal {

    i64 sys_stat(u64 arg0, u64 arg1, u64, u64, u64, u64) {
        const auto path = reinterpret_cast<const char*>(arg0);
        auto* out_buf = reinterpret_cast<stat*>(arg1);

        if (!path || !*path || !out_buf) return -EINVAL;

        char norm[PATH_MAX];
        SYSCALL_TRY_VOID(VFS::resolve_path(path, norm, sizeof(norm)));

        VfsNode* node = SYSCALL_TRY(VFS::open(norm));

        stat st{};
        auto res = VFS::stat(node, &st);
        VFS::close(node);

        if (res.is_err()) return res.to_errno();

        memcpy(out_buf, &st, sizeof(st));
        return SUCCESS_CODE;
    }

}  // namespace syscalls::internal