// handle_resolution.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 09.05.26.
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

#ifndef VESPERAOS_KERNEL_SYS_HANDLE_RESOLUTION_H
#define VESPERAOS_KERNEL_SYS_HANDLE_RESOLUTION_H

#include <klib/result.h>
#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/handles.h>
#include <vespera/realm/handles.h>
#include <vespera/types.h>

namespace syscalls {

    /**
     * @brief Resolves and validates a handle from the current realm.
     *
     * @param hid           Handle ID from userspace.
     * @param type_mask     Required type; 0 skips the type check.
     * @param required_caps Capability bits that must ALL be present; 0 skips.
     *
     * @return HandleRef on success.
     * @return Error::Srch   if no realm is active.
     * @return Error::BadH   if the handle is not found.
     * @return Error::Acces  if capability check fails.
     * @return Error::NotTty if type_mask is set but does not match.
     */
    [[nodiscard]] Result<kernel::realm::handles::HandleRef> resolve_handle(
        HandleId hid, u64 type_mask = 0, capability_set required_caps = 0
    );

}  // namespace syscalls

#endif  // VESPERAOS_KERNEL_SYS_HANDLE_RESOLUTION_H
