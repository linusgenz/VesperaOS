// sys_read.cpp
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

#include <sys/handle_resolution.h>
#include <sys/user_copy.h>
#include <uapi/vespera/capabilities.h>
#include <vespera/mm/memory.h>
#include <vespera/readable.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    namespace {
        constexpr usize INLINE_READ_BUF_SIZE = 4096;
        constexpr usize MAX_READ_CHUNK = 4 * 1024 * 1024;
    }  // namespace

    i64 sys_read(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const HandleId hid = arg0;
        auto* user_buf = reinterpret_cast<void*>(arg1);
        const usize count = arg2;

        if (!user_buf || count == 0) {
            return -EINVAL;
        }

        if (!is_user_range(arg1, count)) {
            return -EFAULT;
        }

        const auto rh = SYSCALL_TRY(resolve_handle(hid, /*type_mask=*/0, CAP_READ));

        Readable* readable = rh.readable();
        if (!readable) {
            return -EBADH;
        }

        const usize to_read = (count > MAX_READ_CHUNK) ? MAX_READ_CHUNK : count;

        u8 stack_buf[INLINE_READ_BUF_SIZE];
        u8* heap_buf = nullptr;
        u8* kbuf = stack_buf;

        if (to_read > sizeof(stack_buf)) {
            heap_buf = static_cast<u8*>(kernel::memory::malloc(to_read));
            if (!heap_buf) return -ENOMEM;
            kbuf = heap_buf;
        }

        i64 n = readable->read(kbuf, to_read);
        if (n > 0) {
            if (!copy_to_user(user_buf, kbuf, static_cast<usize>(n))) {
                n = -EFAULT;
            }
        }

        if (heap_buf) kernel::memory::free(heap_buf);
        return n;
    }
} // namespace syscalls::internal
