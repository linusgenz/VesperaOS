// realm_ops.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 14.05.26.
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

#include <uapi/vespera/wait.h>
#include <units/unit.h>
#include <vespera/realm/exit_code_table.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>

#include "realm.h"

namespace kernel::realm {

    namespace {

        [[nodiscard]] bool has_deliverable_signal(const Unit* u, const Realm* r) {
            const u64 pending = u->signals_pending | (r ? r->signals_pending : 0ULL);
            return (pending & ~u->signals_masked) != 0;
        }

        [[nodiscard]] bool matches_wait_pid(const Realm* child, const Realm* caller, const i64 pid) {
            if (!child->active || child->id == 0 || child->id == caller->id) return false;
            if (child->parent_id != caller->id || child->wait_consumed) return false;

            if (pid == -1) return true;
            if (pid == 0) return child->pgid == caller->pgid;

            // pid < -1: match process group ID == -pid (overflow-safe for INT64_MIN).
            const u64 target_pgid = static_cast<u64>(-(pid + 1)) + 1ULL;
            return child->pgid == target_pgid;
        }

        [[nodiscard]] bool scan_matching_children(
            const Realm* caller,
            const i64 pid,
            bool* out_found_any,
            RealmId* out_reaped_id,
            int* out_exit_code
        ) {
            *out_found_any = false;
            for (usize i = 0; i < RealmManager::MAX_REALMS; ++i) {
                Realm* r = RealmManager::get_slot(i);
                if (!r) continue;

                SpinlockGuardIrq g(r->lock);
                if (!matches_wait_pid(r, caller, pid)) continue;

                *out_found_any = true;
                if (r->exited) {
                    const RealmId rid = r->id;
                    int code = r->exit_code;
                    ExitCodeTable::consume(rid, &code);
                    r->wait_consumed = true;
                    *out_reaped_id = rid;
                    *out_exit_code = code;
                    return true;
                }
            }
            return false;
        }

        Result<WaitResult> wait_specific(Unit* current, Realm* caller, const RealmId id, const u32 flags) {
            if (caller && id == caller->id) return Error::Child;

            bool yielded = false;
            while (true) {
                bool reaped = false;
                int exit_code = 0;

                {
                    Realm* target = RealmManager::get(id);
                    if (!target) return Error::Child;

                    SpinlockGuardIrq g(target->lock);
                    if (target->wait_consumed) return Error::Child;

                    if (target->exited) {
                        exit_code = target->exit_code;
                        ExitCodeTable::consume(id, &exit_code);
                        target->wait_consumed = true;
                        reaped = true;
                    } else if (flags & WNOHANG) {
                        return Result<WaitResult>::ok({false, 0, 0});
                    } else if (yielded && has_deliverable_signal(current, caller)) {
                        target->wait_queue.remove(current);
                        return Error::Intr;
                    } else {
                        target->wait_queue.remove(current);
                        target->waiter_present = true;
                        target->wait_queue.add_wait(current);
                    }
                }

                if (reaped) {
                    RealmManager::reap(id);
                    return Result<WaitResult>::ok({true, id, exit_code});
                }

                yielded = true;
                scheduling::yield();
            }
        }

        Result<WaitResult> wait_matching_children(Unit* current, Realm* caller, const i64 pid, const u32 flags) {
            if (!caller) return Error::Inval;

            bool yielded = false;
            while (true) {
                bool found_any = false;
                RealmId reaped_id = 0;
                int exit_code = 0;

                if (scan_matching_children(caller, pid, &found_any, &reaped_id, &exit_code)) {
                    RealmManager::reap(reaped_id);
                    return Result<WaitResult>::ok({true, reaped_id, exit_code});
                }

                if (!found_any) return Error::Child;

                if (flags & WNOHANG) {
                    return Result<WaitResult>::ok({false, 0, 0});
                }

                if (yielded && has_deliverable_signal(current, caller)) {
                    return Error::Intr;
                }

                // Queue before re-scanning so a concurrent child exit cannot miss our wakeup.
                caller->child_wait_queue.add_wait(current);

                if (scan_matching_children(caller, pid, &found_any, &reaped_id, &exit_code)) {
                    if (!caller->child_wait_queue.remove(current)) {
                        scheduling::remove_unit(current);
                    }
                    current->state = UnitState::Running;
                    RealmManager::reap(reaped_id);
                    return Result<WaitResult>::ok({true, reaped_id, exit_code});
                }

                if (!found_any) {
                    if (!caller->child_wait_queue.remove(current)) {
                        scheduling::remove_unit(current);
                    }
                    current->state = UnitState::Running;
                    return Error::Child;
                }

                yielded = true;
                scheduling::yield();

                caller->child_wait_queue.remove(current);
            }
        }

    }  // namespace

    Result<RealmId> get_pgid(const RealmId id) {
        const Realm* r = RealmManager::get(id);
        if (!r) return Error::Srch;
        return Result<RealmId>::ok(r->pgid);
    }

    Result<RealmId> get_sid(const RealmId id) {
        const Realm* r = RealmManager::get(id);
        if (!r) return Error::Srch;
        return Result<RealmId>::ok(r->sid);
    }

    VoidResult send_signal(const RealmId id, const Signal sig) {
        Realm* r = RealmManager::get(id);
        if (!r) return Error::Srch;
        signal_send_realm(r, sig);
        return VoidResult::ok();
    }

    Result<WaitResult> wait(const i64 pid, const u32 flags) {
        Unit* current = kernel::scheduling::get_current_unit();
        if (!current) return Error::Inval;

        Realm* caller = current->parent;
        if (pid > 0) {
            return wait_specific(current, caller, static_cast<RealmId>(pid), flags);
        }

        return wait_matching_children(current, caller, pid, flags);
    }

    usize get_realm_count() {
        return RealmManager::get_active_count();
    }
} // namespace kernel::realm
