// realm.h
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 19.09.25.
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

#ifndef VESPERAOS_KERNEL_REALM_H
#define VESPERAOS_KERNEL_REALM_H

#ifndef VESPERA_REALM_INTERNAL
#error "kernel/realm/realm.h is internal to kernel/realm/ - use <vespera/realm/realm_ops.h> or <vespera/realm/handles.h>"
#endif

#include <klib/intrusive_queue.h>
#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/limits.h>
#include <vespera/realm/realm_types.h>
#include <vespera/security/credentials.h>
#include <vespera/signal/signalfd.h>
#include <vespera/signals.h>
#include <vespera/sync/spinlock.h>
#include <vespera/sync/wait_queue.h>
#include <vespera/time/itimer.h>
#include <vespera/types.h>

class Unit;
class HandleTable;
class TtyDevice;
namespace kernel::realm {
    class AddressSpace;
}

/**
 * @brief Internal kernel data container for a Realm.
 *
 * Callers outside kernel/realm/ must treat Realm as an opaque type and interact
 * with it exclusively through the kernel::realm namespace APIs.
 */
struct Realm {
    RealmId id{0u};
    char name[64]{};
    capability_set capabilities{CAP_NONE};
    u64 memory_limit{0u};
    u64 max_units{0u};
    u64 unit_count{0u};

    kernel::realm::AddressSpace* address_space{nullptr};

    kernel::realm::TlsTemplate tls_template{};
    uptr tls_region_start{0u};
    uptr tls_region_next{0u};

    char root_path[PATH_MAX]{};
    char cwd_path[PATH_MAX]{};

    int exit_code{0};
    bool exited{false};

    bool waiter_present{false};
    bool wait_consumed{false};
    bool teardown_complete{false};

    Unit* unit_list{nullptr};

    WaitQueue wait_queue;
    WaitQueue child_wait_queue;

    HandleTable* handle_table{nullptr};

    mutable Spinlock lock;
    bool active{false};
    u8 sched_priority{0u};
    u64 cpu_time_accumulated{0u};

    RealmId pgid{0u};
    RealmId sid{0u};
    RealmId parent_id{0u};
    TtyDevice* controlling_tty{nullptr};

    kernel::security::process_credentials cred{};

    u64 signals_pending{0lu};
    SignalAction signal_actions[32]{};
    IntrusiveQueue<Signalfd> signalfd_list;

    kernel::time::itimer::ItimerState itimers{};
};

#endif  // VESPERAOS_KERNEL_REALM_H
