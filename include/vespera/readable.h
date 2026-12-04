// readable.h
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

#ifndef VESPERAOS_READABLE_H
#define VESPERAOS_READABLE_H

#include <vespera/types.h>

class Readable {
public:
    // Reads up to count bytes into buf.
    // Returns bytes read (>= 0, where 0 indicates EOF) or negative errno.
    virtual isize read(void* buf, usize count) = 0;

protected:
    ~Readable() = default;
};

#endif //VESPERAOS_READABLE_H
