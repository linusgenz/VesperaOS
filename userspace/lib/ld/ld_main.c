// ld_main.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 13.08.26.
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

#include <stddef.h>
#include <stdint.h>

#include "dlfcn.h"
#include "elf.h"
#include "elf_loader.h"
#include "link.h"
#include "sys/mman.h"
#include "vespera_rtld.h"
#include "vespera/handles.h"

#define ARCH_SET_FS 0x1002ULL
#define ARCH_GET_FS 0x1003ULL

#define LD_PAGE_SIZE          4096ULL
#define LD_MAX_OBJECTS        128
#define LD_MAX_PATH           256
#define LD_TLS_MAX_MODULES    128
#define LD_STATIC_TLS_SURPLUS (16ULL * 1024ULL)
#define LD_ERR_BUF_SIZE       256

extern int64_t ld_raw_open(const char* path, int64_t flags, int64_t mode);
extern int64_t ld_raw_close(int64_t fd);
extern int64_t ld_raw_read(int64_t fd, void* buf, uint64_t count);
extern int64_t ld_raw_write(int64_t fd, const void* buf, uint64_t count);
extern int64_t ld_raw_seek(int64_t fd, int64_t offset, int64_t whence);
extern void    ld_raw_exit(int64_t code) __attribute__((noreturn));
extern int64_t ld_raw_mmap(void* addr, uint64_t length, int prot, int flags, int64_t fd, int64_t offset);
extern int64_t ld_raw_mprotect(void* addr, uint64_t length, int prot);
extern int64_t ld_raw_munmap(void* addr, uint64_t length);
extern int64_t ld_raw_arch_prctl(uint64_t code, uint64_t addr);

extern void ld_selfreloc_apply(uint64_t load_bias, const Elf64_Dyn* dyn_runtime);
extern Elf64_Dyn _DYNAMIC[];

/* ---------------------------------------------------------------------------
 * Freestanding primitives
 * --------------------------------------------------------------------------- */

static uint64_t ld_strlen(const char* s) {
    uint64_t len = 0;
    while (s[len]) len++;
    return len;
}

static int ld_strcmp(const char* a, const char* b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int ld_strncmp(const char* a, const char* b, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) {
            return (unsigned char)a[i] - (unsigned char)b[i];
        }
    }
    return 0;
}

static const char* ld_strchr(const char* s, int c) {
    while (*s) {
        if (*s == (char)c) return s;
        s++;
    }
    return (c == 0) ? s : NULL;
}

static const char* ld_basename(const char* path) {
    const char* last = path;
    for (const char* p = path; *p; p++) {
        if (*p == '/') last = p + 1;
    }
    return last;
}

static void ld_strcpy_bounded(char* dst, const char* src, uint64_t dst_size) {
    if (dst_size == 0) return;
    uint64_t i = 0;
    for (; i + 1 < dst_size && src[i]; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

static void ld_strcat_bounded(char* dst, const char* src, uint64_t dst_size) {
    uint64_t len = ld_strlen(dst);
    if (len >= dst_size) return;
    ld_strcpy_bounded(dst + len, src, dst_size - len);
}

static void ld_write_err(const char* s) {
    if (!s) return;
    uint64_t len = ld_strlen(s);
    if (len > 0) {
        ld_raw_write(HANDLE_STDERR, s, len);
    }
}

static void ld_err_line(const char* a, const char* b) {
    ld_write_err("[ld-vespera] ");
    ld_write_err(a);
    if (b) {
        ld_write_err(": ");
        ld_write_err(b);
    }
    ld_write_err("\n");
}

void* memset(void* dest, int c, size_t num) {
    uint8_t* d = (uint8_t*)dest;
    for (size_t i = 0; i < num; i++) {
        d[i] = (uint8_t)c;
    }
    return dest;
}

void* memcpy(void* dest, const void* src, size_t len) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    while (len--) *d++ = *s++;
    return dest;
}

void* elf_loader_sys_mmap(void* addr, uint64_t size, int prot, int fixed) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | (fixed ? MAP_FIXED : 0);
    int64_t result = ld_raw_mmap(addr, size, prot, flags, -1, 0);
    if (result < 0 && result > -4096) {
        return (void*)-1;
    }
    return (void*)result;
}

int elf_loader_sys_mprotect(void* addr, uint64_t size, int prot) {
    return (int)ld_raw_mprotect(addr, size, prot);
}

int elf_loader_sys_munmap(void* addr, uint64_t size) {
    return (int)ld_raw_munmap(addr, size);
}

/* ---------------------------------------------------------------------------
 * Loaded object table, global scope, TLS registry, and recursive lock
 * --------------------------------------------------------------------------- */

typedef struct ld_slot {
    elf_loaded_object_t   obj;
    elf_dyn_scan_result_t scan;
    char                  path[LD_MAX_PATH];
    uint32_t              refcount;
    int                   in_use;
    int                   is_main;
    int                   pinned; /* startup objects cannot be unmapped by dlclose */
} ld_slot_t;

typedef struct ld_tls_module {
    uint64_t modid;
    uint64_t image_vaddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
    uint64_t vaddr;
    int64_t  tp_offset;
    int      in_static_block;
    int      active;
} ld_tls_module_t;

/* Per-thread TLS metadata stored directly behind the TCB in the thread's TLS mapping. */
typedef struct ld_thread_tls_meta {
    uint64_t magic;
    void*    map_base;
    uint64_t map_size;
    void*    dyn_blocks[LD_TLS_MAX_MODULES];
    uint64_t dyn_sizes[LD_TLS_MAX_MODULES];
    uint64_t dtv[LD_TLS_MAX_MODULES + 2];
    char     dlerror_buf[LD_ERR_BUF_SIZE];
    int      dlerror_pending;
} ld_thread_tls_meta_t;

#define LD_TLS_META_MAGIC 0x56544C5354434231ULL /* "VTLSTCB1" */

static ld_slot_t            g_slots[LD_MAX_OBJECTS];
static elf_loaded_object_t* g_global_scope[LD_MAX_OBJECTS];
static uint32_t             g_global_scope_count = 0;

static unsigned long long   g_dlpi_adds = 0;
static unsigned long long   g_dlpi_subs = 0;

static const char*          g_ld_library_path = NULL;
static int                  g_tls_initialized = 0;

static ld_tls_module_t      g_tls_modules[LD_TLS_MAX_MODULES];
static uint64_t             g_tls_next_modid = 1;
static uint64_t             g_static_tls_cursor = 0;
static uint64_t             g_static_tls_limit = 0;
static uint64_t             g_static_tls_align = 16;

/* Fallback error buffer before TLS is active */
static char g_fallback_err_buf[LD_ERR_BUF_SIZE];
static int  g_fallback_err_pending = 0;

/* Recursive spinlock keyed by %fs:0 (Thread Pointer) */
static volatile uint64_t g_rtld_lock_owner = 0;
static uint32_t          g_rtld_lock_depth = 0;

static inline uint64_t ld_get_tp(void) {
    if (!g_tls_initialized) return 0;
    uint64_t tp = 0;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(tp));
    return tp;
}

static inline ld_thread_tls_meta_t* ld_get_thread_meta(void) {
    uint64_t tp = ld_get_tp();
    if (!tp) return NULL;
    uint64_t* tcb = (uint64_t*)tp;
    ld_thread_tls_meta_t* meta = (ld_thread_tls_meta_t*)tcb[2];
    if (!meta || meta->magic != LD_TLS_META_MAGIC) return NULL;
    return meta;
}

static void ld_lock_with_id(uint64_t self) {
    if (!self) self = 1;

    if (__atomic_load_n(&g_rtld_lock_owner, __ATOMIC_RELAXED) == self) {
        g_rtld_lock_depth++;
        return;
    }

    for (;;) {
        uint64_t expected = 0;
        if (__atomic_compare_exchange_n(&g_rtld_lock_owner, &expected, self, 0,
                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            g_rtld_lock_depth = 1;
            return;
                                         }
        __asm__ volatile("pause" ::: "memory");
    }
}

static void ld_lock(void) {
    ld_lock_with_id(ld_get_tp());
}

static void ld_unlock(void) {
    if (g_rtld_lock_depth > 1) {
        g_rtld_lock_depth--;
        return;
    }
    g_rtld_lock_depth = 0;
    __atomic_store_n(&g_rtld_lock_owner, 0, __ATOMIC_RELEASE);
}

static void ld_set_error(const char* prefix, const char* detail) {
    ld_thread_tls_meta_t* meta = ld_get_thread_meta();
    char* buf = meta ? meta->dlerror_buf : g_fallback_err_buf;

    ld_strcpy_bounded(buf, prefix, LD_ERR_BUF_SIZE);
    if (detail) {
        ld_strcat_bounded(buf, ": ", LD_ERR_BUF_SIZE);
        ld_strcat_bounded(buf, detail, LD_ERR_BUF_SIZE);
    }

    if (meta) {
        meta->dlerror_pending = 1;
    } else {
        g_fallback_err_pending = 1;
    }
}

/* ---------------------------------------------------------------------------
 * Slot and global scope management
 * --------------------------------------------------------------------------- */

static ld_slot_t* ld_alloc_slot(void) {
    for (int i = 1; i < LD_MAX_OBJECTS; i++) {
        if (!g_slots[i].in_use) {
            memset(&g_slots[i], 0, sizeof(ld_slot_t));
            g_slots[i].in_use = 1;
            return &g_slots[i];
        }
    }
    return NULL;
}

static ld_slot_t* ld_find_by_name_or_path(const char* name_or_path) {
    const char* req_base = ld_basename(name_or_path);
    for (int i = 0; i < LD_MAX_OBJECTS; i++) {
        if (!g_slots[i].in_use) continue;
        if (g_slots[i].path[0] && ld_strcmp(g_slots[i].path, name_or_path) == 0) {
            return &g_slots[i];
        }
        if (g_slots[i].obj.soname && ld_strcmp(g_slots[i].obj.soname, name_or_path) == 0) {
            return &g_slots[i];
        }
        if (g_slots[i].obj.soname && ld_strcmp(g_slots[i].obj.soname, req_base) == 0) {
            return &g_slots[i];
        }
        if (!ld_strchr(name_or_path, '/') && g_slots[i].path[0] &&
            ld_strcmp(ld_basename(g_slots[i].path), name_or_path) == 0) {
            return &g_slots[i];
        }
    }
    return NULL;
}

static void ld_global_scope_add(elf_loaded_object_t* obj) {
    if (!obj || obj->in_global_scope) return;
    if (g_global_scope_count < LD_MAX_OBJECTS) {
        g_global_scope[g_global_scope_count++] = obj;
        obj->in_global_scope = 1;
    }
}

static void ld_global_scope_remove(elf_loaded_object_t* obj) {
    if (!obj || !obj->in_global_scope) return;
    for (uint32_t i = 0; i < g_global_scope_count; i++) {
        if (g_global_scope[i] == obj) {
            for (uint32_t j = i; j + 1 < g_global_scope_count; j++) {
                g_global_scope[j] = g_global_scope[j + 1];
            }
            g_global_scope[--g_global_scope_count] = NULL;
            break;
        }
    }
    obj->in_global_scope = 0;
}

/* ---------------------------------------------------------------------------
 * Library path resolution (DT_RUNPATH / DT_RPATH / $ORIGIN / LD_LIBRARY_PATH)
 * --------------------------------------------------------------------------- */

static const char* const kDefaultSearchPaths[] = {
    "/lib",
    "/usr/lib"
};
#define LD_DEFAULT_SEARCH_N (sizeof(kDefaultSearchPaths) / sizeof(kDefaultSearchPaths[0]))

static void ld_dirname(const char* path, char* out, uint64_t out_size) {
    if (!path || !path[0]) {
        ld_strcpy_bounded(out, "/", out_size);
        return;
    }
    const char* slash = NULL;
    for (const char* p = path; *p; p++) {
        if (*p == '/') slash = p;
    }
    if (!slash) {
        ld_strcpy_bounded(out, ".", out_size);
        return;
    }
    if (slash == path) {
        ld_strcpy_bounded(out, "/", out_size);
        return;
    }
    uint64_t len = (uint64_t)(slash - path);
    if (len >= out_size) len = out_size - 1;
    for (uint64_t i = 0; i < len; i++) out[i] = path[i];
    out[len] = '\0';
}

static int ld_try_open_in_dir(const char* dir, uint64_t dir_len, const char* origin_dir,
                               const char* name, char* out, uint64_t out_size) {
    char expanded[LD_MAX_PATH];
    expanded[0] = '\0';

    if (dir_len == 0) {
        ld_strcpy_bounded(expanded, ".", sizeof(expanded));
    } else if (dir_len >= 7 && ld_strncmp(dir, "$ORIGIN", 7) == 0 &&
               (dir_len == 7 || dir[7] == '/')) {
        ld_strcpy_bounded(expanded, origin_dir, sizeof(expanded));
        if (dir_len > 7) {
            uint64_t cur = ld_strlen(expanded);
            uint64_t rem = dir_len - 7;
            for (uint64_t i = 0; i < rem && cur + 1 < sizeof(expanded); i++) {
                expanded[cur++] = dir[7 + i];
            }
            expanded[cur] = '\0';
        }
    } else {
        uint64_t copy_len = (dir_len < sizeof(expanded) - 1) ? dir_len : (sizeof(expanded) - 1);
        for (uint64_t i = 0; i < copy_len; i++) expanded[i] = dir[i];
        expanded[copy_len] = '\0';
    }

    ld_strcpy_bounded(out, expanded, out_size);
    uint64_t len = ld_strlen(out);
    if (len > 0 && out[len - 1] != '/') {
        ld_strcat_bounded(out, "/", out_size);
    }
    ld_strcat_bounded(out, name, out_size);

    int64_t fd = ld_raw_open(out, /*O_RDONLY=*/0, 0);
    if (fd >= 0) {
        ld_raw_close(fd);
        return 1;
    }
    return 0;
}

static int ld_search_colon_list(const char* list, const char* origin_dir,
                                 const char* name, char* out, uint64_t out_size) {
    if (!list || !list[0]) return 0;
    const char* p = list;
    while (*p) {
        const char* colon = ld_strchr(p, ':');
        uint64_t seg_len = colon ? (uint64_t)(colon - p) : ld_strlen(p);
        if (ld_try_open_in_dir(p, seg_len, origin_dir, name, out, out_size)) {
            return 1;
        }
        if (!colon) break;
        p = colon + 1;
    }
    return 0;
}

static int ld_resolve_path(const char* name, const ld_slot_t* requester,
                            char* out, uint64_t out_size) {
    if (ld_strchr(name, '/')) {
        ld_strcpy_bounded(out, name, out_size);
        int64_t fd = ld_raw_open(out, 0, 0);
        if (fd >= 0) {
            ld_raw_close(fd);
            return 1;
        }
        return 0;
    }

    char origin_dir[LD_MAX_PATH];
    ld_dirname(requester ? requester->path : g_slots[0].path, origin_dir, sizeof(origin_dir));

    /* 1. DT_RPATH (if DT_RUNPATH is absent) */
    if (requester && requester->obj.rpath && !requester->obj.runpath) {
        if (ld_search_colon_list(requester->obj.rpath, origin_dir, name, out, out_size)) {
            return 1;
        }
    }
    /* Also honor main's DT_RPATH when requester has no DT_RUNPATH */
    if ((!requester || !requester->obj.runpath) && g_slots[0].obj.rpath && !g_slots[0].obj.runpath) {
        char main_origin[LD_MAX_PATH];
        ld_dirname(g_slots[0].path, main_origin, sizeof(main_origin));
        if (ld_search_colon_list(g_slots[0].obj.rpath, main_origin, name, out, out_size)) {
            return 1;
        }
    }

    /* 2. LD_LIBRARY_PATH */
    if (g_ld_library_path) {
        if (ld_search_colon_list(g_ld_library_path, origin_dir, name, out, out_size)) {
            return 1;
        }
    }

    /* 3. DT_RUNPATH */
    if (requester && requester->obj.runpath) {
        if (ld_search_colon_list(requester->obj.runpath, origin_dir, name, out, out_size)) {
            return 1;
        }
    }

    /* 4. Default search paths (/lib, /usr/lib) */
    for (uint64_t i = 0; i < LD_DEFAULT_SEARCH_N; i++) {
        if (ld_try_open_in_dir(kDefaultSearchPaths[i], ld_strlen(kDefaultSearchPaths[i]),
                               origin_dir, name, out, out_size)) {
            return 1;
        }
    }

    ld_strcpy_bounded(out, name, out_size);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Streaming FD adapter for elf_loader_map_from_fd (zero 105-MiB static buffer)
 * --------------------------------------------------------------------------- */

typedef struct {
    int64_t fd;
} ld_fd_ctx_t;

static int64_t ld_fd_read_cb(void* ctx, void* buf, uint64_t count) {
    return ld_raw_read(((ld_fd_ctx_t*)ctx)->fd, buf, count);
}

static int64_t ld_fd_seek_cb(void* ctx, int64_t offset, int whence) {
    return ld_raw_seek(((ld_fd_ctx_t*)ctx)->fd, offset, whence);
}

/* ---------------------------------------------------------------------------
 * TLS allocation, registration, per-thread setup/teardown, __tls_get_addr
 * --------------------------------------------------------------------------- */

static uint64_t ld_tls_compute_static_offset(uint64_t cursor, uint64_t memsz,
                                              uint64_t align, uint64_t p_vaddr) {
    if (align == 0) align = 1;
    uint64_t mis = p_vaddr & (align - 1);
    return elf_loader_align_up(cursor + memsz + mis, align) - mis;
}

static int ld_tls_register_module(elf_loaded_object_t* obj, int is_startup) {
    if (!obj || !obj->has_tls || obj->tls_modid != 0) return 1;
    if (g_tls_next_modid >= LD_TLS_MAX_MODULES) return 0;

    uint64_t modid = g_tls_next_modid++;
    uint64_t align = obj->tls_align ? obj->tls_align : 1;

    ld_tls_module_t* m = &g_tls_modules[modid];
    memset(m, 0, sizeof(*m));
    m->modid = modid;
    m->image_vaddr = obj->tls_image_vaddr;
    m->filesz = obj->tls_filesz;
    m->memsz = obj->tls_memsz;
    m->align = align;
    m->vaddr = obj->tls_vaddr;
    m->active = 1;

    if (is_startup) {
        if (align > g_static_tls_align) {
            g_static_tls_align = align;
        }
        uint64_t off = ld_tls_compute_static_offset(g_static_tls_cursor, m->memsz, align, m->vaddr);
        g_static_tls_cursor = off;
        m->tp_offset = -(int64_t)off;
        m->in_static_block = 1;
    } else {
        /* Try placing in static TLS surplus if requested (DF_STATIC_TLS) or if it fits. */
        uint64_t off = ld_tls_compute_static_offset(g_static_tls_cursor, m->memsz, align, m->vaddr);
        if (align <= g_static_tls_align && off <= g_static_tls_limit) {
            g_static_tls_cursor = off;
            m->tp_offset = -(int64_t)off;
            m->in_static_block = 1;
        } else {
            m->tp_offset = 0;
            m->in_static_block = 0;
        }
    }

    obj->tls_modid = modid;
    obj->tls_tp_offset = m->tp_offset;
    obj->tls_in_static_block = m->in_static_block;
    return 1;
}

static void ld_tls_copy_static_images(uint64_t tp, ld_thread_tls_meta_t* meta) {
    for (uint64_t id = 1; id < g_tls_next_modid; id++) {
        const ld_tls_module_t* m = &g_tls_modules[id];
        if (!m->active || !m->in_static_block) continue;

        uint8_t* dst = (uint8_t*)(tp + (uint64_t)m->tp_offset);
        if (m->filesz > 0 && m->image_vaddr != 0) {
            memcpy(dst, (const void*)m->image_vaddr, (size_t)m->filesz);
        }
        if (m->memsz > m->filesz) {
            memset(dst + m->filesz, 0, (size_t)(m->memsz - m->filesz));
        }
        meta->dtv[id] = (uint64_t)dst;
    }
}

static void ld_tls_alloc_for_current_thread(int copy_images_now) {
    uint64_t static_area = elf_loader_align_up(g_static_tls_limit, g_static_tls_align);
    uint64_t tcb_bytes = 32; /* 4 x uint64_t (self, dtv, meta, reserved) */
    uint64_t total_size = elf_loader_align_up(static_area + tcb_bytes + sizeof(ld_thread_tls_meta_t),
                                               LD_PAGE_SIZE);

    void* mem = elf_loader_sys_mmap(NULL, total_size, PROT_READ | PROT_WRITE, 0);
    if (mem == (void*)-1) {
        ld_err_line("out of memory allocating TLS block", NULL);
        ld_raw_exit(126);
    }

    memset(mem, 0, (size_t)total_size);

    uint64_t tp = (uint64_t)mem + static_area;
    uint64_t* tcb = (uint64_t*)tp;
    ld_thread_tls_meta_t* meta = (ld_thread_tls_meta_t*)(tp + tcb_bytes);

    meta->magic = LD_TLS_META_MAGIC;
    meta->map_base = mem;
    meta->map_size = total_size;
    meta->dtv[0] = g_tls_next_modid;

    tcb[0] = tp;
    tcb[1] = (uint64_t)&meta->dtv[0];
    tcb[2] = (uint64_t)meta;
    tcb[3] = 0;

    if (copy_images_now) {
        ld_tls_copy_static_images(tp, meta);
    }

    ld_raw_arch_prctl(ARCH_SET_FS, tp);
    g_tls_initialized = 1;
}

static void* ld_rtld_tls_get_addr(vespera_tls_index_t* ti) {
    if (!ti || ti->ti_module == 0 || ti->ti_module >= LD_TLS_MAX_MODULES) {
        return NULL;
    }

    uint64_t tp = ld_get_tp();
    if (!tp) return NULL;
    uint64_t* tcb = (uint64_t*)tp;
    uint64_t* dtv = (uint64_t*)tcb[1];

    uint64_t base = dtv[ti->ti_module];
    if (base != 0) {
        return (void*)(base + ti->ti_offset);
    }

    /* Slow path: module was dlopen()'d after this thread started. */
    ld_lock();
    ld_thread_tls_meta_t* meta = ld_get_thread_meta();
    const ld_tls_module_t* m = &g_tls_modules[ti->ti_module];

    if (meta && m->active) {
        if (m->in_static_block) {
            uint8_t* dst = (uint8_t*)(tp + (uint64_t)m->tp_offset);
            if (m->filesz > 0 && m->image_vaddr != 0) {
                memcpy(dst, (const void*)m->image_vaddr, (size_t)m->filesz);
            }
            if (m->memsz > m->filesz) {
                memset(dst + m->filesz, 0, (size_t)(m->memsz - m->filesz));
            }
            base = (uint64_t)dst;
            meta->dtv[ti->ti_module] = base;
        } else {
            uint64_t blk_size = elf_loader_align_up(m->memsz ? m->memsz : 1, LD_PAGE_SIZE);
            void* blk = elf_loader_sys_mmap(NULL, blk_size, PROT_READ | PROT_WRITE, 0);
            if (blk != (void*)-1) {
                memset(blk, 0, (size_t)blk_size);
                if (m->filesz > 0 && m->image_vaddr != 0) {
                    memcpy(blk, (const void*)m->image_vaddr, (size_t)m->filesz);
                }
                meta->dyn_blocks[ti->ti_module] = blk;
                meta->dyn_sizes[ti->ti_module] = blk_size;
                base = (uint64_t)blk;
                meta->dtv[ti->ti_module] = base;
            }
        }
    }
    ld_unlock();

    return base ? (void*)(base + ti->ti_offset) : NULL;
}

static void ld_rtld_tls_setup_thread(void) {
    uint64_t owner_token = 0;
    ld_lock_with_id(((uint64_t)(uintptr_t)&owner_token) | 1ULL);
    ld_tls_alloc_for_current_thread(/*copy_images_now=*/1);
    ld_unlock();
}

static void ld_rtld_tls_teardown_thread(void) {
    ld_thread_tls_meta_t* meta = ld_get_thread_meta();
    if (!meta) return;

    for (uint64_t id = 1; id < LD_TLS_MAX_MODULES; id++) {
        if (meta->dyn_blocks[id] && meta->dyn_sizes[id] > 0) {
            elf_loader_sys_munmap(meta->dyn_blocks[id], meta->dyn_sizes[id]);
            meta->dyn_blocks[id] = NULL;
            meta->dyn_sizes[id] = 0;
        }
    }

    void* map_base = meta->map_base;
    uint64_t map_size = meta->map_size;
    if (map_base && map_size > 0) {
        elf_loader_sys_munmap(map_base, map_size);
    }
}

/* ---------------------------------------------------------------------------
 * Forward declarations for built-in RTLD fallback resolver
 * --------------------------------------------------------------------------- */

static void* ld_rtld_dlopen(const char* path, int mode);
static void* ld_rtld_dlsym(void* handle, const char* name, void* caller_addr);
static int   ld_rtld_dlclose(void* handle);
static char* ld_rtld_dlerror(void);
static int   ld_rtld_dladdr(const void* address, Dl_info* info);
static int   ld_rtld_dl_iterate_phdr(
    int (*callback)(struct dl_phdr_info* info, size_t size, void* data),
    void* data
);
static void  ld_rtld_run_fini_all(void);

static void* ld_rtld_dlsym_direct(void* handle, const char* name) {
    return ld_rtld_dlsym(handle, name, __builtin_return_address(0));
}

static void* ld_rtld_dlvsym_direct(void* handle, const char* name, const char* version) {
    (void)version;
    return ld_rtld_dlsym(handle, name, __builtin_return_address(0));
}

static int ld_fallback_resolver(const char* name, uint64_t* out_addr, void* user) {
    (void)user;
    if (ld_strcmp(name, "__tls_get_addr") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_tls_get_addr;
        return 1;
    }
    if (ld_strcmp(name, "dlopen") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dlopen;
        return 1;
    }
    if (ld_strcmp(name, "dlsym") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dlsym_direct;
        return 1;
    }
    if (ld_strcmp(name, "dlvsym") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dlvsym_direct;
        return 1;
    }
    if (ld_strcmp(name, "dlclose") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dlclose;
        return 1;
    }
    if (ld_strcmp(name, "dlerror") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dlerror;
        return 1;
    }
    if (ld_strcmp(name, "dladdr") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dladdr;
        return 1;
    }
    if (ld_strcmp(name, "dl_iterate_phdr") == 0) {
        *out_addr = (uint64_t)(uintptr_t)&ld_rtld_dl_iterate_phdr;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * 3-Phase BFS Loader: Map -> TLS -> Relocate + Protect -> Post-Order Init
 * --------------------------------------------------------------------------- */

static ld_slot_t* ld_map_single_object(const char* resolved_path, int add_to_global, int pinned) {
    int64_t fd = ld_raw_open(resolved_path, /*O_RDONLY=*/0, 0);
    if (fd < 0) {
        ld_set_error("cannot open shared object", resolved_path);
        return NULL;
    }

    ld_slot_t* slot = ld_alloc_slot();
    if (!slot) {
        ld_raw_close(fd);
        ld_set_error("maximum number of loaded shared objects reached", resolved_path);
        return NULL;
    }

    ld_fd_ctx_t fd_ctx = { fd };
    elf_fd_ops_t fd_ops = { ld_fd_read_cb, ld_fd_seek_cb, &fd_ctx };

    int ok = elf_loader_map_from_fd(&fd_ops, &slot->obj);
    ld_raw_close(fd);

    if (!ok) {
        slot->in_use = 0;
        ld_set_error("failed to map ELF shared object", resolved_path);
        return NULL;
    }

    ld_strcpy_bounded(slot->path, resolved_path, sizeof(slot->path));
    slot->obj.name = slot->path;
    slot->refcount = 1;
    slot->pinned = pinned;
    g_dlpi_adds++;

    if (slot->obj.dynamic) {
        elf_loader_scan_dynamic(&slot->obj, slot->obj.dynamic, slot->obj.load_bias, &slot->scan);
    }

    if (add_to_global) {
        ld_global_scope_add(&slot->obj);
    }

    return slot;
}

static void ld_collect_init_postorder(ld_slot_t* slot, uint8_t* visited,
                                       ld_slot_t** out_order, uint32_t* out_count) {
    if (!slot || !slot->in_use) return;
    int idx = (int)(slot - g_slots);
    if (idx < 0 || idx >= LD_MAX_OBJECTS || visited[idx]) return;
    visited[idx] = 1;

    for (uint32_t i = 0; i < slot->obj.needed_count; i++) {
        elf_loaded_object_t* dep_obj = slot->obj.needed[i];
        if (!dep_obj) continue;
        /* elf_loaded_object_t is the first member of ld_slot_t */
        ld_slot_t* dep_slot = (ld_slot_t*)dep_obj;
        ld_collect_init_postorder(dep_slot, visited, out_order, out_count);
    }

    if (!slot->is_main && !slot->obj.init_done && *out_count < LD_MAX_OBJECTS) {
        out_order[(*out_count)++] = slot;
    }
}

/* Load all transitive DT_NEEDED dependencies of `roots[0..root_count-1]` via BFS.
 * Newly mapped slots are appended to `newly_loaded[0..*newly_count-1]`. */
static int ld_bfs_load_deps(ld_slot_t** queue, uint32_t* q_head, uint32_t* q_tail,
                             ld_slot_t** newly_loaded, uint32_t* newly_count,
                             int add_to_global, int pinned) {
    while (*q_head < *q_tail) {
        ld_slot_t* cur = queue[(*q_head)++];
        for (uint32_t i = 0; i < cur->scan.needed_count; i++) {
            if (!cur->obj.dynstr) continue;
            const char* dep_name = cur->obj.dynstr + cur->scan.needed_off[i];

            ld_slot_t* dep = ld_find_by_name_or_path(dep_name);
            if (!dep) {
                char resolved[LD_MAX_PATH];
                if (!ld_resolve_path(dep_name, cur, resolved, sizeof(resolved))) {
                    ld_set_error("cannot find shared library", dep_name);
                    return 0;
                }
                dep = ld_find_by_name_or_path(resolved);
                if (!dep) {
                    dep = ld_map_single_object(resolved, add_to_global, pinned);
                    if (!dep) return 0;
                    if (*newly_count < LD_MAX_OBJECTS) {
                        newly_loaded[(*newly_count)++] = dep;
                    }
                    if (*q_tail < LD_MAX_OBJECTS) {
                        queue[(*q_tail)++] = dep;
                    }
                } else {
                    dep->refcount++;
                    if (add_to_global) ld_global_scope_add(&dep->obj);
                }
            } else {
                dep->refcount++;
                if (add_to_global) ld_global_scope_add(&dep->obj);
            }

            if (cur->obj.needed_count < ELF_LOADER_MAX_NEEDED) {
                cur->obj.needed[cur->obj.needed_count++] = &dep->obj;
            }
        }
    }
    return 1;
}

static void ld_relocate_slot(ld_slot_t* slot) {
    if (!slot || slot->obj.relocated) return;

    elf_reloc_ctx_t ctx = {
        .global_scope = g_global_scope,
        .global_scope_count = g_global_scope_count,
        .fallback_resolver = ld_fallback_resolver,
        .fallback_user = NULL,
    };

    if (slot->scan.relr_addr && slot->scan.relr_size) {
        elf_loader_apply_relr(&slot->obj, slot->scan.relr_addr, slot->scan.relr_size);
    }
    if (slot->scan.rela_addr && slot->scan.rela_size) {
        elf_loader_apply_relocations_scoped(&slot->obj, slot->scan.rela_addr,
                                             slot->scan.rela_size, slot->scan.rela_ent, &ctx);
    }
    if (slot->scan.jmprel_addr && slot->scan.jmprel_size) {
        elf_loader_apply_relocations_scoped(&slot->obj, slot->scan.jmprel_addr,
                                             slot->scan.jmprel_size, sizeof(Elf64_Rela), &ctx);
    }

    slot->obj.relocated = 1;
}

/* ---------------------------------------------------------------------------
 * Runtime RTLD API (dlopen, dlsym, dlclose, dlerror, dladdr, dl_iterate_phdr)
 * --------------------------------------------------------------------------- */

static void* ld_rtld_dlopen(const char* path, int mode) {
    if (!path) {
        return (void*)&g_slots[0];
    }

    if ((mode & (RTLD_LAZY | RTLD_NOW)) == 0) {
        ld_set_error("dlopen: mode must specify RTLD_LAZY or RTLD_NOW", NULL);
        return NULL;
    }

    int add_to_global = (mode & RTLD_GLOBAL) != 0;

    ld_lock();

    ld_slot_t* existing = ld_find_by_name_or_path(path);
    if (!existing) {
        char resolved[LD_MAX_PATH];
        if (!ld_resolve_path(path, &g_slots[0], resolved, sizeof(resolved))) {
            ld_set_error("dlopen: cannot open shared object", path);
            ld_unlock();
            return NULL;
        }
        existing = ld_find_by_name_or_path(resolved);
        if (!existing) {
            ld_slot_t* root = ld_map_single_object(resolved, add_to_global, /*pinned=*/0);
            if (!root) {
                ld_unlock();
                return NULL;
            }

            ld_slot_t* queue[LD_MAX_OBJECTS];
            ld_slot_t* newly_loaded[LD_MAX_OBJECTS];
            uint32_t q_head = 0;
            uint32_t q_tail = 0;
            uint32_t newly_count = 0;

            queue[q_tail++] = root;
            newly_loaded[newly_count++] = root;

            if (!ld_bfs_load_deps(queue, &q_head, &q_tail, newly_loaded, &newly_count,
                                   add_to_global, /*pinned=*/0)) {
                /* Roll back newly mapped objects on failure */
                for (uint32_t i = 0; i < newly_count; i++) {
                    ld_slot_t* s = newly_loaded[i];
                    ld_global_scope_remove(&s->obj);
                    if (s->obj.map_base && s->obj.map_size) {
                        elf_loader_sys_munmap((void*)s->obj.map_base, s->obj.map_size);
                    }
                    s->in_use = 0;
                    g_dlpi_subs++;
                }
                ld_unlock();
                return NULL;
            }

            /* Register TLS for newly loaded modules */
            for (uint32_t i = 0; i < newly_count; i++) {
                ld_tls_register_module(&newly_loaded[i]->obj, /*is_startup=*/0);
            }

            /* Apply relocations (deepest deps first) */
            for (uint32_t i = newly_count; i > 0; i--) {
                ld_relocate_slot(newly_loaded[i - 1]);
            }

            /* Populate static TLS surplus slots in the calling thread if applicable */
            uint64_t tp = ld_get_tp();
            ld_thread_tls_meta_t* meta = ld_get_thread_meta();
            if (tp && meta) {
                for (uint32_t i = 0; i < newly_count; i++) {
                    elf_loaded_object_t* o = &newly_loaded[i]->obj;
                    if (o->has_tls && o->tls_in_static_block && o->tls_modid > 0) {
                        uint8_t* dst = (uint8_t*)(tp + (uint64_t)o->tls_tp_offset);
                        if (o->tls_filesz > 0 && o->tls_image_vaddr != 0) {
                            memcpy(dst, (const void*)o->tls_image_vaddr, (size_t)o->tls_filesz);
                        }
                        if (o->tls_memsz > o->tls_filesz) {
                            memset(dst + o->tls_filesz, 0, (size_t)(o->tls_memsz - o->tls_filesz));
                        }
                        meta->dtv[o->tls_modid] = (uint64_t)dst;
                    }
                }
            }

            /* Apply final PT_LOAD + PT_GNU_RELRO protections */
            for (uint32_t i = 0; i < newly_count; i++) {
                elf_loader_apply_protections(&newly_loaded[i]->obj);
            }

            /* Collect post-order constructors and run them outside the RTLD lock */
            uint8_t visited[LD_MAX_OBJECTS];
            memset(visited, 0, sizeof(visited));
            ld_slot_t* init_order[LD_MAX_OBJECTS];
            uint32_t init_count = 0;
            ld_collect_init_postorder(root, visited, init_order, &init_count);

            ld_unlock();

            for (uint32_t i = 0; i < init_count; i++) {
                elf_loader_run_init_functions(&init_order[i]->obj);
            }

            return (void*)root;
        }
    }

    existing->refcount++;
    if (add_to_global) {
        ld_global_scope_add(&existing->obj);
    }
    ld_unlock();
    return (void*)existing;
}

static void* ld_rtld_dlsym(void* handle, const char* name, void* caller_addr) {
    if (!name) {
        ld_set_error("dlsym: NULL symbol name", NULL);
        return NULL;
    }

    ld_lock();

    elf_reloc_ctx_t ctx = {
        .global_scope = g_global_scope,
        .global_scope_count = g_global_scope_count,
        .fallback_resolver = ld_fallback_resolver,
        .fallback_user = NULL,
    };

    if (handle == RTLD_NEXT) {
        uint64_t caddr = (uint64_t)(uintptr_t)caller_addr;
        uint32_t start_idx = 0;
        for (uint32_t i = 0; i < g_global_scope_count; i++) {
            if (elf_loader_contains_addr(g_global_scope[i], caddr)) {
                start_idx = i + 1;
                break;
            }
        }
        Elf64_Sym* weak_sym = NULL;
        elf_loaded_object_t* weak_owner = NULL;
        for (uint32_t i = start_idx; i < g_global_scope_count; i++) {
            Elf64_Sym* sym = elf_loader_find_symbol_in_object(g_global_scope[i], name);
            if (sym) {
                if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                    if (!weak_sym) {
                        weak_sym = sym;
                        weak_owner = g_global_scope[i];
                    }
                } else {
                    void* res = (void*)elf_loader_symbol_address(g_global_scope[i], sym);
                    ld_unlock();
                    return res;
                }
            }
        }
        if (weak_sym) {
            void* res = (void*)elf_loader_symbol_address(weak_owner, weak_sym);
            ld_unlock();
            return res;
        }
        ld_set_error("dlsym(RTLD_NEXT): symbol not found", name);
        ld_unlock();
        return NULL;
    }

    if (handle == RTLD_DEFAULT || handle == (void*)&g_slots[0]) {
        elf_loaded_object_t* owner = NULL;
        Elf64_Sym* sym = elf_loader_resolve_symbol(&g_slots[0].obj, name, &ctx, 0, &owner);
        if (sym) {
            void* res = (void*)elf_loader_symbol_address(owner, sym);
            ld_unlock();
            return res;
        }
        uint64_t fb = 0;
        if (ld_fallback_resolver(name, &fb, NULL)) {
            ld_unlock();
            return (void*)fb;
        }
        ld_set_error("dlsym: symbol not found", name);
        ld_unlock();
        return NULL;
    }

    ld_slot_t* slot = (ld_slot_t*)handle;
    if (slot < &g_slots[0] || slot >= &g_slots[LD_MAX_OBJECTS] || !slot->in_use) {
        ld_set_error("dlsym: invalid or stale handle", name);
        ld_unlock();
        return NULL;
    }

    elf_loaded_object_t* owner = NULL;
    Elf64_Sym* sym = elf_loader_find_symbol_recursive(&slot->obj, name, &owner, 0);
    if (!sym) {
        ld_set_error("dlsym: symbol not found", name);
        ld_unlock();
        return NULL;
    }

    void* res = (void*)elf_loader_symbol_address(owner, sym);
    ld_unlock();
    return res;
}

static int ld_rtld_dlclose(void* handle) {
    if (!handle) {
        ld_set_error("dlclose: NULL handle", NULL);
        return -1;
    }
    if (handle == (void*)&g_slots[0]) {
        return 0;
    }

    ld_lock();

    ld_slot_t* slot = (ld_slot_t*)handle;
    if (slot < &g_slots[1] || slot >= &g_slots[LD_MAX_OBJECTS] || !slot->in_use) {
        ld_set_error("dlclose: invalid handle", NULL);
        ld_unlock();
        return -1;
    }

    if (slot->pinned || (slot->obj.dt_flags_1 & DF_1_NODELETE)) {
        if (slot->refcount > 1) slot->refcount--;
        ld_unlock();
        return 0;
    }

    if (slot->refcount > 1) {
        slot->refcount--;
        ld_unlock();
        return 0;
    }

    /* Run destructors before unmapping */
    ld_unlock();
    elf_loader_run_fini_functions(&slot->obj);
    ld_lock();

    if (!slot->in_use) {
        ld_unlock();
        return 0;
    }

    /* Decrement dependency refcounts */
    elf_loaded_object_t* deps[ELF_LOADER_MAX_NEEDED];
    uint32_t dep_count = slot->obj.needed_count;
    for (uint32_t i = 0; i < dep_count; i++) {
        deps[i] = slot->obj.needed[i];
    }

    ld_global_scope_remove(&slot->obj);
    if (slot->obj.has_tls && slot->obj.tls_modid > 0 && slot->obj.tls_modid < LD_TLS_MAX_MODULES) {
        g_tls_modules[slot->obj.tls_modid].active = 0;
    }

    if (slot->obj.map_base && slot->obj.map_size) {
        elf_loader_sys_munmap((void*)slot->obj.map_base, slot->obj.map_size);
    }

    memset(slot, 0, sizeof(*slot));
    g_dlpi_subs++;

    ld_unlock();

    for (uint32_t i = 0; i < dep_count; i++) {
        if (deps[i]) {
            ld_rtld_dlclose((void*)deps[i]);
        }
    }

    return 0;
}

static char* ld_rtld_dlerror(void) {
    ld_thread_tls_meta_t* meta = ld_get_thread_meta();
    if (meta) {
        if (!meta->dlerror_pending) return NULL;
        meta->dlerror_pending = 0;
        return meta->dlerror_buf;
    }
    if (!g_fallback_err_pending) return NULL;
    g_fallback_err_pending = 0;
    return g_fallback_err_buf;
}

static int ld_rtld_dladdr(const void* address, Dl_info* info) {
    if (!address || !info) return 0;
    memset(info, 0, sizeof(*info));

    uint64_t addr = (uint64_t)(uintptr_t)address;
    ld_lock();

    for (int i = 0; i < LD_MAX_OBJECTS; i++) {
        if (!g_slots[i].in_use) continue;
        if (!elf_loader_contains_addr(&g_slots[i].obj, addr)) continue;

        info->dli_fname = g_slots[i].path[0] ? g_slots[i].path : "";
        info->dli_fbase = (void*)(g_slots[i].obj.map_base ? g_slots[i].obj.map_base
                                                          : g_slots[i].obj.load_bias);

        const char* sname = NULL;
        uint64_t saddr = 0;
        if (elf_loader_find_nearest_symbol(&g_slots[i].obj, addr, &sname, &saddr)) {
            info->dli_sname = sname;
            info->dli_saddr = (void*)saddr;
        }
        ld_unlock();
        return 1;
    }

    ld_unlock();
    return 0;
}

static int ld_rtld_dl_iterate_phdr(
    int (*callback)(struct dl_phdr_info* info, size_t size, void* data),
    void* data
) {
    if (!callback) return 0;

    /* Snapshot currently loaded objects under lock so callback can safely call dl* APIs. */
    struct dl_phdr_info snapshot[LD_MAX_OBJECTS];
    uint32_t snap_count = 0;

    ld_lock();
    uint64_t tp = ld_get_tp();
    uint64_t* dtv = tp ? (uint64_t*)((uint64_t*)tp)[1] : NULL;

    for (int i = 0; i < LD_MAX_OBJECTS; i++) {
        if (!g_slots[i].in_use) continue;
        const elf_loaded_object_t* o = &g_slots[i].obj;
        if (!o->phdrs || o->phnum == 0) continue;

        struct dl_phdr_info* pi = &snapshot[snap_count++];
        memset(pi, 0, sizeof(*pi));
        pi->dlpi_addr = o->load_bias;
        pi->dlpi_name = g_slots[i].is_main ? "" : g_slots[i].path;
        pi->dlpi_phdr = o->phdrs;
        pi->dlpi_phnum = o->phnum;
        pi->dlpi_adds = g_dlpi_adds;
        pi->dlpi_subs = g_dlpi_subs;
        pi->dlpi_tls_modid = (size_t)o->tls_modid;
        if (dtv && o->tls_modid > 0 && o->tls_modid < LD_TLS_MAX_MODULES) {
            pi->dlpi_tls_data = (void*)dtv[o->tls_modid];
        }
    }
    ld_unlock();

    for (uint32_t i = 0; i < snap_count; i++) {
        int ret = callback(&snapshot[i], sizeof(struct dl_phdr_info), data);
        if (ret != 0) return ret;
    }

    return 0;
}

static void ld_rtld_run_fini_all(void) {
    /* Run DSO destructors in reverse load order (skipping main_obj, which crt0 handles). */
    for (uint32_t i = g_global_scope_count; i > 0; i--) {
        elf_loaded_object_t* o = g_global_scope[i - 1];
        if (!o || o == &g_slots[0].obj) continue;
        elf_loader_run_fini_functions(o);
    }
}

/* Exported symbol discovered by libvesp via AT_BASE */
__attribute__((visibility("default")))
vespera_rtld_api_t __vespera_rtld_api;

/* ---------------------------------------------------------------------------
 * Auxiliary vector parsing & bootstrap entry
 * --------------------------------------------------------------------------- */

typedef struct {
    uint64_t phdr;
    uint64_t phent;
    uint64_t phnum;
    uint64_t entry;
    uint64_t base;
    uint64_t pagesz;
} ld_auxv_info_t;

static char** ld_parse_stack(uint64_t* stack_ptr, ld_auxv_info_t* auxv_out,
                              int64_t* argc_out, char*** envp_out) {
    int64_t argc = (int64_t)stack_ptr[0];
    char** argv = (char**)&stack_ptr[1];
    char** envp = argv + argc + 1;

    uint64_t i = 0;
    while (envp[i] != NULL) {
        i++;
    }
    Elf64_auxv_t* auxv = (Elf64_auxv_t*)(envp + i + 1);

    auxv_out->phdr = 0;
    auxv_out->phent = 0;
    auxv_out->phnum = 0;
    auxv_out->entry = 0;
    auxv_out->base = 0;
    auxv_out->pagesz = LD_PAGE_SIZE;

    for (uint64_t j = 0; auxv[j].a_type != AT_NULL; j++) {
        switch (auxv[j].a_type) {
            case AT_PHDR:   auxv_out->phdr = auxv[j].a_un.a_val; break;
            case AT_PHENT:  auxv_out->phent = auxv[j].a_un.a_val; break;
            case AT_PHNUM:  auxv_out->phnum = auxv[j].a_un.a_val; break;
            case AT_ENTRY:  auxv_out->entry = auxv[j].a_un.a_val; break;
            case AT_BASE:   auxv_out->base = auxv[j].a_un.a_val; break;
            case AT_PAGESZ: auxv_out->pagesz = auxv[j].a_un.a_val; break;
            default: break;
        }
    }

    *argc_out = argc;
    *envp_out = envp;
    return argv;
}

__attribute__((noreturn))
static void ld_jump_to_entry(uint64_t entry, uint64_t stack_ptr,
                              int64_t argc, char** argv, char** envp) {
    __asm__ volatile(
        "mov %0, %%rsp\n"
        "xor %%rbp, %%rbp\n"
        "mov %2, %%rdi\n"
        "mov %3, %%rsi\n"
        "mov %4, %%rdx\n"
        "jmp *%1\n"
        :
        : "r"(stack_ptr), "r"(entry), "r"(argc), "r"(argv), "r"(envp)
        : "memory", "rdi", "rsi", "rdx", "rbp", "rsp"
    );
    __builtin_unreachable();
}

void ld_start_c(uint64_t* stack_ptr) {
    ld_auxv_info_t auxv;
    int64_t argc = 0;
    char** envp = NULL;
    char** argv = ld_parse_stack(stack_ptr, &auxv, &argc, &envp);

    /* Self-relocate ld-vespera.so before touching any relocated globals or calls. */
    ld_selfreloc_apply(auxv.base, _DYNAMIC);

    /* Now safe to inspect envp using string literals and globals. */
    for (uint64_t i = 0; envp && envp[i] != NULL; i++) {
        if (ld_strncmp(envp[i], "LD_LIBRARY_PATH=", 16) == 0) {
            g_ld_library_path = envp[i] + 16;
            break;
        }
    }

    /* Populate exported RTLD API table at runtime (zero non-RELATIVE relocs). */
    __vespera_rtld_api.magic               = VESPERA_RTLD_API_MAGIC;
    __vespera_rtld_api.version             = VESPERA_RTLD_API_VERSION;
    __vespera_rtld_api.dlopen              = ld_rtld_dlopen;
    __vespera_rtld_api.dlsym               = ld_rtld_dlsym;
    __vespera_rtld_api.dlclose             = ld_rtld_dlclose;
    __vespera_rtld_api.dlerror             = ld_rtld_dlerror;
    __vespera_rtld_api.dladdr              = ld_rtld_dladdr;
    __vespera_rtld_api.dl_iterate_phdr     = ld_rtld_dl_iterate_phdr;
    __vespera_rtld_api.tls_get_addr        = ld_rtld_tls_get_addr;
    __vespera_rtld_api.tls_setup_thread    = ld_rtld_tls_setup_thread;
    __vespera_rtld_api.tls_teardown_thread = ld_rtld_tls_teardown_thread;
    __vespera_rtld_api.run_fini_all        = ld_rtld_run_fini_all;

    if (!auxv.phdr || !auxv.entry) {
        ld_err_line("missing AT_PHDR or AT_ENTRY in auxv", NULL);
        ld_raw_exit(125);
    }

    const Elf64_Phdr* main_phdrs = (const Elf64_Phdr*)auxv.phdr;
    uint16_t main_phnum = (uint16_t)auxv.phnum;

    uint64_t main_load_bias = 0;
    for (uint16_t i = 0; i < main_phnum; i++) {
        if (main_phdrs[i].p_type == PT_PHDR) {
            main_load_bias = auxv.phdr - main_phdrs[i].p_vaddr;
            break;
        }
    }

    /* Slot 0 is always the main executable. */
    ld_slot_t* main_slot = &g_slots[0];
    memset(main_slot, 0, sizeof(*main_slot));
    main_slot->in_use = 1;
    main_slot->is_main = 1;
    main_slot->pinned = 1;
    main_slot->refcount = 1;
    if (argc > 0 && argv && argv[0]) {
        ld_strcpy_bounded(main_slot->path, argv[0], sizeof(main_slot->path));
    }
    main_slot->obj.name = "";
    main_slot->obj.load_bias = main_load_bias;

    uint64_t main_vmin = 0;
    uint64_t main_vmax = 0;
    if (elf_loader_calc_phdr_range(main_phdrs, main_phnum, &main_vmin, &main_vmax)) {
        main_slot->obj.map_base = main_vmin + main_load_bias;
        main_slot->obj.map_size = main_vmax - main_vmin;
    }

    elf_loader_scan_phdrs(&main_slot->obj, main_phdrs, main_phnum);
    if (main_slot->obj.dynamic) {
        elf_loader_scan_dynamic(&main_slot->obj, main_slot->obj.dynamic,
                                 main_load_bias, &main_slot->scan);
    }

    ld_global_scope_add(&main_slot->obj);
    g_dlpi_adds = 1;

    /* -----------------------------------------------------------------------
     * Phase 1: BFS-load all transitive DT_NEEDED shared libraries
     * ----------------------------------------------------------------------- */
    ld_slot_t* queue[LD_MAX_OBJECTS];
    ld_slot_t* loaded_dsos[LD_MAX_OBJECTS];
    uint32_t q_head = 0;
    uint32_t q_tail = 0;
    uint32_t dso_count = 0;

    queue[q_tail++] = main_slot;

    if (!ld_bfs_load_deps(queue, &q_head, &q_tail, loaded_dsos, &dso_count,
                           /*add_to_global=*/1, /*pinned=*/1)) {
        ld_err_line("startup dependency loading failed", ld_rtld_dlerror());
        ld_raw_exit(126);
    }

    /* -----------------------------------------------------------------------
     * Compute static TLS layout (main first, then startup DSOs)
     * and install main thread's TLS + DTV at %fs:0
     * ----------------------------------------------------------------------- */
    ld_tls_register_module(&main_slot->obj, /*is_startup=*/1);
    for (uint32_t i = 0; i < dso_count; i++) {
        ld_tls_register_module(&loaded_dsos[i]->obj, /*is_startup=*/1);
    }
    g_static_tls_limit = elf_loader_align_up(g_static_tls_cursor + LD_STATIC_TLS_SURPLUS,
                                              g_static_tls_align);

    /* Allocate and install %fs:0 before relocations (in case IFUNC touches TLS). */
    ld_tls_alloc_for_current_thread(/*copy_images_now=*/0);

    /* -----------------------------------------------------------------------
     * Apply relocations (DSOs deepest-first, then main executable
     * so R_X86_64_COPY reads already-relocated DSO data)
     * ----------------------------------------------------------------------- */
    for (uint32_t i = dso_count; i > 0; i--) {
        ld_relocate_slot(loaded_dsos[i - 1]);
    }
    ld_relocate_slot(main_slot);

    /* Copy .tdata images into main thread's TLS block (now with relocated pointers). */
    uint64_t tp = ld_get_tp();
    ld_thread_tls_meta_t* meta = ld_get_thread_meta();
    if (tp && meta) {
        ld_tls_copy_static_images(tp, meta);
    }

    /* Apply final PT_LOAD permissions and PT_GNU_RELRO on all loaded DSOs. */
    for (uint32_t i = 0; i < dso_count; i++) {
        elf_loader_apply_protections(&loaded_dsos[i]->obj);
    }
    if (main_slot->obj.relro_memsz > 0) {
        uint64_t rs = elf_loader_align_down(main_slot->obj.relro_vaddr, LD_PAGE_SIZE);
        uint64_t re = elf_loader_align_down(main_slot->obj.relro_vaddr + main_slot->obj.relro_memsz,
                                             LD_PAGE_SIZE);
        if (re > rs) {
            elf_loader_sys_mprotect((void*)rs, re - rs, PROT_READ);
        }
    }

    uint8_t visited[LD_MAX_OBJECTS];
    memset(visited, 0, sizeof(visited));
    ld_slot_t* init_order[LD_MAX_OBJECTS];
    uint32_t init_count = 0;
    ld_collect_init_postorder(main_slot, visited, init_order, &init_count);

    for (uint32_t i = 0; i < init_count; i++) {
        elf_loader_run_init_functions(&init_order[i]->obj);
    }

    ld_jump_to_entry(auxv.entry, (uint64_t)stack_ptr, argc, argv, envp);
}
