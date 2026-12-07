// tty_device.h
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <mail@linusgenz.dev>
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

#ifndef VESPERAOS_VESPERA_TTY_DEVICE_H
#define VESPERAOS_VESPERA_TTY_DEVICE_H

#include <vespera/devices/char_device.h>
#include <vespera/types.h>

/**
 * @brief Abstract base class for terminal character devices
 *        (console TTYs /dev/ttyN and PTY slaves /dev/pts/N).
 */
class TtyDevice : public CharDevice {
   public:
    TtyDevice()
        : CharDevice(BusType::Tty) {
    }

    ~TtyDevice() override = default;

    [[nodiscard]] bool is_tty() const final {
        return true;
    }

    TtyDevice* as_tty() final {
        return this;
    }

    [[nodiscard]] virtual RealmId get_fg_pgid() const = 0;
    virtual void set_fg_pgid(RealmId pgid) = 0;
    [[nodiscard]] virtual const char* tty_dev_path() const = 0;
};

namespace kernel::tty {

    /**
     * @brief Returns the default console TTY device (/dev/tty0), or nullptr
     *        if console TTYs have not been initialized yet.
     */
    [[nodiscard]] TtyDevice* get_default_tty();

}  // namespace kernel::tty

#endif  // VESPERAOS_VESPERA_TTY_DEVICE_H
