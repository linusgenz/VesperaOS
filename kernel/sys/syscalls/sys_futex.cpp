// sys_futex.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 23.06.26.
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

#include <uapi/vespera/futex.h>
#include <uapi/vespera/time.h>
#include <vespera/types.h>
#include <vespera/scheduling.h>
#include <vespera/unit/unit_manager.h>
#include <time/clock_manager.h>
#include <vespera/time.h>
#include <drivers/serial/serial.h>
#include <klib/string.h>

#include "vespera_errno.h"
#include "units/unit.h"
#include "vespera/log.h"
#include "vespera/cpu/cpu_manager.h"

namespace syscalls::internal {

    static constexpr usize FUTEX_BUCKETS = 64;

    struct FutexBucket {
        Spinlock lock;
        WaitQueue queue;
    };

    static FutexBucket futex_table[FUTEX_BUCKETS];
    static bool futex_initialized = false;

    static void ensure_init() {
        if (futex_initialized) return;
        for (auto& b : futex_table) {
            b.lock.init("futex_bucket");
        }
        futex_initialized = true;
    }

    struct FutexKey {
        RealmId rid;
        uptr uaddr;
    };

    static FutexBucket& get_bucket(const RealmId rid, const u32* uaddr) {
        const uptr h = reinterpret_cast<uptr>(uaddr);
        const usize idx = ((h >> 2) ^ (h >> 8) ^ (h >> 14) ^ (static_cast<uptr>(rid) * 31ULL)) % FUTEX_BUCKETS;
        return futex_table[idx];
    }

    static bool match_futex_key(const Unit* u, void* raw_ctx) {
        if (!u || !raw_ctx) return false;
        const auto* key = static_cast<const FutexKey*>(raw_ctx);
        return u->rid == key->rid && u->futex_uaddr == key->uaddr;
    }

    i64 sys_futex(u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64 arg4, u64 arg5) {
        ensure_init();

        auto* uaddr        = reinterpret_cast<u32*>(arg0);
        const int op       = static_cast<int>(arg1) & 0xFF;
        const u32 val      = static_cast<u32>(arg2);
        const bool abstime = static_cast<int>(arg1) & FUTEX_ABSTIME;

        if (!uaddr || (reinterpret_cast<uptr>(uaddr) & 3))
            return -EINVAL;

        Unit* self = kernel::scheduling::get_current_unit();
        if (!self)
            return -EINVAL;

        const RealmId rid = self->rid;

        switch (op) {

        case FUTEX_WAIT: {
            FutexBucket& bucket = get_bucket(rid, uaddr);

            u64 timeout_ns = 0;
            if (arg3) {
                const auto* ts = reinterpret_cast<const timespec_t*>(arg3);
                const u64 now = kernel::time::get_uptime_ns();
                if (abstime) {
                    timeout_ns = static_cast<u64>(ts->tv_sec) * 1'000'000'000ULL + ts->tv_nsec;
                } else {
                    timeout_ns = now + static_cast<u64>(ts->tv_sec) * 1'000'000'000ULL + ts->tv_nsec;
                }
                if (timeout_ns <= now) {
                    const u32 current = __atomic_load_n(uaddr, __ATOMIC_SEQ_CST);
                    if (current != val) {
                        return -EAGAIN;
                    }
                    return -ETIMEDOUT;
                }
            }

            {
                SpinlockGuardIrq guard(bucket.lock);

                const u32 current = __atomic_load_n(uaddr, __ATOMIC_SEQ_CST);
                if (current != val) {
                    return -EAGAIN;
                }

                self->futex_uaddr = reinterpret_cast<uptr>(uaddr);
                self->sleep_context.wakeup_ns = timeout_ns;

                bucket.queue.add_wait(self);

                if (arg3) {
                    kernel::scheduling::add_blocked_unit(self, self->cpu_id);
                    kernel::time::sleep_timer::notify_sleep(self->cpu_id, timeout_ns);
                }
            }

            if (static_cast<UnitState>(
                    __atomic_load_n(reinterpret_cast<const u8*>(&self->state), __ATOMIC_ACQUIRE)
                ) == UnitState::Blocked) {
                kernel::scheduling::yield();
            }

            bool removed_from_wait_queue = false;
            {
                SpinlockGuardIrq guard(bucket.lock);
                removed_from_wait_queue = bucket.queue.remove(self);
                self->futex_uaddr = 0;
            }

            if (arg3) {
                self->sleep_context.wakeup_ns = 0;
                kernel::scheduling::remove_blocked_unit(self);
            }

            if (arg3 && removed_from_wait_queue && kernel::time::get_uptime_ns() >= timeout_ns) {
                return -ETIMEDOUT;
            }

            return 0;
        }

        case FUTEX_WAKE: {
            FutexBucket& bucket = get_bucket(rid, uaddr);
            SpinlockGuardIrq g(bucket.lock);

            FutexKey key{rid, reinterpret_cast<uptr>(uaddr)};
            const i64 woken = static_cast<i64>(bucket.queue.wake_matching(val, match_futex_key, &key));
            return woken;
        }

        case FUTEX_WAKE_ALL: {
            FutexBucket& bucket = get_bucket(rid, uaddr);
            SpinlockGuardIrq g(bucket.lock);

            FutexKey key{rid, reinterpret_cast<uptr>(uaddr)};
            const i64 woken = static_cast<i64>(bucket.queue.wake_matching(U32_MAX, match_futex_key, &key));
            return woken;
        }

        default:
            return -ENOSYS;
        }
    }

    void dump_futex_state_serial() {
        auto sputs = [](const char* s) {
            if (s) serial::write(s, strlen(s));
        };
        if (!futex_initialized) {
            sputs("--- Futex Buckets: uninitialized ---\n");
            return;
        }
        sputs("--- Futex Buckets (non-empty or locked) ---\n");
        char buf[256];
        u32 shown = 0;
        for (usize i = 0; i < FUTEX_BUCKETS; ++i) {
            const auto& b = futex_table[i];
            const bool locked = b.lock.is_locked() || b.queue.is_locked();
            u32 count = 0;
            b.queue.for_each_unlocked([&](const WaitQueueEntry*) { ++count; }, 32);
            if (count == 0 && !locked) continue;

            ++shown;
            int n = snprintf(buf, sizeof(buf), "  bucket[%zu] lock=%u q_lock=%u waiters(%u):",
                             i, b.lock.is_locked() ? 1u : 0u, b.queue.is_locked() ? 1u : 0u, count);
            if (n > 0) serial::write(buf, static_cast<usize>(n));

            b.queue.for_each_unlocked([&](const WaitQueueEntry* e) {
                if (e->unit) {
                    int m = snprintf(buf, sizeof(buf), " u%llu(r%llu,uaddr=0x%llx)",
                                     static_cast<unsigned long long>(e->unit->id),
                                     static_cast<unsigned long long>(e->unit->rid),
                                     static_cast<unsigned long long>(e->unit->futex_uaddr));
                    if (m > 0) serial::write(buf, static_cast<usize>(m));
                }
            }, 16);
            sputs("\n");
        }
        if (shown == 0) {
            sputs("  (all buckets empty and unlocked)\n");
        }
    }

} // namespace syscalls::internal