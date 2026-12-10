#ifndef MUTEX_H
#define MUTEX_H

namespace kernel {
    class Mutex {
        volatile bool locked_{false};

       public:
        void init() {
            __atomic_store_n(&locked_, false, __ATOMIC_RELEASE);
        }

        void lock() {
            while (__atomic_test_and_set(&locked_, __ATOMIC_ACQUIRE)) {
                __builtin_ia32_pause();
            }
        }

        void unlock() {
            __atomic_clear(&locked_, __ATOMIC_RELEASE);
        }

        bool try_lock() {
            return !__atomic_test_and_set(&locked_, __ATOMIC_ACQUIRE);
        }

        [[nodiscard]] bool is_locked() const {
            return __atomic_load_n(&locked_, __ATOMIC_ACQUIRE);
        }
    };

    struct MutexGuard {
        Mutex& mtx;

        explicit MutexGuard(Mutex& m)
            : mtx(m) {
            mtx.lock();
        }

        ~MutexGuard() {
            mtx.unlock();
        }

        MutexGuard(const MutexGuard&) = delete;
        MutexGuard& operator=(const MutexGuard&) = delete;
    };
}  // namespace kernel

#endif  // MUTEX_H
