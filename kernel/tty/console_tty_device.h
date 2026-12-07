// console_tty_device.h
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 25.09.25.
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

#ifndef VESPERAOS_CONSOLE_TTY_DEVICE_H
#define VESPERAOS_CONSOLE_TTY_DEVICE_H

#include <filesystem/devfs.h>
#include <uapi/vespera/dev/ioctl_tty.h>
#include <uapi/vespera/poll.h>
#include <vespera/devices/device_manager.h>
#include <vespera/jobctl/jobctl.h>
#include <vespera/scheduling.h>
#include <vespera/sync/poll_table.h>
#include <vespera/terminal.h>
#include <vespera/tty/tty.h>
#include <vespera/tty/tty_device.h>

class ConsoleTtyDevice final : public TtyDevice {
   public:
    kernel::tty::TTY* tty;

    explicit ConsoleTtyDevice(const char* name, kernel::tty::TTY* tty_ptr)
        : tty(tty_ptr) {
        snprintf(dev_path_, sizeof(dev_path_), "/dev/%s", name);
        kd_ = DeviceManager::register_device(
            DeviceDescriptor{}
                .set_name(name)
                .set_type(DeviceType::Char)
                .set_class(DeviceClass::Pseudo)
                .with_char(this)
                .set_controller(ControllerType::None)
                .set_bus(BusType::Tty)
        );
        DevFs::register_device(kd_);
    }

    ~ConsoleTtyDevice() override {
        DevFs::unregister_device(kd_);
        DeviceManager::unregister_device(kd_);
    }

    int open(CharFile**) override {
        return 0;
    }

    int release(CharFile*) override {
        return 0;
    }

    int ioctl(CharFile*, const u32 cmd, void* arg) override {
        if (!tty) {
            return -ENOTTY;
        }
        if (cmd == TIOCSCTTY) {
            return kernel::jobctl::assign_controlling_tty(
                       kernel::scheduling::get_current_realm_id(),
                       this
            )
                .to_errno();
        }
        return kernel::tty::core::handle_common_ioctl(tty->ld, cmd, arg);
    }

    isize read(CharFile*, void* buffer, const usize count, usize) override {
        if (count == 0 || !buffer) {
            return -EINVAL;
        }
        if (!tty) {
            return 0;
        }
        return kernel::tty::core::read(tty->ld, buffer, count);
    }

    isize write(CharFile*, const void* buffer, const usize count) override {
        if (!buffer) {
            return -EINVAL;
        }
        if (count == 0) {
            return 0;
        }
        if (!tty) {
            return static_cast<isize>(count);
        }
        kernel::tty::tty_write_output(tty, static_cast<const char*>(buffer), count);
        return static_cast<isize>(count);
    }

    int poll(CharFile*, PollTable* pt) override {
        if (!tty) {
            return POLLHUP;
        }
        return POLLOUT | kernel::tty::core::poll_in(tty->ld, pt);
    }

    [[nodiscard]] RealmId get_fg_pgid() const override {
        return tty ? kernel::tty::core::get_fg_pgid(tty->ld) : 0;
    }

    void set_fg_pgid(const RealmId pgid) override {
        if (tty) {
            kernel::tty::core::set_fg_pgid(tty->ld, pgid);
        }
    }

    [[nodiscard]] const char* tty_dev_path() const override {
        return dev_path_;
    }

   private:
    KernelDevice* kd_{};
    char dev_path_[32]{};
};

#endif  // VESPERAOS_CONSOLE_TTY_DEVICE_H
