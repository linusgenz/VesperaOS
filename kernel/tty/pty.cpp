// pty.cpp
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

#include "pty.h"

#include <filesystem/devfs.h>
#include <klib/string.h>
#include <uapi/vespera/dev/ioctl_tty.h>
#include <uapi/vespera/poll.h>
#include <vespera/devices/char_device.h>
#include <vespera/devices/device_manager.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/sys/user_copy.h>
#include <vespera/signals.h>
#include <vespera/sync/poll_table.h>
#include <vespera/sync/spinlock.h>
#include <vespera/sync/wait_queue.h>
#include <vespera/tty/tty_device.h>
#include "tty_core.h"
#include <vespera_errno.h>

namespace kernel::tty {
    namespace {
        constexpr usize MAX_PTYS = 32;
        constexpr usize PTY_BUF_SIZE = 4096;

        struct PtyPair {
            Spinlock state_lock;
            core::LineDiscipline ld{};

            u32 id{0u};
            bool allocated{false};
            bool reclaiming{false};
            bool master_open{false};
            bool slave_was_opened{false};
            u32 slave_open_count = 0;
            bool locked{true};

            core::ByteRing<PTY_BUF_SIZE> s2m{}; // Slave -> Master (output + echo)

            WaitQueue master_read_wq;
            WaitQueue slave_write_wq;

            TtyDevice* slave_dev{nullptr};
            KernelDevice* slave_kd{nullptr};
            char dev_name[24]{}; // "pts/N"
            char dev_path[32]{}; // "/dev/pts/N"

            void reset(const u32 slot_id) {
                id = slot_id;
                allocated = true;
                reclaiming = false;
                master_open = true;
                slave_was_opened = false;
                slave_open_count = 0;
                locked = true;
                s2m.clear();
                slave_kd = nullptr;
                snprintf(dev_name, sizeof(dev_name), "pts/%u", slot_id);
                snprintf(dev_path, sizeof(dev_path), "/dev/pts/%u", slot_id);
                core::reset(ld, core::DEFAULT_TTY_ROWS, core::DEFAULT_TTY_COLS);
            }
        };

        void pty_echo_callback(void* ctx, const u8* data, const usize len) {
            auto* pair = static_cast<PtyPair*>(ctx);
            if (pair == nullptr || data == nullptr || len == 0) {
                return;
            }
            {
                SpinlockGuard guard(pair->state_lock);
                for (usize i = 0; i < len; ++i) {
                    pair->s2m.push(data[i]);
                }
            }
            pair->master_read_wq.wake_all();
        }

        Spinlock pty_pool_lock_{};
        PtyPair pty_pool_[MAX_PTYS]{};

        // Unregisters /dev/pts/<N> and returns the slot to the pool once both
        // master and all slave handles are closed. Must NOT hold state_lock or
        // pty_pool_lock_.
        void try_reclaim_pty(PtyPair& pair) {
            KernelDevice* kd_to_remove = nullptr;
            {
                SpinlockGuard pool_guard(pty_pool_lock_);
                SpinlockGuard pair_guard(pair.state_lock);
                if (!pair.allocated || pair.reclaiming || pair.master_open || pair.slave_open_count > 0) {
                    return;
                }
                pair.reclaiming = true;
                kd_to_remove = pair.slave_kd;
                pair.slave_kd = nullptr;
            }

            if (kd_to_remove != nullptr) {
                RealmManager::detach_controlling_tty(pair.slave_dev);
                core::set_fg_pgid(pair.ld, 0);
                DevFs::unregister_device(kd_to_remove);
                DeviceManager::unregister_device(kd_to_remove);
            }

            {
                SpinlockGuard pool_guard(pty_pool_lock_);
                SpinlockGuard pair_guard(pair.state_lock);
                pair.reclaiming = false;
                pair.allocated = false;
            }
        }

        // PTY Slave Device (/dev/pts/<N>)

        class PtySlaveDevice final : public TtyDevice {
        public:
            PtySlaveDevice() = default;

            void bind(PtyPair* pair) {
                pair_ = pair;
            }

            int open(CharFile** out_cf) override {
                if (pair_ == nullptr || out_cf == nullptr || *out_cf == nullptr) {
                    return -ENODEV;
                }

                SpinlockGuard guard(pair_->state_lock);
                if (!pair_->allocated || !pair_->master_open || pair_->locked) {
                    return -EIO;
                }

                ++pair_->slave_open_count;
                pair_->slave_was_opened = true;
                (*out_cf)->driver_private = pair_;
                return 0;
            }

            int release(CharFile* cf) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return 0;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                bool last_slave = false;
                {
                    SpinlockGuard guard(pair->state_lock);
                    if (pair->slave_open_count > 0) {
                        --pair->slave_open_count;
                    }
                    last_slave = (pair->slave_open_count == 0);
                }

                if (last_slave) {
                    pair->master_read_wq.wake_all();
                    try_reclaim_pty(*pair);
                }
                return 0;
            }

            isize read(CharFile* cf, void* buffer, const usize count, usize) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                return core::read(pair->ld, buffer, count);
            }

            isize write(CharFile* cf, const void* buffer, const usize count) override {
                if (buffer == nullptr) {
                    return -EINVAL;
                }
                if (count == 0) {
                    return 0;
                }
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }

                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                const Unit* u = kernel::scheduling::get_current_unit();
                const auto* src = static_cast<const u8*>(buffer);
                usize written = 0;

                while (written < count) {
                    if (core::has_pending_unmasked_signal(u)) {
                        return (written > 0) ? static_cast<isize>(written) : -EINTR;
                    }

                    bool produced = false;
                    bool should_yield = false;
                    {
                        SpinlockGuard guard(pair->state_lock);
                        if (!pair->master_open) {
                            return (written > 0) ? static_cast<isize>(written) : -EIO;
                        }

                        while (written < count) {
                            const u8 ch = src[written];
                            if (ch == '\n') {
                                // ONLCR: translate '\n' to "\r\n" for terminal output.
                                if (pair->s2m.free_space() < 2) {
                                    break;
                                }
                                pair->s2m.push('\r');
                                pair->s2m.push('\n');
                            } else {
                                if (pair->s2m.full()) {
                                    break;
                                }
                                pair->s2m.push(ch);
                            }
                            ++written;
                            produced = true;
                        }

                        if (written < count && !produced) {
                            pair->slave_write_wq.add_wait(kernel::scheduling::get_current_unit());
                            should_yield = true;
                        }
                    }

                    if (produced) {
                        pair->master_read_wq.wake_all();
                    }
                    if (should_yield) {
                        kernel::scheduling::yield();
                    }
                }

                return static_cast<isize>(written);
            }

            int ioctl(CharFile* cf, const u32 cmd, void* arg) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);

                if (cmd == TIOCSCTTY) {
                    return kernel::realm::assign_controlling_tty(
                            kernel::scheduling::get_current_realm_id(),
                            this
                        )
                        .to_errno();
                }

                return core::handle_common_ioctl(pair->ld, cmd, arg);
            }

            int poll(CharFile* cf, PollTable* pt) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return POLLHUP;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);

                int mask = core::poll_in(pair->ld, pt);
                if (pt != nullptr) {
                    pt->add(pair->slave_write_wq);
                }

                SpinlockGuard guard(pair->state_lock);
                if (!pair->master_open) {
                    mask |= POLLHUP;
                } else if (pair->s2m.free_space() >= 2) {
                    mask |= POLLOUT;
                }
                return mask;
            }

            [[nodiscard]] RealmId get_fg_pgid() const override {
                if (pair_ == nullptr) {
                    return 0;
                }
                {
                    SpinlockGuard guard(pair_->state_lock);
                    if (!pair_->allocated) {
                        return 0;
                    }
                }
                return core::get_fg_pgid(pair_->ld);
            }

            void set_fg_pgid(const RealmId pgid) override {
                if (pair_ == nullptr) {
                    return;
                }
                {
                    SpinlockGuard guard(pair_->state_lock);
                    if (!pair_->allocated) {
                        return;
                    }
                }
                core::set_fg_pgid(pair_->ld, pgid);
            }

            [[nodiscard]] const char* tty_dev_path() const override {
                return (pair_ != nullptr) ? pair_->dev_path : nullptr;
            }

        private:
            PtyPair* pair_ = nullptr;
        };

        PtySlaveDevice pty_slaves_[MAX_PTYS]{};

        // PTY Master Multiplexer (/dev/ptmx)

        class PtmxDevice final : public CharDevice {
        public:
            PtmxDevice()
                : CharDevice(BusType::Tty) {
            }

            int open(CharFile** out_cf) override {
                if (out_cf == nullptr || *out_cf == nullptr) {
                    return -EINVAL;
                }

                PtyPair* pair = nullptr;
                {
                    SpinlockGuard pool_guard(pty_pool_lock_);
                    for (usize i = 0; i < MAX_PTYS; ++i) {
                        SpinlockGuard pair_guard(pty_pool_[i].state_lock);
                        if (!pty_pool_[i].allocated) {
                            pty_pool_[i].reset(static_cast<u32>(i));
                            pair = &pty_pool_[i];
                            break;
                        }
                    }
                }

                if (pair == nullptr) {
                    return -ENOSPC;
                }

                KernelDevice* slave_kd = DeviceManager::register_device(
                    DeviceDescriptor{}
                    .set_name(pair->dev_name)
                    .set_type(DeviceType::Char)
                    .set_class(DeviceClass::Pseudo)
                    .with_char(pair->slave_dev)
                    .set_controller(ControllerType::None)
                    .set_bus(BusType::Tty)
                );

                if (slave_kd == nullptr || DevFs::register_device(slave_kd) != 0) {
                    if (slave_kd != nullptr) {
                        DeviceManager::unregister_device(slave_kd);
                    }
                    SpinlockGuard pool_guard(pty_pool_lock_);
                    SpinlockGuard pair_guard(pair->state_lock);
                    pair->master_open = false;
                    pair->allocated = false;
                    return -ENOMEM;
                }

                {
                    SpinlockGuard pair_guard(pair->state_lock);
                    pair->slave_kd = slave_kd;
                }

                (*out_cf)->driver_private = pair;
                return 0;
            }

            int release(CharFile* cf) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return 0;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                {
                    SpinlockGuard guard(pair->state_lock);
                    pair->master_open = false;
                }

                const RealmId pgid_to_hup = core::get_fg_pgid(pair->ld);
                if (pgid_to_hup != 0) {
                    RealmManager::signal_pgid(pgid_to_hup, Signal::SIGHUP);
                }

                RealmManager::detach_controlling_tty(pair->slave_dev);
                core::set_hangup(pair->ld);
                pair->slave_write_wq.wake_all();
                pair->master_read_wq.wake_all();

                try_reclaim_pty(*pair);
                return 0;
            }

            isize read(CharFile* cf, void* buffer, const usize count, usize) override {
                if (buffer == nullptr || count == 0) {
                    return -EINVAL;
                }
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }

                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                const Unit* u = kernel::scheduling::get_current_unit();
                auto* dst = static_cast<u8*>(buffer);

                while (true) {
                    if (core::has_pending_unmasked_signal(u)) {
                        return -EINTR;
                    }

                    usize read_count = 0;
                    bool should_yield = false;
                    {
                        SpinlockGuard guard(pair->state_lock);
                        if (!pair->s2m.empty()) {
                            while (read_count < count) {
                                u8 ch = 0;
                                if (!pair->s2m.pop(ch)) {
                                    break;
                                }
                                dst[read_count++] = ch;
                            }
                        } else if (pair->slave_was_opened && pair->slave_open_count == 0) {
                            return 0;
                        } else {
                            pair->master_read_wq.add_wait(kernel::scheduling::get_current_unit());
                            should_yield = true;
                        }
                    }

                    if (read_count > 0) {
                        pair->slave_write_wq.wake_all();
                        return static_cast<isize>(read_count);
                    }
                    if (should_yield) {
                        kernel::scheduling::yield();
                    }
                }
            }

            isize write(CharFile* cf, const void* buffer, const usize count) override {
                if (buffer == nullptr) {
                    return -EINVAL;
                }
                if (count == 0) {
                    return 0;
                }
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }

                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                core::receive_bytes(pair->ld, static_cast<const u8*>(buffer), count);
                return static_cast<isize>(count);
            }

            int ioctl(CharFile* cf, const u32 cmd, void* arg) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return -EBADH;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);

                switch (cmd) {
                    case TIOCGPTN: {
                        if (arg == nullptr) {
                            return -EINVAL;
                        }
                        u32 id = 0;
                        {
                            SpinlockGuard guard(pair->state_lock);
                            id = pair->id;
                        }
                        if (!syscalls::copy_to_user(arg, &id, sizeof(id))) {
                            return -EFAULT;
                        }
                        return 0;
                    }
                    case TIOCSPTLCK: {
                        if (arg == nullptr) {
                            return -EINVAL;
                        }
                        int lock_val = 0;
                        if (!syscalls::copy_from_user(&lock_val, arg, sizeof(lock_val))) {
                            return -EFAULT;
                        }
                        SpinlockGuard guard(pair->state_lock);
                        pair->locked = (lock_val != 0);
                        return 0;
                    }
                    case TIOCGPTLCK: {
                        if (arg == nullptr) {
                            return -EINVAL;
                        }
                        int lock_val = 0;
                        {
                            SpinlockGuard guard(pair->state_lock);
                            lock_val = pair->locked ? 1 : 0;
                        }
                        if (!syscalls::copy_to_user(arg, &lock_val, sizeof(lock_val))) {
                            return -EFAULT;
                        }
                        return 0;
                    }
                    default:
                        return core::handle_common_ioctl(pair->ld, cmd, arg);
                }
            }

            int poll(CharFile* cf, PollTable* pt) override {
                if (cf == nullptr || cf->driver_private == nullptr) {
                    return POLLHUP;
                }
                auto* pair = static_cast<PtyPair*>(cf->driver_private);
                if (pt != nullptr) {
                    pt->add(pair->master_read_wq);
                }

                SpinlockGuard guard(pair->state_lock);
                int mask = POLLOUT;
                if (!pair->s2m.empty()) {
                    mask |= POLLIN;
                }
                if (pair->slave_was_opened && pair->slave_open_count == 0) {
                    mask |= POLLHUP;
                }
                return mask;
            }
        };

        PtmxDevice* ptmx_device_ = nullptr;
    } // namespace

    void initialize_pty() {
        pty_pool_lock_.init("pty_pool_lock");
        for (usize i = 0; i < MAX_PTYS; ++i) {
            char state_lock_name[28];
            char core_lock_name[28];
            snprintf(state_lock_name, sizeof(state_lock_name), "pty_%zu_state", i);
            snprintf(core_lock_name, sizeof(core_lock_name), "pty_%zu_core", i);

            pty_pool_[i].state_lock.init(state_lock_name);
            core::init(pty_pool_[i].ld, core_lock_name, pty_echo_callback, &pty_pool_[i]);
            pty_pool_[i].id = static_cast<u32>(i);
            pty_pool_[i].allocated = false;
            pty_pool_[i].slave_dev = &pty_slaves_[i];
            pty_slaves_[i].bind(&pty_pool_[i]);
        }

        ptmx_device_ = new PtmxDevice();
        KernelDevice* kd = DeviceManager::register_device(
            DeviceDescriptor{}
            .set_name("ptmx")
            .set_type(DeviceType::Char)
            .set_class(DeviceClass::Pseudo)
            .with_char(ptmx_device_)
            .set_controller(ControllerType::None)
            .set_bus(BusType::Tty)
        );
        if (kd != nullptr) {
            DevFs::register_device(kd);
        }
    }
} // namespace kernel::tty
