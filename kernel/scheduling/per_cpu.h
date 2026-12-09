// per_cpu.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 10.04.26.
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
#ifndef VESPERAOS_PER_CPU_H
#define VESPERAOS_PER_CPU_H

#include <acpi/madt.h>
#include <arch/x86_64/cpu/msr.h>
#include <vespera/types.h>

#include <../kernel/units/unit.h>

struct alignas(64) GsData {
    ExecutionContext* current_ctx;
    u64 cpu_id;
    u64 scratch;
    volatile bool* deferred_on_cpu;
    u64 iret_frame_ptr;
    u64 iret_frame[5];  // rip, cs, rflags, rsp, ss
};

static_assert(__builtin_offsetof(GsData, current_ctx)     == 0x00);
static_assert(__builtin_offsetof(GsData, cpu_id)          == 0x08);
static_assert(__builtin_offsetof(GsData, scratch)         == 0x10);
static_assert(__builtin_offsetof(GsData, deferred_on_cpu) == 0x18);
static_assert(__builtin_offsetof(GsData, iret_frame_ptr)  == 0x20);
static_assert(__builtin_offsetof(GsData, iret_frame)      == 0x28);

extern GsData g_per_cpu[kernel::acpi::madt::MAX_CPU_CORES];

inline void per_cpu_init(u8 cpu_id) {
    g_per_cpu[cpu_id].cpu_id = cpu_id;
    g_per_cpu[cpu_id].current_ctx = nullptr;
    g_per_cpu[cpu_id].scratch = 0;
    g_per_cpu[cpu_id].deferred_on_cpu = nullptr;
    g_per_cpu[cpu_id].iret_frame_ptr = reinterpret_cast<u64>(&g_per_cpu[cpu_id].iret_frame[0]);
    wrmsr(MSR_GS_BASE, reinterpret_cast<u64>(&g_per_cpu[cpu_id]));
    wrmsr(MSR_KERNEL_GS_BASE, 0);
}

#endif  // VESPERAOS_PER_CPU_H
