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
    static void do_switch(const u8 cpu_id, Unit* save_prev, Unit* release_prev, Unit* next, TrapFrame* tf) {
        const u64 now = kernel::time::get_uptime_ns();
        const usize area_size = simd::fpu_area_size();
        const usize fpu_copy_size =
            (area_size <= UnitFpuState::SIZE) ? area_size : UnitFpuState::SIZE;

        if (save_prev) {
            if (save_prev->run_start_ns != 0) {
                save_prev->cpu_time_ns += now - save_prev->run_start_ns;
            }
            if (save_prev->is_user && save_prev->parent && save_prev->itimer_last_ns != 0 &&
                now > save_prev->itimer_last_ns) {
                const u64 delta_ns = now - save_prev->itimer_last_ns;
                save_prev->itimer_last_ns = now;
                time::itimer::account_cpu_time(save_prev->parent, delta_ns, (tf->cs & 0x3) != 0);
            }
            save_prev->context.fs_base = rdmsr(MSR_FS_BASE);
            cpu_context_save(tf, &save_prev->context.cpu_ctx);
            if (tf->fpu_state) {
                memcpy(save_prev->context.fpu_ctx.area, tf->fpu_state, fpu_copy_size);
            } else {
                fpu_save(&save_prev->context.fpu_ctx);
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

        // Defer clearing `release_prev->on_cpu = false` until isr_common_entry has
        // switched RSP off `release_prev`'s kernel stack onto GsData::iret_frame.
        g_per_cpu[cpu_id].deferred_on_cpu =
            (release_prev && !release_prev->is_idle) ? &release_prev->on_cpu : nullptr;
    }

    volatile bool* take_deferred_on_cpu(const u8 cpu_id) {
        volatile bool* ptr = g_per_cpu[cpu_id].deferred_on_cpu;
        g_per_cpu[cpu_id].deferred_on_cpu = nullptr;
        return ptr;
    }

    CpuScheduler* get_cpu_data(const u8 cpu_id) {
        return &global_scheduler.cpus[cpu_id];
    }

    CpuScheduler* lock_unit_cpu(Unit* unit, u8& out_cpu_id, u64& out_flags) {
        while (true) {
            const u8 c = __atomic_load_n(&unit->cpu_id, __ATOMIC_ACQUIRE);
            CpuScheduler* cpu = get_cpu_data(c);
            cpu->lock.lock_irqsave(out_flags);
            if (__atomic_load_n(&unit->cpu_id, __ATOMIC_ACQUIRE) == c) {
                out_cpu_id = c;
                return cpu;
            }
            cpu->lock.unlock_irqrestore(out_flags);
        }
    }

    static u8 find_idle_cpu(const u8 exclude_cpu) {
        const u32 n = global_scheduler.num_cpus;
        if (n <= 1) return 0xFF;

        static u32 rr_hint = 0;
        const u32 start = __atomic_fetch_add(&rr_hint, 1u, __ATOMIC_RELAXED) % n;

        for (u32 offset = 0; offset < n; ++offset) {
            const u32 i = (start + offset) % n;
            if (i == exclude_cpu) continue;
            CpuScheduler& cand = global_scheduler.cpus[i];
            if (!__atomic_load_n(&cand.scheduler_enabled, __ATOMIC_ACQUIRE)) continue;
            const Unit* cur = __atomic_load_n(&cand.current_unit, __ATOMIC_RELAXED);
            if (cur == cand.idle_unit && cand.ready_queue.size() == 0) {
                return static_cast<u8>(i);
            }
        }
        return 0xFF;
    }

    // Attempts to steal one unpinned, off-CPU Ready unit from the busiest remote CPU.
    // Must be called with IRQs disabled and NO CPU locks held.
    static Unit* try_steal_unit(const u8 thief_cpu_id) {
        const u32 n = global_scheduler.num_cpus;
        if (n <= 1) return nullptr;

        u8 best_victim = 0xFF;
        usize best_depth = 0;
        const u32 start = (static_cast<u32>(thief_cpu_id) + 1u) % n;

        for (u32 offset = 0; offset < n; ++offset) {
            const u32 i = (start + offset) % n;
            if (i == thief_cpu_id) continue;
            const CpuScheduler& cand = global_scheduler.cpus[i];
            if (!__atomic_load_n(&cand.scheduler_enabled, __ATOMIC_ACQUIRE)) continue;
            const usize depth = cand.ready_queue.size();
            if (depth > best_depth) {
                best_depth = depth;
                best_victim = static_cast<u8>(i);
            }
        }

        if (best_victim == 0xFF) {
            return nullptr;
        }

        CpuScheduler* victim = get_cpu_data(best_victim);
        if (!victim->lock.try_lock()) {
            return nullptr;
        }

        Unit* stolen = victim->ready_queue.pop_first_matching([&](const Unit* cand) -> bool {
            if (!cand || cand->pinned || cand->is_idle || cand == victim->current_unit) {
                return false;
            }
            const auto st = static_cast<UnitState>(
                __atomic_load_n(reinterpret_cast<const u8*>(&cand->state), __ATOMIC_ACQUIRE)
            );
            if (st != UnitState::Ready) {
                return false;
            }
            return !__atomic_load_n(&cand->on_cpu, __ATOMIC_ACQUIRE);
        });

        if (stolen) {
            __atomic_store_n(&stolen->cpu_id, thief_cpu_id, __ATOMIC_RELEASE);
            on_unit_unassigned(best_victim);
            on_unit_assigned(thief_cpu_id);
        }

        victim->lock.unlock();
        return stolen;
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

    void add_unit_auto(Unit* unit) {
        if (!unit) return;

        u8 old_cpu_id = 0;
        u64 flags = 0;
        CpuScheduler* old_cpu = lock_unit_cpu(unit, old_cpu_id, flags);

        const auto st = static_cast<UnitState>(
            __atomic_load_n(reinterpret_cast<const u8*>(&unit->state), __ATOMIC_ACQUIRE)
        );
        if (st == UnitState::Terminated || st == UnitState::Zombie) {
            old_cpu->lock.unlock_irqrestore(flags);
            return;
        }

        old_cpu->blocked_queue.remove(unit);

        if (old_cpu->current_unit == unit) {
            __atomic_store_n(
                reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Running), __ATOMIC_RELEASE
            );
            old_cpu->lock.unlock_irqrestore(flags);
            return;
        }

        if (old_cpu->ready_queue.contains(unit)) {
            __atomic_store_n(
                reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Ready), __ATOMIC_RELEASE
            );
            old_cpu->lock.unlock_irqrestore(flags);
            return;
        }

        // Idle-Wakeup-Placement: if this unpinned, off-CPU unit's home CPU is busy,
        // place it directly on an idle remote CPU for immediate parallelism.
        // Never migrate while `on_cpu` is still true (old CPU is still unwinding on
        // this unit's kernel stack until iretq).
        const bool on_cpu = __atomic_load_n(&unit->on_cpu, __ATOMIC_ACQUIRE);
        const bool old_busy = (old_cpu->current_unit != old_cpu->idle_unit) || !old_cpu->ready_queue.empty();
        u8 target_cpu_id = old_cpu_id;
        if (!unit->pinned && !unit->is_idle && !on_cpu && old_busy && global_scheduler.num_cpus > 1) {
            const u8 idle_cpu = find_idle_cpu(old_cpu_id);
            if (idle_cpu != 0xFF) {
                target_cpu_id = idle_cpu;
            }
        }

        if (target_cpu_id != old_cpu_id) {
            __atomic_store_n(
                reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Ready), __ATOMIC_RELEASE
            );
            __atomic_store_n(&unit->cpu_id, target_cpu_id, __ATOMIC_RELEASE);
            on_unit_unassigned(old_cpu_id);
            on_unit_assigned(target_cpu_id);
            old_cpu->lock.unlock_irqrestore(flags);

            u8 dst_id = 0;
            u64 dst_flags = 0;
            CpuScheduler* dst_cpu = lock_unit_cpu(unit, dst_id, dst_flags);
            const auto dst_st = static_cast<UnitState>(
                __atomic_load_n(reinterpret_cast<const u8*>(&unit->state), __ATOMIC_ACQUIRE)
            );
            if (dst_st == UnitState::Terminated || dst_st == UnitState::Zombie) {
                dst_cpu->lock.unlock_irqrestore(dst_flags);
                return;
            }
            dst_cpu->blocked_queue.remove(unit);
            if (dst_cpu->current_unit == unit) {
                __atomic_store_n(
                    reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Running), __ATOMIC_RELEASE
                );
                dst_cpu->lock.unlock_irqrestore(dst_flags);
                return;
            }
            __atomic_store_n(
                reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Ready), __ATOMIC_RELEASE
            );
            if (!dst_cpu->ready_queue.contains(unit)) {
                if (kernel::debug::profiler::is_enabled()) {
                    unit->ready_since_ns = time::get_uptime_ns();
                }
                unit->next = nullptr;
                dst_cpu->ready_queue.push(unit);
            }
            bool need_ipi = false;
            if (dst_cpu->scheduler_enabled && dst_cpu->current_unit == dst_cpu->idle_unit) {
                dst_cpu->need_resched = true;
                need_ipi = (dst_id != cpu_manager::get_current_cpu_id());
            }
            dst_cpu->lock.unlock_irqrestore(dst_flags);

            if (need_ipi) {
                const u32 target_apic_id = cpu_manager::get_apic_id(dst_id);
                arch::x86_64::interrupts::apic::send_ipi(target_apic_id, IRQ_YIELD);
            }
            return;
        }

        __atomic_store_n(
            reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Ready), __ATOMIC_RELEASE
        );
        if (kernel::debug::profiler::is_enabled()) {
            unit->ready_since_ns = time::get_uptime_ns();
        }
        unit->next = nullptr;
        old_cpu->ready_queue.push(unit);

        bool need_ipi = false;
        if (old_cpu->scheduler_enabled && old_cpu->current_unit == old_cpu->idle_unit) {
            old_cpu->need_resched = true;
            need_ipi = (old_cpu_id != cpu_manager::get_current_cpu_id());
        }
        old_cpu->lock.unlock_irqrestore(flags);

        if (need_ipi) {
            const u32 target_apic_id = cpu_manager::get_apic_id(old_cpu_id);
            arch::x86_64::interrupts::apic::send_ipi(target_apic_id, IRQ_YIELD);
        }
    }

    void remove_unit_auto(Unit* unit) {
        if (!unit) return;

        u8 cpu_id = 0;
        u64 flags = 0;
        CpuScheduler* cpu = lock_unit_cpu(unit, cpu_id, flags);
        if (cpu->ready_queue.remove(unit)) {
            unit->next = nullptr;
        }
        cpu->lock.unlock_irqrestore(flags);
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

        Unit* next = cpu->ready_queue.pop();

        // Idle-Pull Work-Stealing: before going idle, try to steal one ready
        // unpinned unit from the busiest remote CPU.
        if (!next && global_scheduler.num_cpus > 1) {
            // Publish idle_unit as current_unit before briefly dropping cpu->lock
            // so a concurrent wakeup of a blocked `prev` enqueues `prev` instead
            // of assuming it is still running on this CPU.
            cpu->current_unit = cpu->idle_unit;
            cpu->lock.unlock();

            Unit* stolen = try_steal_unit(cpu_id);

            cpu->lock.lock();
            if (stolen) {
                const auto stolen_st = static_cast<UnitState>(
                    __atomic_load_n(reinterpret_cast<const u8*>(&stolen->state), __ATOMIC_ACQUIRE)
                );
                if (stolen_st != UnitState::Terminated && stolen_st != UnitState::Zombie) {
                    next = stolen;
                }
            }
            if (!next) {
                next = cpu->ready_queue.pop();
            }
        }
        if (!next) {
            next = cpu->idle_unit;
        }

        // Nothing changed – just reset the quantum and continue (also covers
        // the case where a blocked `prev` was woken onto this CPU during steal).
        if (next == prev && !terminated) {
            prev->state = UnitState::Running;
            if (!prev->is_idle) {
                __atomic_store_n(&prev->on_cpu, true, __ATOMIC_RELEASE);
            }
            cpu->current_unit = prev;
            cpu->ticks_remaining = cpu->quantum_ticks;
            cpu->need_resched = false;
            cpu->lock.unlock_irqrestore(flags);
            return;
        }

        next->state = UnitState::Running;
        if (!next->is_idle) {
            __atomic_store_n(&next->on_cpu, true, __ATOMIC_RELEASE);
        }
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

        do_switch(cpu_id, terminated ? nullptr : prev, prev, next, tf);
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
        if (!unit) return;
        u8 cpu_id = 0;
        u64 flags = 0;
        CpuScheduler* cpu = lock_unit_cpu(unit, cpu_id, flags);
        // IntrusiveQueue::remove clears unit->next only if unit was found;
        // never clobber unit->next when unit is already on ready_queue.
        cpu->blocked_queue.remove(unit);
        cpu->lock.unlock_irqrestore(flags);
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
