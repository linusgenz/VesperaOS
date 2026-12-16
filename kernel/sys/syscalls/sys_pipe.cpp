// sys_pipe.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 20.03.26.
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

#include <filesystem/vfs.h>
#include <sys/user_copy.h>
#include <uapi/vespera/handles.h>
#include <vespera/ipc/channel.h>
#include <vespera/realm/handles.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {

    i64 sys_pipe(u64 arg0, u64, u64, u64, u64, u64) {
        auto* user_hdls = reinterpret_cast<i64*>(arg0);
        if (!user_hdls || !is_user_range(arg0, sizeof(i64) * 2)) return -EFAULT;

        const Result<PipePair> pair_result = Channel::create_pipe(65536);
        if (pair_result.is_err()) return pair_result.to_errno();

        const PipePair pair = pair_result.unwrap();

        const Result<HandleId> read_result = kernel::realm::handles::add_to_current(
            HANDLE_TYPE_PIPE,
            pair.read_end,
            CAP_READ,
            /*transferable=*/true,
            ChannelEndpoint::destroy,
            ChannelEndpoint::ref
        );

        if (read_result.is_err()) {
            ChannelEndpoint::destroy(pair.read_end);
            ChannelEndpoint::destroy(pair.write_end);
            return read_result.to_errno();
        }

        const Result<HandleId> write_result = kernel::realm::handles::add_to_current(
            HANDLE_TYPE_PIPE,
            pair.write_end,
            CAP_WRITE,
            /*transferable=*/true,
            ChannelEndpoint::destroy,
            ChannelEndpoint::ref
        );

        if (write_result.is_err()) {
            kernel::realm::handles::close_in_current(read_result.unwrap());
            ChannelEndpoint::destroy(pair.write_end);
            return write_result.to_errno();
        }

        const i64 out_hdls[2] = {
            static_cast<i64>(read_result.unwrap()),
            static_cast<i64>(write_result.unwrap()),
        };

        if (!copy_to_user(user_hdls, out_hdls, sizeof(out_hdls))) {
            kernel::realm::handles::close_in_current(read_result.unwrap());
            kernel::realm::handles::close_in_current(write_result.unwrap());
            return -EFAULT;
        }

        return 0;
    }
} // namespace syscalls::internal
