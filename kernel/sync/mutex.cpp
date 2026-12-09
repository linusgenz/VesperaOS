//
// Created by Linus on 20.07.25.
//

#include <klib/intrusive_queue.h>
#include <units/unit.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/scheduling.h>
#include <vespera/sync/atomic.h>
#include <vespera/sync/mutex.h>

namespace kernel {
    inline bool scheduling_started = false;

    void Mutex::init() {
        locked_.init(false);
        lock_.init("mutex");
    }

    void Mutex::lock() {
        if (!scheduling::is_curent_cpu_enabled()) {
            while (locked_.test_and_set()) {
                kernel::cpu::pause();
            }
            return;
        }

        while (locked_.test_and_set()) {
            Unit *current = scheduling::get_current_unit();
            {
                SpinlockGuardIrq guard(lock_);
                if (!locked_.test_and_set()) {
                    return;
                }
                scheduling::remove_unit(current);
                current->state = UnitState::Blocked;
                waiters_.push(current);
            }

            scheduling::yield();
        }
    }

    void Mutex::unlock() {
        Unit *to_wake = nullptr;
        {
            SpinlockGuardIrq guard(lock_);
            locked_.clear();
            to_wake = waiters_.pop();
        }

        if (to_wake) {
            scheduling::add_unit(to_wake);
        }
    }

    bool Mutex::try_lock() {
        return !locked_.test_and_set();
    }

    bool Mutex::is_locked() const {
        return locked_.load();
    }
}  // namespace kernel
