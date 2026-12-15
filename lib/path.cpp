// path.cpp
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

#include <klib/path.h>
#include <klib/string.h>
#include <vespera/types.h>

#include <uapi/vespera/limits.h>

// "/foo/bar/baz" -> { "foo", "bar", "baz" }
Result<usize> split_path(const char* path, PathComponent* components, const usize max_components) {
    if (!path || (!components && max_components > 0)) {
        return Error::Inval;
    }

    usize count = 0;
    const char* p = path;

    while (*p != '\0') {
        while (*p == '/') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }

        const char* start = p;
        while (*p != '\0' && *p != '/') {
            ++p;
        }
        const auto len = static_cast<usize>(p - start);

        if (len == 1 && start[0] == '.') {
            continue;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (count > 0) {
                --count;
            }
            continue;
        }

        if (len > NAME_MAX) {
            return Error::NameTooLong;
        }
        if (count >= max_components) {
            return Error::NameTooLong;
        }

        components[count++] = PathComponent{start, len};
    }

    return Result<usize>::ok(count);
}

VoidResult normalize_path(const char* in, char* out, const usize out_size) {
    if (!in || !out || out_size < 2) {
        return VoidResult::err(Error::Inval);
    }

    PathComponent segments[VFS_MAX_PATH_COMPONENTS];
    const auto split_res = split_path(in, segments, VFS_MAX_PATH_COMPONENTS);
    if (split_res.is_err()) {
        return VoidResult::err(split_res.error());
    }
    const usize depth = split_res.unwrap();

    usize pos = 0;
    out[pos++] = '/';

    for (usize i = 0; i < depth; ++i) {
        const usize need = (i > 0 ? 1 : 0) + segments[i].len;
        if (pos + need + 1 > out_size) {
            return VoidResult::err(Error::NameTooLong);
        }
        if (i > 0) {
            out[pos++] = '/';
        }
        memcpy(out + pos, segments[i].data, segments[i].len);
        pos += segments[i].len;
    }

    out[pos] = '\0';
    return VoidResult::ok();
}

void strip_trailing_slash(char* path) {
    if (!path) {
        return;
    }
    usize len = strlen(path);
    while (len > 1 && path[len - 1] == '/') {
        path[len - 1] = '\0';
        --len;
    }
}
