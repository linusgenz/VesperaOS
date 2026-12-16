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

#include <sys/user_copy.h>
#include <uapi/vespera/futex.h>
#include <uapi/vespera/time.h>
#include <vespera/types.h>
#include <vespera/scheduling.h>
#include <vespera/time.h>
#include <drivers/serial/serial.h>
#include <klib/string.h>

#include "vespera_errno.h"
#include "units/unit.h"
#include "vespera/cpu/intrinsics.h"
#include "vespera/log.h"

namespace syscalls::internal {

    static constexpr usize FUTEX_BUCKETS = 256;
    static constexpr usize WAKE_BATCH_SIZE = 64;

    // The intrusive waiter node (FutexWaiter) is embedded in Unit (unit.h):
    // zero heap allocation, O(1) enqueue/unlink, and it stays valid even if
    // the waiting unit is destroyed and its kernel stack is freed.

    struct alignas(64) FutexBucket {
        Spinlock lock;
        FutexWaiter* head{nullptr};
        FutexWaiter* tail{nullptr};
        volatile u32 waiter_count{0};

        void push_locked(FutexWaiter* w) {
            w->prev = tail;
            w->next = nullptr;
            if (tail) {
                tail->next = w;
            } else {
                head = w;
            }
            tail = w;
            __atomic_store_n(&w->queued, true, __ATOMIC_RELEASE);
            __atomic_fetch_add(&waiter_count, 1u, __ATOMIC_SEQ_CST);
        }

        void unlink_locked(FutexWaiter* w) {
            if (w->prev) {
                w->prev->next = w->next;
            } else {
                head = w->next;
            }
            if (w->next) {
                w->next->prev = w->prev;
            } else {
                tail = w->prev;
            }
            w->prev = nullptr;
            w->next = nullptr;
            __atomic_store_n(&w->queued, false, __ATOMIC_RELEASE);
            __atomic_fetch_sub(&waiter_count, 1u, __ATOMIC_SEQ_CST);
        }
    };

    static FutexBucket futex_table[FUTEX_BUCKETS];
    static volatile u32 futex_initialized = 0;

    static void ensure_init() {
        if (__atomic_load_n(&futex_initialized, __ATOMIC_ACQUIRE) == 2u) return;
        if (__atomic_exchange_n(&futex_initialized, 1u, __ATOMIC_ACQ_REL) == 0u) {
            for (auto& b : futex_table) {
                b.lock.init("futex_bucket");
            }
            __atomic_store_n(&futex_initialized, 2u, __ATOMIC_RELEASE);
        } else {
            while (__atomic_load_n(&futex_initialized, __ATOMIC_ACQUIRE) != 2u) {
                kernel::cpu::pause();
            }
        }
    }

    static FutexBucket& get_bucket(const RealmId rid, const u32* uaddr) {
        const u64 h = (reinterpret_cast<uptr>(uaddr) >> 2) ^ (static_cast<u64>(rid) * 0x9e3779b97f4a7c15ULL);
        const usize idx = static_cast<usize>((h * 0x9e3779b97f4a7c15ULL) >> 56);
        return futex_table[idx];
    }

    static i64 futex_wake_impl(FutexBucket& bucket, const RealmId rid, const uptr uaddr, const u32 max_wake) {
        if (max_wake == 0) return 0;

        // Lock-free fast path: order caller's userspace store before reading
        // waiter_count (paired with SEQ_CST waiter_count++ before *uaddr load
        // in FUTEX_WAIT).
        kernel::cpu::memory_fence();
        if (__atomic_load_n(&bucket.waiter_count, __ATOMIC_ACQUIRE) == 0u) {
            return 0;
        }

        u32 total_woken = 0;

        // Unlink matching waiters under bucket.lock, then release bucket.lock
        // BEFORE calling add_unit() / sending APIC IPIs so other CPUs never
        // spin on bucket.lock waiting for IPI delivery.
        while (total_woken < max_wake) {
            FutexWaiter* batch[WAKE_BATCH_SIZE];
            usize batch_count = 0;
            const u32 remaining = max_wake - total_woken;
            const usize limit = (remaining < WAKE_BATCH_SIZE) ? remaining : WAKE_BATCH_SIZE;

            {
                SpinlockGuardIrq g(bucket.lock);
                FutexWaiter* cur = bucket.head;
                while (cur && batch_count < limit) {
                    FutexWaiter* next = cur->next;
                    if (cur->rid == rid && cur->uaddr == uaddr) {
                        __atomic_store_n(&cur->waking, 1u, __ATOMIC_RELEASE);
                        bucket.unlink_locked(cur);
                        if (cur->unit) {
                            cur->unit->futex_uaddr = 0;
                        }
                        batch[batch_count++] = cur;
                    }
                    cur = next;
                }
            }

            if (batch_count == 0) {
                break;
            }

            for (usize i = 0; i < batch_count; ++i) {
                FutexWaiter* w = batch[i];
                Unit* u = w->unit;
                if (u) {
                    const auto st = static_cast<UnitState>(
                        __atomic_load_n(reinterpret_cast<const u8*>(&u->state), __ATOMIC_ACQUIRE)
                    );
                    if (st != UnitState::Terminated && st != UnitState::Zombie) {
                        if (u->sleep_context.wakeup_ns != 0) {
                            u->sleep_context.wakeup_ns = 0;
                            kernel::scheduling::remove_blocked_unit(u);
                        }
                        kernel::scheduling::add_unit(u);
                        ++total_woken;
                    }
                }
                __atomic_store_n(&w->waking, 0u, __ATOMIC_RELEASE);
            }

            if (batch_count < limit) {
                break;
            }
        }

        return static_cast<i64>(total_woken);
    }

    i64 sys_futex(u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64 arg4, u64 arg5) {
        (void)arg4;
        (void)arg5;
        ensure_init();

        auto* uaddr        = reinterpret_cast<u32*>(arg0);
        const int op       = static_cast<int>(arg1) & 0xFF;
        const u32 val      = static_cast<u32>(arg2);
        const bool abstime = static_cast<int>(arg1) & FUTEX_ABSTIME;

        if (!uaddr || (reinterpret_cast<uptr>(uaddr) & 3)) return -EINVAL;
        if (!is_user_range(reinterpret_cast<uptr>(uaddr), sizeof(u32))) return -EFAULT;

        Unit* self = kernel::scheduling::get_current_unit();
        if (!self)
            return -EINVAL;

        const RealmId rid = self->rid;

        switch (op) {

        case FUTEX_WAIT: {
            // Lock-free fast path: if *uaddr already changed, bail immediately
            // without touching bucket.lock.
            u32 initial = 0;
            if (!get_user_u32(&initial, uaddr)) return -EFAULT;
            if (initial != val) {
                return -EAGAIN;
            }

            FutexBucket& bucket = get_bucket(rid, uaddr);

            u64 timeout_ns = 0;
            if (arg3) {
                timespec_t kts{};
                if (!copy_from_user(&kts, reinterpret_cast<const void*>(arg3), sizeof(kts))) return -EFAULT;
                if (kts.tv_sec < 0 || kts.tv_nsec < 0 || kts.tv_nsec >= 1'000'000'000LL) return -EINVAL;

                const u64 now = kernel::time::get_uptime_ns();
                if (abstime) {
                    timeout_ns = static_cast<u64>(kts.tv_sec) * 1'000'000'000ULL + static_cast<u64>(kts.tv_nsec);
                } else {
                    timeout_ns = now + static_cast<u64>(kts.tv_sec) * 1'000'000'000ULL + static_cast<u64>(kts.tv_nsec);
                }
                if (timeout_ns <= now) {
                    kernel::cpu::memory_fence();
                    u32 current = 0;
                    if (!get_user_u32(&current, uaddr)) return -EFAULT;
                    if (current != val) {
                        return -EAGAIN;
                    }
                    return -ETIMEDOUT;
                }
            }

            // Previous wait of this unit is fully finished (queued == false,
            // waking == 0), so the embedded node can be reused.
            FutexWaiter& waiter = self->futex_waiter;
            waiter.unit = self;
            waiter.rid = rid;
            waiter.uaddr = reinterpret_cast<uptr>(uaddr);
            waiter.prev = nullptr;
            waiter.next = nullptr;

            {
                SpinlockGuardIrq guard(bucket.lock);

                // Push waiter (which bumps waiter_count with SEQ_CST) BEFORE
                // re-checking *uaddr with full barrier so FUTEX_WAKE's lock-free
                // waiter_count check can never miss us.
                bucket.push_locked(&waiter);
                kernel::cpu::memory_fence();

                u32 current = 0;
                if (!get_user_u32(&current, uaddr)) {
                    bucket.unlink_locked(&waiter);
                    return -EFAULT;
                }
                if (current != val) {
                    bucket.unlink_locked(&waiter);
                    return -EAGAIN;
                }

                self->futex_uaddr = reinterpret_cast<uptr>(uaddr);
                self->sleep_context.wakeup_ns = timeout_ns;
                __atomic_store_n(
                    reinterpret_cast<u8*>(&self->state), static_cast<u8>(UnitState::Blocked), __ATOMIC_RELEASE
                );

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
            if (__atomic_load_n(&waiter.queued, __ATOMIC_ACQUIRE)) {
                SpinlockGuardIrq guard(bucket.lock);
                if (__atomic_load_n(&waiter.queued, __ATOMIC_RELAXED)) {
                    bucket.unlink_locked(&waiter);
                    self->futex_uaddr = 0;
                    removed_from_wait_queue = true;
                }
            }

            // If FUTEX_WAKE unlinked us, wait until it finishes add_unit() and
            // clears waiter.waking before the node may be reused.
            while (__atomic_load_n(&waiter.waking, __ATOMIC_ACQUIRE) != 0u) {
                kernel::cpu::pause();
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
            return futex_wake_impl(bucket, rid, reinterpret_cast<uptr>(uaddr), val);
        }

        case FUTEX_WAKE_ALL: {
            FutexBucket& bucket = get_bucket(rid, uaddr);
            return futex_wake_impl(bucket, rid, reinterpret_cast<uptr>(uaddr), U32_MAX);
        }

        default:
            return -ENOSYS;
        }
    }

    void futex_unlink_unit(Unit* u) {
        if (!u) return;
        if (__atomic_load_n(&futex_initialized, __ATOMIC_ACQUIRE) != 2u) return;

        FutexWaiter& w = u->futex_waiter;

        if (__atomic_load_n(&w.queued, __ATOMIC_ACQUIRE)) {
            FutexBucket& bucket = get_bucket(w.rid, reinterpret_cast<const u32*>(w.uaddr));
            SpinlockGuardIrq guard(bucket.lock);
            if (__atomic_load_n(&w.queued, __ATOMIC_RELAXED)) {
                bucket.unlink_locked(&w);
                u->futex_uaddr = 0;
            }
        }

        // A FUTEX_WAKE may have unlinked the node just before and still be
        // working on it (add_unit). Wait until it is done.
        while (__atomic_load_n(&w.waking, __ATOMIC_ACQUIRE) != 0u) {
            kernel::cpu::pause();
        }
    }

    void dump_futex_state_serial() {
        auto sputs = [](const char* s) {
            if (s) serial::write(s, strlen(s));
        };
        if (__atomic_load_n(&futex_initialized, __ATOMIC_ACQUIRE) != 2u) {
            sputs("--- Futex Buckets: uninitialized ---\n");
            return;
        }
        sputs("--- Futex Buckets (non-empty or locked) ---\n");
        char buf[256];
        u32 shown = 0;
        for (usize i = 0; i < FUTEX_BUCKETS; ++i) {
            const auto& b = futex_table[i];
            const bool locked = b.lock.is_locked();
            const u32 count = __atomic_load_n(&b.waiter_count, __ATOMIC_RELAXED);
            if (count == 0 && !locked) continue;

            ++shown;
            int n = snprintf(buf, sizeof(buf), "  bucket[%zu] lock=%u waiters(%u):",
                             i, locked ? 1u : 0u, count);
            if (n > 0) serial::write(buf, static_cast<usize>(n));

            const FutexWaiter* cur = b.head;
            u32 printed = 0;
            while (cur && printed < 16) {
                if (cur->unit) {
                    int m = snprintf(buf, sizeof(buf), " u%llu(r%llu,uaddr=0x%llx)",
                                     static_cast<unsigned long long>(cur->unit->id),
                                     static_cast<unsigned long long>(cur->rid),
                                     static_cast<unsigned long long>(cur->uaddr));
                    if (m > 0) serial::write(buf, static_cast<usize>(m));
                }
                cur = cur->next;
                ++printed;
            }
            sputs("\n");
        }
        if (shown == 0) {
            sputs("  (all buckets empty and unlocked)\n");
        }
    }

} // namespace syscalls::internal
