// sys_channel_send.cpp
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
        constexpr usize MAX_CHAN_SEND = 4 * 1024 * 1024;
    }  // namespace

    i64 sys_channel_send(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        const auto hid = arg0;
        const auto* user_data = reinterpret_cast<const void*>(arg1);
        const auto len = arg2;

        if (len == 0) return 0;
        if (!user_data || !is_user_range(arg1, len)) return -EFAULT;
        if (len > MAX_CHAN_SEND) return -EMSGSIZE;

        const auto rh = SYSCALL_TRY(resolve_handle(hid, HANDLE_TYPE_CHANNEL, CAP_WRITE));

        auto* ep = rh.resource_as<ChannelEndpoint>();
        if (!ep) return -EINVAL;

        Channel* ch = ep->channel;
        if (!ch) return -EINVAL;

        u8 stack_buf[INLINE_CHAN_BUF_SIZE];
        u8* heap_buf = nullptr;
        u8* kbuf = stack_buf;

        if (len > sizeof(stack_buf)) {
            heap_buf = static_cast<u8*>(kernel::memory::malloc(len));
            if (!heap_buf) return -ENOMEM;
            kbuf = heap_buf;
        }

        if (!copy_from_user(kbuf, user_data, len)) {
            if (heap_buf) kernel::memory::free(heap_buf);
            return -EFAULT;
        }

        const int res = ch->send(kbuf, len);
        if (heap_buf) kernel::memory::free(heap_buf);
        if (res < 0) return -EAGAIN;

        return res;  // bytes written
    }
}  // namespace syscalls::internal
