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

#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/limits.h>
#include <vespera/sync/spinlock.h>
#include <vespera/sync/wait_queue.h>
#include <vespera/time/itimer.h>

#include "klib/intrusive_queue.h"
#include "vespera/security/credentials.h"
#include "vespera/signals.h"
#include "vespera/types.h"
#include "vespera/signal/signalfd.h"

class Unit;
class HandleTable;
class TtyDevice;
namespace kernel::realm {
    class AddressSpace;
}

struct TlsTemplate {
    const void* init_data;
    usize       file_size;
    usize       mem_size;
    usize       align;
    bool        present;
};

class Realm {
   public:
    RealmId id;
    char name[64]{};
    capability_set capabilities;
    u64 memory_limit;
    u64 max_units;
    u64 unit_count;

    kernel::realm::AddressSpace* address_space{nullptr};

    TlsTemplate tls_template{};
    uptr        tls_region_start{};
    uptr        tls_region_next;

    char root_path[PATH_MAX];
    char cwd_path[PATH_MAX];

    int exit_code;
    bool exited;

    bool waiter_present = false;
    bool wait_consumed  = false;
    bool teardown_complete = false;

    Unit* unit_list;

    WaitQueue wait_queue;
    WaitQueue child_wait_queue;

    HandleTable* handle_table;

    mutable Spinlock lock;
    bool active;
    u8 sched_priority;
    u64 cpu_time_accumulated;

    RealmId pgid;
    RealmId sid;
    RealmId parent_id;
    TtyDevice* controlling_tty;

    kernel::security::process_credentials cred;

    u64 signals_pending{0lu};
    SignalAction signal_actions[32]{};
    IntrusiveQueue<Signalfd> signalfd_list;

    Spinlock itimer_lock;
    kernel::time::itimer::RealIntervalTimer itimer_real{};
    kernel::time::itimer::CpuIntervalTimer itimer_virtual{};
    kernel::time::itimer::CpuIntervalTimer itimer_prof{};

    Realm();

    /**
     * @brief Returns the realm's controlling TTY, falling back to the TTY
     *        attached to HANDLE_STDIN if none is explicitly assigned.
     */
    [[nodiscard]] TtyDevice* get_tty_device() const;

    /**
     * @brief Assigns @p tty as this realm's controlling TTY.
     *        Requires the realm to be a session leader without an existing controlling TTY.
     */
    VoidResult assign_controlling_tty(TtyDevice* tty);

    /**
     * @brief Returns true if @p tty is currently this realm's controlling TTY.
     */
    [[nodiscard]] bool is_controlling_tty(const TtyDevice* tty) const;

    /**
     * @brief Detaches the current controlling TTY and returns the previous device, or nullptr.
     */
    TtyDevice* detach_controlling_tty();

    /**
     * @brief Detaches the controlling TTY only if it matches @p tty.
     */
    void detach_controlling_tty_if(const TtyDevice* tty);

    /**
     * @brief Starts a new session with this realm as session and process group leader,
     *        detaching any controlling TTY. Fails with Error::Perm if already a session leader.
     */
    [[nodiscard]] Result<RealmId> become_session_leader();
};

#endif  // VESPERAOS_KERNEL_REALM_H
