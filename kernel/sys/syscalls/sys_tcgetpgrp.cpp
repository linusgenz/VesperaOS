// sys_tcgetpgrp.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 23.04.26.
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

#include <filesystem/devfs.h>
#include <uapi/vespera/handles.h>
#include <vespera/tty/tty_device.h>
#include <vespera_errno.h>
#include "../handle_resolution.h"
#include "filesystem/vfs_handle.h"

namespace syscalls::internal {
    i64 sys_tcgetpgrp(u64 arg0, u64, u64, u64, u64, u64) {
        const auto rh = SYSCALL_TRY(resolve_handle(arg0, HANDLE_TYPE_DEVICE));

        auto* vfs_handle = rh.resource_as<VfsHandle>();
        if (!vfs_handle || !vfs_handle->node) return -EBADH;

        const auto* entry = static_cast<DevfsEntry*>(vfs_handle->node->internal_data);
        if (!entry || !entry->device || !entry->device->chardev) return -EBADH;

        CharDevice* dev = entry->device->chardev;

        const TtyDevice* tty = dev->as_tty();
        if (!tty) return -ENOTTY;

        return static_cast<i64>(tty->get_fg_pgid());
    }
}  // namespace syscalls::internal
