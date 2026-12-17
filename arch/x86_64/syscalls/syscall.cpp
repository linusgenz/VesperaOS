// syscall.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.08.25.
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

#include "arch/x86_64/syscall.h"

#include <arch/x86_64/cpu/msr.h>
#include <vespera/types.h>

extern "C" void syscall_entry();

// Mask RFLAGS bits cleared atomically on SYSCALL entry:
//   TF   (bit 8,  0x00100) - prevent user single-stepping inside kernel
//   IF   (bit 9,  0x00200) - enter with interrupts disabled until swapgs + kernel stack ready
//   DF   (bit 10, 0x00400) - enforce forward string ops (SysV ABI)
//   IOPL (bits 12-13, 0x03000) - clear user I/O privilege level
//   NT   (bit 14, 0x04000) - prevent nested-task #GP on iret
//   AC   (bit 18, 0x40000) - enforce SMAP immediately on syscall entry
inline constexpr u64 RFLAGS_TF   = 1ULL << 8;
inline constexpr u64 RFLAGS_IF   = 1ULL << 9;
inline constexpr u64 RFLAGS_DF   = 1ULL << 10;
inline constexpr u64 RFLAGS_IOPL = 3ULL << 12;
inline constexpr u64 RFLAGS_NT   = 1ULL << 14;
inline constexpr u64 RFLAGS_AC   = 1ULL << 18;

void syscall_init() {
    constexpr u64 user_cs = 0x23;
    constexpr u64 kernel_cs = 0x08;
    constexpr u64 star = ((user_cs - 0x10) << 48) | (kernel_cs << 32);
    wrmsr(MSR_STAR, star);

    wrmsr(MSR_LSTAR, reinterpret_cast<u64>(&syscall_entry));

    wrmsr(MSR_FMASK, RFLAGS_TF | RFLAGS_IF | RFLAGS_DF | RFLAGS_IOPL | RFLAGS_NT | RFLAGS_AC);

    u64 efer = rdmsr(MSR_EFER);
    efer |= arch::x86_64::efer::SCE;
    wrmsr(MSR_EFER, efer);  // enable syscalls
}