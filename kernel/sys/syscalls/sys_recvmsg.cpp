// sys_recvmsg.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 22.09.26.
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
#include <vespera/ipc/socket_handle.h>
#include <vespera/mm/memory.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    namespace {
        constexpr usize MAX_RECVMSG_IOV = 1024;
        constexpr usize MAX_RECVMSG_CTRL = 4096;
        constexpr usize MAX_RECVMSG_PAYLOAD = 4 * 1024 * 1024;
        constexpr usize INLINE_IOV_CAP = 16;
        constexpr usize INLINE_PAYLOAD_CAP = 4096;
    }  // namespace

    i64 sys_recvmsg(const u64 arg0, const u64 arg1, const u64 arg2, u64, u64, u64) {
        const HandleId hid = arg0;
        auto* user_msg = reinterpret_cast<msghdr*>(arg1);
        const auto flags = static_cast<unsigned>(arg2);
        if (!user_msg) return -EFAULT;

        msghdr umsg{};
        if (!copy_from_user(&umsg, user_msg, sizeof(umsg))) return -EFAULT;

        if (umsg.msg_iovlen > MAX_RECVMSG_IOV) return -EMSGSIZE;

        const auto rh = SYSCALL_TRY(resolve_handle(hid, HANDLE_TYPE_SOCKET, CAP_READ));
        auto* handle = rh.resource_as<SocketHandle>();
        if (!handle) return -EBADH;
        if (handle->state != SocketState::CONNECTED || !handle->endpoint) return -ENOTCONN;

        const Realm* self = kernel::scheduling::get_current_realm();
        if (!self) return -ESRCH;

        iovec inline_iovs[INLINE_IOV_CAP]{};
        iovec* heap_iovs = nullptr;
        iovec* kiovs = inline_iovs;

        if (umsg.msg_iovlen > 0) {
            if (!umsg.msg_iov) return -EFAULT;
            if (umsg.msg_iovlen > INLINE_IOV_CAP) {
                heap_iovs = static_cast<iovec*>(kernel::memory::malloc(umsg.msg_iovlen * sizeof(iovec)));
                if (!heap_iovs) return -ENOMEM;
                kiovs = heap_iovs;
            }
            if (!copy_from_user(kiovs, umsg.msg_iov, umsg.msg_iovlen * sizeof(iovec))) {
                if (heap_iovs) kernel::memory::free(heap_iovs);
                return -EFAULT;
            }
        }

        usize total_cap = 0;
        for (usize i = 0; i < umsg.msg_iovlen; ++i) {
            if (kiovs[i].iov_len > 0 && !is_user_range(reinterpret_cast<uptr>(kiovs[i].iov_base), kiovs[i].iov_len)) {
                if (heap_iovs) kernel::memory::free(heap_iovs);
                return -EFAULT;
            }
            const usize room = MAX_RECVMSG_PAYLOAD - total_cap;
            total_cap += (kiovs[i].iov_len < room) ? kiovs[i].iov_len : room;
        }

        const usize ctrl_cap = (umsg.msg_control && umsg.msg_controllen > 0)
                                   ? ((umsg.msg_controllen > MAX_RECVMSG_CTRL) ? MAX_RECVMSG_CTRL : umsg.msg_controllen)
                                   : 0u;
        if (ctrl_cap > 0 && !is_user_range(reinterpret_cast<uptr>(umsg.msg_control), ctrl_cap)) {
            if (heap_iovs) kernel::memory::free(heap_iovs);
            return -EFAULT;
        }

        u8 inline_payload[INLINE_PAYLOAD_CAP];
        u8* heap_payload = nullptr;
        u8* kpayload = inline_payload;

        if (total_cap > INLINE_PAYLOAD_CAP) {
            heap_payload = static_cast<u8*>(kernel::memory::malloc(total_cap));
            if (!heap_payload) {
                if (heap_iovs) kernel::memory::free(heap_iovs);
                return -ENOMEM;
            }
            kpayload = heap_payload;
        }

        alignas(8) u8 kctrl[MAX_RECVMSG_CTRL]{};
        iovec single_iov{kpayload, total_cap};
        msghdr kmsg{};
        kmsg.msg_iov = (total_cap > 0) ? &single_iov : nullptr;
        kmsg.msg_iovlen = (total_cap > 0) ? 1u : 0u;
        kmsg.msg_control = (ctrl_cap > 0) ? kctrl : nullptr;
        kmsg.msg_controllen = static_cast<socklen_t>(ctrl_cap);
        kmsg.msg_flags = 0;

        const unsigned effective_flags = flags | (handle->nonblock ? MSG_DONTWAIT : 0u);
        i64 ret = handle->endpoint->recvmsg(&kmsg, effective_flags, kernel::realm::get_id(self));

        if (ret >= 0) {
            usize remaining = static_cast<usize>(ret);
            usize off = 0;
            for (usize i = 0; i < umsg.msg_iovlen && remaining > 0; ++i) {
                const usize ilen = kiovs[i].iov_len;
                if (ilen == 0) continue;
                const usize n = (remaining < ilen) ? remaining : ilen;
                if (!copy_to_user(kiovs[i].iov_base, kpayload + off, n)) {
                    ret = -EFAULT;
                    break;
                }
                off += n;
                remaining -= n;
            }

            if (ret >= 0 && umsg.msg_control && kmsg.msg_controllen > 0) {
                if (!copy_to_user(umsg.msg_control, kctrl, kmsg.msg_controllen)) {
                    ret = -EFAULT;
                }
            }

            if (ret >= 0) {
                if (!copy_to_user(&user_msg->msg_controllen, &kmsg.msg_controllen, sizeof(kmsg.msg_controllen)) ||
                    !copy_to_user(&user_msg->msg_flags, &kmsg.msg_flags, sizeof(kmsg.msg_flags))) {
                    ret = -EFAULT;
                }
            }
        }

        if (heap_payload) kernel::memory::free(heap_payload);
        if (heap_iovs) kernel::memory::free(heap_iovs);
        return ret;
    }
}