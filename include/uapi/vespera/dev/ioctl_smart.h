// ioctl_smart.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 09.03.26.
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
#ifndef VESPERAOS_IOCTL_SMART_H
#define VESPERAOS_IOCTL_SMART_H

#include <vespera/types.h>
#include <vespera/ioctl.h>

typedef enum SmartDriverType {
    SMART_DRIVER_UNKNOWN = 0,
    SMART_DRIVER_NVME = 1,
    SMART_DRIVER_ATA = 2,
} SmartDriverType;

typedef struct smart_common {
    SmartDriverType driver_type;
    uint8_t temperature_celsius;
    uint64_t power_on_hours;
    uint8_t health_ok;
    uint8_t critical_warning_raw;
} smart_common_t;

typedef struct smart_nvme {
    uint8_t critical_warning_raw;
    uint8_t available_spare;            // 0-100%
    uint8_t available_spare_threshold;  // 0-100%
    uint8_t percentage_used;            // 0-255%
    uint8_t temperature_celsius;
    uint8_t temperature_sensor[8];  // Celsius, 0 = not available/existing

    uint64_t data_units_read;
    uint64_t data_units_written;
    uint64_t host_read_commands;
    uint64_t host_write_commands;
    uint64_t controller_busy_time_min;
    uint64_t power_cycles;
    uint64_t power_on_hours;
    uint64_t unsafe_shutdowns;
    uint64_t media_errors;
    uint64_t error_log_entries;

    uint32_t warning_temp_time_min;
    uint32_t critical_temp_time_min;
} smart_nvme_t;

typedef struct smart_attribute {
    uint8_t id;
    uint16_t flags;
    uint8_t current;
    uint8_t worst;
    uint8_t threshold;
    uint8_t raw[6];
} __attribute__((packed)) smart_attribute_t;

typedef struct smart_ata {
    uint16_t version;
    uint8_t attr_count;
    smart_attribute_t attrs[30];

    uint8_t temperature_celsius;
    uint64_t power_on_hours;
    uint32_t power_cycles;
    uint32_t reallocated_sectors;
    uint32_t pending_sectors;
    uint32_t uncorrectable_sectors;
    uint8_t health_ok;
} smart_ata_t;

typedef struct smart_raw {
    uint8_t data[512];
} smart_raw_t;

#define IOCTL_SMART_GET_RAW    IOR('S', 0x01, smart_raw_t)
#define IOCTL_SMART_GET_COMMON IOR('S', 0x02, smart_common_t)
#define IOCTL_SMART_GET_NVME   IOR('S', 0x03, smart_nvme_t)
#define IOCTL_SMART_GET_ATA    IOR('S', 0x04, smart_ata_t)

#endif