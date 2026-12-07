// stat.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 15.03.26.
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
#ifndef VESPLIB_STAT_H
#define VESPLIB_STAT_H

#include <stdint.h>
#include <sysstd.h>
#include <vespera/stat.h>

#ifndef st_atime
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_GNU_SOURCE) || defined(_BSD_SOURCE) || defined(_DEFAULT_SOURCE)
#ifndef S_IREAD
#define S_IREAD  S_IRUSR
#define S_IWRITE S_IWUSR
#define S_IEXEC  S_IXUSR
#endif
#endif

int stat(const char *__restrict__ path, struct stat *__restrict__ buf);
int fstat(int fd, struct stat *buf);

// TODO change this to lstat syscall when we have symlinks
static inline int lstat(const char *__restrict__ path, struct stat *__restrict__ buf) {
    return stat(path, buf);
}

int stat64(const char *__restrict__ path, struct stat64 *__restrict__ buf);
int fstat64(int fd, struct stat64 *buf);

static inline int lstat64(const char *__restrict__ path, struct stat64 *__restrict__ buf) {
    return stat64(path, buf);
}

/**
 * @brief Create a new directory.
 *
 * Creates a new directory at @p path.
 *
 * @param path Path where the directory should be created.
 * @return @c 0 on success, or @c -1 on failure (errno set).
 *
 * @see opendir()
 * @see creat()
 * @see rmdir()
 */
int mkdir(const char *pathname, mode_t mode);

int mknod(const char *pathname, mode_t mode, dev_t dev);
int mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);

int mkfifo(const char *pathname, mode_t mode);
int mkfifoat(int dirfd, const char *pathname, mode_t mode);

int chmod(const char *path, mode_t mode);
int fchmod(int fd, mode_t mode);

mode_t umask(mode_t mask);

int is_directory(const char* path);

int is_file(const char* path);


#ifdef __cplusplus
}
#endif

#endif  // VESPLIB_STAT_H
