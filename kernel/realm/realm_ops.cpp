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

#include <klib/string.h>
#include <uapi/vespera/wait.h>
#include <units/unit.h>
#include <vespera/mm/memory.h>
#include <vespera/realm/exit_code_table.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>
#include <vespera/unit_config.h>

#include "address_space.h"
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

        Result<WaitResult> wait_specific(Unit* current, const Realm* caller, const RealmId id, const u32 flags) {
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

    //  Identity & state

    RealmId get_id(const Realm* realm) {
        return realm ? realm->id : 0u;
    }

    const char* get_name(const Realm* realm) {
        if (!realm) return "<no-realm>";
        return (realm->name[0] != '\0') ? realm->name : "<unnamed>";
    }

    const char* get_name_by_id(const RealmId id) {
        const Realm* realm = RealmManager::get(id);
        return realm ? get_name(realm) : "<exited>";
    }

    capability_set get_capabilities(const Realm* realm) {
        return realm ? realm->capabilities : CAP_NONE;
    }

    bool is_active(const Realm* realm) {
        return realm && realm->active;
    }

    bool is_alive(const Realm* realm) {
        return realm && realm->active && !realm->exited;
    }

    //  Filesystem paths

    const char* get_cwd(const Realm* realm) {
        if (!realm || realm->cwd_path[0] == '\0') return "/";
        return realm->cwd_path;
    }

    bool set_cwd(Realm* realm, const char* abs_path) {
        if (!realm || !abs_path) return false;
        SpinlockGuardIrq g(realm->lock);
        strncpy(realm->cwd_path, abs_path, sizeof(realm->cwd_path) - 1);
        realm->cwd_path[sizeof(realm->cwd_path) - 1] = '\0';
        return true;
    }

    const char* get_root(const Realm* realm) {
        if (!realm || realm->root_path[0] == '\0') return "/";
        return realm->root_path;
    }

    bool set_root(Realm* realm, const char* abs_path) {
        if (!realm || !abs_path) return false;
        SpinlockGuardIrq g(realm->lock);
        strncpy(realm->root_path, abs_path, sizeof(realm->root_path) - 1);
        realm->root_path[sizeof(realm->root_path) - 1] = '\0';
        return true;
    }

    //  Address space, TLS & heap

    AddressSpace* address_space(Realm* realm) {
        return realm ? realm->address_space : nullptr;
    }

    const AddressSpace* address_space(const Realm* realm) {
        return realm ? realm->address_space : nullptr;
    }

    void set_tls_template(Realm* realm, const TlsTemplate& tmpl) {
        if (!realm) return;
        realm->tls_template = tmpl;
    }

    TlsTemplate get_tls_template(const Realm* realm) {
        return realm ? realm->tls_template : TlsTemplate{};
    }

    void init_tls_region(Realm* realm, const uptr load_end) {
        if (!realm) return;
        realm->tls_region_next =
            (load_end + kernel::memory::PAGE_MASK) & ~static_cast<uptr>(kernel::memory::PAGE_MASK);
    }

    uptr alloc_tls_region(Realm* realm, const usize bytes) {
        if (!realm) return 0u;
        return __atomic_fetch_add(&realm->tls_region_next, bytes, __ATOMIC_ACQ_REL);
    }

    void init_heap_after_tls(const Realm* realm) {
        if (!realm || !realm->address_space) return;
        const uptr heap_base = realm->tls_region_next + TLS_REGION_SIZE;
        realm->address_space->set_heap_start(heap_base);
        realm->address_space->set_heap_end(heap_base);
    }

    //  Credentials

    kernel::security::process_credentials* credentials(Realm* realm) {
        return realm ? &realm->cred : nullptr;
    }

    const kernel::security::process_credentials* credentials(const Realm* realm) {
        return realm ? &realm->cred : nullptr;
    }

    void inherit_credentials(
        Realm* child,
        const Realm* parent,
        const u32 uid_override,
        const u32 gid_override
    ) {
        if (!child) return;
        if (parent) {
            child->cred = parent->cred;
        }
        if (uid_override != 0u) {
            child->cred.uid = child->cred.euid = child->cred.suid = uid_override;
        }
        if (gid_override != 0u) {
            child->cred.gid = child->cred.egid = child->cred.sgid = gid_override;
        }
    }

    //  Interval timers

    kernel::time::itimer::ItimerState* itimers(Realm* realm) {
        return realm ? &realm->itimers : nullptr;
    }

    //  Jobctl / Wait / Stats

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

    //  Signal state

    namespace signals {

        u64 pending(const Realm* realm) {
            return realm ? realm->signals_pending : 0ULL;
        }

        void add_pending(Realm* realm, const u32 signum) {
            if (!realm || signum >= 64u) return;
            __sync_or_and_fetch(&realm->signals_pending, 1ULL << signum);
        }

        void clear_pending(Realm* realm, const u32 signum) {
            if (!realm || signum >= 64u) return;
            __sync_and_and_fetch(&realm->signals_pending, ~(1ULL << signum));
        }

        SignalAction* action(Realm* realm, const u32 signum) {
            if (!realm || signum >= 32u) return nullptr;
            return &realm->signal_actions[signum];
        }

        const SignalAction* action(const Realm* realm, const u32 signum) {
            if (!realm || signum >= 32u) return nullptr;
            return &realm->signal_actions[signum];
        }

        void register_signalfd(Realm* realm, Signalfd* sfd) {
            if (!realm || !sfd) return;
            realm->signalfd_list.push(sfd);
        }

        void unregister_signalfd(Realm* realm, Signalfd* sfd) {
            if (!realm || !sfd) return;
            realm->signalfd_list.remove(sfd);
        }

        void notify_signalfds(const Realm* realm, const Signal sig) {
            if (!realm) return;
            realm->signalfd_list.for_each([&](Signalfd* sfd) {
                sfd->notify(sig);
            });
        }

    }  // namespace signals

    //  Unit membership

    namespace units {

        void attach(Realm* realm, Unit* unit) {
            if (!realm || !unit) return;
            SpinlockGuardIrq rg(realm->lock);
            unit->realm_next = realm->unit_list;
            realm->unit_list = unit;
            realm->unit_count++;
        }

        bool detach(Realm* realm, const Unit* unit, RealmId* out_realm_id) {
            if (!realm || !unit) return false;
            SpinlockGuardIrq rg(realm->lock);
            Unit** prev = &realm->unit_list;
            while (*prev) {
                if (*prev == unit) {
                    *prev = unit->realm_next;
                    realm->unit_count--;
                    break;
                }
                prev = &(*prev)->realm_next;
            }
            if (out_realm_id) {
                *out_realm_id = realm->id;
            }
            return realm->unit_count == 0;
        }

        Unit* list_head(Realm* realm) {
            return realm ? realm->unit_list : nullptr;
        }

        const Unit* list_head(const Realm* realm) {
            return realm ? realm->unit_list : nullptr;
        }

    }  // namespace units

    //  Termination & wait lifecycle

    namespace lifecycle {

        void mark_exited(Realm* realm, const i32 exit_code) {
            if (!realm) return;
            SpinlockGuardIrq g(realm->lock);
            realm->exit_code = exit_code;
            ExitCodeTable::store(realm->id, exit_code);
            realm->exited = true;
        }

        bool mark_exited_if_last_unit(Realm* realm, const i32 exit_code) {
            if (!realm) return false;
            SpinlockGuardIrq g(realm->lock);
            if (realm->unit_count == 1) {
                ExitCodeTable::store(realm->id, exit_code);
                realm->exit_code = exit_code;
                realm->exited = true;
                return true;
            }
            return false;
        }

        void wake_waiters(Realm* realm) {
            if (!realm) return;
            realm->wait_queue.wake_all();
            if (realm->parent_id != 0) {
                if (Realm* parent = RealmManager::get(realm->parent_id)) {
                    parent->child_wait_queue.wake_all();
                }
            }
        }

        usize snapshot_and_claim_units(
            const Realm* realm,
            const Unit* self_unit,
            Unit** out_units,
            const usize max_units,
            bool* out_self_claimed
        ) {
            if (out_self_claimed) *out_self_claimed = false;
            if (!realm) return 0u;

            usize count = 0u;
            SpinlockGuardIrq g(realm->lock);
            for (Unit* u = realm->unit_list; u; u = u->realm_next) {
                if (__atomic_exchange_n(&u->terminating, true, __ATOMIC_ACQ_REL)) {
                    continue;
                }
                if (u == self_unit) {
                    if (out_self_claimed) *out_self_claimed = true;
                } else if (out_units && count < max_units) {
                    out_units[count++] = u;
                }
            }
            return count;
        }

    }  // namespace lifecycle

}  // namespace kernel::realm
