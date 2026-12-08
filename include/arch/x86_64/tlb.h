// tlb.h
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

#ifndef VESPERAOS_ARCH_X86_64_TLB_H
#define VESPERAOS_ARCH_X86_64_TLB_H

#include <vespera/mm/addr.h>
#include <vespera/types.h>

namespace arch::x86_64::tlb {
    /**
     * @brief Performs an SMP TLB shootdown for a virtual address range.
     *
     * Invalidates [start_va, start_va + page_count * PAGE_SIZE) on the local CPU
     * and on all other online CPUs via an APIC IPI, waiting synchronously until
     * every target CPU has acknowledged the flush.
     *
     * - If @p page_count is 0 or exceeds the full-flush threshold, a full TLB
     *   flush is performed instead of per-page `invlpg`.
     * - If @p pml4_phys equals the kernel PML4 (or is null), all online CPUs
     *   flush regardless of their currently loaded CR3 (including global pages
     *   on a full flush).
     * - Otherwise only CPUs currently running with @p pml4_phys in CR3 flush.
     *
     * @note Must NOT be called with interrupts disabled (IF == 0) once SMP is
     *       active, otherwise concurrent shootdowns can deadlock.
     */
    void shootdown(phys_addr_t pml4_phys, uptr start_va, usize page_count);

    /**
     * @brief Records the CR3 physical address currently active on @p cpu_id.
     *
     * Called by the scheduler immediately before loading CR3 so user-space TLB
     * shootdowns can skip idle CPUs and CPUs running a different address space.
     */
    void set_cpu_active_cr3(u8 cpu_id, u64 cr3_phys);

    /**
     * @brief Performs a full SMP TLB shootdown for the given address space.
     */
    inline void shootdown_all(const phys_addr_t pml4_phys) {
        shootdown(pml4_phys, 0, 0);
    }
}  // namespace arch::x86_64::tlb

#endif  // VESPERAOS_ARCH_X86_64_TLB_H
