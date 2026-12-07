// mman.h
//
// VesperaOS - operating system for the x86_64 architecture
// 
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
// 
// Created by Linus Genz on 27.09.25.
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

#ifndef _MMAN_H
#define _MMAN_H

#include <stddef.h>
#include <stdint.h>

#include <vespera/memfd.h>
#include "vespera/types.h"
#include <sys/shm.h>


/**
 * @brief Memory protection flags for mmap
 */
#define PROT_NONE   0x0   ///< No access
#define PROT_READ   0x1   ///< Pages can be read
#define PROT_WRITE  0x2   ///< Pages can be written
#define PROT_EXEC   0x4   ///< Pages can be executed

/**
 * @brief Mapping flags for mmap
 */
#define MAP_SHARED      0x01  ///< Share changes with other processes
#define MAP_PRIVATE     0x02  ///< Changes are private to this process
#define MAP_FIXED       0x10  ///< Use exactly the address requested (dangerous)
#define MAP_ANONYMOUS   0x20  ///< Mapping is not backed by a file
#define MAP_ANON        MAP_ANONYMOUS
#define MAP_NORESERVE   0x4000 ///< Do not reserve swap space for this mapping
#define MAP_FAILED      ((void*)-1) ///< Return value on failure

#define MADV_NORMAL     0 ///< No special treatment
#define MADV_RANDOM     1 ///< Expect random page references
#define MADV_SEQUENTIAL 2 ///< Expect sequential page references
#define MADV_WILLNEED   3 ///< Will need these pages
#define MADV_DONTNEED   4 ///< Don't need these pages

#define MREMAP_MAYMOVE 1
#define MREMAP_FIXED   2

#define MS_ASYNC      1
#define MS_SYNC       4
#define MS_INVALIDATE 2

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Map pages into the process address space.
 *
 * @param addr Desired address (may be 0 for automatic placement).
 * @param length Length of mapping in bytes (rounded up to page size).
 * @param prot Protection flags (PROT_READ, PROT_WRITE, PROT_EXEC).
 * @param flags Mapping flags (MAP_PRIVATE, MAP_SHARED, MAP_ANONYMOUS, ...).
 * @param handle File descriptor or handle (if MAP_ANONYMOUS not set, otherwise ignored).
 * @param offset Offset in file (must be multiple of page size).
 *
 * @return On success: pointer to mapped memory.
 *         On error: (void*) -1 with errno set.
 */
void* mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset);

static inline void* mmap64(void* addr, size_t length, int prot, int flags, int fd, off_t offset) {
    return mmap(addr, length, prot, flags, fd, offset);
}

/**
 * @brief Unmap a previously mapped memory region.
 *
 * @param addr Address returned by mmap().
 * @param length Length of mapping (must match the original length).
 *
 * @return 0 on success, -1 on error (errno set).
 */
int munmap(void* addr, size_t length);

int mprotect(void* addr, size_t length, int prot);

int madvise(void* addr, size_t length, int advice);

void *mremap(void *old_address, size_t old_size, size_t new_size, int flags, ...);

int msync(void *addr, size_t length, int flags);

int mincore(void *addr, size_t length, unsigned char *vec);

int memfd_create(const char* name, unsigned int flags);

#ifdef __cplusplus
}
#endif

#endif //VESPERAOS_MMAN_H