// ioctl_usb_device.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 12.03.26.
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
#ifndef VESPERAOS_IOCTL_USB_DEVICE_H
#define VESPERAOS_IOCTL_USB_DEVICE_H

#include <vespera/types.h>
#include <vespera/ioctl.h>

#define USB_SPEED_FULL_SPEED 1
#define USB_SPEED_LOW_SPEED 2
#define USB_SPEED_HIGH_SPEED 3
#define USB_SPEED_SUPER_SPEED 4
#define USB_SPEED_SUPER_SPEED_PLUS 5

typedef struct usb_device_info {
    // Bus topology
    uint8_t bus_number;
    uint8_t slot_id;
    uint8_t port_num;
    uint8_t speed;  // USB_SPEED_* above

    uint8_t b_device_class;
    uint8_t b_device_subclass;
    uint8_t b_device_protocol;
    uint8_t b_max_packet_size0;

    uint16_t vendor_id;   // idVendor
    uint16_t product_id;  // idProduct
    uint16_t bcd_device;  // bcdDevice  (e.g. 0x0200 → "2.00")
    uint16_t bcd_usb;     // bcdUSB     (e.g. 0x0300 → USB 3.0)

    uint8_t num_configurations;
    uint8_t num_interfaces;

    uint8_t b_configuration_value;
    uint8_t bm_attributes;
    uint8_t b_max_power;

    uint8_t _pad[3];
} usb_device_info_t;

#define IOCTL_USB_GET_DEVICE_INFO IOR('U', 0x00, usb_device_info_t)

#endif  // VESPERAOS_IOCTL_USB_DEVICE_H
