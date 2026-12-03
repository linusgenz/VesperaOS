// sched.c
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

#include <sysstd.h>
#include <stddef.h>
#include <sched.h>
#include <string.h>
#include <errno.h>

void sched_yield(void) {
    sys_yield(0, 0, 0, 0, 0, 0);
}

int sched_getaffinity(pid_t pid, size_t cpusetsize, cpu_set_t* cpuset) {
    long ret = sys_sched_getaffinity(pid, cpusetsize, (uint64_t)(uintptr_t)cpuset, 0, 0, 0);

    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }

    if ((size_t)ret < cpusetsize && cpuset != NULL) {
        memset((char*)cpuset + ret, 0, cpusetsize - (size_t)ret);
    }

    return 0;
}