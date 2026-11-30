// sys_spawn.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 21.09.25.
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

#include "../user_copy.h"

#include <exec/spawn.h>
#include <uapi/vespera/limits.h>
#include <vespera/log.h>

namespace syscalls::internal {
    i64 sys_spawn(u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64, u64) {
        char path[PATH_MAX];
        if (!copy_str_from_user(path, reinterpret_cast<const char*>(arg0), sizeof(path))) {
            return -EFAULT;
        }

        UserStringArray argv_copy;
        const char* default_argv[2] = {path, nullptr};
        const char** kernel_argv = default_argv;

        if (arg1) {
            SYSCALL_TRY_VOID(copy_argv_from_user(
                argv_copy,
                reinterpret_cast<const char**>(arg1),
                EXEC_MAX_ARGS,
                EXEC_MAX_ARG_STRLEN,
                ARG_MAX
            ));
            kernel_argv = argv_copy.ptrs;
        }

        UserStringArray envp_copy;
        const char* default_envp[1] = {nullptr};
        const char** kernel_envp = default_envp;

        if (arg2) {
            const usize remaining_bytes = (ARG_MAX > argv_copy.total_bytes) ? (ARG_MAX - argv_copy.total_bytes) : 0;
            SYSCALL_TRY_VOID(copy_argv_from_user(
                envp_copy,
                reinterpret_cast<const char**>(arg2),
                EXEC_MAX_ENVP,
                EXEC_MAX_ARG_STRLEN,
                remaining_bytes
            ));
            kernel_envp = envp_copy.ptrs;
        }

        spawn_config_t cfg{};
        const spawn_config_t* cfg_ptr = nullptr;
        char cfg_realm_name[64]{};
        char cfg_home[PATH_MAX]{};

        if (arg3) {
            if (!copy_from_user(&cfg, reinterpret_cast<const void*>(arg3), sizeof(cfg))) {
                return -EFAULT;
            }
            if (cfg.realm_name) {
                if (!copy_str_from_user(cfg_realm_name, cfg.realm_name, sizeof(cfg_realm_name))) {
                    return -EFAULT;
                }
                cfg.realm_name = cfg_realm_name;
            }
            if (cfg.home) {
                if (!copy_str_from_user(cfg_home, cfg.home, sizeof(cfg_home))) {
                    return -EFAULT;
                }
                cfg.home = cfg_home;
            }
            cfg_ptr = &cfg;
        }

        return SYSCALL_TRY(kernel::exec::spawn(path, kernel_argv, kernel_envp, cfg_ptr));
    }
}  // namespace syscalls::internal
