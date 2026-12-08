// input_manager.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 09.09.25.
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

#include <klib/string.h>
#include <units/unit.h>
#include <vespera/debug/profiler.h>
#include <vespera/input/input_event.h>
#include <vespera/input/input_manager.h>
#include <vespera/input/kbd_device.h>
#include <vespera/input/mice_device.h>
#include <vespera/scheduling.h>
#include <vespera/system/system_manager.h>
#include <vespera/terminal.h>

namespace kernel::input {

    void InputManager::init() {
        s_tty_lock_.init();
        s_tty_head_ = 0;
        s_tty_tail_ = 0;
        memset(s_tty_buffer_, 0, sizeof(s_tty_buffer_));

        s_tty_wait_queue_ = new WaitQueue();
        s_mice_dev_ = new MiceDevice();
        s_kbd_dev_ = new KbdDevice();
    }

    void InputManager::push_event(const InputEvent& ev) {
        switch (ev.device) {
            case InputDeviceType::KEYBOARD:
                push_key_event(ev.key);
                break;
            case InputDeviceType::MOUSE:
                push_mouse_event(ev.mouse);
                break;
            default:
                break;
        }
    }

    void InputManager::push_key_event(const KeyboardEvent& ev) {
        if (ev.action == KeyAction::PRESS && ev.keycode == KeyCode::F10) {
            kernel::debug::profiler::toggle_from_irq();
            return;
        }
        if (ev.action == KeyAction::PRESS && ev.keycode == KeyCode::F12) {
            kernel::scheduling::dump_debug_state();
            return;
        }

        if (s_kbd_dev_ && s_kbd_dev_->is_grabbed()) {
            s_kbd_dev_->push_event(ev);
            return;
        }

        // Only queue events for the kernel TTY when the console owns the display.
        const Terminal* term = kernel::SystemManager::get_system_terminal();
        if (term == nullptr || !term->is_display_active()) {
            return;
        }

        bool pushed = false;
        {
            SpinlockGuardIrq g(s_tty_lock_);
            const usize next = (s_tty_head_ + 1) % TTY_BUFFER_SIZE;
            if (next != s_tty_tail_) {
                s_tty_buffer_[s_tty_head_] = ev;
                s_tty_head_ = next;
                pushed = true;
            }
        }

        if (pushed && s_tty_wait_queue_) {
            s_tty_wait_queue_->wake_one_irq();
        }
    }

    void InputManager::push_mouse_event(const MouseEvent& ev) {
        if (s_mice_dev_) {
            s_mice_dev_->push_event(ev);
        }
    }

    bool InputManager::pop_tty_event(KeyboardEvent& ev) {
        SpinlockGuardIrq g(s_tty_lock_);
        if (s_tty_head_ == s_tty_tail_) {
            return false;
        }
        ev = s_tty_buffer_[s_tty_tail_];
        s_tty_tail_ = (s_tty_tail_ + 1) % TTY_BUFFER_SIZE;
        return true;
    }

    void InputManager::clear_tty_events() {
        SpinlockGuardIrq g(s_tty_lock_);
        s_tty_head_ = 0;
        s_tty_tail_ = 0;
    }

    bool InputManager::wait_pop_tty_event(KeyboardEvent& ev) {
        while (true) {
            const Unit* u = kernel::scheduling::get_current_unit();
            if (u != nullptr && (u->signals_pending & ~u->signals_masked) != 0) {
                return false;
            }

            {
                SpinlockGuardIrq g(s_tty_lock_);
                if (s_tty_head_ != s_tty_tail_) {
                    ev = s_tty_buffer_[s_tty_tail_];
                    s_tty_tail_ = (s_tty_tail_ + 1) % TTY_BUFFER_SIZE;
                    return true;
                }
                if (s_tty_wait_queue_ != nullptr) {
                    s_tty_wait_queue_->add_wait(kernel::scheduling::get_current_unit());
                }
            }

            kernel::scheduling::yield();
        }
    }

}  // namespace kernel::input
