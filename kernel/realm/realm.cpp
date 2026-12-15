// realm.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 28.11.25.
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

#include "realm.h"

#include <klib/string.h>
#include <realm/handle_table.h>
#include <uapi/vespera/handles.h>
#include <vespera/scheduling.h>

Realm::Realm()
    : id(0)
    , capabilities(CAP_NONE)
    , memory_limit(0)
    , max_units(0)
    , unit_count(0)
    , cwd_path{}
    , exit_code(0)
    , exited(false)
    , unit_list(nullptr)
    , handle_table(new HandleTable())
    , active(false)
    , sched_priority(0)
    , cpu_time_accumulated(0)
    , pgid(0)
    , sid(0)
    , parent_id(0)
    , controlling_tty(nullptr) {
    char buf[50];
    snprintf(buf, sizeof(buf), "realm_%s:%u_lock", name, id);
    lock.init(buf);
    itimer_lock.init("realm_itimer_lock");
}

TtyDevice* Realm::get_tty_device() const {
    {
        SpinlockGuardIrq guard(lock);
        if (controlling_tty != nullptr) {
            return controlling_tty;
        }
    }

    if (handle_table == nullptr) {
        return nullptr;
    }

    const Result<HandleEntry*> result = handle_table->lookup_and_acquire(HANDLE_STDIN);
    if (result.is_err()) {
        return nullptr;
    }

    HandleEntry* he = result.unwrap();

    TtyDevice* tty = (he->type == HANDLE_TYPE_DEVICE && he->resource != nullptr)
        ? he->resource->as_tty()
        : nullptr;
    handle_table->release(HANDLE_STDIN);
    return tty;
}

VoidResult Realm::assign_controlling_tty(TtyDevice* tty) {
    if (!tty) return Error::NotTty;

    SpinlockGuardIrq guard(lock);
    if (sid != id) return Error::Perm;
    if (controlling_tty != nullptr) return Error::Perm;
    controlling_tty = tty;
    return VoidResult::ok();
}

bool Realm::is_controlling_tty(const TtyDevice* tty) const {
    SpinlockGuardIrq guard(lock);
    return controlling_tty == tty;
}

TtyDevice* Realm::detach_controlling_tty() {
    SpinlockGuardIrq guard(lock);
    TtyDevice* prev = controlling_tty;
    controlling_tty = nullptr;
    return prev;
}

void Realm::detach_controlling_tty_if(const TtyDevice* tty) {
    SpinlockGuardIrq guard(lock);
    if (active && controlling_tty == tty) {
        controlling_tty = nullptr;
    }
}

Result<RealmId> Realm::become_session_leader() {
    SpinlockGuardIrq guard(lock);
    if (sid == id) return Error::Perm;

    controlling_tty = nullptr;
    sid = id;
    pgid = id;
    return Result<RealmId>::ok(id);
}

namespace kernel::realm {

    Result<HandleId> add_handle(Realm* realm, const u64 type, HandleResource* resource,
                                 const capability_set caps, const bool transferable,
                                 void (*destroy)(void*), void (*acquire)(void*)) {
        if (!realm) return Error::Inval;
        return realm->handle_table->add(type, resource, caps, transferable, destroy, acquire);
    }

    Result<HandleId> add_handle_to_current(const u64 type, HandleResource* resource,
                                            const capability_set caps, const bool transferable,
                                            void (*destroy)(void*), void (*acquire)(void*)) {
        Realm* realm = scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return add_handle(realm, type, resource, caps, transferable, destroy, acquire);
    }

    VoidResult release_handle_from_current(const HandleId hid) {
        Realm* realm = scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return realm->handle_table->close(hid);
    }

} // namespace kernel::realm