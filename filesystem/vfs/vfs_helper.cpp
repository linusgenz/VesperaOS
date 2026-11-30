// vfs_helper.cpp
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

#include <filesystem/vfs.h>
#include <filesystem/vfs_node.h>
#include <klib/path.h>
#include <klib/string.h>
#include <uapi/vespera/limits.h>
#include <vespera/log.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/scheduling.h>

#include "../kernel/realm/realm.h"

namespace {
    VoidResult resolve_path_impl(const char* base_path, const char* user_path, char* out, const usize out_size) {
        if (!user_path || user_path[0] == '\0' || !out || out_size < 2) {
            return VoidResult::err(Error::Inval);
        }

        const Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) {
            return VoidResult::err(Error::Srch);
        }

        const char* root = (realm->root_path[0] != '\0') ? realm->root_path : "/";
        const char* base = (base_path && base_path[0] != '\0') ? base_path : root;

        char abs[PATH_MAX];
        const usize user_len = strlen(user_path);

        if (user_path[0] != '/') {
            if (strcmp(base, "/") == 0) {
                if (1 + user_len + 1 > sizeof(abs)) {
                    return VoidResult::err(Error::NameTooLong);
                }
                abs[0] = '/';
                memcpy(abs + 1, user_path, user_len + 1);
            } else {
                const usize base_len = strlen(base);
                if (base_len + 1 + user_len + 1 > sizeof(abs)) {
                    return VoidResult::err(Error::NameTooLong);
                }
                memcpy(abs, base, base_len);
                abs[base_len] = '/';
                memcpy(abs + base_len + 1, user_path, user_len + 1);
            }
        } else {
            if (strcmp(root, "/") == 0) {
                if (user_len + 1 > sizeof(abs)) {
                    return VoidResult::err(Error::NameTooLong);
                }
                memcpy(abs, user_path, user_len + 1);
            } else {
                const usize root_len = strlen(root);
                if (root_len + user_len + 1 > sizeof(abs)) {
                    return VoidResult::err(Error::NameTooLong);
                }
                memcpy(abs, root, root_len);
                memcpy(abs + root_len, user_path, user_len + 1);
            }
        }

        TRY_VOID(normalize_path(abs, out, out_size));

        usize root_len = strlen(root);
        while (root_len > 1 && root[root_len - 1] == '/') {
            --root_len;
        }

        if (!(root_len == 1 && root[0] == '/')) {
            if (strncmp(out, root, root_len) != 0 || (out[root_len] != '/' && out[root_len] != '\0')) {
                out[0] = '\0';
                return VoidResult::err(Error::Acces);
            }
        }

        return VoidResult::ok();
    }
}  // namespace

VoidResult VFS::resolve_parent(const char* path, VfsNode** parent_out, char* name_out, const usize name_out_size) {
    if (!path || !parent_out || !name_out || name_out_size == 0) {
        return VoidResult::err(Error::Inval);
    }

    PathComponent components[VFS_MAX_PATH_COMPONENTS];
    const auto split_res = split_path(path, components, VFS_MAX_PATH_COMPONENTS);
    if (split_res.is_err()) {
        return VoidResult::err(split_res.error());
    }
    const usize count = split_res.unwrap();
    if (count == 0) {
        return VoidResult::err(Error::NoEnt);
    }

    const PathComponent& leaf = components[count - 1];
    if (leaf.len + 1 > name_out_size) {
        return VoidResult::err(Error::NameTooLong);
    }

    if (count == 1) {
        auto root_res = open("/");
        if (root_res.is_err()) {
            return VoidResult::err(root_res.error());
        }
        *parent_out = root_res.unwrap();
        memcpy(name_out, leaf.data, leaf.len);
        name_out[leaf.len] = '\0';
        return VoidResult::ok();
    }

    // Reconstruct parent path, e.g. "/mnt/sd0/foo/bar" -> parent: "/mnt/sd0/foo", name: "bar"
    char parent_path[PATH_MAX];
    usize pos = 0;
    parent_path[pos++] = '/';

    for (usize i = 0; i < count - 1; ++i) {
        const usize need = (i > 0 ? 1 : 0) + components[i].len;
        if (pos + need + 1 > sizeof(parent_path)) {
            return VoidResult::err(Error::NameTooLong);
        }
        if (i > 0) {
            parent_path[pos++] = '/';
        }
        memcpy(parent_path + pos, components[i].data, components[i].len);
        pos += components[i].len;
    }
    parent_path[pos] = '\0';

    auto parent_res = open(parent_path);
    if (parent_res.is_err()) {
        return VoidResult::err(parent_res.error());
    }
    *parent_out = parent_res.unwrap();

    memcpy(name_out, leaf.data, leaf.len);
    name_out[leaf.len] = '\0';
    return VoidResult::ok();
}

dirent_type_t VFS::node_type_to_dirent_type(const VfsNodeType type) {
    switch (type) {
        case VfsNodeType::File: return DT_REG;
        case VfsNodeType::Directory: return DT_DIR;
        case VfsNodeType::CharDevice: return DT_CHR;
        case VfsNodeType::BlockDevice: return DT_BLK;
        case VfsNodeType::Fifo: return DT_FIFO;
        case VfsNodeType::Symlink: return DT_LNK;
        case VfsNodeType::Socket: return DT_SOCK;
        case VfsNodeType::OtherDevice:
        default:
            return DT_UNKNOWN;
    }
}

void VFS::ensure_path_exists(const char* path) {
    if (!path || path[0] != '/') {
        return;
    }

    PathComponent components[VFS_MAX_PATH_COMPONENTS];
    const auto split_res = split_path(path, components, VFS_MAX_PATH_COMPONENTS);
    if (split_res.is_err()) {
        return;
    }
    const usize count = split_res.unwrap();

    char current[PATH_MAX];
    usize pos = 0;
    current[pos++] = '/';
    current[pos] = '\0';

    for (usize i = 0; i < count; ++i) {
        const usize need = (pos > 1 ? 1 : 0) + components[i].len;
        if (pos + need + 1 > sizeof(current)) {
            return;
        }
        if (pos > 1) {
            current[pos++] = '/';
        }
        memcpy(current + pos, components[i].data, components[i].len);
        pos += components[i].len;
        current[pos] = '\0';

        if (auto res = VFS::open(current); res.is_err()) {
            (void)VFS::mkdir(current, 0755);
        } else {
            VFS::close(res.unwrap());
        }
    }
}

VoidResult VFS::resolve_path(const char* user_path, char* out, const usize out_size) {
    const Realm* realm = kernel::scheduling::get_current_realm();
    if (!realm) {
        return VoidResult::err(Error::Srch);
    }

    const char* cwd = (realm->cwd_path[0] != '\0') ? realm->cwd_path : nullptr;
    return resolve_path_impl(cwd, user_path, out, out_size);
}

VoidResult VFS::resolve_path_at(const char* base_path, const char* user_path, char* out, const usize out_size) {
    return resolve_path_impl(base_path, user_path, out, out_size);
}
