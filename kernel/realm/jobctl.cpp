// jobctl.cpp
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

#include <uapi/vespera/handles.h>
#include <vespera/realm/handles.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/tty/tty_device.h>

#include "realm.h"

namespace kernel::realm {

    VoidResult assign_controlling_tty(const RealmId realm_id, TtyDevice* tty) {
        if (!tty) return Error::NotTty;

        Realm* r = RealmManager::get(realm_id);
        if (!r) return Error::Srch;

        SpinlockGuardIrq guard(r->lock);
        if (r->sid != r->id) return Error::Perm;
        if (r->controlling_tty != nullptr) return Error::Perm;
        r->controlling_tty = tty;
        return VoidResult::ok();
    }

    void set_controlling_tty(Realm* realm, TtyDevice* tty) {
        if (!realm) return;
        SpinlockGuardIrq guard(realm->lock);
        realm->controlling_tty = tty;
    }

    bool is_controlling_tty(const RealmId realm_id, const TtyDevice* tty) {
        const Realm* r = RealmManager::get(realm_id);
        if (!r) return false;

        SpinlockGuardIrq guard(r->lock);
        return r->controlling_tty == tty;
    }

    TtyDevice* get_tty_device(Realm* realm) {
        if (!realm) return nullptr;

        {
            SpinlockGuardIrq guard(realm->lock);
            if (realm->controlling_tty != nullptr) {
                return realm->controlling_tty;
            }
        }

        const auto ref_res = handles::acquire(realm, HANDLE_STDIN);
        if (ref_res.is_err()) return nullptr;

        const handles::HandleRef& ref = ref_res.unwrap();
        return (ref.type() == HANDLE_TYPE_DEVICE) ? ref.tty() : nullptr;
    }

    TtyDevice* detach_controlling_tty(Realm* realm) {
        if (!realm) return nullptr;

        SpinlockGuardIrq guard(realm->lock);
        TtyDevice* prev = realm->controlling_tty;
        realm->controlling_tty = nullptr;
        return prev;
    }

    void detach_controlling_tty_if(Realm* realm, const TtyDevice* tty) {
        if (!realm) return;

        SpinlockGuardIrq guard(realm->lock);
        if (realm->active && realm->controlling_tty == tty) {
            realm->controlling_tty = nullptr;
        }
    }

    TtyDevice* init_child_session(Realm* child, Realm* parent, const bool background) {
        if (!child) return nullptr;

        child->parent_id = parent ? parent->id : 0u;
        child->pgid = child->id;

        if (background) {
            child->sid = child->id;
            child->controlling_tty = nullptr;
            return nullptr;
        }

        child->sid = parent ? parent->sid : child->id;
        TtyDevice* tty_dev = parent ? get_tty_device(parent) : kernel::tty::get_default_tty();
        child->controlling_tty = tty_dev;
        return tty_dev;
    }

    VoidResult set_foreground_pgid(const RealmId realm_id, TtyDevice* tty, const RealmId new_pgid) {
        if (!tty) return Error::NotTty;
        if (!is_controlling_tty(realm_id, tty)) return Error::Perm;

        tty->set_fg_pgid(new_pgid);
        return VoidResult::ok();
    }

    Result<RealmId> get_foreground_pgid(const TtyDevice* tty) {
        if (!tty) return Error::NotTty;

        return Result<RealmId>::ok(tty->get_fg_pgid());
    }

    Result<RealmId> create_session(const RealmId realm_id) {
        Realm* r = RealmManager::get(realm_id);
        if (!r) return Error::Srch;

        SpinlockGuardIrq guard(r->lock);
        if (r->sid == r->id) return Error::Perm;

        r->controlling_tty = nullptr;
        r->sid = r->id;
        r->pgid = r->id;
        return Result<RealmId>::ok(r->id);
    }

    VoidResult set_pgid(const RealmId caller_id, const RealmId target_id, const RealmId desired_pgid) {
        const Realm* caller = RealmManager::get(caller_id);
        if (!caller) return Error::Srch;

        Realm* target = RealmManager::get(target_id);
        if (!target) return Error::Srch;

        // Session leader darf pgid nicht ändern.
        if (target->sid == target->id) return Error::Perm;

        // Nur innerhalb derselben Session erlaubt.
        if (target->sid != caller->sid) return Error::Perm;

        // pgid validation: muss in derselben Session existieren.
        if (desired_pgid != target->id) {
            bool found = false;

            for (usize i = 0; i < RealmManager::MAX_REALMS; ++i) {
                const Realm* r = RealmManager::get_slot(i);
                if (!r || !r->active) continue;

                if (r->sid == caller->sid && r->pgid == desired_pgid) {
                    found = true;
                    break;
                }
            }

            if (!found) return Error::Perm;
        }

        SpinlockGuardIrq guard(target->lock);
        target->pgid = desired_pgid;
        return VoidResult::ok();
    }

}  // namespace kernel::realm
