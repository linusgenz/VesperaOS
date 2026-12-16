// sys_ioctl.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 21.09.25.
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

#include <sys/handle_resolution.h>
#include <sys/user_copy.h>
#include <uapi/vespera/capabilities.h>
#include <vespera/ioctlable.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_ioctl(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const HandleId hid = arg0;
        const auto req = static_cast<u32>(arg1);

        if (arg2 > USER_ADDR_MAX) return -EFAULT;

        const auto arg = reinterpret_cast<void*>(arg2);

        const auto rh = SYSCALL_TRY(resolve_handle(hid, /*type_mask=*/0, CAP_DEVICE_ACCESS));

        Ioctlable* ioctlable = rh.ioctlable();
        if (!ioctlable) {
            return -EBADH;
        }

        return ioctlable->ioctl(req, arg);
    }
}  // namespace syscalls::internal
