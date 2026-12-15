// vfs.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.08.25.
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
#include <vespera/devices/device_manager.h>
#include <vespera/ipc/channel.h>
#include <vespera/log.h>

#include "dentry_cache.h"
#include "fs_detection.h"
#include "uapi/vespera/fcntl.h"
#include "uapi/vespera/mount.h"

// Hardcoded; TODO add F_SETPIPE_SZ
static constexpr usize VFS_FIFO_DEFAULT_CAPACITY = 64 * 1024;

Vector<MountPoint*>* VFS::mount_points_ = nullptr;
Spinlock VFS::mount_points_lock_;

void VFS::init() {
    mount_points_ = new Vector<MountPoint*>();
    mount_points_lock_.init("mount_points_lock");

    filesystem::g_dentry_cache.init();

    FilesystemDetector::init();

    FilesystemDetector::register_all_drivers();

    // FilesystemDetector::ScanAndMountAll();

    // FilesystemDetector::PrintDetectedFilesystems();
}

VfsNode* VFS::mount_virtual(VfsNode* root, const char* mount_path) {
    if (!root || !mount_path) return nullptr;

    auto* mp = new MountPoint();
    strncpy(mp->path, mount_path, sizeof(mp->path) - 1);
    mp->path[sizeof(mp->path) - 1] = '\0';
    mp->is_virtual = true;
    mp->root = root;
    mp->root->mount = mp;

    {
        SpinlockGuard g(mount_points_lock_);
        mount_points_->push_back(mp);
    }

    return root;
}

static bool is_read_only(const VfsNode* node) {
    if (!node->mount) return false;
    return (node->mount->flags & MS_RDONLY);
}

VfsNode* ref_node(VfsNode* node) {
    if (!node) return nullptr;

    __atomic_fetch_add(&node->ref_count, 1, __ATOMIC_RELAXED);
    return node;
}

void unref_node(VfsNode* node) {
    VFS::close(node);
}

Result<VfsNode*> VFS::open(const char* path) {
    if (!path || !*path) return Error::Inval;

    const MountPoint* best_match = nullptr;
    usize best_len = 0;

    {
        SpinlockGuard g(mount_points_lock_);
        for (const auto& mp : *mount_points_) {
            if (const usize len = strlen(mp->path);
                strncmp(path, mp->path, len) == 0 &&
                (strcmp(mp->path, "/") == 0 || path[len] == '/' || path[len] == '\0') && len > best_len) {
                best_match = mp;
                best_len = len;
            }
        }
    }

    if (!best_match) return Error::NoEnt;

    // Only cache entries for the root non-virtual mount. Virtual filesystems
    // (/dev, /realms) live in memory and register/unregister nodes dynamically,
    // and non-root sub-paths must not be inserted directly under '/' in the cache.
    const bool use_dentry_cache = !best_match->is_virtual && strcmp(best_match->path, "/") == 0;

    if (use_dentry_cache) {
        if (VfsNode* cached = filesystem::g_dentry_cache.lookup(path)) {
            if (cached->type == VfsNodeType::Fifo && !cached->fifo_channel) {
                cached->fifo_channel = Channel::create(VFS_FIFO_DEFAULT_CAPACITY);
                if (!cached->fifo_channel) {
                    close(cached);
                    return Error::NoMem;
                }
            }
            return Result<VfsNode*>::ok(cached);
        }
    }

    const char* sub_path = path + best_len;
    if (*sub_path == '/') sub_path++;

    if (!best_match->root->ops || !best_match->root->ops->find) return Error::NoSys;

    VfsNode* current = best_match->root;
    current->mount = best_match;
    bool owns_current = false;

    PathComponent components[VFS_MAX_PATH_COMPONENTS];
    const usize count = TRY(split_path(sub_path, components, VFS_MAX_PATH_COMPONENTS));

    filesystem::dentry* current_dentry = nullptr;
    bool cache_walk = use_dentry_cache;
    char comp_name[VFS_NAME_BUF_SIZE];

    for (usize i = 0; i < count; i++) {
        memcpy(comp_name, components[i].data, components[i].len);
        comp_name[components[i].len] = '\0';

        VfsNode* next_node = nullptr;

        if (cache_walk) {
            filesystem::dentry* next_dentry = nullptr;
            VfsNode* cached_node = filesystem::g_dentry_cache.lookup_component(current_dentry, comp_name, &next_dentry);
            if (cached_node) {
                next_node = cached_node;
                current_dentry = next_dentry;
            } else {
                auto found = current->ops->find(current, comp_name);
                if (found.is_err()) {
                    if (owns_current) close(current);
                    return found.error();
                }
                next_node = found.unwrap();
                current_dentry = filesystem::g_dentry_cache.insert_component(current_dentry, comp_name, next_node);
                if (!current_dentry) cache_walk = false;
            }
        } else {
            auto found = current->ops->find(current, comp_name);
            if (found.is_err()) {
                if (owns_current) close(current);
                return found.error();
            }
            next_node = found.unwrap();
        }

        if (owns_current) {
            close(current);
        }
        current = next_node;
        owns_current = true;
    }

    if (current->type == VfsNodeType::Fifo && !current->fifo_channel) {
        // Lazily create the runtime pipe object the first time anyone opens
        // this path. Subsequent opens of the same path hit the dentry cache
        // above and reuse the same VfsNode*, hence the same fifo_channel.
        // Torn down by Channel itself once both reader_count and
        // writer_count drop back to zero (see Channel::remove_reader /
        // remove_writer).
        current->fifo_channel = Channel::create(VFS_FIFO_DEFAULT_CAPACITY);
        if (!current->fifo_channel) {
            if (owns_current) close(current);
            return Error::NoMem;
        }
    }

    return Result<VfsNode*>::ok(current);
}

Result<VfsDir*> VFS::opendir(VfsNode* node) {
    if (!node) return Error::Inval;
    if (node->type != VfsNodeType::Directory) return Error::NotDir;
    if (!node->ops || !node->ops->opendir) return Error::NoSys;

    void* handle = TRY(node->ops->opendir(node));

    auto* dir = new VfsDir();
    if (!dir) return Error::NoMem;

    dir->node = node;
    dir->handle = handle;
    return Result<VfsDir*>::ok(dir);
}

Result<bool> VFS::readdir(const VfsDir* dir, dirent_t* out) {
    if (!dir || !dir->node || !dir->node->ops || !dir->node->ops->readdir) return Error::NoSys;
    return dir->node->ops->readdir(dir->handle, out);
}

void VFS::close_session(VfsNode* node, VfsHandleContext* ctx) {
    if (!node || !node->ops || !node->ops->close_session) return;
    node->ops->close_session(node, ctx);
}

void VFS::close(VfsNode* node) {
    if (!node || !node->ops || !node->ops->close || node->permanent) return;

    if ((__atomic_sub_fetch(&node->ref_count, 1, __ATOMIC_ACQ_REL) == 0)) {
        node->ops->close(node);
    }
}

VoidResult VFS::open_session(VfsNode* node, VfsHandleContext* ctx) {
    if (!node) return Error::Inval;
    if (!node->ops || !node->ops->open_session) return VoidResult::ok(); // no per-session hook, nothing to do
    return node->ops->open_session(node, ctx);
}

void VFS::closedir(VfsDir* dir) {
    if (!dir) return;
    if (dir->node && dir->node->ops && dir->node->ops->closedir && dir->handle) dir->node->ops->closedir(dir->handle);
    delete dir;
}

Result<usize> VFS::read(const VfsNode* node, const usize offset, const usize size, void* buffer,
                         VfsHandleContext* ctx, u32 flags) {
    if (!node) return Error::Inval;

    if (node->type == VfsNodeType::Fifo) {
        if (!node->fifo_channel) {
            Log::error("FIFO CHANNEL NULL WHILE READING ON PIPE");
            // should never happen
            return Error::Io;
        }

        const bool blocking = (flags & O_NONBLOCK) == 0;
        const isize r = node->fifo_channel->recv(static_cast<u8*>(buffer), size, blocking);
        if (r < 0) return Result<usize>::err(static_cast<Error>(-r));
        return Result<usize>::ok(static_cast<usize>(r)); // r == 0 is EOF, a valid ok() result
    }

    if (!node->ops || !node->ops->read) return Error::NoSys;

    return node->ops->read(node, offset, size, buffer, ctx);
}

Result<usize> VFS::write(VfsNode* node, const usize offset, const usize size, const void* buffer,
                          VfsHandleContext* ctx, u32 flags) {
    if (!node) return Error::Inval;

    if (node->type == VfsNodeType::Fifo) {
        if (!node->fifo_channel) {
            Log::error("FIFO CHANNEL NULL WHILE WRITTING ON PIPE");
            return Error::Io;
        }

        const bool blocking = (flags & O_NONBLOCK) == 0;
        const isize r = node->fifo_channel->send(static_cast<const u8*>(buffer), size, blocking);
        if (r < 0) return Result<usize>::err(static_cast<Error>(-r));
        return Result<usize>::ok(static_cast<usize>(r));
    }

    if (!node->ops || !node->ops->write) return Error::NoSys;
    if (is_read_only(node)) return Error::RoFs;

    return node->ops->write(node, offset, size, buffer, ctx);
}

VoidResult VFS::create(const char* path, const mode_t mode) {
    if (!path) return Error::Inval;

    VfsNode* parent = nullptr;
    char name[VFS_NAME_BUF_SIZE];
    TRY_VOID(resolve_parent(path, &parent, name, sizeof(name)));

    if (is_read_only(parent)) {
        close(parent);
        return Error::RoFs;
    }
    if (!parent->ops || !parent->ops->create) {
        close(parent);
        return Error::NoSys;
    }

    const auto result = parent->ops->create(parent, name, mode);
    close(parent);

    if (result.is_ok())
        filesystem::g_dentry_cache.invalidate(path);

    return result;
}

VoidResult VFS::rename(const char* old_path, const char* new_path) {
    if (!old_path || !new_path) return Error::Inval;

    VfsNode *old_parent = nullptr, *new_parent = nullptr;
    char old_name[VFS_NAME_BUF_SIZE], new_name[VFS_NAME_BUF_SIZE];

    TRY_VOID(resolve_parent(old_path, &old_parent, old_name, sizeof(old_name)));
    if (const auto res = resolve_parent(new_path, &new_parent, new_name, sizeof(new_name)); res.is_err()) {
        close(old_parent);
        return res;
    }

    if (is_read_only(old_parent)) {
        close(old_parent);
        close(new_parent);
        return Error::RoFs;
    }

    if (old_parent != new_parent) {
        close(old_parent);
        close(new_parent);
        return Error::XDev;
    }

    if (!old_parent->ops || !old_parent->ops->rename) {
        close(old_parent);
        close(new_parent);
        return Error::NoSys;
    }

    const auto result = old_parent->ops->rename(old_parent, old_name, new_parent, new_name);
    close(old_parent);
    close(new_parent);

    if (result.is_ok()) {
        filesystem::g_dentry_cache.invalidate_prefix(old_path);
        filesystem::g_dentry_cache.invalidate(new_path);
    }

    return result;
}

VoidResult VFS::mkdir(const char* path, mode_t mode) {
    if (!path) return Error::Inval;

    VfsNode* parent = nullptr;
    char name[VFS_NAME_BUF_SIZE];
    TRY_VOID(resolve_parent(path, &parent, name, sizeof(name)));

    if (is_read_only(parent)) {
        close(parent);
        return Error::RoFs;
    }
    if (!parent->ops || !parent->ops->mkdir) {
        close(parent);
        return Error::NoSys;
    }

    const auto result = parent->ops->mkdir(parent, name, mode);
    close(parent);

    if (result.is_ok())
        filesystem::g_dentry_cache.invalidate(path);

    return result;
}

VoidResult VFS::rmdir(const char* path) {
    if (!path) return Error::Inval;

    {
        SpinlockGuard guard(mount_points_lock_);
        for (const auto& mp : *mount_points_)
            if (strcmp(mp->path, path) == 0) return Error::Perm;
    }

    VfsNode* parent = nullptr;
    char name[VFS_NAME_BUF_SIZE];
    TRY_VOID(resolve_parent(path, &parent, name, sizeof(name)));

    if (is_read_only(parent)) {
        close(parent);
        return Error::RoFs;
    }
    if (!parent->ops || !parent->ops->rmdir) {
        close(parent);
        return Error::NoSys;
    }

    const auto result = parent->ops->rmdir(parent, name);
    close(parent);

    if (result.is_ok())
        filesystem::g_dentry_cache.invalidate_prefix(path);

    return result;
}

VoidResult VFS::unlink(const char* path) {
    if (!path) return Error::Inval;

    VfsNode* parent = nullptr;
    char name[VFS_NAME_BUF_SIZE];
    TRY_VOID(resolve_parent(path, &parent, name, sizeof(name)));

    if (is_read_only(parent)) {
        close(parent);
        return Error::RoFs;
    }
    if (!parent->ops || !parent->ops->unlink) {
        close(parent);
        return Error::NoSys;
    }

    const auto result = parent->ops->unlink(parent, name);
    close(parent);

    if (result.is_ok())
        filesystem::g_dentry_cache.invalidate(path);

    return result;
}

VoidResult VFS::truncate(VfsNode* node, const usize new_size) {
    if (!node || !node->ops || !node->ops->truncate) return Error::NoSys;
    if (is_read_only(node)) return Error::RoFs;
    return node->ops->truncate(node, new_size);
}

static u32 node_flags_from_vfs(const VfsNode* n) {
    u32 f = VSTAT_FLAG_READABLE;
    if (n->ops && n->ops->write) f |= VSTAT_FLAG_WRITABLE;
    if (n->type == VfsNodeType::CharDevice || n->type == VfsNodeType::BlockDevice ||
        n->type == VfsNodeType::OtherDevice)
        f |= VSTAT_FLAG_VIRTUAL;
    if (n->permanent) f |= VSTAT_FLAG_PERMANENT;
    return f;
}

static u8 vfs_type_to_stat_type(VfsNodeType t) {
    switch (t) {
        case VfsNodeType::File:        return VSTAT_TYPE_FILE;
        case VfsNodeType::Directory:   return VSTAT_TYPE_DIR;
        case VfsNodeType::CharDevice:  return VSTAT_TYPE_CHARDEV;
        case VfsNodeType::BlockDevice: return VSTAT_TYPE_BLOCKDEV;
        default:                       return VSTAT_TYPE_UNKNOWN;
    }
}

VoidResult VFS::stat(const VfsNode* node, struct stat* out) {
    if (!node || !node->ops || !node->ops->stat) return Error::NoSys;

    *out = {};
    out->v_node_type = vfs_type_to_stat_type(node->type);
    out->v_flags = node_flags_from_vfs(node);
    out->st_size = node->size;

    return node->ops->stat(node, out);
}

VoidResult VFS::chown(VfsNode* node, const u32 uid, const u32 gid) {
    if (!node || !node->ops || !node->ops->chown) return Error::NoSys;
    if (is_read_only(node)) return Error::RoFs;
    return node->ops->chown(node, uid, gid);
}

VoidResult VFS::chmod(VfsNode* node, const u16 mode) {
    if (!node || !node->ops || !node->ops->chmod) return Error::NoSys;
    if (is_read_only(node)) return Error::RoFs;
    return node->ops->chmod(node, mode);
}

bool VFS::is_seekable(const VfsNode* node) {
    if (!node) return false;
    return node->seekable;
}

/*
bool VFS::probe_filesystem(BlockDevice* device) {
    FilesystemInfo info{};
    return FilesystemDetector::detect_filesystem(device, &info);
}*/

void VFS::list_devices() {
    FilesystemDetector::print_detected_filesystems();
}

void VFS::remount_all() {
    Log::info("[VFS] Remounting all detected devices...");

    filesystem::g_dentry_cache.flush();

    FilesystemDetector::init();
    FilesystemDetector::register_all_drivers();
    FilesystemDetector::scan_and_mount_all();
    // FilesystemDetector::print_detected_filesystems();
}

void VFS::emergency_detach_device(const BlockDevice* device) {
    filesystem::g_dentry_cache.flush();
    FilesystemDetector::emergency_detach_device(device);
}

/*
void VFS::get_stats(VfsStats* stats) { ... }
*/

namespace {
    KernelDevice* resolve_block_device(const char* source) {
        if (!source) return nullptr;

        // Normalize: strip leading '/' and optional "dev/"
        if (source[0] == '/') source++;
        if (strncmp(source, "dev/", 4) == 0) source += 4;

        auto devices = DeviceManager::query([](const KernelDevice* kd) { return kd->block != nullptr; });
        for (auto* kd : devices) {
            if (kd && kd->name && strcmp(kd->name, source) == 0) return kd;
        }
        return nullptr;
    }
} // namespace

i64 VFS::mount(const char* source, const char* target, const char* fstype, const u64 flags) {
    if (!target || target[0] != '/') return -EINVAL;

    if (flags & MS_REMOUNT) {
        MountPoint* mp = find_mount_point(target);
        if (!mp) return -EINVAL;
        mp->flags = flags & ~MS_REMOUNT;
        return 0;
    }

    const KernelDevice* kd = resolve_block_device(source);
    if (!kd) return -ENODEV;

    for (const auto& mp : get_mount_points_snapshot()) {
        if (mp->device && mp->device->device == kd->block) return -EBUSY;
    }

    return FilesystemDetector::mount_manual(kd, target, fstype, flags);
}

i64 VFS::unmount(const char* target) {
    if (!target || target[0] != '/') return -EINVAL;

    MountPoint* mp = find_mount_point(target);
    if (!mp) return -ENOENT;
    if (mp->is_root_device || mp->is_virtual) return -EACCES;

    if (!FilesystemDetector::unmount(mp)) return -EBUSY;

    filesystem::g_dentry_cache.invalidate_prefix(target);

    return 0;
}

void VFS::unmount_all() {
    filesystem::g_dentry_cache.flush();
    FilesystemDetector::unmount_all();
}

void VFS::add_mount_point(MountPoint* mp) {
    SpinlockGuard g(mount_points_lock_);
    mount_points_->push_back(mp);
}

usize VFS::mount_points_count() {
    SpinlockGuard g(mount_points_lock_);
    return mount_points_->size();
}

MountPoint* VFS::find_mount_point(const char* path) {
    if (!path) return nullptr;

    char norm[PATH_MAX];
    if (normalize_path(path, norm, sizeof(norm)).is_err()) {
        return nullptr;
    }
    strip_trailing_slash(norm);

    SpinlockGuard g(mount_points_lock_);

    for (const auto& mp : *mount_points_) {
        char mp_norm[VFS_MOUNT_PATH_MAX];
        if (normalize_path(mp->path, mp_norm, sizeof(mp_norm)).is_err()) {
            continue;
        }
        strip_trailing_slash(mp_norm);

        if (strcmp(mp_norm, norm) == 0) {
            return mp;
        }
    }

    return nullptr;
}

bool VFS::remove_mount_point(const MountPoint* mp) {
    if (!mp) return false;
    SpinlockGuard g(mount_points_lock_);

    for (usize i = 0; i < mount_points_->size(); ++i) {
        if (MountPoint* mp_iter = (*mount_points_)[i]; mp_iter == mp) {
            if (mp_iter->device) {
                delete mp_iter->device;
                mp_iter->device = nullptr;
            }
            mount_points_->erase(i);
            return true;
        }
    }
    return false; // Not found
}
