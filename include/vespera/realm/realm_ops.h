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
#include <vespera/types.h>

#include <uapi/vespera/wait.h>

class TtyDevice;
enum class Signal : u32;

namespace kernel::realm {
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
     * @brief Returns true if @p tty is the controlling TTY of the given realm.
     */
    [[nodiscard]] bool is_controlling_tty(RealmId realm_id, const TtyDevice* tty);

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

    /**
     * @brief Sends a signal to the first unit in the given realm.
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
} // namespace kernel::realm

#endif  // VESPERAOS_VESPERA_REALM_REALM_OPS_H
