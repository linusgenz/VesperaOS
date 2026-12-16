// itimer.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 06.12.26.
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

#ifndef VESPERAOS_TIME_ITIMER_H
#define VESPERAOS_TIME_ITIMER_H

#include <uapi/vespera/time.h>
#include <vespera/sync/spinlock.h>
#include <vespera/time/callback_timer.h>
#include <vespera/types.h>

struct Realm;

namespace kernel::time::itimer {

    struct RealIntervalTimer {
        u64 deadline_ns{0u};
        u64 interval_ns{0u};
        u64 generation{0u};
        callback_timer::CallbackHandle handle{callback_timer::INVALID_CALLBACK_HANDLE};
        bool armed{false};
    };

    struct CpuIntervalTimer {
        u64 remaining_ns{0u};
        u64 interval_ns{0u};
        bool armed{false};
    };

    struct ItimerState {
        Spinlock lock{};
        RealIntervalTimer real{};
        CpuIntervalTimer virt{};
        CpuIntervalTimer prof{};
    };

    [[nodiscard]] i64 set(Realm* realm, int which, const itimerval_t& new_val, itimerval_t* old_val);

    [[nodiscard]] i64 get(Realm* realm, int which, itimerval_t* curr_val);

    void cancel_all(Realm* realm);

    void account_cpu_time(Realm* realm, u64 delta_ns, bool in_user_mode);

}  // namespace kernel::time::itimer

#endif  // VESPERAOS_TIME_ITIMER_H
