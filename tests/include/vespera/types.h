// types.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 07.03.26.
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
#pragma once
#define VESPERAOS_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <bits/types.h>

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;

typedef signed char        i8;
typedef signed short       i16;
typedef signed int         i32;
typedef signed long long   i64;

typedef long int isize;
typedef __SIZE_TYPE__ usize;

typedef __UINTPTR_TYPE__ uptr;
typedef __INTPTR_TYPE__ iptr;

#define I8_MIN (-(127) - 1)
#define I8_MAX (127)
#define I16_MIN (-(32767) - 1)
#define I16_MAX (32767)
#define I32_MIN (-(2147483647) - 1)
#define I32_MAX (2147483647)
#define I64_MIN (-(9223372036854775807LL) - 1)
#define I64_MAX (9223372036854775807LL)

#define U8_MAX (255U)
#define U16_MAX (65535U)
#define U32_MAX (4294967295U)
#define U64_MAX (18446744073709551615ULL)


#define IPTR_MIN  I64_MIN
#define IPTR_MAX  I64_MAX
#define UPTR_MAX  U64_MAX

typedef u64 RealmId;
typedef u64 HandleId;
typedef u64 UnitId;

typedef struct {
    u32 x;
    u32 y;
} point_t;

#ifndef __dev_t_defined
typedef __dev_t dev_t;
#define __dev_t_defined
#endif
#ifndef __ino_t_defined
typedef __ino_t ino_t;
#define __ino_t_defined
#endif
#ifndef __mode_t_defined
typedef __mode_t mode_t;
#define __mode_t_defined
#endif
#ifndef __nlink_t_defined
typedef __nlink_t nlink_t;
#define __nlink_t_defined
#endif
#ifndef __uid_t_defined
typedef __uid_t uid_t;
#define __uid_t_defined
#endif
#ifndef __gid_t_defined
typedef __gid_t gid_t;
#define __gid_t_defined
#endif
#ifndef __off_t_defined
typedef __off_t off_t;
#define __off_t_defined
#endif
#ifndef __blksize_t_defined
typedef __blksize_t blksize_t;
#define __blksize_t_defined
#endif
#ifndef __blkcnt_t_defined
typedef __blkcnt_t blkcnt_t;
#define __blkcnt_t_defined
#endif
#ifndef __time_t_defined
typedef __time_t time_t;
#define __time_t_defined 1
#endif
#ifndef __pid_t_defined
typedef __pid_t pid_t;
#define __pid_t_defined
#endif

// Pre-include the hosted test shim for uapi/vespera/time.h so relative
// `#include "time.h"` inside include/uapi/vespera/stat.h does not redefine
// glibc's struct timespec / struct timeval.
#include <uapi/vespera/time.h>