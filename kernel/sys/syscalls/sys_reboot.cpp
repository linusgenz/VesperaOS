// sys_reboot.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 05.08.25.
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

#include <vespera/cpu/intrinsics.h>
#include <vespera/system/system_manager.h>
#define REBOOT_MAGIC1 0xfee1dead
#define REBOOT_MAGIC2 672274793

#define REBOOT_RESTART 0
#define REBOOT_POWER_OFF 1
#define REBOOT_HALT 2

namespace syscalls::internal {
    i64 sys_reboot(u64 magic1, u64 magic2, u64 cmd, u64, u64, u64) {
        if (magic1 != REBOOT_MAGIC1 || magic2 != REBOOT_MAGIC2) {
            return -1;
        }

        switch (cmd) {
            case REBOOT_RESTART:
                kernel::SystemManager::initiate_shutdown(nullptr, true);
                break;
            case REBOOT_POWER_OFF:
                kernel::SystemManager::initiate_shutdown(nullptr, false);
                break;
            case REBOOT_HALT:
                kernel::cpu::halt_forever();
            default:
                return -1;
        }

        return 0;
    }
}  // namespace syscalls::internal
