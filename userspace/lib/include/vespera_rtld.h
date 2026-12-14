// vespera_rtld.h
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
//
// Runtime interface exported by /lib/ld-vespera.so and discovered by libvesp
// via AT_BASE during crt0 startup.

#ifndef VESPERA_RTLD_H
#define VESPERA_RTLD_H

#include <stddef.h>
#include <stdint.h>

#include "dlfcn.h"
#include "link.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VESPERA_RTLD_API_MAGIC   0x5652544CU /* "VRTL" */
#define VESPERA_RTLD_API_VERSION 1U

typedef struct vespera_tls_index {
    uint64_t ti_module;
    uint64_t ti_offset;
} vespera_tls_index_t;

typedef struct vespera_rtld_api {
    uint32_t magic;
    uint32_t version;

    void* (*dlopen)(const char* path, int mode);
    void* (*dlsym)(void* handle, const char* name, void* caller_addr);
    int   (*dlclose)(void* handle);
    char* (*dlerror)(void);
    int   (*dladdr)(const void* address, Dl_info* info);
    int   (*dl_iterate_phdr)(
        int (*callback)(struct dl_phdr_info* info, size_t size, void* data),
        void* data
    );

    void* (*tls_get_addr)(vespera_tls_index_t* ti);
    void  (*tls_setup_thread)(void);
    void  (*tls_teardown_thread)(void);
    void  (*run_fini_all)(void);
} vespera_rtld_api_t;

/* Called by libvesp's init_environ(envp) to discover auxv & ld-vespera.so */
void __vespera_auxv_init(char** envp);

/* Called by libvesp's pthread_trampoline to initialize/teardown multi-DSO TLS */
void __vespera_tls_thread_init(void);
void __vespera_tls_thread_fini(void);

/* Called by libvesp's exit() to run DSO destructors */
void __vespera_rtld_fini(void);

#ifdef __cplusplus
}
#endif

#endif // VESPERA_RTLD_H
