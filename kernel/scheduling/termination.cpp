// unit_termination.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 18.03.26.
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

#include "termination.h"

#include <arch/x86_64/apic.h>
#include <cpu/cpu_manager.h>
#include <realm/realm.h>
#include <scheduling/scheduler_types.h>
#include <units/unit.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/kerrno.h>
#include <vespera/log.h>
#include <vespera/realm/exit_code_table.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/scheduling.h>
#include <vespera/system/system_manager.h>
#include <vespera/time.h>

#include "../arch/x86_64/interrupts/interrupts_internal.h"
#include "cpu_scheduler.h"
#include "drivers/serial/serial.h"

static void finish_terminate_unit(Unit* unit, i32 exit_code, u8 self_cpu_id) {
    if (unit->run_start_ns != 0) {
        unit->cpu_time_ns += kernel::time::get_uptime_ns() - unit->run_start_ns;
        unit->run_start_ns = 0;
    }

    u8 target_cpu_id = 0;
    u64 lock_flags = 0;
    auto* target_cpu = kernel::scheduling::cpu_scheduler::lock_unit_cpu(unit, target_cpu_id, lock_flags);

    bool do_enqueue = false;
    bool send_ipi = false;

    unit->exit_code = exit_code;
    __atomic_store_n(
        reinterpret_cast<u8*>(&unit->state), static_cast<u8>(UnitState::Terminated), __ATOMIC_RELEASE
    );

    target_cpu->ready_queue.remove(unit);
    target_cpu->blocked_queue.remove(unit);

    if (target_cpu->current_unit == unit) {
        if (target_cpu_id == self_cpu_id) {
            // Self-termination (IRQs disabled): keep current_unit == unit so the
            // immediately following yield() sees prev == unit as Terminated,
            // enqueues it to the reaper, and defers unit->on_cpu = false until
            // isr_common_entry switches off unit's kernel stack.
            target_cpu->need_resched = true;
        } else {
            // Unit is actively executing on another core: request an immediate reschedule
            // via IPI and let that core's yield_cpu() enqueue it to its reaper once it has
            // switched off the unit's stack.
            target_cpu->need_resched = true;
            send_ipi = true;
        }
    } else {
        do_enqueue = !__atomic_exchange_n(&unit->reaper_enqueued, true, __ATOMIC_ACQ_REL);
    }

    target_cpu->lock.unlock_irqrestore(lock_flags);

    if (do_enqueue) {
        target_cpu->reaper.enqueue(unit);
    }

    if (send_ipi) {
        const u32 target_apic_id = cpu_manager::get_apic_id(target_cpu_id);
        arch::x86_64::interrupts::apic::send_ipi(target_apic_id, IRQ_YIELD);
    }
}

namespace kernel::scheduling {
    static void finalize_realm_exit(Realm* realm, i32 exit_code) {
        SpinlockGuardIrq g(realm->lock);
        realm->exit_code = exit_code;
        ExitCodeTable::store(realm->id, exit_code);
        realm->exited = true;
    }

    static void wake_realm_waiters(Realm* realm) {
        realm->wait_queue.wake_all();
        if (realm->parent_id != 0) {
            if (Realm* parent = RealmManager::get(realm->parent_id)) {
                parent->child_wait_queue.wake_all();
            }
        }
    }

    /// Claims termination ownership for all not-yet-terminating units in @p realm,
    /// wakes realm waiters, terminates all remote/sibling units (sending IPIs to
    /// cores actively executing them), and finally terminates @p self_unit if it
    /// belongs to @p realm and was claimed by this call.
    ///
    /// @return true if @p self_unit was claimed and terminated by this call.
    static bool terminate_realm_units(Realm* realm, i32 unit_exit_code, Unit* self_unit, u8 self_cpu_id) {
        static constexpr usize MAX_SNAPSHOT = 256;
        Unit* snapshot[MAX_SNAPSHOT];
        usize count = 0;
        bool self_claimed = false;

        {
            SpinlockGuardIrq g(realm->lock);
            for (Unit* u = realm->unit_list; u; u = u->realm_next) {
                if (__atomic_exchange_n(&u->terminating, true, __ATOMIC_ACQ_REL)) {
                    continue;
                }
                if (u == self_unit) {
                    self_claimed = true;
                } else if (count < MAX_SNAPSHOT) {
                    snapshot[count++] = u;
                }
            }
        }

        // Wake waiters before remote reapers can finish tearing down the realm.
        wake_realm_waiters(realm);

        for (usize i = 0; i < count; ++i) {
            finish_terminate_unit(snapshot[i], unit_exit_code, self_cpu_id);
        }

        if (self_claimed) {
            finish_terminate_unit(self_unit, unit_exit_code, self_cpu_id);
        }

        return self_claimed;
    }

    [[noreturn]] static void kill_realm_internal(Realm* realm, Signal sig, const char* reason) {
        if (!realm) {
            Log::error("kill_realm_internal: null realm (%s)", reason);
            SystemManager::system_panic("Null realm", -KENOCTXFLT);
        }

        kernel::cpu::disable_interrupts();
        const u8 self_cpu_id = cpu_manager::get_current_cpu_id();
        Unit* self = cpu_scheduler::get_cpu_data(self_cpu_id)->current_unit;

        finalize_realm_exit(realm, static_cast<i32>(sig) & 0x7f);

        // TODO: core dump

        const bool self_claimed = terminate_realm_units(realm, -static_cast<i32>(sig), self, self_cpu_id);

        if (self_claimed) {
            yield();
            for (;;) kernel::cpu::halt();
        }

        // Another core already claimed termination of self; re-enable interrupts so its
        // reschedule IPI / timer tick can switch us off and reap us cleanly.
        kernel::cpu::enable_interrupts();
        for (;;) {
            yield();
            kernel::cpu::halt();
        }
    }

    [[noreturn]] void kill_current_realm(Signal sig, const char* reason) {
        kernel::cpu::disable_interrupts();

        const u8 cpu_id = cpu_manager::get_current_cpu_id();
        auto* cpu = cpu_scheduler::get_cpu_data(cpu_id);

        Unit* current = cpu->current_unit;
        Realm* realm = current ? current->parent : nullptr;

        if (!realm) {
            Log::error("Fatal fault without realm context: %s", reason);
            SystemManager::system_panic("Uncontexted fault", -KENOCTXFLT);
        }

        kill_realm_internal(realm, sig, reason);
    }

    [[noreturn]] void exit_current_realm(i32 status) {
        kernel::cpu::disable_interrupts();
        const u8 self_cpu_id = cpu_manager::get_current_cpu_id();
        auto* cpu = cpu_scheduler::get_cpu_data(self_cpu_id);

        Unit* current = cpu->current_unit;
        Realm* realm = current ? current->parent : nullptr;

        if (!realm) {
            SystemManager::system_panic("exit_realm: no realm context", -KENOCTXFLT);
        }

        finalize_realm_exit(realm, status);

        const bool self_claimed = terminate_realm_units(realm, status, current, self_cpu_id);

        if (self_claimed) {
            yield();
            for (;;) kernel::cpu::halt();
        }

        kernel::cpu::enable_interrupts();
        for (;;) {
            yield();
            kernel::cpu::halt();
        }
    }

    i64 kill_realm(Realm* realm, Signal sig) {
        if (!realm) return -ESRCH;

        const u8 self_cpu_id = cpu_manager::get_current_cpu_id();
        auto* cpu = cpu_scheduler::get_cpu_data(self_cpu_id);

        Unit* current = cpu->current_unit;

        if (current && current->rid == realm->id) {
            kill_realm_internal(realm, sig, "self kill");
        }

        finalize_realm_exit(realm, static_cast<i32>(sig) & 0x7f);
        terminate_realm_units(realm, -static_cast<i32>(sig), nullptr, self_cpu_id);

        return SUCCESS_CODE;
    }

    i64 kill_realm_by_id(const u64 rid, const Signal sig) {
        Realm* realm = RealmManager::get(rid);
        if (!realm) return -ESRCH;
        return kill_realm(realm, sig);
    }

    void exit_current(const int exit_code) {
        kernel::cpu::disable_interrupts();

        const u8 self_cpu_id = cpu_manager::get_current_cpu_id();
        cpu_scheduler::CpuScheduler* cpu = cpu_scheduler::get_cpu_data(self_cpu_id);

        Unit* current = cpu->current_unit;
        if (!current) kernel::SystemManager::system_panic("exit_current: no active unit", -KENOUNIT);

        if (__atomic_exchange_n(&current->terminating, true, __ATOMIC_ACQ_REL)) {
            // Concurrent realm termination already owns this unit.
            kernel::cpu::enable_interrupts();
            for (;;) {
                yield();
                kernel::cpu::halt();
            }
        }

        if (Realm* realm = current->parent) {
            bool realm_exited = false;
            {
                SpinlockGuardIrq g(realm->lock);
                if (realm->unit_count == 1) {
                    ExitCodeTable::store(realm->id, exit_code);
                    realm->exit_code = exit_code;
                    realm->exited = true;
                    realm_exited = true;
                }
            }
            if (realm_exited) {
                wake_realm_waiters(realm);
            }
        }

        finish_terminate_unit(current, exit_code, self_cpu_id);

        yield();
        for (;;) kernel::cpu::halt();
    }
}  // namespace kernel::scheduling