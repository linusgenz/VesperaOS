// path.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 06.07.25.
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

#ifndef VESPERAOS_KLIB_PATH_H
#define VESPERAOS_KLIB_PATH_H

#include <klib/result.h>
#include <uapi/vespera/limits.h>
#include <vespera/types.h>

struct PathComponent {
    const char* data;
    usize len;
};

[[nodiscard]] Result<usize> split_path(const char* path, PathComponent* components, usize max_components);

[[nodiscard]] VoidResult normalize_path(const char* in, char* out, usize out_size);

void strip_trailing_slash(char* path);

#endif  // VESPERAOS_KLIB_PATH_H
