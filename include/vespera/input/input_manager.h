// input_manager.h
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

#ifndef VESPERAOS_INPUT_MANAGER_H
#define VESPERAOS_INPUT_MANAGER_H

#include <vespera/input/input_event.h>
#include <vespera/sync/spinlock.h>
#include <vespera/sync/wait_queue.h>

namespace kernel::input {

    class KbdDevice;
    class MiceDevice;

    /**
     * @brief Central input multiplexer and router (BSD wscons/wsmux style).
     *
     * Hardware drivers (PS/2, USB xHCI, Synaptics, ...) push normalized events here.
     * - Mouse events are routed directly to /dev/mice (MiceDevice).
     * - Keyboard events are routed exclusively to /dev/kbd (KbdDevice) while a
     *   compositor/reader holds it open; otherwise they are queued for the kernel TTY.
     */
    class InputManager {
       public:
        InputManager() = delete;
        static constexpr usize TTY_BUFFER_SIZE = 256;

        static void init();

        static void push_event(const InputEvent& ev);
        static void push_key_event(const KeyboardEvent& ev);
        static void push_mouse_event(const MouseEvent& ev);

        static bool pop_tty_event(KeyboardEvent& ev);
        static bool wait_pop_tty_event(KeyboardEvent& ev);
        static void clear_tty_events();

        [[nodiscard]] static WaitQueue* tty_wait_queue() {
            return s_tty_wait_queue_;
        }

        [[nodiscard]] static KbdDevice* kbd_device() {
            return s_kbd_dev_;
        }
        [[nodiscard]] static MiceDevice* mice_device() {
            return s_mice_dev_;
        }

       private:
        static inline KeyboardEvent s_tty_buffer_[TTY_BUFFER_SIZE]{};
        static volatile inline usize s_tty_head_ = 0;
        static volatile inline usize s_tty_tail_ = 0;
        static inline Spinlock s_tty_lock_{};
        static inline WaitQueue* s_tty_wait_queue_ = nullptr;

        static inline KbdDevice* s_kbd_dev_ = nullptr;
        static inline MiceDevice* s_mice_dev_ = nullptr;
    };

}  // namespace kernel::input

#endif  // VESPERAOS_INPUT_MANAGER_H
