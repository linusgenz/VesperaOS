// credentials.cpp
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

#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/security/credentials.h>

namespace kernel::security {

    Result<process_credentials> current_credentials() {
        const auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        return Result<process_credentials>::ok(*cred);
    }

    VoidResult set_current_uid(const u32 uid) {
        auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        if (is_root(*cred)) {
            cred->uid = uid;
            cred->euid = uid;
            cred->suid = uid;
            return VoidResult::ok();
        }

        if (!may_set_uid(*cred, uid)) return Error::Perm;

        cred->euid = uid;
        return VoidResult::ok();
    }

    VoidResult set_current_gid(const u32 gid) {
        auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        if (is_root(*cred)) {
            cred->gid = gid;
            cred->egid = gid;
            cred->sgid = gid;
            return VoidResult::ok();
        }

        if (!may_set_gid(*cred, gid)) return Error::Perm;

        cred->egid = gid;
        return VoidResult::ok();
    }

    VoidResult set_current_euid(const u32 euid) {
        auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        const process_credentials old = *cred;

        if (!may_set_uid(old, euid)) return Error::Perm;

        cred->euid = euid;
        return VoidResult::ok();
    }

    VoidResult set_current_egid(const u32 egid) {
        auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        const process_credentials old = *cred;

        if (!may_set_gid(old, egid)) return Error::Perm;

        cred->egid = egid;
        return VoidResult::ok();
    }

    VoidResult set_full_credentials(const process_credentials& c) {
        auto* cred = kernel::realm::credentials(kernel::scheduling::get_current_realm());
        if (!cred) return Error::Srch;

        const auto old = *cred;

        auto valid = [&](const u32 v, const bool is_uid) {
            if (v == static_cast<u32>(-1)) return true;
            if (is_root(old)) return true;
            return is_uid
                ? (v == old.uid || v == old.euid || v == old.suid)
                : (v == old.gid || v == old.egid || v == old.sgid);
        };

        if (!valid(c.uid, true) || !valid(c.euid, true) || !valid(c.suid, true)) return Error::Perm;

        if (!valid(c.gid, false) || !valid(c.egid, false) || !valid(c.sgid, false)) return Error::Perm;

        *cred = c;
        return VoidResult::ok();
    }

}  // namespace kernel::security
