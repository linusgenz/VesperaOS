// writable.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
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

#ifndef VESPERAOS_WRITABLE_H
#define VESPERAOS_WRITABLE_H

#include <vespera/types.h>

class Writable {
public:
    // Writes up to count bytes from buf.
    // Returns bytes written (>= 0) or negative errno.
    virtual isize write(const void* buf, usize count) = 0;

protected:
    ~Writable() = default;
};

#endif //VESPERAOS_WRITABLE_H
