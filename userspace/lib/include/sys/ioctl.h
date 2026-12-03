// ioctl.h
//
// VesperaOS - operating system for the x86_64 architecture
// 
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
// 
// Created by Linus Genz on 22.09.25.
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

#ifndef VESPLIB_IOCTL_H
#define VESPLIB_IOCTL_H

#include <stdint.h>

#include <vespera/ioctl.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef FIONREAD
#define FIONREAD 0x541B
#endif

#ifndef SIOCGIFCONF
#define SIOCGIFCONF    0x8912
#define SIOCGIFFLAGS   0x8913
#define SIOCGIFADDR    0x8915
#define SIOCGIFDSTADDR 0x8917
#define SIOCGIFBRDADDR 0x8919
#define SIOCGIFNETMASK 0x891B
#define SIOCGIFMTU     0x8921
#define SIOCGIFHWADDR  0x8927
#define SIOCGIFINDEX   0x8933
#endif

typedef uint64_t ioctl_request_t;

/**
 *
 * @param fd File descriptor of the device.
 * @param request Request code.
 * @param arg Pointer to request-specific argument.
 * @return 0 on success, negative error code on failure.
 */
int ioctl(int fd, ioctl_request_t request, void* arg);

#ifdef __cplusplus
}
#endif

#endif //VESPLIB_IOCTL_H