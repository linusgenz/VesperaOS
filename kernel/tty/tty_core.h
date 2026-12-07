// tty_core.h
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

#ifndef VESPERAOS_TTY_CORE_H
#define VESPERAOS_TTY_CORE_H

#include <vespera/sync/poll_table.h>
#include <vespera/sync/spinlock.h>
#include <vespera/sync/wait_queue.h>
#include <vespera/types.h>

class Unit;

namespace kernel::tty::core {

    constexpr usize TTY_INPUT_BUF_SIZE = 4096;
    constexpr usize TTY_CANON_BUF_SIZE = 1024;
    constexpr u16 DEFAULT_TTY_ROWS = 24;
    constexpr u16 DEFAULT_TTY_COLS = 80;

    template <usize N>
    struct ByteRing {
        u8 data[N]{};
        usize head = 0;
        usize tail = 0;
        usize count = 0;

        void clear() {
            head = 0;
            tail = 0;
            count = 0;
        }

        [[nodiscard]] bool empty() const {
            return count == 0;
        }

        [[nodiscard]] bool full() const {
            return count == N;
        }

        [[nodiscard]] usize size() const {
            return count;
        }

        [[nodiscard]] usize free_space() const {
            return N - count;
        }

        bool push(const u8 byte) {
            if (count == N) {
                return false;
            }
            data[head] = byte;
            head = (head + 1) % N;
            ++count;
            return true;
        }

        bool pop(u8& out) {
            if (count == 0) {
                return false;
            }
            out = data[tail];
            tail = (tail + 1) % N;
            --count;
            return true;
        }
    };

    /**
     * @brief Output callback for echoed characters produced by the line discipline.
     *
     * Always invoked WITHOUT holding LineDiscipline::lock, so implementations
     * may safely acquire their own locks or flush displays.
     */
    using EchoCallback = void (*)(void* ctx, const u8* data, usize len);

    /**
     * @brief Shared TTY / PTY line-discipline state (plain data struct).
     */
    struct LineDiscipline {
        mutable Spinlock lock;
        WaitQueue read_wq;

        EchoCallback echo_fn{nullptr};
        void* echo_ctx{nullptr};

        bool canonical{true};
        bool echo{true};
        bool hangup{false};
        u16 rows = DEFAULT_TTY_ROWS;
        u16 cols = DEFAULT_TTY_COLS;
        RealmId fg_pgid{0};

        u8 canon_buf[TTY_CANON_BUF_SIZE]{};
        usize canon_len{0u};
        u32 pending_eof{0u};
        ByteRing<TTY_INPUT_BUF_SIZE> input_ring{};
    };

    void init(LineDiscipline& ld, const char* lock_name, EchoCallback echo_fn, void* echo_ctx);
    void reset(LineDiscipline& ld, u16 rows = DEFAULT_TTY_ROWS, u16 cols = DEFAULT_TTY_COLS);

    // Processes incoming bytes (keyboard worker or PTY master write)
    // through canonical/raw line discipline, echo, and Ctrl+C/Ctrl+D handling.
    void receive_bytes(LineDiscipline& ld, const u8* data, usize len);

    // Pushes raw bytes directly into the readable input ring without
    // canonical editing or echo (e.g. CSI 6n cursor position reports).
    void inject_input(LineDiscipline& ld, const u8* data, usize len);

    // Clears buffered canonical and pending input bytes.
    void clear_input(LineDiscipline& ld);

    // Blocking reader shared by console TTY and PTY slave.
    isize read(LineDiscipline& ld, void* buffer, usize count);

    // Registers read_wq on pt and returns POLLIN / POLLHUP flags.
    int poll_in(LineDiscipline& ld, PollTable* pt);

    // Handles IOCTL_TTY_GET_MODE, IOCTL_TTY_SET_MODE,
    // IOCTL_TTY_GET_SIZE, IOCTL_TTY_SET_SIZE (+ SIGWINCH).
    int handle_common_ioctl(LineDiscipline& ld, u32 cmd, void* arg);

    // Marks the peer/master side as closed and wakes all blocked readers.
    void set_hangup(LineDiscipline& ld);

    [[nodiscard]] bool is_canonical(const LineDiscipline& ld);
    [[nodiscard]] RealmId get_fg_pgid(const LineDiscipline& ld);
    void set_fg_pgid(LineDiscipline& ld, RealmId pgid);

    [[nodiscard]] bool has_pending_unmasked_signal(const Unit* u);

}  // namespace kernel::tty::core

#endif  // VESPERAOS_TTY_CORE_H
