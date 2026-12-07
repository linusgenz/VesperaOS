// stat.c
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

#include <sys/stat.h>
#include <errno.h>
#include <stdint.h>

#include <fcntl.h>

#include "vespera/handles.h"
#include "sys/types.h"
#include "../internal/fd_table.h"

#ifdef __cplusplus
extern "C" {

#endif

int stat(const char* restrict path, struct stat* restrict buf) {
    if (!path || !buf) {
        errno = EINVAL;
        return -1;
    }

    int64_t res = sys_stat((uint64_t)path, (uint64_t)buf, 0, 0, 0, 0);
    if (res < 0) {
        errno = (int)(-res);
        return -1;
    }
    return 0;
}

int fstat(int fd, struct stat* buf) {
    if (!buf) {
        errno = EINVAL;
        return -1;
    }

    FILE_HANDLE handle = fd_table_get(fd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t res = sys_fstat((uint64_t)handle, (uint64_t)buf, 0, 0, 0, 0);
    if (res < 0) {
        errno = (int)(-res);
        return -1;
    }
    return 0;
}

static void copy_stat_to_stat64(const struct stat* src, struct stat64* dst) {
    dst->st_dev     = src->st_dev;
    dst->st_ino     = src->st_ino;
    dst->st_mode    = src->st_mode;
    dst->st_nlink   = src->st_nlink;
    dst->st_uid     = src->st_uid;
    dst->st_gid     = src->st_gid;
    dst->st_rdev    = src->st_rdev;
    dst->st_size    = src->st_size;
    dst->st_blksize = src->st_blksize;
    dst->st_blocks  = src->st_blocks;
    dst->st_atim    = src->st_atim;
    dst->st_mtim    = src->st_mtim;
    dst->st_ctim    = src->st_ctim;
}

int stat64(const char* __restrict__ path, struct stat64* __restrict__ buf) {
    if (!buf) {
        errno = EFAULT;
        return -1;
    }
    struct stat st;
    int ret = stat(path, &st);
    if (ret == 0) {
        copy_stat_to_stat64(&st, buf);
    }
    return ret;
}

int fstat64(int fd, struct stat64* buf) {
    if (!buf) {
        errno = EFAULT;
        return -1;
    }
    struct stat st;
    int ret = fstat(fd, &st);
    if (ret == 0) {
        copy_stat_to_stat64(&st, buf);
    }
    return ret;
}

int mknodat(int dirfd, const char* pathname, mode_t mode, dev_t dev) {
    if (!pathname) {
        errno = EFAULT;
        return -1;
    }

    uint64_t native_dirfd = 0;
    if (dirfd == AT_FDCWD || (pathname[0] == '/')) {
        native_dirfd = (uint64_t)(int64_t)AT_FDCWD;
    } else {
        FILE_HANDLE handle = fd_table_get(dirfd);
        if (handle == INVALID_HANDLE) {
            errno = EBADH;
            return -1;
        }
        native_dirfd = (uint64_t)handle;
    }

    int64_t ret = sys_mknodat(native_dirfd, (uint64_t)pathname, (uint64_t)mode, (uint64_t)dev, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int mknod(const char* pathname, mode_t mode, dev_t dev) {
    return mknodat(AT_FDCWD, pathname, mode, dev);
}

int mkfifoat(int dirfd, const char* pathname, mode_t mode) {
    return mknodat(dirfd, pathname, mode | S_IFIFO, 0);
}

int mkfifo(const char* pathname, mode_t mode) {
    return mkfifoat(AT_FDCWD, pathname, mode);
}

int mkdir(const char* path, mode_t mode) {
    long ret = (int)sys_mkdir((uint64_t)path, (uint64_t)mode, 0, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int chmod(const char* path, mode_t mode) {
    int64_t ret = sys_chmod((uint64_t)path, (uint64_t)mode, 0, 0, 0, 0);

    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int fchmod(int fd, mode_t mode) {
    FILE_HANDLE handle = fd_table_get(fd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t ret = sys_fchmod(handle, (uint64_t)mode, 0, 0, 0, 0);

    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }

    return 0;
}

static mode_t g_umask = 0022;

mode_t umask(mode_t mask) {
    return __atomic_exchange_n(&g_umask, mask & 0777, __ATOMIC_SEQ_CST);
}

int is_directory(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return st.v_node_type == VSTAT_TYPE_DIR;
}

int is_file(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return st.v_node_type == VSTAT_TYPE_FILE;
}

#include <sys/statvfs.h>

int statvfs(const char* __restrict__ path, struct statvfs* __restrict__ buf) {
    if (!path || !buf) {
        errno = EINVAL;
        return -1;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    buf->f_bsize = 4096;
    buf->f_frsize = 4096;
    buf->f_blocks = 262144;
    buf->f_bfree = 131072;
    buf->f_bavail = 131072;
    buf->f_files = 65536;
    buf->f_ffree = 32768;
    buf->f_favail = 32768;
    buf->f_fsid = 0;
    buf->f_flag = 0;
    buf->f_namemax = 255;
    return 0;
}

int fstatvfs(int fd, struct statvfs* buf) {
    if (!buf) {
        errno = EINVAL;
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return -1;
    }
    buf->f_bsize = 4096;
    buf->f_frsize = 4096;
    buf->f_blocks = 262144;
    buf->f_bfree = 131072;
    buf->f_bavail = 131072;
    buf->f_files = 65536;
    buf->f_ffree = 32768;
    buf->f_favail = 32768;
    buf->f_fsid = 0;
    buf->f_flag = 0;
    buf->f_namemax = 255;
    return 0;
}

#ifdef __cplusplus
}
#endif
