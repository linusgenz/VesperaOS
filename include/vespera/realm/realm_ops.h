// realm_ops.h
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

#ifndef VESPERAOS_VESPERA_REALM_REALM_OPS_H
#define VESPERAOS_VESPERA_REALM_REALM_OPS_H

#include <klib/result.h>
#include <uapi/vespera/capabilities.h>
#include <vespera/realm/realm_types.h>
#include <vespera/types.h>

struct Realm;
class TtyDevice;
class Unit;
class Signalfd;
struct SignalAction;
enum class Signal : u32;

namespace kernel::security {
    struct process_credentials;
}

namespace kernel::time::itimer {
    struct ItimerState;
}

namespace kernel::realm {

    class AddressSpace;

    //  Identity & state

    [[nodiscard]] RealmId get_id(const Realm* realm);
    [[nodiscard]] const char* get_name(const Realm* realm);
    [[nodiscard]] const char* get_name_by_id(RealmId id);
    [[nodiscard]] capability_set get_capabilities(const Realm* realm);
    [[nodiscard]] bool is_active(const Realm* realm);
    [[nodiscard]] bool is_alive(const Realm* realm);

    //  Filesystem paths (cwd / root)

    [[nodiscard]] const char* get_cwd(const Realm* realm);
    bool set_cwd(Realm* realm, const char* abs_path);
    [[nodiscard]] const char* get_root(const Realm* realm);
    bool set_root(Realm* realm, const char* abs_path);

    //  Address space, TLS & heap

    [[nodiscard]] AddressSpace* address_space(Realm* realm);
    [[nodiscard]] const AddressSpace* address_space(const Realm* realm);

    void set_tls_template(Realm* realm, const TlsTemplate& tmpl);
    [[nodiscard]] TlsTemplate get_tls_template(const Realm* realm);
    void init_tls_region(Realm* realm, uptr load_end);
    [[nodiscard]] uptr alloc_tls_region(Realm* realm, usize bytes);
    void init_heap_after_tls(const Realm* realm);

    //  Credentials

    [[nodiscard]] kernel::security::process_credentials* credentials(Realm* realm);
    [[nodiscard]] const kernel::security::process_credentials* credentials(const Realm* realm);
    void inherit_credentials(Realm* child, const Realm* parent, u32 uid_override = 0u, u32 gid_override = 0u);

    //  Interval timers

    [[nodiscard]] kernel::time::itimer::ItimerState* itimers(Realm* realm);

    //  Job control, sessions & TTY

    [[nodiscard]] Result<RealmId> get_pgid(RealmId id);
    [[nodiscard]] Result<RealmId> get_sid(RealmId id);

    /**
     * @brief Sets process group ID of a realm (POSIX setpgid rules).
     *
     * - Session leaders cannot change their pgid.
     * - Target must be in the same session as caller.
     * - Desired pgid must equal target_id or refer to an existing process group in the same session.
     */
    [[nodiscard]] VoidResult set_pgid(RealmId caller_id, RealmId target_id, RealmId desired_pgid);

    /**
     * @brief Creates a new session for the given realm (setsid).
     *
     * The realm becomes session leader and process group leader; any controlling TTY is detached.
     *
     * @return Error::Perm if the realm is already a session leader.
     */
    [[nodiscard]] Result<RealmId> create_session(RealmId realm_id);

    /**
     * @brief Assigns a controlling TTY to a realm (TIOCSCTTY).
     *
     * Requires the realm to be its own session leader and have no controlling TTY yet.
     *
     * @return Error::Perm if preconditions are not met.
     */
    VoidResult assign_controlling_tty(RealmId realm_id, TtyDevice* tty);

    /**
     * @brief Directly sets the controlling TTY of @p realm during initialization.
     */
    void set_controlling_tty(Realm* realm, TtyDevice* tty);

    /**
     * @brief Returns true if @p tty is the controlling TTY of the given realm.
     */
    [[nodiscard]] bool is_controlling_tty(RealmId realm_id, const TtyDevice* tty);

    /**
     * @brief Returns the realm's controlling TTY, falling back to the TTY
     *        attached to HANDLE_STDIN if none is explicitly assigned.
     */
    [[nodiscard]] TtyDevice* get_tty_device(Realm* realm);

    /**
     * @brief Detaches the current controlling TTY from @p realm and returns it, or nullptr.
     */
    TtyDevice* detach_controlling_tty(Realm* realm);

    /**
     * @brief Detaches the controlling TTY from @p realm only if it matches @p tty.
     */
    void detach_controlling_tty_if(Realm* realm, const TtyDevice* tty);

    /**
     * @brief Configures parent_id, pgid, sid, and controlling TTY for a newly spawned child realm.
     *
     * @return The controlling TTY assigned to @p child, or nullptr for background realms.
     */
    TtyDevice* init_child_session(Realm* child, Realm* parent, bool background);

    /**
     * @brief Sets the foreground process group on a TTY (tcsetpgrp).
     *
     * Requires @p tty to be the controlling TTY of @p realm_id.
     *
     * @return Error::Perm if the TTY is not the controlling TTY.
     */
    VoidResult set_foreground_pgid(RealmId realm_id, TtyDevice* tty, RealmId new_pgid);

    /**
     * @brief Returns the current foreground process group of a TTY (tcgetpgrp).
     */
    [[nodiscard]] Result<RealmId> get_foreground_pgid(const TtyDevice* tty);

    //  Signals, wait & stats

    /**
     * @brief Sends a signal to the given realm.
     */
    VoidResult send_signal(RealmId id, Signal sig);

    struct WaitResult {
        bool ready;
        RealmId reaped_id;
        int exit_code;
    };

    /**
     * @brief Waits for a child realm matching @p pid to exit and returns its status.
     *
     * Supports POSIX waitpid/wait4 semantics for @p pid:
     *   - pid > 0  : wait for the specific realm with ID == pid
     *   - pid == -1: wait for any child realm of the calling realm
     *   - pid == 0 : wait for any child realm in the caller's process group
     *   - pid < -1 : wait for any child realm in process group -pid
     *
     * If WNOHANG is set in @p flags and matching child realms exist but none
     * have exited yet, returns {ready = false, reaped_id = 0, exit_code = 0}.
     *
     * @return Error::Child if no matching realm exists.
     */
    [[nodiscard]]
    Result<WaitResult> wait(i64 pid, u32 flags = 0);

    /**
     * @brief Get total active realm count
     */
    usize get_realm_count();

    //  Signal state

    namespace signals {
        [[nodiscard]] u64 pending(const Realm* realm);
        void add_pending(Realm* realm, u32 signum);
        void clear_pending(Realm* realm, u32 signum);
        [[nodiscard]] SignalAction* action(Realm* realm, u32 signum);
        [[nodiscard]] const SignalAction* action(const Realm* realm, u32 signum);
        void register_signalfd(Realm* realm, Signalfd* sfd);
        void unregister_signalfd(Realm* realm, Signalfd* sfd);
        void notify_signalfds(const Realm* realm, Signal sig);
    }  // namespace signals

    //  Unit membership

    namespace units {
        void attach(Realm* realm, Unit* unit);
        [[nodiscard]] bool detach(Realm* realm, const Unit* unit, RealmId* out_realm_id = nullptr);
        [[nodiscard]] Unit* list_head(Realm* realm);
        [[nodiscard]] const Unit* list_head(const Realm* realm);
    }  // namespace units

    //  Termination & wait lifecycle

    namespace lifecycle {
        void mark_exited(Realm* realm, i32 exit_code);
        [[nodiscard]] bool mark_exited_if_last_unit(Realm* realm, i32 exit_code);
        void wake_waiters(Realm* realm);
        [[nodiscard]] usize snapshot_and_claim_units(
            const Realm* realm,
            const Unit* self_unit,
            Unit** out_units,
            usize max_units,
            bool* out_self_claimed
        );
    }  // namespace lifecycle

}  // namespace kernel::realm

#endif  // VESPERAOS_VESPERA_REALM_REALM_OPS_H
