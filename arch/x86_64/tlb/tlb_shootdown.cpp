// tlb_shootdown.cpp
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

#include "tlb_shootdown.h"

#include <acpi/madt.h>
#include <arch/x86_64/apic.h>
#include <vespera/cpu/cpu_manager.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/mm/memory.h>
#include <vespera/sync/atomic.h>

#include "x86_64/interrupts/interrupts_internal.h"

namespace arch::x86_64::tlb {
    namespace {
        constexpr usize FULL_FLUSH_THRESHOLD = 32;
        constexpr u64 CR3_ADDR_MASK = ~static_cast<u64>(kernel::memory::PAGE_MASK);
        constexpr u64 CR4_PGE = 1ULL << 7;
        constexpr u64 RFLAGS_IF = 1ULL << 9;

        struct ShootdownRequest {
            u64 target_cr3{0u};
            uptr start_va{0u};
            usize page_count{0u};
            bool all_spaces{};
            AtomicU32 pending_cpus;
        };

        struct ShootdownNode {
            ShootdownNode* next;
            ShootdownRequest* req;
        };

        struct alignas(64) PerCpuTlbQueue {
            AtomicPtr<ShootdownNode> head{};
        };

        // Lock-free MPSC per-CPU mailbox: senders push stack-allocated nodes via
        // CAS, and the target CPU atomically drains the entire list via exchange.
        PerCpuTlbQueue g_queues[kernel::acpi::madt::MAX_CPU_CORES]{};

        struct alignas(64) ActiveCr3Slot {
            volatile u64 cr3{0};
        };
        ActiveCr3Slot g_active_cr3[kernel::acpi::madt::MAX_CPU_CORES]{};

        inline bool are_irqs_enabled() {
            return (kernel::cpu::read_rflags() & RFLAGS_IF) != 0;
        }

        void flush_local_all(const bool flush_global) {
            if (flush_global) {
                const u64 cr4 = kernel::cpu::read_cr4();
                if ((cr4 & CR4_PGE) != 0) {
                    kernel::cpu::write_cr4(cr4 & ~CR4_PGE);
                    kernel::cpu::write_cr4(cr4);
                    return;
                }
            }
            const u64 cr3 = kernel::cpu::read_cr3();
            kernel::cpu::write_cr3(cr3);
        }

        void flush_local_range(const uptr start_va, const usize page_count, const bool flush_global) {
            if (page_count == 0 || page_count > FULL_FLUSH_THRESHOLD) {
                flush_local_all(flush_global);
                return;
            }
            for (usize i = 0; i < page_count; ++i) {
                const uptr va = start_va + i * kernel::memory::PAGE_SIZE;
                kernel::cpu::invlpg(va);
            }
        }

        void push_node(const u32 target_cpu_id, ShootdownNode* node) {
            ShootdownNode* old_head = g_queues[target_cpu_id].head.load();
            do {
                node->next = old_head;
            } while (!g_queues[target_cpu_id].head.compare_exchange(&old_head, node));
        }

        void drain_local_queue(const u32 cpu_id) {
            if (cpu_id >= kernel::acpi::madt::MAX_CPU_CORES) {
                return;
            }

            ShootdownNode* node = g_queues[cpu_id].head.exchange(nullptr);
            const u64 current_cr3 = kernel::cpu::read_cr3() & CR3_ADDR_MASK;

            while (node != nullptr) {
                // Capture next and request fields BEFORE decrementing pending_cpus,
                // because the initiator's stack frame may be freed immediately once
                // pending_cpus reaches 0.
                ShootdownNode* const next = node->next;
                ShootdownRequest* const req = node->req;

                const u64 target_cr3 = req->target_cr3;
                const uptr start_va = req->start_va;
                const usize page_count = req->page_count;
                const bool all_spaces = req->all_spaces;

                if (all_spaces || current_cr3 == target_cr3) {
                    flush_local_range(start_va, page_count, all_spaces);
                }

                req->pending_cpus.fetch_sub(1u);
                node = next;
            }
        }
    }  // namespace

    void set_cpu_active_cr3(const u8 cpu_id, const u64 cr3_phys) {
        if (cpu_id < kernel::acpi::madt::MAX_CPU_CORES) {
            __atomic_store_n(&g_active_cr3[cpu_id].cr3, cr3_phys & CR3_ADDR_MASK, __ATOMIC_SEQ_CST);
        }
    }

    void shootdown(const phys_addr_t pml4_phys, const uptr start_va, const usize page_count) {
        const u64 kernel_cr3 = kernel::memory::get_pagetable_address() & CR3_ADDR_MASK;
        const u64 target_cr3 = phys_raw(pml4_phys) & CR3_ADDR_MASK;
        const bool all_spaces = (target_cr3 == 0) || (target_cr3 == kernel_cr3);

        // Early boot (before APIC / cpu_manager init) or single-core: local flush only.
        if (cpu_manager::get_online_cpu_count() <= 1) {
            if (all_spaces || (kernel::cpu::read_cr3() & CR3_ADDR_MASK) == target_cr3) {
                flush_local_range(start_va, page_count, all_spaces);
            }
            return;
        }

        // Order prior PTE clears before reading remote CPUs' active CR3.
        kernel::cpu::memory_fence();

        const u32 self_apic_id = arch::x86_64::interrupts::apic::get_id();
        u32 self_cpu_id = 0;

        u32 target_apic_ids[kernel::acpi::madt::MAX_CPU_CORES];
        u32 target_cpu_ids[kernel::acpi::madt::MAX_CPU_CORES];
        u32 target_count = 0;

        cpu_manager::for_each_online_cpu([&](const cpu_manager::CpuInfo& cpu) {
            if (cpu.apic_id == self_apic_id) {
                self_cpu_id = cpu.cpu_id;
                return;
            }
            if (cpu.cpu_id < kernel::acpi::madt::MAX_CPU_CORES && target_count < kernel::acpi::madt::MAX_CPU_CORES) {
                if (!all_spaces) {
                    const u64 remote_cr3 = __atomic_load_n(&g_active_cr3[cpu.cpu_id].cr3, __ATOMIC_SEQ_CST);
                    if (remote_cr3 != 0 && remote_cr3 != target_cr3) {
                        return;
                    }
                }
                target_apic_ids[target_count] = cpu.apic_id;
                target_cpu_ids[target_count] = cpu.cpu_id;
                ++target_count;
            }
        });

        if (target_count == 0) {
            if (all_spaces || (kernel::cpu::read_cr3() & CR3_ADDR_MASK) == target_cr3) {
                flush_local_range(start_va, page_count, all_spaces);
            }
            return;
        }

        ShootdownRequest req{};
        req.target_cr3 = target_cr3;
        req.start_va = start_va;
        req.page_count = page_count;
        req.all_spaces = all_spaces;
        req.pending_cpus.init(target_count);

        ShootdownNode nodes[kernel::acpi::madt::MAX_CPU_CORES];
        for (u32 i = 0; i < target_count; ++i) {
            nodes[i].next = nullptr;
            nodes[i].req = &req;
            push_node(target_cpu_ids[i], &nodes[i]);
        }

        for (u32 i = 0; i < target_count; ++i) {
            arch::x86_64::interrupts::apic::send_ipi(target_apic_ids[i], IRQ_TLB_SHOOTDOWN);
        }

        // Flush local TLB while target cores are servicing the IPI.
        if (all_spaces || (kernel::cpu::read_cr3() & CR3_ADDR_MASK) == target_cr3) {
            flush_local_range(start_va, page_count, all_spaces);
        }

        const bool irqs_enabled = are_irqs_enabled();
        while (req.pending_cpus.load() != 0) {
            // If a caller unexpectedly invoked shootdown() with IF == 0, service
            // our own mailbox directly so two IRQ-disabled cores cannot deadlock.
            if (!irqs_enabled) {
                drain_local_queue(self_cpu_id);
            }
            kernel::cpu::pause();
        }
    }

    void handle_shootdown_ipi() {
        const u32 cpu_id = cpu_manager::get_current_cpu_id();
        drain_local_queue(cpu_id);
    }
}  // namespace arch::x86_64::tlb
