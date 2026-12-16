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
#include <vespera/realm/handles.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/tty/tty_device.h>
#include <uapi/vespera/handles.h>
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

        bool transfer_handle(Realm* src, Realm* dst, const u64 src_hid, const HandleId dst_fixed_id) {
            if (src_hid == 0) return true;
            return kernel::realm::handles::transfer_at(src, src_hid, dst, dst_fixed_id).is_ok();
        }

    }  // namespace

    Result<RealmId> spawn(const char* path, const char** argv, const char** envp, const spawn_config_t* cfg) {
        if (!path) return Error::Inval;

        Realm* parent = kernel::scheduling::get_current_realm();

        const char* base = strrchr(path, '/');
        base = base ? base + 1 : path;
        const char* rname = (cfg && cfg->realm_name) ? cfg->realm_name : base;

        const RealmConfig rcfg {
            .name = rname,
            .capabilities = CAP_RW | CAP_DEVICE_ACCESS,
            .is_user = true,
        };

        Realm* r = RealmManager::create(&rcfg);
        if (!r) return Error::NoMem;

        const RealmId child_id = kernel::realm::get_id(r);

        // Session + process group + stdio
        const bool is_bg = cfg && cfg->bg_realm;
        TtyDevice* tty_dev = kernel::realm::init_child_session(r, parent, is_bg);
        const char* stdio_path = (!is_bg && tty_dev && tty_dev->tty_dev_path())
                                     ? tty_dev->tty_dev_path()
                                     : "/dev/null";
        if (kernel::realm::handles::setup_stdio(r, stdio_path).is_err()) {
            RealmManager::abort(child_id);
            return Error::NoMem;
        }

        // VBUS channel
        if (kernel::realm::handles::setup_vbus(r).is_err()) {
            RealmManager::abort(child_id);
            return Error::NoMem;
        }

        // Credentials
        kernel::realm::inherit_credentials(r, parent, cfg ? cfg->uid : 0u, cfg ? cfg->gid : 0u);

        if (cfg) {
            if (parent) {
                if (!transfer_handle(parent, r, cfg->stdin_handle, HANDLE_STDIN) ||
                    !transfer_handle(parent, r, cfg->stdout_handle, HANDLE_STDOUT) ||
                    !transfer_handle(parent, r, cfg->stderr_handle, HANDLE_STDERR)) {
                    RealmManager::abort(child_id);
                    return Error::BadH;
                }
            }
        }

        // CWD
        char norm[PATH_MAX];
        if (!VFS::resolve_path(path, norm, sizeof(norm))) {
            RealmManager::abort(child_id);
            return Error::Inval;
        }

        if (cfg && cfg->home) {
            char resolved[PATH_MAX];
            if (VFS::resolve_path(cfg->home, resolved, sizeof(resolved))) {
                kernel::realm::set_cwd(r, resolved);
            }
        } else if (parent) {
            kernel::realm::set_cwd(r, kernel::realm::get_cwd(parent));
        }

        // Exec check + ELF load
        auto exec_res = VFS::open(norm);
        if (exec_res.is_err()) {
            RealmManager::abort(child_id);
            return exec_res.error();
        }
        VfsNode* node = exec_res.unwrap();
        const bool noexec = node->mount && (node->mount->flags & MS_NOEXEC);
        VFS::close(node);
        if (noexec) {
            RealmManager::abort(child_id);
            return Error::Acces;
        }

        const ElfLoader::LoadResult elf = ElfLoader::load(norm, 0x500000, r);
        if (!elf.success) {
            Log::debug("elf error: %s", elf.error_message);
            RealmManager::abort(child_id);
            return Error::NoExec;
        }

        kernel::realm::init_tls_region(r, elf.load_end);

        void* start_entry = elf.has_interp ? elf.interp_entry : elf.entry_point;

        const AuxVectorInfo aux_info = {
            .phdr_vaddr = elf.phdr_vaddr,
            .phent = elf.phent,
            .phnum = elf.phnum,
            .entry_point = reinterpret_cast<uptr>(elf.entry_point),
            .has_interp = elf.has_interp,
            .interp_base = elf.interp_base,
        };

        const UnitConfig ucfg = {
            .name = "main_unit",
            .cpu_id = CPU_ANY,
            .priority = 5,
            .is_user = true,
            .is_main_unit = true,
            .auto_schedule = false,
            .argv = argv,
            .envp = envp,
            .has_aux_info = true,
            .aux_info = aux_info,
        };

        Unit* u = UnitManager::create(child_id, reinterpret_cast<unit_entry_t>(start_entry), nullptr, &ucfg);
        if (!u) {
            RealmManager::abort(child_id);
            return Error::Fault;
        }

        kernel::realm::init_heap_after_tls(r);

        kernel::cpu::memory_fence();

        kernel::scheduling::add_unit(u);
        return Result<RealmId>::ok(child_id);
    }

}  // namespace kernel::exec