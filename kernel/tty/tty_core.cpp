// tty_core.cpp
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

#include <uapi/vespera/dev/ioctl_tty.h>
#include <uapi/vespera/poll.h>
#include <units/unit.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>
#include <vespera/sys/user_copy.h>
#include "tty_core.h"
#include <vespera_errno.h>

namespace kernel::tty::core {

    namespace {

        // Caller holds ld.lock.
        void flush_canon_locked(LineDiscipline& ld) {
            for (usize i = 0; i < ld.canon_len; ++i) {
                ld.input_ring.push(ld.canon_buf[i]);
            }
            ld.canon_len = 0;
        }

    }  // namespace

    bool has_pending_unmasked_signal(const Unit* u) {
        return u != nullptr && (u->signals_pending & ~u->signals_masked) != 0;
    }

    void init(LineDiscipline& ld, const char* lock_name, const EchoCallback echo_fn, void* echo_ctx) {
        ld.lock.init(lock_name);
        ld.echo_fn = echo_fn;
        ld.echo_ctx = echo_ctx;
        reset(ld, DEFAULT_TTY_ROWS, DEFAULT_TTY_COLS);
    }

    void reset(LineDiscipline& ld, const u16 rows, const u16 cols) {
        SpinlockGuard guard(ld.lock);
        ld.canonical = true;
        ld.echo = true;
        ld.hangup = false;
        ld.rows = (rows > 0) ? rows : DEFAULT_TTY_ROWS;
        ld.cols = (cols > 0) ? cols : DEFAULT_TTY_COLS;
        ld.fg_pgid = 0;
        ld.canon_len = 0;
        ld.pending_eof = 0;
        ld.input_ring.clear();
    }

    void receive_bytes(LineDiscipline& ld, const u8* data, const usize len) {
        if (data == nullptr || len == 0) {
            return;
        }

        usize i = 0;
        while (i < len) {
            u8 echo_buf[128];
            usize echo_len = 0;
            RealmId sigint_pgid = 0;
            bool wake_readers = false;
            EchoCallback echo_fn = nullptr;
            void* echo_ctx = nullptr;

            auto push_echo = [&](const u8 c) {
                if (echo_len < sizeof(echo_buf)) {
                    echo_buf[echo_len++] = c;
                }
            };

            auto echo_char = [&](const u8 c) {
                if (!ld.echo) {
                    return;
                }
                if (c == '\n') {
                    push_echo('\r');
                    push_echo('\n');
                } else {
                    push_echo(c);
                }
            };

            {
                SpinlockGuard guard(ld.lock);
                echo_fn = ld.echo_fn;
                echo_ctx = ld.echo_ctx;

                // Reserve at least 4 bytes in echo_buf per iteration (worst case: "^C\r\n").
                while (i < len && echo_len <= sizeof(echo_buf) - 4) {
                    const u8 raw_ch = data[i++];

                    if (ld.canonical) {
                        if (raw_ch == 0x03) {
                            // Ctrl+C (ETX): discard buffered input and signal foreground group.
                            ld.canon_len = 0;
                            ld.input_ring.clear();
                            if (ld.echo) {
                                push_echo('^');
                                push_echo('C');
                                push_echo('\r');
                                push_echo('\n');
                            }
                            sigint_pgid = ld.fg_pgid;
                            break;
                        }

                        if (raw_ch == 0x04) {
                            // Ctrl+D (EOT): flush partial line or queue EOF if line is empty.
                            if (ld.canon_len > 0) {
                                flush_canon_locked(ld);
                            } else {
                                ++ld.pending_eof;
                            }
                            wake_readers = true;
                            continue;
                        }

                        if (raw_ch == 0x7F || raw_ch == '\b') {
                            // Backspace / DEL
                            if (ld.canon_len > 0) {
                                --ld.canon_len;
                                if (ld.echo) {
                                    push_echo('\b');
                                    push_echo(' ');
                                    push_echo('\b');
                                }
                            }
                            continue;
                        }

                        const u8 ch = (raw_ch == '\r') ? '\n' : raw_ch;
                        if (ch == '\n') {
                            if (ld.canon_len < TTY_CANON_BUF_SIZE) {
                                ld.canon_buf[ld.canon_len++] = '\n';
                            }
                            flush_canon_locked(ld);
                            echo_char('\n');
                            wake_readers = true;
                        } else if (ld.canon_len < TTY_CANON_BUF_SIZE - 1) {
                            ld.canon_buf[ld.canon_len++] = ch;
                            echo_char(ch);
                        }
                    } else {
                        // Raw mode: deliver bytes verbatim.
                        ld.input_ring.push(raw_ch);
                        if (ld.echo) {
                            echo_char(raw_ch);
                        }
                        wake_readers = true;
                    }
                }
            }

            if (echo_len > 0 && echo_fn != nullptr) {
                echo_fn(echo_ctx, echo_buf, echo_len);
            }
            if (sigint_pgid != 0) {
                RealmManager::signal_pgid(sigint_pgid, Signal::SIGINT);
            }
            if (wake_readers) {
                ld.read_wq.wake_all();
            }
        }
    }

    void inject_input(LineDiscipline& ld, const u8* data, const usize len) {
        if (data == nullptr || len == 0) {
            return;
        }
        {
            SpinlockGuard guard(ld.lock);
            for (usize i = 0; i < len; ++i) {
                ld.input_ring.push(data[i]);
            }
        }
        ld.read_wq.wake_all();
    }

    void clear_input(LineDiscipline& ld) {
        SpinlockGuard guard(ld.lock);
        ld.canon_len = 0;
        ld.pending_eof = 0;
        ld.input_ring.clear();
    }

    isize read(LineDiscipline& ld, void* buffer, const usize count) {
        if (buffer == nullptr || count == 0) {
            return -EINVAL;
        }

        const Unit* u = kernel::scheduling::get_current_unit();
        const RealmId my_pgid = (u != nullptr) ? kernel::realm::get_pgid(u->rid).value_or(0) : 0;
        auto* dst = static_cast<u8*>(buffer);

        while (true) {
            if (has_pending_unmasked_signal(u)) {
                return -EINTR;
            }

            bool should_yield = false;
            {
                SpinlockGuard guard(ld.lock);

                if (ld.fg_pgid != 0 && ld.fg_pgid != my_pgid) {
                    if (ld.hangup) {
                        return 0;
                    }
                    ld.read_wq.add_wait(kernel::scheduling::get_current_unit());
                    should_yield = true;
                } else if (!ld.input_ring.empty()) {
                    usize read_count = 0;
                    while (read_count < count) {
                        u8 ch = 0;
                        if (!ld.input_ring.pop(ch)) {
                            break;
                        }
                        dst[read_count++] = ch;
                        if (ld.canonical && ch == '\n') {
                            break;
                        }
                    }
                    return static_cast<isize>(read_count);
                } else if (ld.pending_eof > 0) {
                    --ld.pending_eof;
                    return 0;
                } else if (ld.hangup) {
                    return 0;
                } else {
                    ld.read_wq.add_wait(kernel::scheduling::get_current_unit());
                    should_yield = true;
                }
            }

            if (should_yield) {
                kernel::scheduling::yield();
            }
        }
    }

    int poll_in(LineDiscipline& ld, PollTable* pt) {
        if (pt != nullptr) {
            pt->add(ld.read_wq);
        }

        SpinlockGuard guard(ld.lock);
        int mask = 0;
        if (!ld.input_ring.empty() || ld.pending_eof > 0) {
            mask |= POLLIN;
        }
        if (ld.hangup) {
            mask |= POLLHUP;
        }
        return mask;
    }

    int handle_common_ioctl(LineDiscipline& ld, const u32 cmd, void* arg) {
        switch (cmd) {
            case IOCTL_TTY_GET_MODE: {
                if (arg == nullptr) {
                    return -EINVAL;
                }
                tty_mode_t m{};
                {
                    SpinlockGuard guard(ld.lock);
                    m.mode = ld.canonical ? TTY_MODE_CANONICAL : TTY_MODE_RAW;
                    m.echo = ld.echo ? 1 : 0;
                }
                if (!syscalls::copy_to_user(arg, &m, sizeof(m))) {
                    return -EFAULT;
                }
                return 0;
            }
            case IOCTL_TTY_SET_MODE: {
                if (arg == nullptr) {
                    return -EINVAL;
                }
                tty_mode_t m{};
                if (!syscalls::copy_from_user(&m, arg, sizeof(m))) {
                    return -EFAULT;
                }
                bool wake = false;
                {
                    SpinlockGuard guard(ld.lock);
                    const bool new_canon = (m.mode == TTY_MODE_CANONICAL);
                    if (ld.canonical && !new_canon && ld.canon_len > 0) {
                        // Leaving canonical mode: release buffered partial line immediately.
                        flush_canon_locked(ld);
                        wake = true;
                    }
                    ld.canonical = new_canon;
                    ld.echo = (m.echo != 0);
                }
                if (wake) {
                    ld.read_wq.wake_all();
                }
                return 0;
            }
            case IOCTL_TTY_GET_SIZE: {
                if (arg == nullptr) {
                    return -EINVAL;
                }
                tty_size_t s{};
                {
                    SpinlockGuard guard(ld.lock);
                    s.rows = ld.rows;
                    s.cols = ld.cols;
                }
                if (!syscalls::copy_to_user(arg, &s, sizeof(s))) {
                    return -EFAULT;
                }
                return 0;
            }
            case IOCTL_TTY_SET_SIZE: {
                if (arg == nullptr) {
                    return -EINVAL;
                }
                tty_size_t s{};
                if (!syscalls::copy_from_user(&s, arg, sizeof(s))) {
                    return -EFAULT;
                }
                RealmId pgid_to_signal = 0;
                {
                    SpinlockGuard guard(ld.lock);
                    if (ld.rows != s.rows || ld.cols != s.cols) {
                        ld.rows = s.rows;
                        ld.cols = s.cols;
                        pgid_to_signal = ld.fg_pgid;
                    }
                }
                if (pgid_to_signal != 0) {
                    RealmManager::signal_pgid(pgid_to_signal, Signal::SIGWINCH);
                }
                return 0;
            }
            default:
                return -ENOTTY;
        }
    }

    void set_hangup(LineDiscipline& ld) {
        {
            SpinlockGuard guard(ld.lock);
            ld.hangup = true;
        }
        ld.read_wq.wake_all();
    }

    bool is_canonical(const LineDiscipline& ld) {
        SpinlockGuard guard(ld.lock);
        return ld.canonical;
    }

    RealmId get_fg_pgid(const LineDiscipline& ld) {
        SpinlockGuard guard(ld.lock);
        return ld.fg_pgid;
    }

    void set_fg_pgid(LineDiscipline& ld, const RealmId pgid) {
        {
            SpinlockGuard guard(ld.lock);
            ld.fg_pgid = pgid;
        }
        ld.read_wq.wake_all();
    }

}  // namespace kernel::tty::core
