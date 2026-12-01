// semaphore.h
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

#ifndef _SEMAPHORE_H
#define _SEMAPHORE_H

#include <fcntl.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEM_FAILED ((sem_t*)0)

#ifndef SEM_VALUE_MAX
#define SEM_VALUE_MAX 0x7fffffff
#endif

/* Futex-backed POSIX semaphore.
 *   count   : available permits (stored as uint32_t for futex_wait/wake)
 *   waiters : number of threads currently sleeping on count == 0, allowing
 *             sem_post() to skip the futex_wake syscall when uncontended. */
typedef struct sem_t {
    uint32_t count;
    uint32_t waiters;
} sem_t;

int    sem_init(sem_t* sem, int pshared, unsigned int value);
int    sem_destroy(sem_t* sem);
int    sem_wait(sem_t* sem);
int    sem_trywait(sem_t* sem);
int    sem_timedwait(sem_t* __restrict sem, const struct timespec* __restrict abs_timeout);
int    sem_post(sem_t* sem);
int    sem_getvalue(sem_t* __restrict sem, int* __restrict sval);

sem_t* sem_open(const char* name, int oflag, ...);
int    sem_close(sem_t* sem);
int    sem_unlink(const char* name);

#ifdef __cplusplus
}
#endif

#endif // _SEMAPHORE_H
