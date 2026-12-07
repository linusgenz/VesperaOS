// tty.cpp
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

// tty.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// This file is part of VesperaOS (GPL-3.0-or-later).

#include <klib/string.h>
#include <vespera/graphics/colors.h>
#include <vespera/input/input_manager.h>
#include <vespera/input/keycode.h>
#include <vespera/terminal.h>
#include <vespera/tty/tty.h>

#include "vespera/unit_config.h"
#include "vespera/realm/realm_types.h"
#include "vespera/unit/unit_manager.h"

namespace kernel::tty {

    TTY* keyboard_focus_tty = nullptr;
    TTY tty_instances[6];
    TtyDevice* tty_devices[6];

    namespace {

        void tty_echo_callback(void* ctx, const u8* data, const usize len) {
            auto* tty = static_cast<TTY*>(ctx);
            if (tty == nullptr || data == nullptr || len == 0) {
                return;
            }
            tty_write_output(tty, reinterpret_cast<const char*>(data), len);
        }

        void tty_input_worker(void*) {
            input::KeyboardEvent ev{};
            while (true) {
                if (!input::InputManager::wait_pop_tty_event(ev)) {
                    continue;
                }
                tty_handle_input(ev);
            }
        }

        void initialize_tty_input_worker() {
            constexpr UnitConfig uc = {
                .name = "tty_input_worker",
                .cpu_id = 3,
                .priority = 5,
                .stack_size = DEFAULT_UNIT_KERNEL_STACK_SIZE,
                .initial_handles = nullptr,
                .initial_handle_count = 0,
                .is_idle = false,
                .is_user = false,
                .user_stack_size = 0
            };
            UnitManager::create(kernel::realm::REALM_SYSTEM, tty_input_worker, nullptr, &uc);
        }

    }  // namespace

    void tty_init(TTY* tty, Terminal* term, const char* name) {
        tty->term = term;
        tty->fg = WHITE;
        tty->bg = BLACK;
        tty->reverse = false;
        tty->utf8 = {};
        tty->esc_state = EscapeState::NONE;
        tty->esc_param = 0;
        tty->esc_param_count = 0;
        tty->esc_private_mode = false;
        tty->cursor_x = 0;
        tty->cursor_y = 0;
        tty->saved_cursor_x = 0;
        tty->saved_cursor_y = 0;

        char core_lock_name[32];
        char out_lock_name[32];
        snprintf(core_lock_name, sizeof(core_lock_name), "%s_core_lock", name);
        snprintf(out_lock_name, sizeof(out_lock_name), "%s_out_lock", name);

        tty->output_lock.init(out_lock_name);
        core::init(tty->ld, core_lock_name, tty_echo_callback, tty);

        if (term != nullptr) {
            core::reset(
                tty->ld,
                static_cast<u16>(term->visible_rows()),
                static_cast<u16>(term->visible_cols())
            );
            term->set_colour(tty->fg, tty->bg);
        }

        initialize_tty_input_worker();
    }

    void tty_handle_input(const input::KeyboardEvent& ev) {
        if (ev.action != input::KeyAction::PRESS) {
            return;
        }

        TTY* tty = keyboard_focus_tty;
        if (tty == nullptr || tty->term == nullptr || !tty->term->is_display_active()) {
            return;
        }

        if (ev.modifiers & input::MOD_SHIFT) {
            if (ev.keycode == KeyCode::PAGE_UP) {
                SpinlockGuard guard(tty->output_lock);
                tty->term->scrollback_up(tty->term->visible_rows() / 4);
                return;
            }
            if (ev.keycode == KeyCode::PAGE_DOWN) {
                SpinlockGuard guard(tty->output_lock);
                tty->term->scrollback_down(tty->term->visible_rows() / 4);
                return;
            }
        }

        {
            SpinlockGuard guard(tty->output_lock);
            if (!tty->term->is_at_bottom()) {
                tty->term->scrollback_to_bottom();
            }
        }

        if (!core::is_canonical(tty->ld)) {
            struct SpecialKey {
                KeyCode key;
                const char* seq;
                usize len;
            };
            static constexpr SpecialKey TABLE[] = {
                {KeyCode::ARROW_UP,    "\033[A",   3},
                {KeyCode::ARROW_DOWN,  "\033[B",   3},
                {KeyCode::ARROW_RIGHT, "\033[C",   3},
                {KeyCode::ARROW_LEFT,  "\033[D",   3},
                {KeyCode::HOME,        "\033[H",   3},
                {KeyCode::END,         "\033[F",   3},
                {KeyCode::INSERT,      "\033[2~",  4},
                {KeyCode::DELETE,      "\033[3~",  4},
                {KeyCode::PAGE_UP,     "\033[5~",  4},
                {KeyCode::PAGE_DOWN,   "\033[6~",  4},
                {KeyCode::F1,          "\033OP",   3},
                {KeyCode::F2,          "\033OQ",   3},
                {KeyCode::F3,          "\033OR",   3},
                {KeyCode::F4,          "\033OS",   3},
                {KeyCode::F5,          "\033[15~", 5},
                {KeyCode::F6,          "\033[17~", 5},
                {KeyCode::F7,          "\033[18~", 5},
                {KeyCode::F8,          "\033[19~", 5},
                {KeyCode::F9,          "\033[20~", 5},
                {KeyCode::F10,         "\033[21~", 5},
                {KeyCode::F11,         "\033[23~", 5},
                {KeyCode::F12,         "\033[24~", 5},
            };
            for (const auto& sk : TABLE) {
                if (ev.keycode == sk.key) {
                    core::receive_bytes(tty->ld, reinterpret_cast<const u8*>(sk.seq), sk.len);
                    return;
                }
            }
        }

        const char c = ev.ascii;
        if (!c) {
            return;  // CTRL+Space (NUL) silently swallowed
        }

        const auto byte = static_cast<u8>(c);
        core::receive_bytes(tty->ld, &byte, 1);
    }

    // reference: https://gist.github.com/fnky/458719343aabd01cfb17a3a4f7296797
    static u64 ansi_to_colour(const int code, bool, const bool bright = false) {
        switch (code) {
            case 30:
            case 40:
                return bright ? 0x00808080 : BLACK;
            case 31:
            case 41:
                return bright ? 0x00FF6060 : RED;
            case 32:
            case 42:
                return bright ? 0x0060FF60 : GREEN;
            case 33:
            case 43:
                return bright ? 0x00FFFF60 : YELLOW;
            case 34:
            case 44:
                return bright ? 0x0060A0FF : BLUE;
            case 35:
            case 45:
                return bright ? 0x00FF60FF : MAGENTA;
            case 36:
            case 46:
                return bright ? 0x0060FFFF : CYAN;
            case 37:
            case 47:
                return bright ? 0x00FFFFFF : WHITE;
            case 90:
            case 100:
                return 0x00808080;
            case 91:
            case 101:
                return 0x00FF6060;
            case 92:
            case 102:
                return 0x0060FF60;
            case 93:
            case 103:
                return 0x00FFFF60;
            case 94:
            case 104:
                return 0x0060A0FF;
            case 95:
            case 105:
                return 0x00FF60FF;
            case 96:
            case 106:
                return 0x0060FFFF;
            case 97:
            case 107:
                return 0x00FFFFFF;
            default:
                return WHITE;
        }
    }

    static void tty_apply_sgr_locked(TTY* tty) {
        usize i = 0;
        while (i < tty->esc_param_count) {
            switch (const int code = tty->esc_params[i++]) {
                case 0:
                    tty->fg = WHITE;
                    tty->bg = BLACK;
                    tty->reverse = false;
                    break;
                case 7:
                    tty->reverse = true;
                    break;
                case 27:
                    tty->reverse = false;
                    break;
                case 30 ... 37:
                    tty->fg = ansi_to_colour(code, false);
                    break;
                case 40 ... 47:
                    tty->bg = ansi_to_colour(code, true);
                    break;
                case 90 ... 97:
                    tty->fg = ansi_to_colour(code, false, true);
                    break;
                case 100 ... 107:
                    tty->bg = ansi_to_colour(code, true, true);
                    break;
                case 38:
                    if (i < tty->esc_param_count && tty->esc_params[i] == 2 && i + 3 < tty->esc_param_count) {
                        tty->fg =
                            ((tty->esc_params[i + 1] << 16) | (tty->esc_params[i + 2] << 8) | tty->esc_params[i + 3]);
                        i += 4;
                    }
                    break;
                case 39:
                    tty->fg = WHITE;
                    break;
                case 48:
                    if (i < tty->esc_param_count && tty->esc_params[i] == 2 && i + 3 < tty->esc_param_count) {
                        tty->bg =
                            ((tty->esc_params[i + 1] << 16) | (tty->esc_params[i + 2] << 8) | tty->esc_params[i + 3]);
                        i += 4;
                    }
                    break;
                case 49:
                    tty->bg = BLACK;
                    break;
                default:
                    break;
            }
        }

        u32 fg = static_cast<u32>(tty->fg);
        u32 bg = static_cast<u32>(tty->bg);
        if (tty->reverse) {
            const u32 tmp = fg;
            fg = bg;
            bg = tmp;
        }
        tty->term->set_colour(fg, bg);
    }

    static void tty_clear_screen_locked(TTY* tty) {
        tty->term->clear();
        tty->cursor_x = 0;
        tty->cursor_y = 0;
        tty->esc_state = EscapeState::NONE;
        tty->esc_param = 0;
        tty->esc_param_count = 0;
        tty->esc_private_mode = false;
    }

    void tty_process_output_locked(TTY* tty, const char c) {
        switch (tty->esc_state) {
            case EscapeState::NONE:
                if (c == 0x1B) {
                    tty->esc_state = EscapeState::ESC_RECEIVED;
                } else if (c == '\n') {
                    tty->term->new_line();
                    tty->cursor_x = 0;
                    tty->cursor_y++;
                } else if (c == '\r') {
                    tty->cursor_x = 0;
                    tty->term->set_cursor(0, tty->cursor_y);
                } else if (c == '\b') {
                    if (tty->cursor_x > 0) {
                        tty->cursor_x--;
                        tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                    }
                } else if (c == '\t') {
                    const usize cols = tty->term->visible_cols();
                    const usize next_tab = (tty->cursor_x / TTY_TAB_WIDTH + 1) * TTY_TAB_WIDTH;
                    const usize target = (next_tab < cols) ? next_tab : cols - 1;
                    while (tty->cursor_x < target) {
                        tty->term->put_char(' ');
                        tty->cursor_x++;
                    }
                } else {
                    u32 cp = 0;
                    if (utf8_decode(&tty->utf8, static_cast<u8>(c), &cp)) {
                        tty->term->put_codepoint(cp);
                        tty->cursor_x++;
                    }
                }
                break;

            case EscapeState::ESC_RECEIVED:
                if (c == '[') {
                    tty->esc_state = EscapeState::CSI_RECEIVED;
                    tty->esc_param = 0;
                    tty->esc_param_count = 0;
                } else {
                    tty->esc_state = EscapeState::NONE;
                }
                break;

            case EscapeState::CSI_RECEIVED:
                if (c == '?') {
                    tty->esc_private_mode = true;
                    break;
                }
                if (c >= '0' && c <= '9') {
                    tty->esc_param = tty->esc_param * 10 + (c - '0');
                    break;
                }
                if (c == ';') {
                    if (tty->esc_param_count < TTY::MAX_PARAMS) {
                        tty->esc_params[tty->esc_param_count++] = tty->esc_param;
                    }
                    tty->esc_param = 0;
                    break;
                }
                if (tty->esc_param_count < TTY::MAX_PARAMS) {
                    tty->esc_params[tty->esc_param_count++] = tty->esc_param;
                }

                {
                    auto p = [&](const usize idx, const int def) -> int {
                        if (idx >= tty->esc_param_count) return def;
                        const int v = tty->esc_params[idx];
                        return v == 0 ? def : v;
                    };

                    const usize cols = tty->term->visible_cols();
                    const usize rows = tty->term->visible_rows();

                    if (tty->esc_private_mode) {
                        const int mode = (tty->esc_param_count > 0) ? tty->esc_params[0] : 0;
                        switch (c) {
                            case 'h':
                                if (mode == 25) tty->term->set_cursor_visible(true);
                                break;
                            case 'l':
                                if (mode == 25) tty->term->set_cursor_visible(false);
                                break;
                            default:
                                break;
                        }
                    } else {
                        switch (c) {
                            case 'm':
                                tty_apply_sgr_locked(tty);
                                break;
                            case 'H':
                            case 'f': {
                                int row = p(0, 1) - 1;
                                int col = p(1, 1) - 1;
                                if (row < 0) row = 0;
                                if (col < 0) col = 0;
                                if (static_cast<usize>(row) >= rows) row = static_cast<int>(rows) - 1;
                                if (static_cast<usize>(col) >= cols) col = static_cast<int>(cols) - 1;
                                tty->cursor_y = static_cast<usize>(row);
                                tty->cursor_x = static_cast<usize>(col);
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'A': {
                                int r = static_cast<int>(tty->cursor_y) - p(0, 1);
                                if (r < 0) r = 0;
                                tty->cursor_y = static_cast<usize>(r);
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'B': {
                                usize r = tty->cursor_y + static_cast<usize>(p(0, 1));
                                if (r >= rows) r = rows - 1;
                                tty->cursor_y = r;
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'C': {
                                usize col = tty->cursor_x + static_cast<usize>(p(0, 1));
                                if (col >= cols) col = cols - 1;
                                tty->cursor_x = col;
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'D': {
                                int col = static_cast<int>(tty->cursor_x) - p(0, 1);
                                if (col < 0) col = 0;
                                tty->cursor_x = static_cast<usize>(col);
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'E': {
                                usize r = tty->cursor_y + static_cast<usize>(p(0, 1));
                                if (r >= rows) r = rows - 1;
                                tty->cursor_y = r;
                                tty->cursor_x = 0;
                                tty->term->set_cursor(0, tty->cursor_y);
                                break;
                            }
                            case 'F': {
                                int r = static_cast<int>(tty->cursor_y) - p(0, 1);
                                if (r < 0) r = 0;
                                tty->cursor_y = static_cast<usize>(r);
                                tty->cursor_x = 0;
                                tty->term->set_cursor(0, tty->cursor_y);
                                break;
                            }
                            case 'G': {
                                int col = p(0, 1) - 1;
                                if (col < 0) col = 0;
                                if (static_cast<usize>(col) >= cols) col = static_cast<int>(cols) - 1;
                                tty->cursor_x = static_cast<usize>(col);
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'd': {
                                int row = p(0, 1) - 1;
                                if (row < 0) row = 0;
                                if (static_cast<usize>(row) >= rows) row = static_cast<int>(rows) - 1;
                                tty->cursor_y = static_cast<usize>(row);
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 's':
                                tty->saved_cursor_x = tty->cursor_x;
                                tty->saved_cursor_y = tty->cursor_y;
                                break;
                            case 'u':
                                tty->cursor_x = tty->saved_cursor_x;
                                tty->cursor_y = tty->saved_cursor_y;
                                tty->term->set_cursor(tty->cursor_x, tty->cursor_y);
                                break;
                            case 'J': {
                                const int mode = (tty->esc_param_count > 0) ? tty->esc_params[0] : 0;
                                if (mode == 2) {
                                    tty_clear_screen_locked(tty);
                                } else {
                                    tty->term->erase_in_display(mode, tty->cursor_x, tty->cursor_y);
                                }
                                break;
                            }
                            case 'K': {
                                const int mode = (tty->esc_param_count > 0) ? tty->esc_params[0] : 0;
                                tty->term->erase_in_line(mode, tty->cursor_x, tty->cursor_y);
                                break;
                            }
                            case 'n': {
                                if (const int mode = p(0, 0); mode == 6) {
                                    char response[32];
                                    const int len = snprintf(
                                        response,
                                        sizeof(response),
                                        "\033[%zu;%zuR",
                                        tty->cursor_y + 1,
                                        tty->cursor_x + 1
                                    );
                                    if (len > 0) {
                                        core::inject_input(
                                            tty->ld,
                                            reinterpret_cast<const u8*>(response),
                                            static_cast<usize>(len)
                                        );
                                    }
                                }
                                break;
                            }
                            default:
                                break;
                        }
                    }
                }

                tty->esc_state = EscapeState::NONE;
                tty->esc_param = 0;
                tty->esc_param_count = 0;
                tty->esc_private_mode = false;
                break;
        }
    }

    void tty_write_output(TTY* tty, const char* data, const usize len) {
        if (tty == nullptr || tty->term == nullptr || data == nullptr || len == 0) {
            return;
        }
        SpinlockGuard guard(tty->output_lock);
        for (usize i = 0; i < len; ++i) {
            tty_process_output_locked(tty, data[i]);
        }
        tty->term->flush();
    }

    void tty_clear(TTY* tty) {
        if (tty == nullptr || tty->term == nullptr) {
            return;
        }
        SpinlockGuard guard(tty->output_lock);
        tty_clear_screen_locked(tty);
        tty->term->flush();
    }

    isize tty_read(TTY* tty, char* buf, const usize count) {
        if (tty == nullptr) {
            return -ENODEV;
        }
        return core::read(tty->ld, buf, count);
    }

}  // namespace kernel::tty
