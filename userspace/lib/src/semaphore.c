// semaphore.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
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

#include <semaphore.h>

#include <errno.h>
#include <futex.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

static int try_acquire(sem_t* sem) {
    uint32_t cur = __atomic_load_n(&sem->count, __ATOMIC_RELAXED);
    while (cur > 0) {
        if (__atomic_compare_exchange_n(&sem->count, &cur, cur - 1,
                                        true, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            return 1;
        }
    }
    return 0;
}

/* sys_futex(FUTEX_WAIT | FUTEX_ABSTIME) compares against the kernel's
 * monotonic uptime clock, while POSIX sem_timedwait() takes an absolute
 * CLOCK_REALTIME deadline. Translate realtime -> uptime via back-to-back
 * clock_gettime() calls (same model as pthread_cond_timedwait). */
static int translate_realtime_to_uptime_deadline(const struct timespec* abstime,
                                                 struct timespec* out_deadline) {
    struct timespec now_real;
    struct timespec now_mono;

    if (clock_gettime(CLOCK_REALTIME, &now_real) != 0) return -1;
    if (clock_gettime(CLOCK_MONOTONIC, &now_mono) != 0) return -1;

    const int64_t real_ns = (int64_t)now_real.tv_sec * 1000000000LL + now_real.tv_nsec;
    const int64_t mono_ns = (int64_t)now_mono.tv_sec * 1000000000LL + now_mono.tv_nsec;
    const int64_t offset_ns = real_ns - mono_ns;

    const int64_t deadline_real_ns = (int64_t)abstime->tv_sec * 1000000000LL + abstime->tv_nsec;
    int64_t deadline_uptime_ns = deadline_real_ns - offset_ns;
    if (deadline_uptime_ns < 0) deadline_uptime_ns = 0;

    out_deadline->tv_sec  = (time_t)(deadline_uptime_ns / 1000000000LL);
    out_deadline->tv_nsec = (long)(deadline_uptime_ns % 1000000000LL);
    return 0;
}

int sem_init(sem_t* sem, int pshared, unsigned int value) {
    if (!sem || value > (unsigned int)SEM_VALUE_MAX) {
        errno = EINVAL;
        return -1;
    }
    if (pshared != 0) {
        errno = ENOSYS;
        return -1;
    }

    __atomic_store_n(&sem->count, (uint32_t)value, __ATOMIC_RELAXED);
    __atomic_store_n(&sem->waiters, 0, __ATOMIC_RELEASE);
    return 0;
}

int sem_destroy(sem_t* sem) {
    if (!sem) {
        errno = EINVAL;
        return -1;
    }
    if (__atomic_load_n(&sem->waiters, __ATOMIC_ACQUIRE) != 0) {
        errno = EBUSY;
        return -1;
    }
    return 0;
}

int sem_trywait(sem_t* sem) {
    if (!sem) {
        errno = EINVAL;
        return -1;
    }
    if (try_acquire(sem)) {
        return 0;
    }
    errno = EAGAIN;
    return -1;
}

int sem_wait(sem_t* sem) {
    if (!sem) {
        errno = EINVAL;
        return -1;
    }

    if (try_acquire(sem)) {
        return 0;
    }

    /* Publish our waiter presence with SEQ_CST before re-checking count so
     * sem_post() cannot increment count and miss our waiter flag. */
    __atomic_fetch_add(&sem->waiters, 1, __ATOMIC_SEQ_CST);

    for (;;) {
        if (try_acquire(sem)) {
            __atomic_fetch_sub(&sem->waiters, 1, __ATOMIC_RELEASE);
            return 0;
        }

        const int ret = futex_wait(&sem->count, 0, NULL);
        if (ret == -EINTR) {
            __atomic_fetch_sub(&sem->waiters, 1, __ATOMIC_RELEASE);
            errno = EINTR;
            return -1;
        }
    }
}

int sem_timedwait(sem_t* __restrict sem, const struct timespec* __restrict abs_timeout) {
    if (!sem) {
        errno = EINVAL;
        return -1;
    }

    if (try_acquire(sem)) {
        return 0;
    }

    if (!abs_timeout || abs_timeout->tv_nsec < 0 || abs_timeout->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }

    struct timespec uptime_deadline;
    if (translate_realtime_to_uptime_deadline(abs_timeout, &uptime_deadline) != 0) {
        errno = EINVAL;
        return -1;
    }

    __atomic_fetch_add(&sem->waiters, 1, __ATOMIC_SEQ_CST);

    for (;;) {
        if (try_acquire(sem)) {
            __atomic_fetch_sub(&sem->waiters, 1, __ATOMIC_RELEASE);
            return 0;
        }

        const int ret = futex_wait_until(&sem->count, 0, &uptime_deadline);
        if (ret == -ETIMEDOUT) {
            __atomic_fetch_sub(&sem->waiters, 1, __ATOMIC_RELEASE);
            errno = ETIMEDOUT;
            return -1;
        }
        if (ret == -EINTR) {
            __atomic_fetch_sub(&sem->waiters, 1, __ATOMIC_RELEASE);
            errno = EINTR;
            return -1;
        }
    }
}

int sem_post(sem_t* sem) {
    if (!sem) {
        errno = EINVAL;
        return -1;
    }

    uint32_t cur = __atomic_load_n(&sem->count, __ATOMIC_RELAXED);
    for (;;) {
        if (cur >= (uint32_t)SEM_VALUE_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
        if (__atomic_compare_exchange_n(&sem->count, &cur, cur + 1,
                                        true, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {
            break;
        }
    }

    if (__atomic_load_n(&sem->waiters, __ATOMIC_SEQ_CST) > 0) {
        futex_wake(&sem->count, 1);
    }

    return 0;
}

int sem_getvalue(sem_t* __restrict sem, int* __restrict sval) {
    if (!sem || !sval) {
        errno = EINVAL;
        return -1;
    }

    *sval = (int)__atomic_load_n(&sem->count, __ATOMIC_ACQUIRE);
    return 0;
}

sem_t* sem_open(const char* name, int oflag, ...) {
    (void)name;
    (void)oflag;
    errno = ENOSYS;
    return SEM_FAILED;
}

int sem_close(sem_t* sem) {
    (void)sem;
    errno = ENOSYS;
    return -1;
}

int sem_unlink(const char* name) {
    (void)name;
    errno = ENOSYS;
    return -1;
}
