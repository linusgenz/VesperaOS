// time.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 15.08.26.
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

#include <sys/time.h>
#include <sys/times.h>
#include <utime.h>
#include <errno.h>
#include <stdint.h>
#include <sysstd.h>
#include <time.h>
#include <unistd.h>

/**
 * @brief Get current time of day (microsecond resolution).
 */
int gettimeofday(struct timeval *restrict tv, void *restrict tz) {
    if (!tv) {
        errno = EINVAL;
        return -1;
    }

    int res = (int)sys_gettimeofday((uint64_t)tv, (uint64_t)tz, 0, 0, 0, 0);
    if (res < 0) {
        errno = (int)(-res);
        return -1;
    }
    return 0;
}

/**
 * @brief Set system time (requires privileges).
 */
int settimeofday(const struct timeval *tv, const struct timezone *tz) {
    (void)tv;
    (void)tz;

    errno = ENOSYS;
    return -1;
}

/**
 * @brief Get value of an interval timer.
 */
int getitimer(int which, struct itimerval *curr_value) {
    if (!curr_value) {
        errno = EFAULT;
        return -1;
    }

    int64_t res = sys_getitimer((uint64_t)which, (uint64_t)(uintptr_t)curr_value, 0, 0, 0, 0);
    if (res < 0) {
        errno = (int)(-res);
        return -1;
    }
    return 0;
}

/**
 * @brief Set value of an interval timer.
 */
int setitimer(int which, const struct itimerval *restrict new_value,
              struct itimerval *restrict old_value) {
    if (!new_value) {
        errno = EFAULT;
        return -1;
    }

    int64_t res = sys_setitimer((uint64_t)which,
                                (uint64_t)(uintptr_t)new_value,
                                (uint64_t)(uintptr_t)old_value,
                                0, 0, 0);
    if (res < 0) {
        errno = (int)(-res);
        return -1;
    }
    return 0;
}

clock_t times(struct tms *buf) {
    int64_t clk_tck = sysconf(_SC_CLK_TCK);
    if (clk_tck <= 0) {
        clk_tck = 100;
    }

    if (buf) {
        buf->tms_utime = 0;
        buf->tms_stime = 0;
        buf->tms_cutime = 0;
        buf->tms_cstime = 0;

        timespec_t cpu_ts;
        if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_ts) == 0) {
            buf->tms_utime = (clock_t)(cpu_ts.tv_sec * clk_tck +
                                       (cpu_ts.tv_nsec * clk_tck) / 1000000000LL);
        }
    }

    timespec_t mono_ts;
    if (clock_gettime(CLOCK_MONOTONIC, &mono_ts) < 0) {
        errno = ENOSYS;
        return (clock_t)-1;
    }
    return (clock_t)(mono_ts.tv_sec * clk_tck +
                     (mono_ts.tv_nsec * clk_tck) / 1000000000LL);
}

int utime(const char *filename, const struct utimbuf *times) {
    (void)times;
    if (!filename) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int utimes(const char *filename, const struct timeval times[2]) {
    (void)times;
    if (!filename) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}