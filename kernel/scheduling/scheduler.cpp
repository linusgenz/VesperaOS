//
// Created by Linus on 17.07.25.
//

#include <arch/x86_64/apic.h>
#include <arch/x86_64/cpu/msr.h>
#include <drivers/serial/serial.h>
#include <klib/string.h>
#include <realm/realm.h>
#include <units/unit.h>
#include <vespera/log.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/scheduling.h>
#include <vespera/time.h>
#include <vespera/time/itimer.h>

#include "cpu/cpu_manager.h"
#include "cpu_scheduler.h"
#include "scheduler_types.h"
#include "vespera/unit/unit_manager.h"

namespace syscalls::internal {
    void dump_futex_state_serial();
}

namespace kernel::scheduling {
    GlobalScheduler global_scheduler = {{}};

    void init(u32 num_cpus) {
        global_scheduler.num_cpus = num_cpus;
        global_scheduler.rr_cursor = 0;
        global_scheduler.initialized = true;

        for (u32 i = 0; i < num_cpus; i++) {
            cpu_scheduler::init_cpu(i);
        }
    }

    u8 select_target_cpu() {
        if (!global_scheduler.initialized || global_scheduler.num_cpus <= 1) {
            return 0;
        }

        const u32 n = global_scheduler.num_cpus;
        const u32 start = __atomic_fetch_add(&global_scheduler.rr_cursor, 1u, __ATOMIC_RELAXED) % n;

        bool found = false;
        u8 best_cpu = 0;
        u32 best_runnable = U32_MAX;
        u32 best_assigned = U32_MAX;

        for (u32 offset = 0; offset < n; ++offset) {
            const u32 i = (start + offset) % n;
            const auto& cpu = global_scheduler.cpus[i];
            if (!__atomic_load_n(&cpu.scheduler_enabled, __ATOMIC_ACQUIRE)) {
                continue;
            }
            const auto* ci = cpu_manager::get_cpu_info_by_index(i);
            if (!ci) {
                continue;
            }
            cpu_manager::CpuState st{};
            __atomic_load(&ci->state, &st, __ATOMIC_ACQUIRE);
            if (st != cpu_manager::CpuState::Online) {
                continue;
            }

            u32 runnable = static_cast<u32>(cpu.ready_queue.size());
            const Unit* cur = __atomic_load_n(&cpu.current_unit, __ATOMIC_RELAXED);
            if (cur && !cur->is_idle) {
                ++runnable;
            }
            const u32 assigned = __atomic_load_n(&cpu.assigned_units, __ATOMIC_RELAXED);

            if (!found || runnable < best_runnable || (runnable == best_runnable && assigned < best_assigned)) {
                found = true;
                best_cpu = static_cast<u8>(i);
                best_runnable = runnable;
                best_assigned = assigned;
            }
        }

        if (found) {
            return best_cpu;
        }

        for (u32 offset = 0; offset < n; ++offset) {
            const u32 i = (start + offset) % n;
            const auto* ci = cpu_manager::get_cpu_info_by_index(i);
            if (!ci) {
                continue;
            }
            cpu_manager::CpuState st{};
            __atomic_load(&ci->state, &st, __ATOMIC_ACQUIRE);
            if (st != cpu_manager::CpuState::Online) {
                continue;
            }
            const u32 assigned = __atomic_load_n(&global_scheduler.cpus[i].assigned_units, __ATOMIC_RELAXED);
            if (!found || assigned < best_assigned) {
                found = true;
                best_cpu = static_cast<u8>(i);
                best_assigned = assigned;
            }
        }

        return found ? best_cpu : 0;
    }

    void on_unit_assigned(const u8 cpu_id) {
        if (!global_scheduler.initialized || cpu_id >= global_scheduler.num_cpus) {
            return;
        }
        __atomic_fetch_add(&global_scheduler.cpus[cpu_id].assigned_units, 1u, __ATOMIC_RELAXED);
    }

    void on_unit_unassigned(const u8 cpu_id) {
        if (!global_scheduler.initialized || cpu_id >= global_scheduler.num_cpus) {
            return;
        }
        u32 prev = __atomic_load_n(&global_scheduler.cpus[cpu_id].assigned_units, __ATOMIC_RELAXED);
        while (prev > 0) {
            if (__atomic_compare_exchange_n(
                    &global_scheduler.cpus[cpu_id].assigned_units, &prev, prev - 1u, true,
                    __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                break;
            }
        }
    }

    void add_unit(Unit* unit) {
        if (!unit || !global_scheduler.initialized) return;

        const u8 cpu_id = unit->cpu_id;
        if (cpu_id >= global_scheduler.num_cpus) return;

        cpu_scheduler::add_unit_to_cpu(unit, cpu_id);
    }

    void remove_unit(Unit* unit) {
        if (!unit || !global_scheduler.initialized) return;

        const u8 cpu_id = unit->cpu_id;
        if (cpu_id >= global_scheduler.num_cpus) return;

        cpu_scheduler::remove_unit_from_cpu(unit, cpu_id);
    }

    void yield() {
        asm volatile("int $0x23");
    }

    void yield_cpu(u8 cpu_id, TrapFrame* frame) {
        cpu_scheduler::yield_cpu(cpu_id, frame);
    }

    void enable_on_cpu(u8 cpu_id) {
        if (cpu_id >= global_scheduler.num_cpus) return;

        cpu_scheduler::enable_cpu(cpu_id);
        yield();
    }

    void disable_on_cpu(u8 cpu_id) {
        if (cpu_id >= global_scheduler.num_cpus) return;

        cpu_scheduler::disable_cpu(cpu_id);
    }

    void add_blocked_unit(Unit* unit, u8 cpu_id) {
        cpu_scheduler::add_blocked_unit(unit, cpu_id);
    }

    void remove_blocked_unit(Unit* unit) {
        cpu_scheduler::remove_blocked_unit(unit);
    }

    bool is_curent_cpu_enabled() {
        const u8 cpu_id = cpu_manager::get_current_cpu_id();
        return cpu_scheduler::is_cpu_enabled(cpu_id);
    }

    bool set_fs_base(u64 addr) {
        Unit* u = get_current_unit();
        if (!u) return false;
        u->context.fs_base = addr;
        wrmsr(MSR_FS_BASE, addr);
        return true;
    }

    bool get_fs_base(u64* out) {
        const Unit* u = get_current_unit();
        if (!u || !out) return false;
        *out = u->context.fs_base;
        return true;
    }

    bool is_current_unit_idle() {
        const Unit* u = get_current_unit();
        return !u || u->is_idle;
    }

    Unit* get_current_unit() {
        const u32 cpu_id = cpu_manager::get_current_cpu_id();
        if (!global_scheduler.cpus[cpu_id].scheduler_enabled) return nullptr;
        return cpu_scheduler::get_current_unit_on_cpu(cpu_id);
    }

    Realm* get_current_realm() {
        const Unit* u = get_current_unit();
        if (!u) return nullptr;
        return u->parent;
    }

    u64 get_realm_cpu_time_ns(const RealmId realm_id) {
        const Realm* realm = RealmManager::get(realm_id);
        if (!realm) return 0;

        const Unit* current = get_current_unit();
        u64 total_ns = 0;

        for (const Unit* u = realm->unit_list; u; u = u->realm_next) {
            total_ns += u->cpu_time_ns;
            if (u == current && u->run_start_ns != 0) total_ns += time::get_uptime_ns() - u->run_start_ns;
        }

        return total_ns;
    }

    u64 get_unit_cpu_time_ns(const UnitId unit_id) {
        const Unit* u = UnitManager::get(unit_id);
        if (!u) return 0;

        return u->cpu_time_ns;
    }

    UnitId get_current_unit_id() {
        if (!is_curent_cpu_enabled()) return 0;
        const Unit* u = get_current_unit();
        return (u && u->id) ? u->id : 0;
    }

    RealmId get_current_realm_id() {
        if (!is_curent_cpu_enabled()) return 0;
        const Unit* u = get_current_unit();
        return (u && u->rid) ? u->rid : 0;
    }

    capability_set get_current_capabilities() {
        Realm* r = get_current_realm();
        if (!r) return 0;

        return r->capabilities;
    }

    const char* get_current_cwd() {
        const Unit* u = get_current_unit();
        if (!u) return "/";
        const Realm* realm = u->parent;
        if (!realm) return "/";
        return realm->cwd_path;
    }

    bool set_current_cwd(const char* abs_path) {
        Unit* u = get_current_unit();
        if (!u) return false;
        Realm* realm = u->parent;
        if (!realm) return false;

        SpinlockGuardIrq g(realm->lock);
        strncpy(realm->cwd_path, abs_path, sizeof(realm->cwd_path) - 1);
        realm->cwd_path[sizeof(realm->cwd_path) - 1] = '\0';
        return true;
    }

    bool is_initialized() {
        return global_scheduler.initialized;
    }

    u32 get_num_cpus() {
        return global_scheduler.num_cpus;
    }

    void wake_sleeping_units(u8 cpu_id) {
        cpu_scheduler::wake_sleeping_units(cpu_id);
    }

    void tick_cpu(u8 cpu_id, TrapFrame* frame) {
        cpu_scheduler::tick_cpu(cpu_id, frame);
    }

    bool on_user_fault(TrapFrame* frame, Signal sig, const char* fault_name, void* fault_addr, i32 si_code) {
        if (!(frame->cs & 0x3)) {
            return false;
        }

        Unit* u = get_current_unit();
        if (!u) {
            return false;
        }

        if (signal_deliver_sync(u, sig, frame, fault_addr, si_code)) {
            return true;
        }

        if (Realm* realm = u->parent) {
            Log::print_ln("[%llu]  %s (core dumped)  %s (rip=0x%llx addr=0x%llx err=0x%llx)",
                static_cast<u64>(realm->id), fault_name, realm->name,
                frame->rip, reinterpret_cast<u64>(fault_addr), frame->error_code);
        }

        signal_default(u, sig);
        return true;
    }

    void on_timer_tick(TrapFrame* frame) {
        Unit* u = get_current_unit();
        if (u && u->is_user && u->state == UnitState::Running && u->parent) {
            const u64 now = time::get_uptime_ns();
            if (u->itimer_last_ns != 0 && now > u->itimer_last_ns) {
                const u64 delta_ns = now - u->itimer_last_ns;
                u->itimer_last_ns = now;
                time::itimer::account_cpu_time(u->parent, delta_ns, (frame->cs & 0x3) != 0);
            } else {
                u->itimer_last_ns = now;
            }
        }

        if (!(frame->cs & 0x3)) {
            return;
        }

        if (u && u->is_user && u->state == UnitState::Running) {
            signal_dispatch(u, frame);
        }
    }

    void on_syscall_exit(u64 ret) {
        Unit* u = get_current_unit();
        if (!u || !u->is_user) {
            return;
        }

        TrapFrame* trap = &u->context.current_trap_frame;
        if (u->context.use_iret_return == 0) {
            trap->rax = ret;
        }
        signal_dispatch(u, trap);

        if (u->context.restore_fpu_on_exit != 0) {
            u->context.restore_fpu_on_exit = 0;
            fpu_restore(&u->context.fpu_ctx);
        }
    }

    static void dump_queue_ids(const IntrusiveQueue<Unit>& q) {
        char buf[32];
        const Unit* cur = q.front();
        usize steps = 0;
        while (cur && steps < 16) {
            const int n = snprintf(buf, sizeof(buf), "%su%llu",
                                   steps == 0 ? "" : ",",
                                   static_cast<unsigned long long>(cur->id));
            if (n > 0) serial::write(buf, static_cast<usize>(n));
            cur = __atomic_load_n(&cur->next, __ATOMIC_RELAXED);
            ++steps;
        }
        if (cur) {
            serial::write(",...", 4);
        }
    }

    void dump_debug_state() {
        static bool s_dump_active = false;
        if (__atomic_exchange_n(&s_dump_active, true, __ATOMIC_ACQ_REL)) {
            return;
        }

        auto sputs = [](const char* s) {
            if (s) serial::write(s, strlen(s));
        };

        const u64 uptime_ms = time::get_uptime_ms();
        const u8 self_cpu = cpu_manager::get_current_cpu_id();
        char buf[256];

        int h = snprintf(
            buf, sizeof(buf),
            "\n================ [F12] SCHEDULER & UNIT DUMP (uptime=%llums, dump_cpu=%u) ================\n",
            static_cast<unsigned long long>(uptime_ms),
            static_cast<unsigned>(self_cpu)
        );
        if (h > 0) serial::write(buf, static_cast<usize>(h));

        sputs("--- CPUs ---\n");
        const u32 n = global_scheduler.num_cpus;
        for (u32 i = 0; i < n; ++i) {
            const auto& cpu = global_scheduler.cpus[i];
            const auto* ci = cpu_manager::get_cpu_info_by_index(i);
            cpu_manager::CpuState st = cpu_manager::CpuState::Offline;
            if (ci) {
                __atomic_load(&ci->state, &st, __ATOMIC_ACQUIRE);
            }

            const Unit* cur = __atomic_load_n(&cpu.current_unit, __ATOMIC_RELAXED);
            const u64 ticks = arch::x86_64::interrupts::apic::get_ticks(static_cast<u8>(i));
            const u32 assigned = __atomic_load_n(&cpu.assigned_units, __ATOMIC_RELAXED);
            const usize r_sz = cpu.ready_queue.size();
            const usize b_sz = cpu.blocked_queue.size();

            int m = snprintf(
                buf, sizeof(buf),
                "  CPU %u: on=%u sched=%u lock=%u resched=%u ticks=%-7llu asgn=%-2u rdy=%zu[",
                i,
                (st == cpu_manager::CpuState::Online) ? 1u : 0u,
                __atomic_load_n(&cpu.scheduler_enabled, __ATOMIC_RELAXED) ? 1u : 0u,
                cpu.lock.is_locked() ? 1u : 0u,
                __atomic_load_n(&cpu.need_resched, __ATOMIC_RELAXED) ? 1u : 0u,
                static_cast<unsigned long long>(ticks),
                assigned,
                r_sz
            );
            if (m > 0) serial::write(buf, static_cast<usize>(m));
            dump_queue_ids(cpu.ready_queue);

            m = snprintf(buf, sizeof(buf), "] blk=%zu[", b_sz);
            if (m > 0) serial::write(buf, static_cast<usize>(m));
            dump_queue_ids(cpu.blocked_queue);

            if (cur) {
                const char* uname = cur->name ? cur->name : "?";
                m = snprintf(buf, sizeof(buf), "] cur=u%llu(r%llu,%s)\n",
                             static_cast<unsigned long long>(cur->id),
                             static_cast<unsigned long long>(cur->rid),
                             uname);
            } else {
                m = snprintf(buf, sizeof(buf), "] cur=null\n");
            }
            if (m > 0) serial::write(buf, static_cast<usize>(m));
        }

        UnitManager::dump_units_serial();
        syscalls::internal::dump_futex_state_serial();

        sputs("==========================================================================================\n");

        __atomic_store_n(&s_dump_active, false, __ATOMIC_RELEASE);
    }
} // namespace kernel::scheduling
