// wait.c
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

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <sysstd.h>

pid_t wait4(pid_t pid, int* wstatus, int options, struct rusage* rusage) {
    int64_t ret = sys_wait(
        (uint64_t)(int64_t)pid,
        (uint64_t)(uintptr_t)wstatus,
        (uint64_t)(uint32_t)options,
        0,
        0,
        0
    );
    if (ret < 0) {
        errno = (int)(-ret);
        return (pid_t)-1;
    }

    if (ret > 0 && rusage) {
        memset(rusage, 0, sizeof(*rusage));
    }

    return (pid_t)ret;
}

pid_t waitpid(pid_t pid, int* wstatus, int options) {
    return wait4(pid, wstatus, options, NULL);
}

pid_t wait(int* wstatus) {
    return wait4(-1, wstatus, 0, NULL);
}
