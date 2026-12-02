// sys_fchdir.cpp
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

#include <filesystem/vfs_handle.h>
#include <filesystem/vfs_node.h>
#include <security/permission.h>
#include <sys/handle_resolution.h>
#include <uapi/vespera/handles.h>
#include <vespera/scheduling.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_fchdir(u64 arg0, u64, u64, u64, u64, u64) {
        const auto hid = static_cast<HandleId>(arg0);

        const auto rh = SYSCALL_TRY(resolve_handle(hid));
        if (rh.type() != HANDLE_TYPE_DIRECTORY) {
            return -ENOTDIR;
        }

        const auto* vh = rh.resource_as<VfsHandle>();
        if (!vh || !vh->node || !vh->context) {
            return -EBADH;
        }

        if (vh->node->type != VfsNodeType::Directory) {
            return -ENOTDIR;
        }

        if (vh->context->path[0] == '\0') {
            return -EBADH;
        }

        const auto cred = SYSCALL_TRY(kernel::security::current_credentials());
        if (const int err = kernel::security::vfs_check_exec(vh->node, cred); err != 0) {
            return err;
        }

        if (!kernel::scheduling::set_current_cwd(vh->context->path)) {
            return -ESRCH;
        }

        return SUCCESS_CODE;
    }
}  // namespace syscalls::internal
