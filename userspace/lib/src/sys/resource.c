// resource.c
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

#include <sys/resource.h>

#include <errno.h>
#include <string.h>
#include <unistd.h>

int getrlimit(int resource, struct rlimit* rlim) {
    if (!rlim) {
        errno = EFAULT;
        return -1;
    }

    switch (resource) {
        case RLIMIT_NOFILE: {
            int64_t open_max = sysconf(_SC_OPEN_MAX);
            rlim_t lim = (open_max > 0) ? (rlim_t)open_max : 256;
            rlim->rlim_cur = lim;
            rlim->rlim_max = lim;
            return 0;
        }
        case RLIMIT_STACK:
            rlim->rlim_cur = 8ULL * 1024ULL * 1024ULL;
            rlim->rlim_max = 8ULL * 1024ULL * 1024ULL;
            return 0;
        case RLIMIT_CORE:
            rlim->rlim_cur = 0;
            rlim->rlim_max = 0;
            return 0;
        case RLIMIT_NPROC:
            rlim->rlim_cur = 256;
            rlim->rlim_max = 256;
            return 0;
        case RLIMIT_CPU:
        case RLIMIT_FSIZE:
        case RLIMIT_DATA:
        case RLIMIT_RSS:
        case RLIMIT_MEMLOCK:
        case RLIMIT_AS:
        case RLIMIT_LOCKS:
        case RLIMIT_SIGPENDING:
        case RLIMIT_MSGQUEUE:
        case RLIMIT_NICE:
        case RLIMIT_RTPRIO:
        case RLIMIT_RTTIME:
            rlim->rlim_cur = RLIM_INFINITY;
            rlim->rlim_max = RLIM_INFINITY;
            return 0;
        default:
            errno = EINVAL;
            return -1;
    }
}

int setrlimit(int resource, const struct rlimit* rlim) {
    if (!rlim) {
        errno = EFAULT;
        return -1;
    }
    if (resource < 0 || resource >= RLIM_NLIMITS) {
        errno = EINVAL;
        return -1;
    }
    if (rlim->rlim_cur > rlim->rlim_max) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int getrusage(int who, struct rusage* usage) {
    if (!usage) {
        errno = EFAULT;
        return -1;
    }
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN && who != RUSAGE_THREAD) {
        errno = EINVAL;
        return -1;
    }
    memset(usage, 0, sizeof(*usage));
    return 0;
}

int getpriority(int which, id_t who) {
    (void)who;
    if (which != PRIO_PROCESS && which != PRIO_PGRP && which != PRIO_USER) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int setpriority(int which, id_t who, int prio) {
    (void)who;
    (void)prio;
    if (which != PRIO_PROCESS && which != PRIO_PGRP && which != PRIO_USER) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}
