#include "cpu_scheduler.h"

#include <arch/x86_64/apic.h>
#include <arch/x86_64/cpu/msr.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/tlb.h>
#include <cpu/cpu_manager.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/debug/profiler.h>
#include <klib/string.h>
#include <units/unit.h>
#include <vespera/log.h>
#include <vespera/realm/realm_types.h>
#include <vespera/scheduling.h>
#include <vespera/time.h>
#include <vespera/time/itimer.h>
#include <vespera/unit/unit_manager.h>
#include <vespera/unit_config.h>

#include "per_cpu.h"
#include "vespera/mm/memory.h"
#include "../arch/x86_64/interrupts/interrupts_internal.h"

GsData g_per_cpu[kernel::acpi::madt::MAX_CPU_CORES];

extern "C" [[noreturn]] void idle_unit_func(void* /*arg*/) {
    while (true) {
        kernel::cpu::enable_interrupts_and_halt();
    }
}

/// Terminates the currently running unit on this CPU.
/// Marks it Terminated, removes it from all queues, hands it to the reaper,
/// then spins on HLT – the next tick/yield will switch to another unit.
[[noreturn]] static void terminate_current_unit() {
    kernel::cpu::disable_interrupts();

    const u8 cpu_id = cpu_manager::get_current_cpu_id();
    kernel::scheduling::cpu_scheduler::CpuScheduler* cpu = kernel::scheduling::cpu_scheduler::get_cpu_data(cpu_id);
    Unit* u = cpu->current_unit;

    if (u && !u->is_idle) {
        if (!__atomic_exchange_n(&u->terminating, true, __ATOMIC_ACQ_REL)) {
            bool do_enqueue = false;
            {
                SpinlockGuardIrq guard(cpu->lock);
                __atomic_store_n(
                    reinterpret_cast<u8*>(&u->state), static_cast<u8>(UnitState::Terminated), __ATOMIC_RELEASE
                );
                cpu->ready_queue.remove(u);
                cpu->blocked_queue.remove(u);
                if (cpu->current_unit == u) {
                    cpu->current_unit = nullptr;
                }
                cpu->need_resched = true;
                do_enqueue = !__atomic_exchange_n(&u->reaper_enqueued, true, __ATOMIC_ACQ_REL);
            }
            if (do_enqueue) {
                cpu->reaper.enqueue(u);
            }
            kernel::scheduling::yield();
            while (true) kernel::cpu::halt();
        }
    }

    kernel::cpu::enable_interrupts();
    while (true) {
        kernel::scheduling::yield();
        kernel::cpu::halt();
    }
}

/// Entry trampoline for every new unit.
/// Reads the unit's entry/arg from its ExecutionContext and calls through.
/// When the entry function returns, the unit is terminated cleanly.
extern "C" [[noreturn]] void unit_trampoline() {
    const u8 cpu_id = cpu_manager::get_current_cpu_id();
    const Unit* u = kernel::scheduling::cpu_scheduler::get_current_unit_on_cpu(cpu_id);

    if (u && u->context.entry) {
        u->context.entry(u->context.arg);
    }

    Log::debug("unit_trampoline: unit %u finished", u ? u->id : 0u);
    terminate_current_unit();
}

/// Allocates and registers the idle unit for the given CPU.
/// Called once per CPU during scheduler initialization.
Unit* setup_idle_unit(const u8 cpu_id) {
    const UnitConfig cfg = {
        .name                 = "idle_thread",
        .cpu_id               = cpu_id,
        .priority             = PRIORITY_NONE,
        .stack_size           = 0x4000,
        .initial_handles      = nullptr,
        .initial_handle_count = 0,
        .is_idle              = true,
        .is_user              = false,
        .user_stack_size      = 0,
    };
    return UnitManager::create(kernel::realm::REALM_SYSTEM, idle_unit_func, nullptr, &cfg);
}

namespace kernel::scheduling::cpu_scheduler {
    /// Saves prev's register state / FPU, loads next's state, updates CR3 and
    /// the MSRs that govern GS/FS and the kernel stack pointer in the TSS.
    ///
    /// GS / KERNEL_GS invariant
    /// ────────────────────────
    /// We always leave the MSRs in "kernel layout" before iretq:
    ///   GS_BASE        = GsData*   (kernel pointer)
    ///   KERNEL_GS_BASE = 0         (user placeholder)
    ///
    /// isr_common_entry swapgs before iretq iff CS has RPL=3, producing:
    ///   GS_BASE        = 0         (user GS / future TLS)
    ///   KERNEL_GS_BASE = GsData*   (restored on the next syscall/interrupt)
    ///
    /// For kernel units isr_common_entry skips swapgs, so GS_BASE stays as
    /// GsData* directly.
    static void do_switch(const u8 cpu_id, Unit* prev, Unit* next, TrapFrame* tf) {
        const u64 now = kernel::time::get_uptime_ns();
        const usize area_size = simd::fpu_area_size();
        const usize fpu_copy_size =
            (area_size <= UnitFpuState::SIZE) ? area_size : UnitFpuState::SIZE;

        if (prev) {
            if (prev->run_start_ns != 0) {
                prev->cpu_time_ns += now - prev->run_start_ns;
            }
            if (prev->is_user && prev->parent && prev->itimer_last_ns != 0 && now > prev->itimer_last_ns) {
                const u64 delta_ns = now - prev->itimer_last_ns;
                prev->itimer_last_ns = now;
                time::itimer::account_cpu_time(prev->parent, delta_ns, (tf->cs & 0x3) != 0);
            }
            prev->context.fs_base = rdmsr(MSR_FS_BASE);
            cpu_context_save(tf, &prev->context.cpu_ctx);
            if (tf->fpu_state) {
                memcpy(prev->context.fpu_ctx.area, tf->fpu_state, fpu_copy_size);
            } else {
                fpu_save(&prev->context.fpu_ctx);
            }
        }

        next->run_start_ns = now;
        next->itimer_last_ns = now;
        kernel::debug::profiler::record_ctx_switch(cpu_id, next, now);
        if (tf->fpu_state) {
            memcpy(tf->fpu_state, next->context.fpu_ctx.area, fpu_copy_size);
        } else {
            fpu_restore(&next->context.fpu_ctx);
        }
        cpu_context_load(&next->context.cpu_ctx, tf);

        g_per_cpu[cpu_id].current_ctx = &next->context;

        wrmsr(MSR_GS_BASE, reinterpret_cast<u64>(&g_per_cpu[cpu_id]));
        if (next->is_user) {
            wrmsr(MSR_KERNEL_GS_BASE, 0);
        }

        // only user units get the cr3 field set so we do not have to check for the type of unit
        const u64 target_cr3 = (next->cr3 != 0) ? next->cr3 : memory::get_pagetable_address();
        arch::x86_64::tlb::set_cpu_active_cr3(cpu_id, target_cr3);
        kernel::cpu::write_cr3(target_cr3);

        tss_set_rsp0(cpu_id, virt_raw(next->context.stack_pointer));
        wrmsr(MSR_FS_BASE, next->context.fs_base);
    }

    CpuScheduler* get_cpu_data(const u8 cpu_id) {
        return &global_scheduler.cpus[cpu_id];
    }

    void init_cpu(const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);

        cpu->idle_unit = setup_idle_unit(cpu_id);
        cpu->current_unit = nullptr;
        cpu->quantum_ticks = SCHEDULER_TICKS;
        cpu->ticks_remaining = cpu->quantum_ticks;
        cpu->assigned_units = 0;
        cpu->scheduler_enabled = false;
        cpu->ready_queue.clear();
        cpu->blocked_queue.clear();

        char name[32];
        snprintf(name, sizeof(name), "cpu%u", cpu_id);
        cpu->lock.init(name);

        // Each CPU gets a reaper unit that periodically frees terminated units.
        const UnitConfig reaper_cfg = {
            .name                 = "reaper_unit",
            .cpu_id               = cpu_id,
            .priority             = 5,
            .stack_size           = DEFAULT_UNIT_KERNEL_STACK_SIZE,
            .initial_handles      = nullptr,
            .initial_handle_count = 0,
            .is_idle              = false,
            .is_user              = false,
            .user_stack_size      = 0,
        };
        UnitManager::create(kernel::realm::REALM_SYSTEM, reaper_unit, nullptr, &reaper_cfg);
    }

    void enable_cpu(const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);
        cpu->ticks_remaining = cpu->quantum_ticks;
        __atomic_store_n(&cpu->scheduler_enabled, true, __ATOMIC_RELEASE);
    }

    void disable_cpu(const u8 cpu_id) {
        __atomic_store_n(&get_cpu_data(cpu_id)->scheduler_enabled, false, __ATOMIC_RELEASE);
    }

    void add_unit_to_cpu(Unit* unit, const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);

        u64 flags = 0;
        cpu->lock.lock_irqsave(flags);

        if (unit->state == UnitState::Terminated || unit->state == UnitState::Zombie) {
            cpu->lock.unlock_irqrestore(flags);
            return;
        }

        cpu->blocked_queue.remove(unit);
        if (cpu->current_unit == unit) {
            __atomic_store_n(
                reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Running), __ATOMIC_RELEASE
            );
            cpu->lock.unlock_irqrestore(flags);
            return;
        }
        __atomic_store_n(
            reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Ready), __ATOMIC_RELEASE
        );
        if (!cpu->ready_queue.contains(unit)) {
            if (kernel::debug::profiler::is_enabled()) {
                unit->ready_since_ns = time::get_uptime_ns();
            }
            unit->next = nullptr;
            cpu->ready_queue.push(unit);
        }

        bool need_ipi = false;
        if (cpu->scheduler_enabled && cpu->current_unit == cpu->idle_unit) {
            cpu->need_resched = true;
            need_ipi = (cpu_id != cpu_manager::get_current_cpu_id());
        }

        cpu->lock.unlock_irqrestore(flags);

        if (need_ipi) {
            const u32 target_apic_id = cpu_manager::get_apic_id(cpu_id);
            arch::x86_64::interrupts::apic::send_ipi(target_apic_id, IRQ_YIELD);
        }
    }

    void remove_unit_from_cpu(Unit* unit, const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);

        u64 flags = 0;
        cpu->lock.lock_irqsave(flags);

        if (cpu->ready_queue.remove(unit)) {
            unit->next = nullptr;
        }

        cpu->lock.unlock_irqrestore(flags);
    }


    static Unit* pick_next(CpuScheduler* cpu) {
        Unit* next = cpu->ready_queue.pop();
        return next ? next : cpu->idle_unit;
    }

    void yield_cpu(const u8 cpu_id, TrapFrame* tf) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);
        if (!cpu->scheduler_enabled || !tf) return;

        u64 flags = 0;
        cpu->lock.lock_irqsave(flags);

        Unit* prev = cpu->current_unit;
        const bool terminated = prev && prev->state == UnitState::Terminated;
        const bool blocked = prev && prev->state == UnitState::Blocked;
        const bool idle = prev && prev->is_idle;
        const bool can_requeue = prev && !terminated && !blocked && !idle && prev->state == UnitState::Running;

        Unit* reap_prev = nullptr;
        if (terminated) {
            cpu->ready_queue.remove(prev);
            cpu->blocked_queue.remove(prev);
            if (!__atomic_exchange_n(&prev->reaper_enqueued, true, __ATOMIC_ACQ_REL)) {
                reap_prev = prev;
            }
        } else if (can_requeue) {
            prev->state = UnitState::Ready;
            if (kernel::debug::profiler::is_enabled()) {
                prev->ready_since_ns = time::get_uptime_ns();
            }
            cpu->ready_queue.push(prev);
        }

        Unit* next = pick_next(cpu);

        // Nothing changed – just reset the quantum and continue.
        if (next == prev && !terminated && !blocked) {
            prev->state = UnitState::Running;
            cpu->ticks_remaining = cpu->quantum_ticks;
            cpu->need_resched = false;
            cpu->lock.unlock_irqrestore(flags);
            return;
        }

        next->state = UnitState::Running;
        cpu->current_unit = next;
        cpu->ticks_remaining = cpu->quantum_ticks;
        cpu->need_resched = false;

        time::sleep_timer::set_quantum_deadline(
            cpu_id, time::get_uptime_ns() + arch::x86_64::interrupts::apic::QUANTUM_NS
        );

        // Unlock before touching the TrapFrame or waking the reaper; IRQs are still off.
        cpu->lock.unlock();

        if (reap_prev) {
            cpu->reaper.enqueue(reap_prev);
        }

        do_switch(cpu_id, terminated ? nullptr : prev, next, tf);
    }

    void tick_cpu(const u8 cpu_id, TrapFrame* frame) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);
        if (!cpu->scheduler_enabled) return;

        if (kernel::debug::profiler::is_enabled() && frame) {
            const Unit* cur = cpu->current_unit;
            const bool is_idle = (!cur || cur->is_idle);
            const bool is_user = (frame->cs & 0x3ULL) != 0;
            kernel::debug::profiler::record_tick(cpu_id, is_idle, is_user, frame->rip, cpu->ready_queue.size());
        }

        bool should_yield = false;

        // Decrement remaining ticks atomically; yield when the slice expires.
        if (cpu->ticks_remaining > 0) {
            const u32 prev = __sync_fetch_and_sub(&cpu->ticks_remaining, 1);
            should_yield = (prev == 1);
        }

        // Also yield if another path (e.g. add_unit_to_cpu) raised need_resched.
        if (__sync_lock_test_and_set(&cpu->need_resched, false)) {
            should_yield = true;
        }

        if (should_yield) {
            yield_cpu(cpu_id, frame);
        }
    }

    Unit* get_current_unit_on_cpu(const u8 cpu_id) {
        return get_cpu_data(cpu_id)->current_unit;
    }

    bool is_cpu_enabled(const u8 cpu_id) {
        return get_cpu_data(cpu_id)->scheduler_enabled;
    }

    void add_blocked_unit(Unit* unit, const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);

        // Remove from ready/blocked queues first so intrusive links stay valid.
        {
            SpinlockGuardIrq guard(cpu->lock);
            cpu->ready_queue.remove(unit);
            cpu->blocked_queue.remove(unit);
            unit->next = nullptr;
            unit->state = UnitState::Blocked;
            cpu->blocked_queue.push(unit);

            if (unit == cpu->current_unit) {
                cpu->need_resched = true;
            }
        }
    }

    void remove_blocked_unit(Unit* unit) {
        CpuScheduler* cpu = get_cpu_data(unit->cpu_id);
        {
            SpinlockGuardIrq guard(cpu->lock);
            // IntrusiveQueue::remove clears unit->next only if unit was found;
            // never clobber unit->next when unit is already on ready_queue.
            cpu->blocked_queue.remove(unit);
        }
    }

    void wake_sleeping_units(const u8 cpu_id) {
        CpuScheduler* cpu = get_cpu_data(cpu_id);
        const u64 now = time::get_uptime_ns();

        u64 new_min = 0;
        bool need_ipi = false;

        {
            SpinlockGuardIrq guard(cpu->lock);

            // Extract all units whose sleep deadline has passed or that are already
            // marked Ready (e.g. woken by an event before the timer fired).
            Unit* woken = cpu->blocked_queue.extract_if([&](const Unit* u) -> bool {
                return u->sleep_context.wakeup_ns <= now || u->state == UnitState::Ready;
            });

            // Recalculate the earliest remaining wakeup so the sleep timer can be
            // programmed accurately.
            cpu->blocked_queue.for_each([&](const Unit* u) {
                if (new_min == 0 || u->sleep_context.wakeup_ns < new_min) {
                    new_min = u->sleep_context.wakeup_ns;
                }
            });

            bool any_woken = false;
            while (woken) {
                Unit* next = woken->next;
                woken->next = nullptr;
                woken->sleep_context.wakeup_ns = 0;
                if (woken->state != UnitState::Terminated && woken->state != UnitState::Zombie) {
                    woken->state = UnitState::Ready;
                    if (!cpu->ready_queue.contains(woken)) {
                        if (kernel::debug::profiler::is_enabled()) {
                            woken->ready_since_ns = now;
                        }
                        cpu->ready_queue.push(woken);
                    }
                    any_woken = true;
                }
                woken = next;
            }

            if (any_woken && cpu->scheduler_enabled && cpu->current_unit == cpu->idle_unit) {
                cpu->need_resched = true;
                need_ipi = (cpu_id != cpu_manager::get_current_cpu_id());
            }
        }

        if (need_ipi) {
            const u32 target_apic_id = cpu_manager::get_apic_id(cpu_id);
            arch::x86_64::interrupts::apic::send_ipi(target_apic_id, IRQ_YIELD);
        }

        time::sleep_timer::update_min_wakeup(cpu_id, new_min);
    }
} // namespace kernel::scheduling::cpu_scheduler
