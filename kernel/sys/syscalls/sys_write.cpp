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
#include <sys/user_copy.h>
#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/handles.h>
#include <vespera/log.h>
#include <vespera/mm/memory.h>
#include <vespera/types.h>
#include <vespera/writable.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    namespace {
        constexpr usize INLINE_WRITE_BUF_SIZE = 4096;
        constexpr usize MAX_WRITE_CHUNK = 4 * 1024 * 1024;
    }  // namespace

    i64 sys_write(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const HandleId hid = arg0;
        const auto* user_buf = reinterpret_cast<const void*>(arg1);
        const usize count = arg2;

        if (count == 0) {
            return 0;
        }
        if (!user_buf || !is_user_range(arg1, count)) {
            return -EFAULT;
        }

        const auto rh = SYSCALL_TRY(resolve_handle(hid, /*type_mask=*/0, CAP_WRITE));

        Writable* writable = rh.writable();
        if (!writable) {
            return -EBADH;
        }

        const usize to_write = (count > MAX_WRITE_CHUNK) ? MAX_WRITE_CHUNK : count;

        u8 stack_buf[INLINE_WRITE_BUF_SIZE];
        u8* heap_buf = nullptr;
        u8* kbuf = stack_buf;

        if (to_write > sizeof(stack_buf)) {
            heap_buf = static_cast<u8*>(kernel::memory::malloc(to_write));
            if (!heap_buf) return -ENOMEM;
            kbuf = heap_buf;
        }

        if (!copy_from_user(kbuf, user_buf, to_write)) {
            if (heap_buf) kernel::memory::free(heap_buf);
            return -EFAULT;
        }

#ifndef NDEBUG
        if (hid == HANDLE_STDOUT || hid == HANDLE_STDERR) {
            serial::write(kbuf, to_write);
            Log::print_dbc(kbuf, to_write);
        }
#endif

        const i64 n = writable->write(kbuf, to_write);
        if (heap_buf) kernel::memory::free(heap_buf);
        return n;
    }
} // namespace syscalls::internal
