// itimer.cpp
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

#include <vespera/time/itimer.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/signals.h>
#include <vespera/sync/spinlock.h>
#include <vespera/time.h>
#include <vespera_errno.h>

#include "realm/realm.h"

namespace kernel::time::itimer {

    namespace {

        constexpr i64 USEC_PER_SEC = 1'000'000LL;
        constexpr u64 NS_PER_USEC  = 1'000ULL;
        constexpr u64 NS_PER_SEC   = 1'000'000'000ULL;
        constexpr u64 MAX_SAFE_SEC = (~0ULL / NS_PER_SEC) - 1ULL;
        constexpr u64 GEN_MASK     = 0x0000'FFFF'FFFF'FFFFULL;

        [[nodiscard]] bool is_valid_timeval(const timeval_t& tv) {
            return tv.tv_sec >= 0 && tv.tv_usec >= 0 && tv.tv_usec < USEC_PER_SEC;
        }

        [[nodiscard]] u64 timeval_to_ns(const timeval_t& tv) {
            const u64 sec = static_cast<u64>(tv.tv_sec);
            const u64 usec = static_cast<u64>(tv.tv_usec);
            if (sec >= MAX_SAFE_SEC) {
                return MAX_SAFE_SEC * NS_PER_SEC;
            }
            return sec * NS_PER_SEC + usec * NS_PER_USEC;
        }

        [[nodiscard]] timeval_t ns_to_timeval_ceil(const u64 ns) {
            const u64 us = (ns + NS_PER_USEC - 1ULL) / NS_PER_USEC;
            timeval_t tv{};
            tv.tv_sec  = static_cast<i64>(us / static_cast<u64>(USEC_PER_SEC));
            tv.tv_usec = static_cast<i64>(us % static_cast<u64>(USEC_PER_SEC));
            return tv;
        }

        [[nodiscard]] timeval_t ns_to_timeval(const u64 ns) {
            const u64 us = ns / NS_PER_USEC;
            timeval_t tv{};
            tv.tv_sec  = static_cast<i64>(us / static_cast<u64>(USEC_PER_SEC));
            tv.tv_usec = static_cast<i64>(us % static_cast<u64>(USEC_PER_SEC));
            return tv;
        }

        [[nodiscard]] void* pack_callback_arg(const usize slot_idx, const u64 generation) {
            const u64 packed = (static_cast<u64>(slot_idx) << 48) | (generation & GEN_MASK);
            return reinterpret_cast<void*>(packed);
        }

        void read_real_locked(const RealIntervalTimer& timer, itimerval_t* out) {
            if (!timer.armed) {
                *out = itimerval_t{};
                return;
            }

            const u64 now = kernel::time::get_uptime_ns();
            if (timer.deadline_ns > now) {
                out->it_value = ns_to_timeval_ceil(timer.deadline_ns - now);
            } else {
                // Timer is armed and expiration is imminent; report 1 usec rather than 0.
                out->it_value.tv_sec  = 0;
                out->it_value.tv_usec = 1;
            }
            out->it_interval = ns_to_timeval(timer.interval_ns);
        }

        void read_cpu_locked(const CpuIntervalTimer& timer, itimerval_t* out) {
            if (!timer.armed) {
                *out = itimerval_t{};
                return;
            }

            if (timer.remaining_ns > 0) {
                out->it_value = ns_to_timeval_ceil(timer.remaining_ns);
            } else {
                out->it_value.tv_sec  = 0;
                out->it_value.tv_usec = 1;
            }
            out->it_interval = ns_to_timeval(timer.interval_ns);
        }

        void on_real_timer_fire(void* arg) {
            const u64 packed = reinterpret_cast<u64>(arg);
            const usize slot_idx = static_cast<usize>(packed >> 48);
            const u64 expected_gen = packed & GEN_MASK;

            Realm* realm = RealmManager::get_slot(slot_idx);
            if (!realm) return;

            SpinlockGuardIrq guard(realm->itimer_lock);
            if (!realm->active || realm->exited) return;

            RealIntervalTimer& timer = realm->itimer_real;
            if (!timer.armed || (timer.generation & GEN_MASK) != expected_gen) return;

            if (timer.interval_ns > 0) {
                const u64 now = kernel::time::get_uptime_ns();
                u64 next_deadline = timer.deadline_ns + timer.interval_ns;
                if (next_deadline <= now) {
                    const u64 missed = (now - next_deadline) / timer.interval_ns + 1ULL;
                    next_deadline += missed * timer.interval_ns;
                }

                timer.deadline_ns = next_deadline;
                const u64 next_gen = ++timer.generation;
                timer.handle = kernel::time::schedule_callback(
                    next_deadline,
                    on_real_timer_fire,
                    pack_callback_arg(slot_idx, next_gen)
                );
                if (!timer.handle.valid()) {
                    timer.armed       = false;
                    timer.deadline_ns = 0;
                    timer.interval_ns = 0;
                }
            } else {
                timer.armed       = false;
                timer.deadline_ns = 0;
                timer.interval_ns = 0;
                timer.handle      = callback_timer::INVALID_CALLBACK_HANDLE;
                ++timer.generation;
            }

            signal_send_realm(realm, Signal::SIGALRM);
        }

        void tick_cpu_timer_locked(Realm* realm, CpuIntervalTimer& timer, const u64 delta_ns, const Signal sig) {
            if (!timer.armed) return;

            if (delta_ns < timer.remaining_ns) {
                timer.remaining_ns -= delta_ns;
                return;
            }

            const u64 overshoot = delta_ns - timer.remaining_ns;
            if (timer.interval_ns > 0) {
                const u64 rem_overshoot = overshoot % timer.interval_ns;
                timer.remaining_ns = timer.interval_ns - rem_overshoot;
            } else {
                timer.armed        = false;
                timer.remaining_ns = 0;
                timer.interval_ns  = 0;
            }

            signal_send_realm(realm, sig);
        }

    }  // namespace

    i64 set(Realm* realm, const int which, const itimerval_t& new_val, itimerval_t* old_val) {
        if (!realm) return -ESRCH;
        if (!is_valid_timeval(new_val.it_value) || !is_valid_timeval(new_val.it_interval)) {
            return -EINVAL;
        }

        const u64 value_ns    = timeval_to_ns(new_val.it_value);
        const u64 interval_ns = timeval_to_ns(new_val.it_interval);

        switch (which) {
            case ITIMER_REAL: {
                const usize slot_idx = RealmManager::slot_of(realm);
                if (slot_idx >= RealmManager::MAX_REALMS) return -EINVAL;

                SpinlockGuardIrq guard(realm->itimer_lock);
                RealIntervalTimer& timer = realm->itimer_real;

                if (old_val) {
                    read_real_locked(timer, old_val);
                }

                if (timer.handle.valid()) {
                    kernel::time::cancel_callback(timer.handle);
                    timer.handle = callback_timer::INVALID_CALLBACK_HANDLE;
                }

                const u64 next_gen = ++timer.generation;

                if (value_ns == 0) {
                    timer.armed       = false;
                    timer.deadline_ns = 0;
                    timer.interval_ns = 0;
                    return 0;
                }

                const u64 now = kernel::time::get_uptime_ns();
                const u64 deadline_ns = (value_ns > (~0ULL - now)) ? ~0ULL : (now + value_ns);

                const auto handle = kernel::time::schedule_callback(
                    deadline_ns,
                    on_real_timer_fire,
                    pack_callback_arg(slot_idx, next_gen)
                );
                if (!handle.valid()) {
                    timer.armed       = false;
                    timer.deadline_ns = 0;
                    timer.interval_ns = 0;
                    return -EAGAIN;
                }

                timer.deadline_ns = deadline_ns;
                timer.interval_ns = interval_ns;
                timer.handle      = handle;
                timer.armed       = true;
                return 0;
            }

            case ITIMER_VIRTUAL:
            case ITIMER_PROF: {
                SpinlockGuardIrq guard(realm->itimer_lock);
                CpuIntervalTimer& timer = (which == ITIMER_VIRTUAL) ? realm->itimer_virtual : realm->itimer_prof;

                if (old_val) {
                    read_cpu_locked(timer, old_val);
                }

                if (value_ns == 0) {
                    timer.armed        = false;
                    timer.remaining_ns = 0;
                    timer.interval_ns  = 0;
                } else {
                    timer.remaining_ns = value_ns;
                    timer.interval_ns  = interval_ns;
                    timer.armed        = true;
                }
                return 0;
            }

            default:
                return -EINVAL;
        }
    }

    i64 get(Realm* realm, const int which, itimerval_t* curr_val) {
        if (!realm) return -ESRCH;
        if (!curr_val) return -EFAULT;

        switch (which) {
            case ITIMER_REAL: {
                SpinlockGuardIrq guard(realm->itimer_lock);
                read_real_locked(realm->itimer_real, curr_val);
                return 0;
            }
            case ITIMER_VIRTUAL: {
                SpinlockGuardIrq guard(realm->itimer_lock);
                read_cpu_locked(realm->itimer_virtual, curr_val);
                return 0;
            }
            case ITIMER_PROF: {
                SpinlockGuardIrq guard(realm->itimer_lock);
                read_cpu_locked(realm->itimer_prof, curr_val);
                return 0;
            }
            default:
                return -EINVAL;
        }
    }

    void cancel_all(Realm* realm) {
        if (!realm) return;

        SpinlockGuardIrq guard(realm->itimer_lock);
        if (realm->itimer_real.handle.valid()) {
            kernel::time::cancel_callback(realm->itimer_real.handle);
            realm->itimer_real.handle = callback_timer::INVALID_CALLBACK_HANDLE;
        }
        realm->itimer_real.armed       = false;
        realm->itimer_real.deadline_ns = 0;
        realm->itimer_real.interval_ns = 0;
        ++realm->itimer_real.generation;

        realm->itimer_virtual.armed        = false;
        realm->itimer_virtual.remaining_ns = 0;
        realm->itimer_virtual.interval_ns  = 0;

        realm->itimer_prof.armed        = false;
        realm->itimer_prof.remaining_ns = 0;
        realm->itimer_prof.interval_ns  = 0;
    }

    void account_cpu_time(Realm* realm, const u64 delta_ns, const bool in_user_mode) {
        if (!realm || delta_ns == 0) return;
        if (!realm->itimer_virtual.armed && !realm->itimer_prof.armed) return;

        SpinlockGuardIrq guard(realm->itimer_lock);
        if (!realm->active || realm->exited) return;

        if (in_user_mode) {
            tick_cpu_timer_locked(realm, realm->itimer_virtual, delta_ns, Signal::SIGVTALRM);
        }
        tick_cpu_timer_locked(realm, realm->itimer_prof, delta_ns, Signal::SIGPROF);
    }

}  // namespace kernel::time::itimer
