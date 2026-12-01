// utsname.c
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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <sys/utsname.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vespera/dev/version.h>

int uname(struct utsname* buf) {
    if (!buf) {
        errno = EFAULT;
        return -1;
    }

    memset(buf, 0, sizeof(*buf));
    if (gethostname(buf->nodename, sizeof(buf->nodename)) != 0) {
        strlcpy(buf->nodename, "vespera", sizeof(buf->nodename));
    }
    strlcpy(buf->domainname, "(none)", sizeof(buf->domainname));

    int saved_errno = errno;
    int fd = open("/dev/version", O_RDONLY);
    if (fd >= 0) {
        version_info_t info;
        if (ioctl(fd, IOCTL_VERSION_GET, &info) == 0) {
            close(fd);
            errno = saved_errno;
            strlcpy(buf->sysname, info.sysname, sizeof(buf->sysname));
            strlcpy(buf->release, info.release, sizeof(buf->release));
            strlcpy(buf->version, info.version, sizeof(buf->version));
            strlcpy(buf->machine, info.machine, sizeof(buf->machine));
            return 0;
        }
        close(fd);
    }
    errno = saved_errno;

    strlcpy(buf->sysname, "VesperaOS", sizeof(buf->sysname));
    strlcpy(buf->release, "0.0.0", sizeof(buf->release));
#ifdef BUILD_DEF
    strlcpy(buf->version, "#1 SMP " BUILD_DEF, sizeof(buf->version));
#else
    strlcpy(buf->version, "#1 SMP", sizeof(buf->version));
#endif
    strlcpy(buf->machine, "x86_64", sizeof(buf->machine));

    return 0;
}
