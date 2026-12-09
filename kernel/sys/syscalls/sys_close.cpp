// sys_close.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 02.08.25.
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

#include <realm/handle_table.h>
#include <realm/realm.h>
#include <vespera/scheduling.h>
#include <vespera/types.h>
#include <vespera_errno.h>

namespace syscalls::internal {
    i64 sys_close(u64 arg0, u64, u64, u64, u64, u64) {
        const Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm || !realm->handle_table) return -ESRCH;
        return realm->handle_table->close(arg0) ? SUCCESS_CODE : -EBADH;
    }
}  // namespace syscalls::internal
