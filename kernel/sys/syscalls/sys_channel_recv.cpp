// sys_channel_recv.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.10.25.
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
#include <uapi/vespera/handles.h>
#include <vespera/ipc/channel.h>
#include <vespera/mm/memory.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    namespace {
        constexpr usize INLINE_CHAN_BUF_SIZE = 4096;
        constexpr usize MAX_CHAN_RECV = 4 * 1024 * 1024;
    }  // namespace

    i64 sys_channel_recv(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const auto hid = arg0;
        auto* user_buf = reinterpret_cast<void*>(arg1);
        const auto len = arg2;

        if (len == 0) return 0;
        if (!user_buf || !is_user_range(arg1, len)) return -EFAULT;

        const auto rh = SYSCALL_TRY(resolve_handle(hid, HANDLE_TYPE_CHANNEL, CAP_READ));

        auto* ep = rh.resource_as<ChannelEndpoint>();
        if (!ep) return -EINVAL;

        Channel* ch = ep->channel;
        if (!ch) return -EINVAL;

        const usize to_recv = (len > MAX_CHAN_RECV) ? MAX_CHAN_RECV : len;

        u8 stack_buf[INLINE_CHAN_BUF_SIZE];
        u8* heap_buf = nullptr;
        u8* kbuf = stack_buf;

        if (to_recv > sizeof(stack_buf)) {
            heap_buf = static_cast<u8*>(kernel::memory::malloc(to_recv));
            if (!heap_buf) return -ENOMEM;
            kbuf = heap_buf;
        }

        const int res = ch->recv(kbuf, to_recv);
        i64 ret = (res < 0) ? -EAGAIN : res;
        if (ret > 0 && !copy_to_user(user_buf, kbuf, static_cast<usize>(ret))) {
            ret = -EFAULT;
        }

        if (heap_buf) kernel::memory::free(heap_buf);
        return ret;
    }
} // namespace syscalls::internal
