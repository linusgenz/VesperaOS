// sys_write.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.08.25.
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

#include <drivers/serial/serial.h>
#include <sys/handle_resolution.h>
#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/handles.h>
#include <vespera/log.h>
#include <vespera/types.h>
#include <vespera/writable.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_write(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const HandleId hid = arg0;
        const auto buf = reinterpret_cast<const void*>(arg1);
        const usize count = arg2;

        if (!buf || count == 0) {
            return 0;
        }

        if (hid == HANDLE_STDOUT || hid == HANDLE_STDERR) {
            serial::write(buf, count);
            Log::print_dbc(buf, count);
        }

        const auto rh = SYSCALL_TRY(resolve_handle(hid, /*type_mask=*/0, CAP_WRITE));

        Writable* writable = rh.writable();
        if (!writable) {
            return -EBADH;
        }

        return writable->write(buf, count);
    }
} // namespace syscalls::internal
