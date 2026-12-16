// sys_time.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 17.04.26.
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

#include <sys/user_copy.h>
#include <vespera/time.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_time(u64 arg0, u64, u64, u64, u64, u64) {
        const u64 unix_sec =
            kernel::time::get_realtime_ns() / 1'000'000'000ULL;

        auto* tloc = reinterpret_cast<u64*>(arg0);
        if (tloc && !copy_to_user(tloc, &unix_sec, sizeof(unix_sec))) return -EFAULT;

        return static_cast<i64>(unix_sec);
    }
}