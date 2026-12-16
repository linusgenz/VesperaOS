// handle_resolution.cpp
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

#include "handle_resolution.h"

namespace syscalls {

    Result<kernel::realm::handles::HandleRef> resolve_handle(
        const HandleId hid,
        const u64 type_mask,
        const capability_set required_caps
    ) {
        auto ref = TRY(kernel::realm::handles::acquire_from_current(hid));

        if (required_caps != 0 && !(ref.capabilities() & required_caps)) {
            return Error::Acces;
        }

        if (type_mask != 0 && ref.type() != type_mask) {
            return Error::NotTty;
        }

        return Result<kernel::realm::handles::HandleRef>::ok(
            static_cast<kernel::realm::handles::HandleRef&&>(ref)
        );
    }

}  // namespace syscalls
