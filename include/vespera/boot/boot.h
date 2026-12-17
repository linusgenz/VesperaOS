// boot.h
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 15.11.25.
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

#ifndef VESPERAOS_BOOT_H
#define VESPERAOS_BOOT_H

#include <acpi/acpi_subsystem.h>
#include <vespera/graphics/fb.h>
#include <vespera/graphics/psf.h>
#include <vespera/mm/efi_memory.h>
#include <vespera/types.h>

struct BootInfo {
    Framebuffer* framebuffer{nullptr};
    PsfFont* font{nullptr};
    EFI_MEMORY_DESCRIPTOR* m_map{nullptr};
    u64 m_map_size{0};
    u64 m_map_desc_size{0};
    kernel::acpi::RSDP2* rsdp{nullptr};
    u64 hhdm_offset{0};
    u64 kernel_phys_base{0};
    u64 kernel_virt_base{0};
    const char* cmdline{nullptr};
    const void* init_module_data{nullptr};
    usize init_module_size{0};
};

#endif  // VESPERAOS_BOOT_H