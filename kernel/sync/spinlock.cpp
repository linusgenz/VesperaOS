// spinlock.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 20.11.25.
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

#include <vespera/cpu/intrinsics.h>
#include <vespera/debug/profiler.h>
#include <vespera/sync/spinlock.h>
#include <vespera/time.h>

#if DEBUG_SPINLOCK
#include <kernel/debug/lock_debug.h>
#endif

void Spinlock::init(const char* name) {
    locked_ = 0;
    if (name && name[0]) {
        usize i = 0;
        for (; i < sizeof(name_) - 1 && name[i] != '\0'; ++i) {
            name_[i] = name[i];
        }
        name_[i] = '\0';
    } else {
        name_[0] = 'u'; name_[1] = 'n'; name_[2] = 'n'; name_[3] = 'a';
        name_[4] = 'm'; name_[5] = 'e'; name_[6] = 'd'; name_[7] = '\0';
    }
#if DEBUG_SPINLOCK
    lock_debug_register(this, name);
#endif
}

void Spinlock::lock() {
    if (xchg(&locked_, 1) == 0) {
        return;
    }

    if (!kernel::debug::profiler::is_enabled()) {
        while (xchg(&locked_, 1)) {
            kernel::cpu::pause();
        }
        return;
    }

    const u64 t0 = kernel::time::get_uptime_ns();
    u64 spins = 0;
    while (xchg(&locked_, 1)) {
        kernel::cpu::pause();
        ++spins;
    }
    const u64 wait_ns = kernel::time::get_uptime_ns() - t0;
    kernel::debug::profiler::record_spinlock_contention(name_, wait_ns, spins);
}

void Spinlock::unlock() {
    // u32 uid = kernel::scheduling::get_current_unit()->id;

    //  lock_debug_release(this, uid);

    __atomic_store_n(&locked_, 0, __ATOMIC_RELEASE);
}
