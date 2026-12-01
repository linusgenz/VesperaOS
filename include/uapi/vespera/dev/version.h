// version.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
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

#ifndef VESPERAOS_UAPI_VERSION_H
#define VESPERAOS_UAPI_VERSION_H

#include <vespera/ioctl.h>
#include <vespera/types.h>

/**
 * @brief Structured kernel version information returned by /dev/version ioctl.
 */
typedef struct version_info {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
    char sysname[65];   ///< Operating system name (e.g. "VesperaOS")
    char release[65];   ///< Kernel release string (e.g. "0.32.0-dev")
    char version[65];   ///< Build/codename string (e.g. "#1 SMP 'lunar eclipse' +20261129-g")
    char machine[65];   ///< Hardware architecture (e.g. "x86_64")
    char stage[32];     ///< Release stage (e.g. "dev")
    char build[64];     ///< Build identifier (e.g. "20261129-g")
    char codename[64];  ///< Release codename (e.g. "lunar eclipse")
} version_info_t;

#define IOCTL_VERSION_GET IOR('V', 0x01, version_info_t)

#endif  // VESPERAOS_UAPI_VERSION_H
