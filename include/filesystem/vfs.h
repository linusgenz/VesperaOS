// vfs.h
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

#ifndef VESPERAOS_FILESYSTEM_VFS_H
#define VESPERAOS_FILESYSTEM_VFS_H

#include <klib/result.h>
#include <klib/vector.h>
#include <uapi/vespera/dirent.h>
#include <uapi/vespera/limits.h>
#include <uapi/vespera/stat.h>
#include <vespera/sync/spinlock.h>

class BlockDevice;
struct FilesystemInfo;
struct VfsNode;
struct VfsHandleContext;
struct BlkDeviceDescriptor;
enum class VfsNodeType : u8;

struct MountPoint {
    char path[VFS_MOUNT_PATH_MAX]{};
    VfsNode* root = nullptr;
    BlkDeviceDescriptor* device{};  // null when virtual
    bool is_virtual = false;

    bool is_root_device = false;
    bool is_partition = false;

    u64 flags = 0;

    MountPoint() = default;
    ~MountPoint() = default;

    MountPoint(const MountPoint&) = delete;
    MountPoint& operator=(const MountPoint&) = delete;
};

struct VfsDir {
    VfsNode* node;
    void* handle;
};

struct VfsStats {
    usize total_devices;          // Total number of storage devices found
    usize mounted_devices;        // Number of successfully mounted devices
    usize supported_filesystems;  // Number of supported filesystem types
};

class VFS {
   public:
    static void init();

    static VfsNode* mount_virtual(VfsNode* root, const char* mount_path);

    static Result<VfsNode*> open(const char* path);

    /// Runs `node`'s per-session bring-up hook (VfsNodeOps::open)
    /// Only called for blk and char devs, as files do not need session handling
    static VoidResult open_session(VfsNode* node, VfsHandleContext* ctx);

    static Result<VfsDir*> opendir(VfsNode* node);

    static Result<usize> read(const VfsNode* node, usize offset, usize size, void* buffer, VfsHandleContext* ctx,
                               u32 flags = 0);
    static Result<usize> write(VfsNode* node, usize offset, usize size, const void* buffer, VfsHandleContext* ctx,
                                u32 flags = 0);

    static Result<bool> readdir(const VfsDir* dir, dirent_t* out);

    /// Ends *this one* session (VfsHandle) on `node` -- always runs, once
    /// per open() call, regardless of how many other sessions are still
    /// open on the same node.
    static void close_session(VfsNode* node, VfsHandleContext* ctx);

    static void close(VfsNode* node);

    static void closedir(VfsDir* dir);

    static VoidResult create(const char* path, mode_t mode);

    static VoidResult rename(const char* old_path, const char* new_path);

    static VoidResult mkdir(const char* path, mode_t mode);

    static VoidResult rmdir(const char* path);

    static VoidResult unlink(const char* path);
    static VoidResult truncate(VfsNode* node, usize new_size);
    static VoidResult stat(const VfsNode* node, stat* out);
    static VoidResult chown(VfsNode* node, u32 uid, u32 gid);
    static VoidResult chmod(VfsNode* node, u16 mode);

    static bool is_seekable(const VfsNode* node);

    // static bool probe_filesystem(BlockDevice* device);

    static void list_devices();

    static void remount_all();

    // static void get_stats(VfsStats* stats);

    /**
     * @brief Mounts a block device or virtual filesystem at the given target path.
     *
     * Resolves @p source as a /dev/ path to a registered block device, detects or
     * uses the given @p fstype, and adds a new mount point. On MS_REMOUNT only the
     * flags are updated.
     *
     * @param source  Device path (e.g. "/dev/nvme0n1p1") or nullptr for virtual mounts.
     * @param target  Absolute path of the mount point.
     * @param fstype  Filesystem type string or nullptr to auto-detect.
     * @param flags   MS_* flag bits.
     *
     * @return 0 on success, negative errno on failure.
     */
    [[nodiscard]] static i64 mount(const char* source, const char* target, const char* fstype, u64 flags);

    /**
     * @brief Unmounts the filesystem mounted at @p target.
     *
     * Refuses to unmount root or virtual mounts.
     *
     * @return 0 on success, negative errno on failure.
     */
    [[nodiscard]] static i64 unmount(const char* target);

    static void unmount_all();

    static void add_mount_point(MountPoint* mp);

    static usize mount_points_count();

    static MountPoint* find_mount_point(const char* path);

    static bool remove_mount_point(const MountPoint* mp);

    static Vector<MountPoint*> get_mount_points_snapshot() {
        SpinlockGuard g(mount_points_lock_);
        return mount_points_->copy();
    }

    static VoidResult resolve_parent(const char* path, VfsNode** parent_out, char* name_out, usize name_out_size);
    static dirent_type_t node_type_to_dirent_type(VfsNodeType type);
    static void ensure_path_exists(const char* path);
    static VoidResult resolve_path(const char* user_path, char* out, usize out_size);
    static VoidResult resolve_path_at(const char* base_path, const char* user_path, char* out, usize out_size);

    /**
     * @brief Forcefully unmounts all mount points backed by @p device or
     *        any partition thereof. Safe to call from driver detach paths.
     */
    static void emergency_detach_device(const BlockDevice* device);

   private:
    static Spinlock mount_points_lock_;
    static Vector<MountPoint*>* mount_points_;
};

#endif  // VESPERAOS_FILESYSTEM_VFS_H
