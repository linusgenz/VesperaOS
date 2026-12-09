// profiler.h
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

#ifndef VESPERAOS_DEBUG_PROFILER_H
#define VESPERAOS_DEBUG_PROFILER_H

#include <vespera/types.h>

class Unit;

namespace kernel::debug::profiler {

    extern volatile bool g_enabled;

    [[nodiscard]] inline bool is_enabled() {
        return __atomic_load_n(&g_enabled, __ATOMIC_RELAXED);
    }

    // Toggles profiling on/off from IRQ context (F10 hotkey).
    // Turning ON resets all counters and snapshots units.
    // Turning OFF stops sampling and dumps a full report to serial.
    void toggle_from_irq();

    // Sampled from the APIC timer tick on `cpu_id`.
    void record_tick(u8 cpu_id, bool is_idle, bool is_user_mode, u64 rip, usize rq_depth);

    // Recorded on context switch to `next` on `cpu_id`.
    // Also records runqueue wait latency if `next->ready_since_ns` is set.
    void record_ctx_switch(u8 cpu_id, Unit* next, u64 now_ns);

    // Recorded on syscall exit (duration_ns = wall time inside syscall handler).
    void record_syscall(u64 syscall_num, u64 duration_ns);

    // Recorded on page fault handled by kernel::vm::handle_page_fault.
    void record_page_fault(u8 cpu_id, u64 duration_ns);

    // Recorded on successful sys_mmap() calls (size histogram + anon/backed split).
    void record_mmap(usize length, bool is_anon);

    // Recorded on contended Spinlock::lock() acquisitions only.
    void record_spinlock_contention(const char* name, u64 wait_ns, u64 spins);

    // Human-readable name for a syscall number (shared by profiler & F12 dump).
    [[nodiscard]] const char* syscall_name(u64 num);

}  // namespace kernel::debug::profiler

#endif  // VESPERAOS_DEBUG_PROFILER_H
