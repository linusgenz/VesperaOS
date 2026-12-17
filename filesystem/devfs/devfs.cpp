// devfs.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 12.09.25.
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

#include <filesystem/devfs.h>
#include <filesystem/vfs.h>
#include <klib/string.h>
#include <uapi/vespera/dev/ioctl_devinfo.h>
#include <uapi/vespera/dev/ioctl_smart.h>
#include <uapi/vespera/poll.h>
#include <vespera/devices/char_device.h>
#include <vespera/devices/device_info.h>
#include <vespera/graphics/display_manager.h>
#include <vespera/mm/memory.h>
#include <vespera/sys/user_copy.h>
#include <vespera_errno.h>

#include "../drivers/ahci/ahci.h"
#include "filesystem/vfs_handle.h"
#include "uapi/vespera/dev/ioctl_usb_device.h"
#include "vespera/log.h"
#include "vespera/devices/usb_device_info.h"

const char* DevFs::bus_to_str(const BusType bus) {
    switch (bus) {
        case BusType::Usb:
            return "usb";
        case BusType::I2C:
            return "I2c";
        case BusType::Ps2:
            return "ps2";
        case BusType::Spi:
            return "spi";
        case BusType::Pci:
            return "pci";
        case BusType::Tty:
            return "tty";
        case BusType::VIRTUAL:
            return "virtual";
        default:
            return "unknown";
    }
}

u32 DevFs::next_char_minor_ = 0;
u32 DevFs::next_block_minor_ = 0;
u32 DevFs::next_other_minor_ = 0;

VfsNodeType map_device_type(const DeviceType type) {
    switch (type) {
        case DeviceType::Char:
            return VfsNodeType::CharDevice;
        case DeviceType::Block:
            return VfsNodeType::BlockDevice;
        default:
            return VfsNodeType::OtherDevice;
    }
}

void DevFs::init() {
    VirtualFilesystem::init("/dev", "dev");
    ops_.read = read;
    ops_.write = write;
    ops_.find = find;
    ops_.close_session = close_session;
    ops_.open_session = open;
    ops_.close = close_node;
    ops_.opendir = open_dir;
    ops_.readdir = read_dir;
    ops_.closedir = close_dir;
    ops_.ioctl = ioctl;
    ops_.create = nullptr;
    ops_.rename = nullptr;
    ops_.mkdir = nullptr;
    ops_.rmdir = nullptr;
    ops_.unlink = nullptr;
    ops_.truncate = nullptr;
    ops_.poll = poll;
    ops_.stat = stat;
}

int DevFs::register_device(KernelDevice* kd) {
    if (!kd || !kd->name) return -EINVAL;

    SpinlockGuard guard(lock_);

    if (!root_) return -ENOMEM;

    // Buffer für Pfadmanipulation erstellen
    char path_buf[256];
    strncpy(path_buf, kd->name, sizeof(path_buf) - 1);
    path_buf[sizeof(path_buf) - 1] = '\0';

    VfsNode* current_dir = root_;
    const char* dev_basename = kd->name;

    char* last_slash = strrchr(path_buf, '/');
    if (last_slash) {
        *last_slash = '\0';
        dev_basename = last_slash + 1;

        char* token = strtok(path_buf, '/');
        while (token) {
            current_dir = ensure_subdirectory(token, current_dir);
            if (!current_dir) return -ENOMEM;
            token = strtok(nullptr, '/');
        }
    }

    if (lookup_device(current_dir, dev_basename)) return -EEXIST;

    auto* node = new VfsNode();
    if (!node) return -ENOMEM;

    char* name_copy = strdup(dev_basename);
    if (!name_copy) {
        delete node;
        return -ENOMEM;
    }

    node->name = name_copy;
    node->type = map_device_type(kd->type);
    node->mount = nullptr;
    node->ops = &ops_;
    node->permanent = false;
    node->seekable = (kd->type == DeviceType::Block);

    auto* entry = new DevfsEntry();
    if (!entry) {
        kernel::memory::free(name_copy);
        delete node;
        return -ENOMEM;
    }

    entry->device = kd;
    entry->node = node;
    entry->is_directory = false;
    entry->parent = current_dir;

    switch (node->type) {
        case VfsNodeType::CharDevice:
            entry->rdev_minor = next_char_minor_++;
            break;
        case VfsNodeType::BlockDevice:
            entry->rdev_minor = next_block_minor_++;
            break;
        default:
            entry->rdev_minor = next_other_minor_++;
            break;
    }

    node->internal_data = entry;
    kd->vfs_node_parent = current_dir;

    auto* dir_data = static_cast<DirData*>(current_dir->internal_data);
    if (!dir_data) {
        dir_data = new DirData();
        if (!dir_data) {
            delete entry;
            kernel::memory::free(name_copy);
            delete node;
            return -ENOMEM;
        }
        current_dir->internal_data = dir_data;
    }

    dir_data->files.push_back(node);

    return SUCCESS_CODE;
}

Result<VfsNode*> DevFs::find(VfsNode* dir, const char* name) {
    SpinlockGuard guard(lock_);
    auto res = VirtualFilesystem::find(dir, name);
    if (res.is_ok()) {
        VfsNode* found = res.unwrap();
        if (found && !found->permanent) {
            ref_node(found);
        }
    }
    return res;
}

void DevFs::close_node(VfsNode* node) {
    if (!node) return;

    if (auto* entry = static_cast<DevfsEntry*>(node->internal_data)) {
        delete entry;
        node->internal_data = nullptr;
    }

    if (node->name) {
        kernel::memory::free(const_cast<char*>(node->name));
        node->name = nullptr;
    }

    delete node;
}

int DevFs::unregister_device(KernelDevice* kd) {
    if (!kd) return -EINVAL;

    VfsNode* target_node = nullptr;
    {
        SpinlockGuard guard(lock_);

        VfsNode* parent_dir = kd->vfs_node_parent ? kd->vfs_node_parent : root_;
        if (!parent_dir) return -ENOENT;

        auto* dir_data = static_cast<DirData*>(parent_dir->internal_data);
        if (!dir_data) return -ENOENT;

        usize target_idx = 0;

        for (usize i = 0; i < dir_data->files.size(); ++i) {
            VfsNode* file_node = dir_data->files[i];
            if (!file_node) continue;

            auto* e = static_cast<DevfsEntry*>(file_node->internal_data);
            if (e && e->device == kd) {
                target_node = file_node;
                target_idx = i;
                break;
            }
        }

        if (!target_node) return -ENOENT;

        dir_data->files.erase(target_idx);

        if (auto* entry = static_cast<DevfsEntry*>(target_node->internal_data)) {
            // Detach the KernelDevice pointer so any still-open VfsHandles see
            // the device as gone instead of dereferencing a freed KernelDevice*.
            entry->device = nullptr;
        }

        kd->vfs_node_parent = nullptr;
    }

    VFS::close(target_node);

    return SUCCESS_CODE;
}

VoidResult DevFs::open(VfsNode* node, VfsHandleContext* ctx) {
    if (!node || !ctx) return Error::Inval;

    auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return Error::Inval;

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }
    if (!kd) return Error::NoDev;

    if (kd->chardev) {
        auto* cf = new CharFile();
        cf->node = kd;
        if (const int ret = kd->chardev->open(&cf); ret != 0) {
            delete cf;
            return static_cast<Error>(-ret);
        }

        ctx->type_specific_data = cf;
    }

    return VoidResult::ok();
}

Result<usize> DevFs::read(const VfsNode* node, const usize offset, const usize size, void* buffer,
                           VfsHandleContext* ctx) {
    if (!node) return Error::Inval;

    const auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return Error::Inval;

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }
    if (!kd) return Error::NoDev;

    if (kd->chardev) {
        if (!ctx || !ctx->type_specific_data) return Error::Inval;
        auto* cf = static_cast<CharFile*>(ctx->type_specific_data);
        const isize r = kd->chardev->read(cf, buffer, size, offset);
        if (r < 0) return static_cast<Error>(-r);
        return Result<usize>::ok(static_cast<usize>(r));
    }
    if (kd->block) {
        const usize sector_size = kd->block->get_sector_size();
        const u64 lba = offset / sector_size;
        const u32 sectors = (size + sector_size - 1) / sector_size;
        const isize r = kd->block->read(lba, sectors, buffer, size);
        if (r < 0) return Error::Io;
        return Result<usize>::ok(static_cast<usize>(r));
    }

    return Error::Inval;
}

Result<usize> DevFs::write(VfsNode* node, const usize offset, const usize size, const void* buffer,
                            VfsHandleContext* ctx) {
    if (!node) return Error::Inval;

    const auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return Error::Inval;

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }
    if (!kd) return Error::NoDev;

    // CharDevice
    if (kd->chardev) {
        if (!ctx || !ctx->type_specific_data) return Error::Inval;
        auto* cf = static_cast<CharFile*>(ctx->type_specific_data);
        const isize r = kd->chardev->write(cf, buffer, size);
        if (r < 0) return static_cast<Error>(-r);
        return Result<usize>::ok(static_cast<usize>(r));
    }

    // BlockDevice
    if (kd->block) {
        const usize sector_size = kd->block->get_sector_size();
        const u64 lba = offset / sector_size;
        const u32 sectors = (size + sector_size - 1) / sector_size;

        const isize r = kd->block->write(lba, sectors, const_cast<void*>(buffer), sizeof(buffer));
        if (r < 0) return Error::Io;
        return Result<usize>::ok(static_cast<usize>(r));
    }

    return Error::Inval;
}

isize DevFs::ioctl(const VfsNode* node, const u32 cmd, void* arg, VfsHandleContext* ctx) {
    if (!node) return -EINVAL;

    const auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return -EINVAL;

    SpinlockGuard guard(lock_);

    const KernelDevice* kd = entry->device;
    if (!kd) return -ENODEV;

    if (IOC_GET_TYPE(cmd) == 'D') {
        IDeviceInfo* info = kd->info;

        if (!info && kd->dev_class == DeviceClass::Pseudo && strcmp(kd->name, "gpu") == 0) {
            auto primary = DisplayManager::primary();
            if (primary.kd) {
                info = primary.kd->info;
            }
        }

        if (!info && kd->parent) {
            info = kd->parent->info;
        }

        switch (cmd) {
            case IOCTL_DEVINFO_GET_ALL: {
                if (!info) return -ENOTTY;
                if (!arg) return -EINVAL;

                devinfo_t d{};
                info->get_model(d.model, sizeof(d.model));
                info->get_serial(d.serial, sizeof(d.serial));
                info->get_vendor(d.vendor, sizeof(d.vendor));
                info->get_firmware(d.firmware, sizeof(d.firmware));

                return syscalls::copy_to_user(arg, &d, sizeof(d)) ? 0 : -EFAULT;
            }

            case IOCTL_DEVINFO_GET_MODEL: {
                if (!info) return -ENOTTY;
                if (!arg) return -EINVAL;

                devinfo_string_t s{};
                if (!info->get_model(s.value, sizeof(s.value))) return -EIO;
                return syscalls::copy_to_user(arg, &s, sizeof(s)) ? 0 : -EFAULT;
            }

            case IOCTL_DEVINFO_GET_SERIAL: {
                if (!info) return -ENOTTY;
                if (!arg) return -EINVAL;

                devinfo_string_t s{};
                if (!info->get_serial(s.value, sizeof(s.value))) return -EIO;
                return syscalls::copy_to_user(arg, &s, sizeof(s)) ? 0 : -EFAULT;
            }

            case IOCTL_DEVINFO_GET_VENDOR: {
                if (!info) return -ENOTTY;
                if (!arg) return -EINVAL;

                devinfo_string_t s{};
                if (!info->get_vendor(s.value, sizeof(s.value))) return -EIO;
                return syscalls::copy_to_user(arg, &s, sizeof(s)) ? 0 : -EFAULT;
            }

            case IOCTL_DEVINFO_GET_FW: {
                if (!info) return -ENOTTY;
                if (!arg) return -EINVAL;

                devinfo_string_t s{};
                if (!info->get_firmware(s.value, sizeof(s.value))) return -EIO;
                return syscalls::copy_to_user(arg, &s, sizeof(s)) ? 0 : -EFAULT;
            }

            default:
                break;
        }
    }

    if (cmd == IOCTL_USB_GET_DEVICE_INFO) {
        const IUsbDeviceInfo* usb_info = kd->usb_info;

        if (!usb_info && kd->parent) {
            usb_info = kd->parent->usb_info;
        }

        if (!usb_info) return -ENOTTY;
        if (!arg) return -EINVAL;

        usb_device_info_t uinfo{};
        if (!usb_info->get_usb_device_info(&uinfo)) return -EIO;
        return syscalls::copy_to_user(arg, &uinfo, sizeof(uinfo)) ? 0 : -EFAULT;
    }

    if (kd->chardev) {
        if (!ctx || !ctx->type_specific_data) return -EINVAL;
        auto* cf = static_cast<CharFile*>(ctx->type_specific_data);

        return kd->chardev->ioctl(cf, cmd, arg);
    }

    if (kd->block) {
        ISmartDevice* smart = kd->smart;

        if (!smart && kd->parent) {
            smart = kd->parent->smart;
        }

        switch (cmd) {
            case IOCTL_SMART_GET_RAW: {
                if (!smart) return -ENOTTY;
                if (!arg) return -EINVAL;

                smart_raw raw{};
                if (!smart->smart_read_data(raw.data)) return -EIO;
                return syscalls::copy_to_user(arg, &raw, sizeof(raw)) ? 0 : -EFAULT;
            }

            case IOCTL_SMART_GET_COMMON: {
                if (!smart) return -ENOTTY;
                if (!arg) return -EINVAL;

                smart_common common{};
                if (!smart->smart_get_common(&common)) return -EIO;
                return syscalls::copy_to_user(arg, &common, sizeof(common)) ? 0 : -EFAULT;
            }

            case IOCTL_SMART_GET_NVME: {
                if (!smart) return -ENOTTY;
                if (!arg) return -EINVAL;

                smart_nvme nvme{};
                if (!smart->smart_get_nvme(&nvme)) return -ENOTTY;
                return syscalls::copy_to_user(arg, &nvme, sizeof(nvme)) ? 0 : -EFAULT;
            }

            case IOCTL_SMART_GET_ATA: {
                if (!smart) return -ENOTTY;
                if (!arg) return -EINVAL;

                smart_ata ata{};
                if (!smart->smart_get_ata(&ata)) return -ENOTTY;
                return syscalls::copy_to_user(arg, &ata, sizeof(ata)) ? 0 : -EFAULT;
            }

            default:
                return -ENOTTY;
        }
    }

    Log::debug("invalid ioctl: %d", cmd);
    return -EINVAL;
}

void DevFs::close_session(VfsNode* node, VfsHandleContext* ctx) {
    if (!node || !ctx) return;

    auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry || !ctx->type_specific_data) return;

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }

    auto* cf = static_cast<CharFile*>(ctx->type_specific_data);
    if (kd != nullptr && kd->chardev != nullptr) {
        kd->chardev->release(cf);
    }

    // Releases *this* session's CharFile* -- other sessions on the same
    // device path have their own in their own ctx
    delete cf;
    ctx->type_specific_data = nullptr;
}

namespace {

constexpr u32 DEVFS_MAJOR_CHAR = 0;
constexpr u32 DEVFS_MAJOR_BLOCK = 1;
constexpr u32 DEVFS_MAJOR_OTHER = 2;

constexpr u64 make_rdev(const u32 major, const u32 minor) {
    return (static_cast<u64>(major) << 32) | minor;
}

}  // namespace

VoidResult DevFs::stat(const VfsNode* node, struct stat* out) {
    if (!node || !out) return VoidResult::err(Error::Inval);

    const auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return VoidResult::err(Error::Inval);

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }
    if (!kd) return VoidResult::err(Error::NoDev);

    memset(out, 0, sizeof(struct stat));

    out->st_dev = 0;
    out->st_ino = 0;
    out->st_blksize = 0;
    out->st_blocks = 0;
    out->st_size = 0;

    if (kd->block) {
        const usize sector_size = kd->block->get_sector_size();
        out->st_mode = S_IFBLK | S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP;
        out->st_rdev = make_rdev(DEVFS_MAJOR_BLOCK, entry->rdev_minor);
        out->st_blksize = static_cast<isize>(sector_size);
    } else if (kd->chardev) {
        out->st_mode = S_IFCHR | S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP;
        out->st_rdev = make_rdev(DEVFS_MAJOR_CHAR, entry->rdev_minor);
    } else {
        out->st_mode = S_IFDIR | S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH;
        out->st_rdev = make_rdev(DEVFS_MAJOR_OTHER, entry->rdev_minor);
    }

    return VoidResult::ok();
}

int DevFs::poll(const VfsNode* node, VfsHandleContext* ctx, PollTable* pt) {
    if (!node) return POLLERR;

    const auto* entry = static_cast<DevfsEntry*>(node->internal_data);
    if (!entry) return POLLHUP;

    const KernelDevice* kd = nullptr;
    {
        SpinlockGuard guard(lock_);
        kd = entry->device;
    }
    if (!kd) return POLLHUP;

    if (kd->chardev) {
        if (!ctx || !ctx->type_specific_data) return POLLERR;
        auto* cf = static_cast<CharFile*>(ctx->type_specific_data);
        return kd->chardev->poll(cf, pt);
    }

    if (kd->block) return POLLIN | POLLOUT;

    return POLLERR;
}

CharFile* DevFs::get_char_file(VfsHandleContext* ctx) {
    if (!ctx) return nullptr;
    return static_cast<CharFile*>(ctx->type_specific_data);
}

CharDevice* DevFs::get_char_device(const VfsNode* node) {
    if (!node || node->type != VfsNodeType::CharDevice || node->ops != &ops_ || !node->internal_data) {
        return nullptr;
    }

    const auto* entry = static_cast<const DevfsEntry*>(node->internal_data);
    SpinlockGuard guard(lock_);
    return (entry->device != nullptr) ? entry->device->chardev : nullptr;
}

TtyDevice* DevFs::get_tty_device(const VfsNode* node) {
    CharDevice* chardev = get_char_device(node);
    return chardev ? chardev->as_tty() : nullptr;
}
