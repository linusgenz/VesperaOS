// vbus.h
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
#ifndef UAPI_VESPERA_VBUS_H
#define UAPI_VESPERA_VBUS_H

#include <vespera/types.h>

//  Layout on the channel:  [ vbus_header_t ][ payload_size bytes ]

#define VBUS_MAGIC 0x56425553UL

#define VBUS_MAX_PAYLOAD_SIZE 4096

/** @brief Maximum length of interface / member strings including NUL. */
#define VBUS_NAME_MAX 48

// Message types
static const uint8_t VBUS_MSG_SIGNAL = 0x01; // One-way broadcast, no reply
static const uint8_t VBUS_MSG_CALL   = 0x02; // Method call (reply expected)
static const uint8_t VBUS_MSG_RETURN = 0x03; // Reply to a CALL
static const uint8_t VBUS_MSG_ERROR  = 0x04;

#define VBUS_IFACE_POWER "vespera.power"
#define VBUS_IFACE_DISPLAY "vespera.display"
#define VBUS_IFACE_INPUT "vespera.input"
#define VBUS_IFACE_STORAGE "vespera.storage"
#define VBUS_IFACE_PROC "vespera.proc"

#define VBUS_SIG_PROC_ORPHANED "Orphaned"
#define VBUS_SIG_BATTERY_CHANGED "BatteryChanged"  // payload: vbus_battery_t
#define VBUS_SIG_AC_CHANGED "AcChanged"            // payload: vbus_ac_t
#define VBUS_SIG_SLEEP_REQUEST "SleepRequest"      // payload: none
#define VBUS_SIG_WAKE "Wake"                       // payload: none
#define VBUS_SIG_LID_CHANGED "LidChanged"          // payload: vbus_lid_t

// Subscribe flags
#define VBUS_SUB_WILDCARD 0x01  // empty member = subscribe all members of interface

typedef struct vbus_header {
    uint32_t magic;  // VBUS_MAGIC
    uint8_t type;    // VBUS_MSG_*
    uint8_t flags;
    uint16_t header_size;  // sizeof(vbus_header_t) for forward compat
    uint32_t payload_size;      // bytes that follow this header
    uint64_t serial;            // monotonic counter, set by emitter
    uint64_t reply_serial;      // serial of the CALL being answered; 0 for signals
    uint64_t dest_realm_id; // 0 = broadcast, else unicast
    char interface[48];    // e.g. "vespera.power"
    char member[48];       // e.g. "BatteryChanged"
    uint32_t sender_id;       // 0 for kernel or realm id
} vbus_header_t;

typedef struct vbus_orphaned {
    uint64_t realm_id;
    uint64_t old_parent_id;
} vbus_orphaned_t;

typedef struct vbus_battery {
    uint8_t percent;             // 0–100; 255 = unknown (battery removed)
    uint8_t charging;            // 1 = charging, 0 = discharging
    uint8_t present;             // 1 = battery present
    uint8_t critical;            // 1 = critically low (≤5%)
    uint32_t remaining_mwh;      // remaining energy in mWh; 0xFFFFFFFF = unknown
    uint32_t rate_mw;            // current charge/discharge rate in mW; 0 = unknown
    uint32_t full_capacity_mwh;  // last full capacity for reference
    uint8_t index;               // battery index (bat0=0, bat1=1, ...)
    uint8_t _pad[3];
} vbus_battery_t;

typedef struct vbus_ac {
    uint8_t online;  // 1 = AC adapter plugged in
    uint8_t _pad[3];
} vbus_ac_t;

typedef struct vbus_lid {
    uint8_t open;  // 1 = lid open, 0 = lid closed
    uint8_t _pad[3];
} vbus_lid_t;

typedef struct vbus_subscribe_args {
    char interface[48];
    char member[48];  // empty string = subscribe all members
    uint32_t flags;        // VBUS_SUB_*
} vbus_subscribe_args_t;

#endif  // UAPI_VESPERA_VBUS_H