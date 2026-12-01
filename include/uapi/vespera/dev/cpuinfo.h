// cpuinfo.h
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

#ifndef VESPERAOS_UAPI_CPUINFO_H
#define VESPERAOS_UAPI_CPUINFO_H

#include <vespera/types.h>

/**
 * @brief Struct representing CPU information in user-space.
 *
 * This struct mirrors the data provided by the kernel CPUInfo device.
 * It contains the CPU vendor string, brand string, and a bitfield
 * representing CPU features.
 */
typedef struct cpu_info {
    char vendor[13]; ///< CPU vendor string (null-terminated)
    char brand[49];  ///< CPU brand string (null-terminated)
    uint64_t features;    ///< CPU features bitfield
    uint8_t cores;        ///< usable cores (should be equal to total_cores)
    uint8_t total_cores;  ///< total cores
} cpu_info_t;

#endif //VESPERAOS_UAPI_CPUINFO_H
