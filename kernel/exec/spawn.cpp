// spawn.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 15.05.26.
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

#include <exec/spawn.h>
#include <filesystem/vfs.h>
#include <filesystem/vfs_handle.h>
#include <realm/handle_table.h>
#include <realm/realm.h>
#include <vespera/tty/tty_device.h>
#include <uapi/vespera/mount.h>
#include <units/unit.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/scheduling.h>
#include <vespera/unit/unit_manager.h>
#include <vespera/unit_config.h>

#include "elf.h"
#include "realm/address_space.h"
#include "vespera/log.h"

namespace kernel::exec {

    namespace {

        bool transfer_handle(Realm* src, Realm* dst, u64 src_hid, HandleId dst_fixed_id) {
            if (src_hid == 0) return true;

            const HandleEntry* he = src->handle_table->lookup(src_hid);
            if (!he || !he->transferable) return false;

            if (he->acquire) he->acquire(he->resource);

            if (dst->handle_table->lookup(dst_fixed_id)) dst->handle_table->release(dst_fixed_id);

            return dst->handle_table
                ->add_at(
                    dst_fixed_id, he->type, he->resource, he->capabilities, he->transferable, he->destroy, he->acquire
                )
                .is_ok();
        }

    }  // namespace

    bool tes = true;
    Result<RealmId> spawn(const char* path, const char** argv, const char** envp, const spawn_config_t* cfg) {
        if (!path) return Error::Inval;

        Realm* parent = kernel::scheduling::get_current_realm();

        const char* base = strrchr(path, '/');
        base = base ? base + 1 : path;
        const char* rname = (cfg && cfg->realm_name) ? cfg->realm_name : base;

        const RealmConfig rcfg = {
            .name = rname,
            .capabilities = CAP_RW | CAP_DEVICE_ACCESS,
            .is_user = true,
        };

        Realm* r = RealmManager::create(&rcfg);
        if (!r) return Error::NoMem;

        // Session + process group
        r->parent_id = parent ? parent->id : 0;
        r->pgid = r->id;

        if (cfg && cfg->bg_realm) {
            // Background realm: detached session, no controlling TTY, stdio → /dev/null
            r->sid = r->id;
            r->controlling_tty = nullptr;
            if (r->handle_table->setup_stdio("/dev/null").is_err()) {
                RealmManager::abort(r->id);
                return Error::NoMem;
            }
        } else {
            // Foreground realm: inherit session and parent's TTY (or default TTY from kernel context)
            r->sid = parent ? parent->sid : r->id;
            TtyDevice* tty_dev = parent ? parent->get_tty_device() : kernel::tty::get_default_tty();
            r->controlling_tty = tty_dev;
            const char* stdio_path = (tty_dev && tty_dev->tty_dev_path()) ? tty_dev->tty_dev_path() : "/dev/null";
            if (r->handle_table->setup_stdio(stdio_path).is_err()) {
                RealmManager::abort(r->id);
                return Error::NoMem;
            }
        }

        // VBUS channel
        if (r->handle_table->setup_vbus().is_err()) {
            RealmManager::abort(r->id);
            return Error::NoMem;
        }

        // Credentials
        if (parent) {
            memcpy(&r->cred, &parent->cred, sizeof(r->cred));
        }

        if (cfg) {
            if (cfg->uid != 0) r->cred.uid = r->cred.euid = r->cred.suid = cfg->uid;
            if (cfg->gid != 0) r->cred.gid = r->cred.egid = r->cred.sgid = cfg->gid;

            if (parent) {
                if (!transfer_handle(parent, r, cfg->stdin_handle, HANDLE_STDIN) ||
                    !transfer_handle(parent, r, cfg->stdout_handle, HANDLE_STDOUT) ||
                    !transfer_handle(parent, r, cfg->stderr_handle, HANDLE_STDERR)) {
                    RealmManager::abort(r->id);
                    return Error::BadH;
                }
            }
        }

        // CWD
        char norm[PATH_MAX];
        if (!VFS::resolve_path(path, norm, sizeof(norm))) {
            RealmManager::abort(r->id);
            return Error::Inval;
        }

        if (cfg && cfg->home) {
            char resolved[PATH_MAX];
            if (VFS::resolve_path(cfg->home, resolved, sizeof(resolved))) {
                strncpy(r->cwd_path, resolved, sizeof(r->cwd_path) - 1);
                r->cwd_path[sizeof(r->cwd_path) - 1] = '\0';
            }
        } else if (parent) {
            strncpy(r->cwd_path, parent->cwd_path, sizeof(r->cwd_path) - 1);
            r->cwd_path[sizeof(r->cwd_path) - 1] = '\0';
        }

        // Exec check + ELF load
        auto exec_res = VFS::open(norm);
        if (exec_res.is_err()) {
            RealmManager::abort(r->id);
            return exec_res.error();
        }
        VfsNode* node = exec_res.unwrap();
        const bool noexec = node->mount && (node->mount->flags & MS_NOEXEC);
        VFS::close(node);
        if (noexec) {
            RealmManager::abort(r->id);
            return Error::Acces;
        }

        const ElfLoader::LoadResult elf = ElfLoader::load(norm, 0x500000, r);
        if (!elf.success) {
            Log::debug("elf error: %s", elf.error_message);
            RealmManager::abort(r->id);
            return Error::NoExec;
        }

        r->tls_region_next = (elf.load_end + kernel::memory::PAGE_MASK) & ~static_cast<uptr>(kernel::memory::PAGE_MASK);

        void* start_entry = elf.has_interp ? elf.interp_entry : elf.entry_point;

        const AuxVectorInfo aux_info = {
            .phdr_vaddr = elf.phdr_vaddr,
            .phent = elf.phent,
            .phnum = elf.phnum,
            .entry_point = reinterpret_cast<uptr>(elf.entry_point),
            .has_interp = elf.has_interp,
            .interp_base = elf.interp_base,
        };

        tes = !tes;
         UnitConfig ucfg = {
            .name = "main_unit",
            .cpu_id = static_cast<u8>(tes ? 6 : 5),
            .priority = 5,
            .is_user = true,
            .is_main_unit = true,
            .auto_schedule = false,
            .argv = argv,
            .envp = envp,
            .has_aux_info = true,
            .aux_info = aux_info,
        };

        Unit* u = UnitManager::create(r->id, reinterpret_cast<unit_entry_t>(start_entry), nullptr, &ucfg);
        if (!u) {
            RealmManager::abort(r->id);
            return Error::Fault;
        }

        r->address_space->set_heap_start(r->tls_region_next + TLS_REGION_SIZE);
        r->address_space->set_heap_end(r->tls_region_next + TLS_REGION_SIZE);

        kernel::cpu::memory_fence();

        kernel::scheduling::add_unit(u);
        return Result<RealmId>::ok(r->id);
    }

}  // namespace kernel::exec