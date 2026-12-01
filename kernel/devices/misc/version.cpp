// version.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 26.09.25.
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

#include "version.h"

#include <klib/string.h>
#include <kversion.h>
#include <sys/user_copy.h>
#include <uapi/vespera/dev/version.h>
#include <vespera/mm/memory.h>

namespace {
    constexpr version_info_t VERSION_INFO{
        .major    = VERSION_MAJOR,
        .minor    = VERSION_MINOR,
        .patch    = VERSION_PATCH,
        .sysname  = "VesperaOS",
        .release  = VERSION_RELEASE,
        .version  = "#1 SMP '" VERSION_NAME "' +" VERSION_BUILD,
        .machine  = "x86_64",
        .stage    = VERSION_STAGE,
        .build    = VERSION_BUILD,
        .codename = VERSION_NAME,
    };
}  // namespace

VersionDevice::VersionDevice()
    : CharDevice(BusType::VIRTUAL) {
}

int VersionDevice::open(CharFile**) {
    return 0;
}

int VersionDevice::release(CharFile*) {
    return 0;
}

isize VersionDevice::read(CharFile*, void* buffer, const usize count, const usize offset) {
    if (!buffer || count == 0) return -EINVAL;

    const char* ver = get_kernel_version();
    const usize len = strlen(ver);
    if (offset >= len) {
        return 0;
    }

    usize to_copy = len - offset;
    if (count < to_copy) {
        to_copy = count;
    }

    memcpy(buffer, ver + offset, to_copy);
    return static_cast<isize>(to_copy);
}

isize VersionDevice::write(CharFile*, const void*, usize) {
    return -EUNSUPPORTED;  // why would you write on the version device lol
}

int VersionDevice::ioctl(CharFile*, const u32 request, void* arg) {
    switch (request) {
        case IOCTL_VERSION_GET: {
            if (!arg) {
                return -EINVAL;
            }
            if (!syscalls::copy_to_user(arg, &VERSION_INFO, sizeof(VERSION_INFO))) {
                return -EFAULT;
            }
            return 0;
        }
        default:
            return -ENOTTY;
    }
}