// sys_vbus_subscribe.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 03.04.26.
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
#include <uapi/vespera/vbus.h>
#include <vespera/ipc/channel.h>
#include <vespera/ipc/vbus_manager.h>
#include <vespera/scheduling.h>
#include <vespera_errno.h>

namespace syscalls::internal {

    i64 sys_vbus_subscribe(u64 arg0, u64, u64, u64, u64, u64) {
        vbus_subscribe_args_t kargs{};
        if (!copy_from_user(&kargs, reinterpret_cast<const void*>(arg0), sizeof(kargs))) return -EFAULT;
        kargs.interface[sizeof(kargs.interface) - 1] = '\0';
        kargs.member[sizeof(kargs.member) - 1] = '\0';

        const auto rh = SYSCALL_TRY(resolve_handle(HANDLE_VBUS, HANDLE_TYPE_CHANNEL));

        auto* ep = rh.resource_as<ChannelEndpoint>();
        if (!ep) return -ENOENT;

        const RealmId caller_id = kernel::scheduling::get_current_realm_id();

        if (caller_id == 0) return -ESRCH;

        return VBusManager::subscribe(caller_id, ep, kargs.interface, kargs.member);
    }

    i64 sys_vbus_unsubscribe(u64, u64, u64, u64, u64, u64) {
        const RealmId caller_id = kernel::scheduling::get_current_realm_id();

        if (caller_id == 0) return -ESRCH;

        VBusManager::unsubscribe_realm(caller_id);

        return SUCCESS_CODE;
    }

    i64 sys_vbus_emit(u64 hdr_uptr, u64 payload_uptr, u64 payload_len, u64, u64, u64) {
        if (!hdr_uptr) return -EFAULT;
        if (payload_len > VBUS_MAX_PAYLOAD_SIZE) return -EINVAL;

        vbus_header_t hdr{};
        if (!copy_from_user(&hdr, reinterpret_cast<const void*>(hdr_uptr), sizeof(hdr))) return -EFAULT;
        hdr.interface[sizeof(hdr.interface) - 1] = '\0';
        hdr.member[sizeof(hdr.member) - 1] = '\0';

        if (hdr.magic != VBUS_MAGIC) return -EINVAL;

        u8 payload_buf[VBUS_MAX_PAYLOAD_SIZE];
        void* payload_ptr = nullptr;
        if (payload_len > 0) {
            if (!copy_from_user(payload_buf, reinterpret_cast<const void*>(payload_uptr), payload_len)) {
                return -EFAULT;
            }
            payload_ptr = payload_buf;
        }

        const auto rh = SYSCALL_TRY(resolve_handle(HANDLE_VBUS, HANDLE_TYPE_CHANNEL));

        auto* ep = rh.resource_as<ChannelEndpoint>();
        if (!ep) return -ENOENT;

        const RealmId rid = kernel::scheduling::get_current_realm_id();
        return VBusManager::emit_from_realm(rid, ep, &hdr, payload_ptr, payload_len);
    }

}  // namespace syscalls::internal