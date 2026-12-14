//
// Created by Linus on 17.07.25.
//

#ifndef SPINLOCK_H
#define SPINLOCK_H
#include <vespera/cpu/intrinsics.h>
#include <vespera/types.h>

#if defined(__JETBRAINS_IDE__) || defined(__RESHARPER__)
    #define GUARD_ATTRIBUTE [[jetbrains::guard]]
#else
    #define GUARD_ATTRIBUTE
#endif

class Spinlock {
    volatile u32 locked_{0};
    const char* name_{"unnamed"};
#if DEBUG_SPINLOCK
    u8 debug_registered_{0};
#endif

public:
    constexpr Spinlock() = default;

    constexpr explicit Spinlock(const char* name)
        : name_((name && name[0]) ? name : "unnamed") {}

    void init(const char* name = "unnamed_lock");

    void lock();

    [[nodiscard]] bool try_lock() {
        return xchg(&locked_, 1) == 0;
    }

    void unlock();

    void lock_irqsave(u64& flags) {
        flags = irq_save();
        lock();
    }

    void unlock_irqrestore(const u64 flags) {
        unlock();
        irq_restore(flags);
    }

    [[nodiscard]] bool is_locked() const {
        return __atomic_load_n(&locked_, __ATOMIC_RELAXED) != 0;
    }

private:
    u32 xchg(volatile u32* ptr, u32 val) {
        u32 old = 0;
        __asm__ volatile("lock xchg %0, %1" : "=r"(old), "+m"(*ptr) : "0"(val) : "memory");
        return old;
    }

    static u64 irq_save() {
        return kernel::cpu::save_and_disable_interrupts();
    }

    static void irq_restore(u64 flags) {
        kernel::cpu::restore_interrupts(flags);
    }
};

struct GUARD_ATTRIBUTE SpinlockGuard {
    Spinlock &lock_ref;

    explicit SpinlockGuard(Spinlock &lock)
        : lock_ref(lock) {
        lock_ref.lock();
    }

    ~SpinlockGuard() {
        lock_ref.unlock();
    }

    SpinlockGuard(const SpinlockGuard &) = delete;

    SpinlockGuard &operator=(const SpinlockGuard &) = delete;
};

struct GUARD_ATTRIBUTE SpinlockGuardIrq {
    Spinlock &lock_ref;
    u64 flags{};

    explicit SpinlockGuardIrq(Spinlock &lock)
        : lock_ref(lock) {
        lock_ref.lock_irqsave(flags);
    }

    ~SpinlockGuardIrq() {
        lock_ref.unlock_irqrestore(flags);
    }

    SpinlockGuardIrq(const SpinlockGuardIrq &) = delete;
    SpinlockGuardIrq &operator=(const SpinlockGuardIrq &) = delete;
};

#endif  // SPINLOCK_H
