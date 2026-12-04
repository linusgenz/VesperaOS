// kbd_device.cpp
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

#include <filesystem/devfs.h>
#include <uapi/vespera/poll.h>
#include <vespera/devices/device_manager.h>
#include <vespera/input/kbd_device.h>
#include <vespera/scheduling.h>
#include <vespera/time.h>

namespace kernel::input {

    namespace {

        // Translates USB HID Usage ID (Page 0x07, KeyCode) to Linux evdev keycode
        // (matching <linux/input-event-codes.h> and Wayland wl_keyboard.key).
        constexpr u32 hid_to_evdev(const KeyCode kc) {
            switch (kc) {
                case KeyCode::A: return 30;
                case KeyCode::B: return 48;
                case KeyCode::C: return 46;
                case KeyCode::D: return 32;
                case KeyCode::E: return 18;
                case KeyCode::F: return 33;
                case KeyCode::G: return 34;
                case KeyCode::H: return 35;
                case KeyCode::I: return 23;
                case KeyCode::J: return 36;
                case KeyCode::K: return 37;
                case KeyCode::L: return 38;
                case KeyCode::M: return 50;
                case KeyCode::N: return 49;
                case KeyCode::O: return 24;
                case KeyCode::P: return 25;
                case KeyCode::Q: return 16;
                case KeyCode::R: return 19;
                case KeyCode::S: return 31;
                case KeyCode::T: return 20;
                case KeyCode::U: return 22;
                case KeyCode::V: return 47;
                case KeyCode::W: return 17;
                case KeyCode::X: return 45;
                case KeyCode::Y: return 21;
                case KeyCode::Z: return 44;

                case KeyCode::N1: return 2;
                case KeyCode::N2: return 3;
                case KeyCode::N3: return 4;
                case KeyCode::N4: return 5;
                case KeyCode::N5: return 6;
                case KeyCode::N6: return 7;
                case KeyCode::N7: return 8;
                case KeyCode::N8: return 9;
                case KeyCode::N9: return 10;
                case KeyCode::N0: return 11;

                case KeyCode::ENTER: return 28;
                case KeyCode::ESCAPE: return 1;
                case KeyCode::BACKSPACE: return 14;
                case KeyCode::TAB: return 15;
                case KeyCode::SPACE: return 57;

                case KeyCode::MINUS: return 12;
                case KeyCode::EQUALS: return 13;
                case KeyCode::LEFT_BRACKET: return 26;
                case KeyCode::RIGHT_BRACKET: return 27;
                case KeyCode::BACKSLASH: return 43;
                case KeyCode::SEMICOLON: return 39;
                case KeyCode::APOSTROPHE: return 40;
                case KeyCode::GRAVE: return 41;
                case KeyCode::COMMA: return 51;
                case KeyCode::PERIOD: return 52;
                case KeyCode::SLASH: return 53;
                case KeyCode::CAPS_LOCK: return 58;

                case KeyCode::F1: return 59;
                case KeyCode::F2: return 60;
                case KeyCode::F3: return 61;
                case KeyCode::F4: return 62;
                case KeyCode::F5: return 63;
                case KeyCode::F6: return 64;
                case KeyCode::F7: return 65;
                case KeyCode::F8: return 66;
                case KeyCode::F9: return 67;
                case KeyCode::F10: return 68;
                case KeyCode::F11: return 87;
                case KeyCode::F12: return 88;

                case KeyCode::PRINT_SCREEN: return 99;
                case KeyCode::SCROLL_LOCK: return 70;
                case KeyCode::PAUSE: return 119;

                case KeyCode::INSERT: return 110;
                case KeyCode::HOME: return 102;
                case KeyCode::PAGE_UP: return 104;
                case KeyCode::DELETE: return 111;
                case KeyCode::END: return 107;
                case KeyCode::PAGE_DOWN: return 109;

                case KeyCode::ARROW_RIGHT: return 106;
                case KeyCode::ARROW_LEFT: return 105;
                case KeyCode::ARROW_DOWN: return 108;
                case KeyCode::ARROW_UP: return 103;

                case KeyCode::NUM_LOCK: return 69;
                case KeyCode::KP_SLASH: return 98;
                case KeyCode::KP_STAR: return 55;
                case KeyCode::KP_MINUS: return 74;
                case KeyCode::KP_PLUS: return 78;
                case KeyCode::KP_ENTER: return 96;
                case KeyCode::KP_1: return 79;
                case KeyCode::KP_2: return 80;
                case KeyCode::KP_3: return 81;
                case KeyCode::KP_4: return 75;
                case KeyCode::KP_5: return 76;
                case KeyCode::KP_6: return 77;
                case KeyCode::KP_7: return 71;
                case KeyCode::KP_8: return 72;
                case KeyCode::KP_9: return 73;
                case KeyCode::KP_0: return 82;
                case KeyCode::KP_DOT: return 83;
                case KeyCode::NON_US_BACKSLASH: return 86;

                case KeyCode::LEFT_CTRL: return 29;
                case KeyCode::LEFT_SHIFT: return 42;
                case KeyCode::LEFT_ALT: return 56;
                case KeyCode::LEFT_SUPER: return 125;
                case KeyCode::RIGHT_CTRL: return 97;
                case KeyCode::RIGHT_SHIFT: return 54;
                case KeyCode::RIGHT_ALT: return 100;
                case KeyCode::RIGHT_SUPER: return 126;

                case KeyCode::UNKNOWN:
                default:
                    return 0;
            }
        }

    }  // namespace

    KbdDevice::KbdDevice() : CharDevice(BusType::VIRTUAL) {
        lock_.init();
        grabbed_.init(false);

        devnode_ = DeviceManager::register_device(
            DeviceDescriptor{}
                .set_name("kbd")
                .set_type(DeviceType::Char)
                .set_class(DeviceClass::Input)
                .with_char(this)
                .set_bus(BusType::VIRTUAL)
        );
        DevFs::register_device(devnode_);
    }

    KbdDevice::~KbdDevice() {
        DevFs::unregister_device(devnode_);
        DeviceManager::unregister_device(devnode_);
    }

    int KbdDevice::open(CharFile**) {
        SpinlockGuardIrq g(lock_);
        if (grabbed_.load()) {
            return -EBUSY;
        }
        head_ = 0;
        tail_ = 0;
        grabbed_.set(true);
        return 0;
    }

    int KbdDevice::release(CharFile*) {
        {
            SpinlockGuardIrq g(lock_);
            grabbed_.clear();
            head_ = 0;
            tail_ = 0;
        }
        wait_queue_.wake_all_irq();
        return 0;
    }

    isize KbdDevice::write(CharFile*, const void*, usize) {
        return -EPERM;  // Read-Only
    }

    void KbdDevice::push_event(const KeyboardEvent& ev) {
        const u32 evdev_code = hid_to_evdev(ev.keycode);
        if (evdev_code == 0) {
            return;
        }

        kbd_event out{};
        out.keycode = evdev_code;
        out.modifiers = ev.modifiers;
        out.action = (ev.action == KeyAction::PRESS) ? KBD_ACTION_PRESS : KBD_ACTION_RELEASE;
        out.ascii = ev.ascii;
        out.timestamp_ns = kernel::time::get_uptime_ns();

        bool pushed = false;
        {
            SpinlockGuardIrq g(lock_);
            if (grabbed_.load()) {
                const usize next = (head_ + 1) % BUFFER_SIZE;
                if (next != tail_) {
                    buffer_[head_] = out;
                    head_ = next;
                    pushed = true;
                }
            }
        }

        if (pushed) {
            wait_queue_.wake_one_irq();
        }
    }

    isize KbdDevice::read(CharFile*, void* buf, usize count, usize) {
        if (!buf || count < sizeof(kbd_event)) {
            return -EINVAL;
        }

        auto* user_buf = static_cast<kbd_event*>(buf);
        const usize events_to_read = count / sizeof(kbd_event);
        usize events_read = 0;

        while (events_read < events_to_read) {
            bool should_block = false;

            {
                SpinlockGuardIrq g(lock_);

                if (head_ != tail_) {
                    user_buf[events_read] = buffer_[tail_];
                    tail_ = (tail_ + 1) % BUFFER_SIZE;
                    events_read++;
                } else if (events_read == 0) {
                    wait_queue_.add_wait(kernel::scheduling::get_current_unit());
                    should_block = true;
                } else {
                    break;
                }
            }

            if (should_block) {
                kernel::scheduling::yield();
            }
        }

        if (events_read == 0) {
            return 0;
        }
        return static_cast<isize>(events_read * sizeof(kbd_event));
    }

    int KbdDevice::poll(CharFile*, PollTable* pt) {
        if (pt) {
            pt->add(wait_queue_);
        }
        SpinlockGuardIrq g(lock_);
        return (head_ != tail_) ? POLLIN : 0;
    }

}  // namespace kernel::input
