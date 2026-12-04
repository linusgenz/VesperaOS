// kbd.h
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

#ifndef VESPERAOS_UAPI_DEV_KBD_H
#define VESPERAOS_UAPI_DEV_KBD_H

#include <vespera/types.h>

typedef enum kbd_action {
    KBD_ACTION_RELEASE = 0,
    KBD_ACTION_PRESS = 1,
    KBD_ACTION_REPEAT = 2,
} kbd_action;

#define KBD_MOD_LCTRL  (1u << 0)
#define KBD_MOD_LSHIFT (1u << 1)
#define KBD_MOD_LALT   (1u << 2)
#define KBD_MOD_LSUPER (1u << 3)
#define KBD_MOD_RCTRL  (1u << 4)
#define KBD_MOD_RSHIFT (1u << 5)
#define KBD_MOD_RALT   (1u << 6)
#define KBD_MOD_RSUPER (1u << 7)

#define KBD_MOD_SHIFT  (KBD_MOD_LSHIFT | KBD_MOD_RSHIFT)
#define KBD_MOD_CTRL   (KBD_MOD_LCTRL | KBD_MOD_RCTRL)
#define KBD_MOD_ALT    (KBD_MOD_LALT | KBD_MOD_RALT)
#define KBD_MOD_SUPER  (KBD_MOD_LSUPER | KBD_MOD_RSUPER)

typedef struct kbd_event {
    uint32_t keycode;       // Linux evdev keycode (e.g. KEY_ESC=1, KEY_A=30, KEY_LEFTSHIFT=42)
    uint32_t modifiers;     // KBD_MOD_* bitmask — modifier state after this event
    uint8_t action;         // KBD_ACTION_* (PRESS / RELEASE / REPEAT)
    char ascii;             // Translated ASCII char if printable/control, else 0
    uint8_t reserved[2];
    uint64_t timestamp_ns;  // Monotonic uptime in nanoseconds
} kbd_event;

#endif  // VESPERAOS_UAPI_DEV_KBD_H
