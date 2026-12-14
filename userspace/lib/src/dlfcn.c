// dlfcn.c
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

#define _GNU_SOURCE
#include "dlfcn.h"

#include <fcntl.h>
#include <link.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sysstd.h>

#include "elf.h"
#include "elf_loader.h"
#include "internal/fd_table.h"
#include "vespera_rtld.h"

#define DL_MAX_LOADED     64
#define DL_MAX_PATH       256
#define DL_ERR_BUF_SIZE   256
#define DL_SEARCH_PATHS_N 3

/* ---------------------------------------------------------------------------
 * Runtime linker handoff state (populated by __vespera_auxv_init)
 * --------------------------------------------------------------------------- */

static const vespera_rtld_api_t* g_rtld_api = NULL;
static const Elf64_Phdr*         g_main_phdr = NULL;
static uint16_t                  g_main_phnum = 0;
static uint64_t                  g_main_load_bias = 0;

void __vespera_auxv_init(char** envp) {
    if (!envp) return;

    size_t i = 0;
    while (envp[i] != NULL) {
        i++;
    }
    const Elf64_auxv_t* auxv = (const Elf64_auxv_t*)(envp + i + 1);

    uint64_t phdr_addr = 0;
    uint64_t phnum = 0;
    uint64_t interp_base = 0;

    for (size_t j = 0; auxv[j].a_type != AT_NULL; j++) {
        switch (auxv[j].a_type) {
            case AT_PHDR:  phdr_addr = auxv[j].a_un.a_val; break;
            case AT_PHNUM: phnum = auxv[j].a_un.a_val; break;
            case AT_BASE:  interp_base = auxv[j].a_un.a_val; break;
            default: break;
        }
    }

    if (phdr_addr >= 0x1000ULL && phnum > 0) {
        g_main_phdr = (const Elf64_Phdr*)phdr_addr;
        g_main_phnum = (uint16_t)phnum;
        for (uint16_t k = 0; k < g_main_phnum; k++) {
            if (g_main_phdr[k].p_type == PT_PHDR) {
                g_main_load_bias = phdr_addr - g_main_phdr[k].p_vaddr;
                break;
            }
        }
    }

    /* Discover __vespera_rtld_api exported by /lib/ld-vespera.so mapped at AT_BASE. */
    if (interp_base != 0) {
        const Elf64_Ehdr* eh = (const Elf64_Ehdr*)interp_base;
        if (elf_loader_validate_ehdr(eh)) {
            elf_loaded_object_t interp_obj;
            memset(&interp_obj, 0, sizeof(interp_obj));
            interp_obj.load_bias = interp_base;

            const Elf64_Phdr* phdrs = (const Elf64_Phdr*)(interp_base + eh->e_phoff);
            elf_loader_scan_phdrs(&interp_obj, phdrs, eh->e_phnum);

            if (interp_obj.dynamic) {
                elf_dyn_scan_result_t scan;
                memset(&scan, 0, sizeof(scan));
                elf_loader_scan_dynamic(&interp_obj, interp_obj.dynamic, interp_base, &scan);

                Elf64_Sym* sym = elf_loader_find_symbol_in_object(&interp_obj, "__vespera_rtld_api");
                if (sym) {
                    const vespera_rtld_api_t* api =
                        (const vespera_rtld_api_t*)elf_loader_symbol_address(&interp_obj, sym);
                    if (api && api->magic == VESPERA_RTLD_API_MAGIC &&
                        api->version == VESPERA_RTLD_API_VERSION) {
                        g_rtld_api = api;
                    }
                }
            }
        }
    }
}

void __vespera_tls_thread_init(void) {
    if (g_rtld_api && g_rtld_api->tls_setup_thread) {
        g_rtld_api->tls_setup_thread();
    }
}

void __vespera_tls_thread_fini(void) {
    if (g_rtld_api && g_rtld_api->tls_teardown_thread) {
        g_rtld_api->tls_teardown_thread();
    }
}

void __vespera_rtld_fini(void) {
    if (g_rtld_api && g_rtld_api->run_fini_all) {
        g_rtld_api->run_fini_all();
    }
}

void* __tls_get_addr(vespera_tls_index_t* ti) {
    if (g_rtld_api && g_rtld_api->tls_get_addr) {
        return g_rtld_api->tls_get_addr(ti);
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * Standalone fallback loader (used only when binary has no PT_INTERP)
 * --------------------------------------------------------------------------- */

static const char* const kDefaultSearchPaths[DL_SEARCH_PATHS_N] = {
    "/lib/",
    "/usr/lib/",
    ""
};

typedef struct dl_object {
    elf_loaded_object_t   base;
    elf_dyn_scan_result_t scan;
    char                  path[DL_MAX_PATH];
    uint32_t              refcount;
    int                   in_use;
} dl_object_t;

static dl_object_t          g_objects[DL_MAX_LOADED];
static elf_loaded_object_t* g_static_global_scope[DL_MAX_LOADED];
static uint32_t             g_static_global_count = 0;
static int                  g_main_program_handle;
static _Thread_local char   g_dlerror_buf[DL_ERR_BUF_SIZE];
static _Thread_local int    g_dlerror_pending = 0;

typedef struct {
    const char* name;
    void*       addr;
} dl_builtin_sym_t;

#define DL_SYM(fn) { #fn, (void*)(uintptr_t)(fn) }

static const dl_builtin_sym_t g_builtin_syms[] = {
    DL_SYM(memcpy),  DL_SYM(memset),  DL_SYM(memmove), DL_SYM(memcmp),
    DL_SYM(strlen),  DL_SYM(strcmp),  DL_SYM(strncmp),
    DL_SYM(malloc),  DL_SYM(calloc),  DL_SYM(realloc), DL_SYM(free),
    DL_SYM(abort),   DL_SYM(printf),  DL_SYM(fprintf), DL_SYM(snprintf), DL_SYM(vsnprintf),
    DL_SYM(sin),     DL_SYM(sinf),    DL_SYM(cos),     DL_SYM(cosf),
    DL_SYM(tan),     DL_SYM(tanf),    DL_SYM(asin),    DL_SYM(asinf),
    DL_SYM(acos),    DL_SYM(acosf),   DL_SYM(atan),    DL_SYM(atanf),
    DL_SYM(atan2),   DL_SYM(atan2f),  DL_SYM(exp),     DL_SYM(expf),
    DL_SYM(exp2),    DL_SYM(exp2f),   DL_SYM(log),     DL_SYM(logf),
    DL_SYM(log2),    DL_SYM(log2f),   DL_SYM(log10),   DL_SYM(log10f),
    DL_SYM(pow),     DL_SYM(powf),    DL_SYM(sqrt),    DL_SYM(sqrtf),
    DL_SYM(cbrt),    DL_SYM(cbrtf),   DL_SYM(fabs),    DL_SYM(fabsf),
    DL_SYM(floor),   DL_SYM(floorf),  DL_SYM(ceil),    DL_SYM(ceilf),
    DL_SYM(trunc),   DL_SYM(truncf),  DL_SYM(round),   DL_SYM(roundf),
    DL_SYM(nearbyint), DL_SYM(nearbyintf), DL_SYM(rint), DL_SYM(rintf),
    DL_SYM(fmod),    DL_SYM(fmodf),   DL_SYM(remainder), DL_SYM(remainderf),
    DL_SYM(fmin),    DL_SYM(fminf),   DL_SYM(fmax),    DL_SYM(fmaxf),
    DL_SYM(fma),     DL_SYM(fmaf),    DL_SYM(copysign), DL_SYM(copysignf),
    DL_SYM(ldexp),   DL_SYM(ldexpf),  DL_SYM(frexp),   DL_SYM(frexpf),
    DL_SYM(sinh),    DL_SYM(sinhf),   DL_SYM(cosh),    DL_SYM(coshf),
    DL_SYM(tanh),    DL_SYM(tanhf),   DL_SYM(hypot),   DL_SYM(hypotf),
    DL_SYM(sincos),  DL_SYM(sincosf),
    DL_SYM(dlopen),  DL_SYM(dlsym),   DL_SYM(dlclose), DL_SYM(dlerror),
    DL_SYM(dladdr),  DL_SYM(dl_iterate_phdr), DL_SYM(__tls_get_addr),
    { NULL, NULL }
};

#undef DL_SYM

static void* lookup_builtin_symbol(const char* name) {
    for (size_t i = 0; g_builtin_syms[i].name != NULL; i++) {
        if (strcmp(g_builtin_syms[i].name, name) == 0) {
            return g_builtin_syms[i].addr;
        }
    }
    return NULL;
}

static int static_fallback_resolver(const char* name, uint64_t* out_addr, void* user) {
    (void)user;
    void* addr = lookup_builtin_symbol(name);
    if (!addr) return 0;
    *out_addr = (uint64_t)(uintptr_t)addr;
    return 1;
}

static void dl_set_error(const char* fmt, const char* arg) {
    if (arg) {
        snprintf(g_dlerror_buf, sizeof(g_dlerror_buf), fmt, arg);
    } else {
        snprintf(g_dlerror_buf, sizeof(g_dlerror_buf), "%s", fmt);
    }
    g_dlerror_pending = 1;
}

void* elf_loader_sys_mmap(void* addr, uint64_t size, int prot, int fixed) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | (fixed ? MAP_FIXED : 0);
    void* result = mmap(addr, (size_t)size, prot, flags, -1, 0);
    return result == MAP_FAILED ? (void*)-1 : result;
}

int elf_loader_sys_mprotect(void* addr, uint64_t size, int prot) {
    return mprotect(addr, (size_t)size, prot);
}

int elf_loader_sys_munmap(void* addr, uint64_t size) {
    return munmap(addr, (size_t)size);
}

typedef struct {
    int64_t hid;
} dl_fd_ctx_t;

static int64_t dl_fd_read_cb(void* ctx, void* buf, uint64_t count) {
    return sys_read((uint64_t)((dl_fd_ctx_t*)ctx)->hid, (uint64_t)buf, count, 0, 0, 0);
}

static int64_t dl_fd_seek_cb(void* ctx, int64_t offset, int whence) {
    return sys_seek((uint64_t)((dl_fd_ctx_t*)ctx)->hid, (uint64_t)offset, (uint64_t)whence, 0, 0, 0);
}

static dl_object_t* alloc_object_slot(void) {
    for (int i = 0; i < DL_MAX_LOADED; i++) {
        if (!g_objects[i].in_use) {
            memset(&g_objects[i], 0, sizeof(dl_object_t));
            g_objects[i].in_use = 1;
            return &g_objects[i];
        }
    }
    return NULL;
}

static dl_object_t* find_object_by_path(const char* path) {
    for (int i = 0; i < DL_MAX_LOADED; i++) {
        if (!g_objects[i].in_use) continue;
        if (strcmp(g_objects[i].path, path) == 0) return &g_objects[i];
        if (g_objects[i].base.soname && strcmp(g_objects[i].base.soname, path) == 0) return &g_objects[i];
    }
    return NULL;
}

static void static_scope_add(elf_loaded_object_t* obj) {
    if (!obj || obj->in_global_scope || g_static_global_count >= DL_MAX_LOADED) return;
    g_static_global_scope[g_static_global_count++] = obj;
    obj->in_global_scope = 1;
}

static void static_scope_remove(elf_loaded_object_t* obj) {
    if (!obj || !obj->in_global_scope) return;
    for (uint32_t i = 0; i < g_static_global_count; i++) {
        if (g_static_global_scope[i] == obj) {
            for (uint32_t j = i; j + 1 < g_static_global_count; j++) {
                g_static_global_scope[j] = g_static_global_scope[j + 1];
            }
            g_static_global_scope[--g_static_global_count] = NULL;
            break;
        }
    }
    obj->in_global_scope = 0;
}

static int resolve_path(const char* name, char* out, size_t out_size) {
    if (strchr(name, '/')) {
        snprintf(out, out_size, "%s", name);
        return 1;
    }

    for (int i = 0; i < DL_SEARCH_PATHS_N; i++) {
        snprintf(out, out_size, "%s%s", kDefaultSearchPaths[i], name);
        int64_t hid = sys_open((uint64_t)out, O_RDONLY, 0, 0, 0, 0);
        if (!IS_ERR(hid)) {
            sys_close((uint64_t)hid, 0, 0, 0, 0, 0);
            return 1;
        }
    }

    snprintf(out, out_size, "%s", name);
    return 0;
}

static dl_object_t* map_object_from_path(const char* resolved, int add_to_global) {
    int64_t hid = sys_open((uint64_t)resolved, O_RDONLY, 0, 0, 0, 0);
    if (IS_ERR(hid)) {
        dl_set_error("dlopen: cannot open '%s'", resolved);
        return NULL;
    }

    dl_object_t* obj = alloc_object_slot();
    if (!obj) {
        sys_close((uint64_t)hid, 0, 0, 0, 0, 0);
        dl_set_error("dlopen: too many loaded objects (limit reached)", NULL);
        return NULL;
    }

    dl_fd_ctx_t fd_ctx = { hid };
    elf_fd_ops_t ops = { dl_fd_read_cb, dl_fd_seek_cb, &fd_ctx };

    int ok = elf_loader_map_from_fd(&ops, &obj->base);
    sys_close((uint64_t)hid, 0, 0, 0, 0, 0);

    if (!ok) {
        obj->in_use = 0;
        dl_set_error("dlopen: failed to map ELF '%s'", resolved);
        return NULL;
    }

    snprintf(obj->path, sizeof(obj->path), "%s", resolved);
    obj->base.name = obj->path;
    obj->refcount = 1;

    if (obj->base.dynamic) {
        elf_loader_scan_dynamic(&obj->base, obj->base.dynamic, obj->base.load_bias, &obj->scan);
    }

    if (add_to_global) {
        static_scope_add(&obj->base);
    }
    return obj;
}

static void static_collect_postorder(dl_object_t* obj, uint8_t* visited,
                                      dl_object_t** out, uint32_t* count) {
    int idx = (int)(obj - g_objects);
    if (idx < 0 || idx >= DL_MAX_LOADED || visited[idx]) return;
    visited[idx] = 1;

    for (uint32_t i = 0; i < obj->base.needed_count; i++) {
        dl_object_t* dep = (dl_object_t*)obj->base.needed[i];
        static_collect_postorder(dep, visited, out, count);
    }
    if (!obj->base.init_done && *count < DL_MAX_LOADED) {
        out[(*count)++] = obj;
    }
}

/* ---------------------------------------------------------------------------
 * Public POSIX / GNU dlfcn & link.h entry points
 * --------------------------------------------------------------------------- */

char* dlerror(void) {
    if (g_rtld_api) return g_rtld_api->dlerror();
    if (!g_dlerror_pending) return NULL;
    g_dlerror_pending = 0;
    return g_dlerror_buf;
}

void* dlopen(const char* path, int mode) {
    if (g_rtld_api) return g_rtld_api->dlopen(path, mode);

    if (!path) {
        (void)mode;
        return (void*)&g_main_program_handle;
    }
    if ((mode & (RTLD_LAZY | RTLD_NOW)) == 0) {
        dl_set_error("dlopen: mode must specify RTLD_LAZY or RTLD_NOW", NULL);
        return NULL;
    }

    int add_to_global = (mode & RTLD_GLOBAL) != 0;

    char resolved[DL_MAX_PATH];
    resolve_path(path, resolved, sizeof(resolved));

    dl_object_t* existing = find_object_by_path(resolved);
    if (existing) {
        existing->refcount++;
        if (add_to_global) static_scope_add(&existing->base);
        return (void*)existing;
    }

    dl_object_t* root = map_object_from_path(resolved, add_to_global);
    if (!root) return NULL;

    /* Phase 1: BFS load dependencies */
    dl_object_t* queue[DL_MAX_LOADED];
    dl_object_t* newly[DL_MAX_LOADED];
    uint32_t qh = 0, qt = 0, newly_count = 0;
    queue[qt++] = root;
    newly[newly_count++] = root;

    while (qh < qt) {
        dl_object_t* cur = queue[qh++];
        for (uint32_t i = 0; i < cur->scan.needed_count; i++) {
            if (!cur->base.dynstr) continue;
            const char* dep_name = cur->base.dynstr + cur->scan.needed_off[i];
            char dep_resolved[DL_MAX_PATH];
            resolve_path(dep_name, dep_resolved, sizeof(dep_resolved));

            dl_object_t* dep = find_object_by_path(dep_resolved);
            if (!dep) {
                dep = map_object_from_path(dep_resolved, add_to_global);
                if (!dep) {
                    for (uint32_t k = 0; k < newly_count; k++) {
                        static_scope_remove(&newly[k]->base);
                        munmap((void*)newly[k]->base.map_base, (size_t)newly[k]->base.map_size);
                        newly[k]->in_use = 0;
                    }
                    return NULL;
                }
                if (newly_count < DL_MAX_LOADED) newly[newly_count++] = dep;
                if (qt < DL_MAX_LOADED) queue[qt++] = dep;
            } else {
                dep->refcount++;
                if (add_to_global) static_scope_add(&dep->base);
            }

            if (cur->base.needed_count < ELF_LOADER_MAX_NEEDED) {
                cur->base.needed[cur->base.needed_count++] = &dep->base;
            }
        }
    }

    /* Phase 2: Relocations + Protections */
    elf_reloc_ctx_t ctx = {
        .global_scope = g_static_global_scope,
        .global_scope_count = g_static_global_count,
        .fallback_resolver = static_fallback_resolver,
        .fallback_user = NULL,
    };

    for (uint32_t i = newly_count; i > 0; i--) {
        dl_object_t* o = newly[i - 1];
        if (o->scan.relr_addr && o->scan.relr_size) {
            elf_loader_apply_relr(&o->base, o->scan.relr_addr, o->scan.relr_size);
        }
        if (o->scan.rela_addr && o->scan.rela_size) {
            elf_loader_apply_relocations_scoped(&o->base, o->scan.rela_addr,
                                                 o->scan.rela_size, o->scan.rela_ent, &ctx);
        }
        if (o->scan.jmprel_addr && o->scan.jmprel_size) {
            elf_loader_apply_relocations_scoped(&o->base, o->scan.jmprel_addr,
                                                 o->scan.jmprel_size, sizeof(Elf64_Rela), &ctx);
        }
        o->base.relocated = 1;
        elf_loader_apply_protections(&o->base);
    }

    /* Phase 3: Post-order constructors */
    uint8_t visited[DL_MAX_LOADED];
    memset(visited, 0, sizeof(visited));
    dl_object_t* order[DL_MAX_LOADED];
    uint32_t order_count = 0;
    static_collect_postorder(root, visited, order, &order_count);

    for (uint32_t i = 0; i < order_count; i++) {
        elf_loader_run_init_functions(&order[i]->base);
    }

    return (void*)root;
}

void* dlsym(void* handle, const char* name) {
    if (g_rtld_api) return g_rtld_api->dlsym(handle, name, __builtin_return_address(0));

    if (!name || handle == RTLD_NEXT) {
        dl_set_error("dlsym: invalid arguments", NULL);
        return NULL;
    }

    if (handle == RTLD_DEFAULT || handle == (void*)&g_main_program_handle) {
        for (int i = 0; i < DL_MAX_LOADED; i++) {
            if (!g_objects[i].in_use) continue;
            elf_loaded_object_t* owner = NULL;
            Elf64_Sym* sym = elf_loader_find_symbol_recursive(&g_objects[i].base, name, &owner, 0);
            if (sym) return (void*)elf_loader_symbol_address(owner, sym);
        }
        void* builtin = lookup_builtin_symbol(name);
        if (builtin) return builtin;
        dl_set_error("dlsym: symbol '%s' not found", name);
        return NULL;
    }

    dl_object_t* obj = (dl_object_t*)handle;
    if (!obj->in_use) {
        dl_set_error("dlsym: stale handle", NULL);
        return NULL;
    }

    elf_loaded_object_t* owner = NULL;
    Elf64_Sym* sym = elf_loader_find_symbol_recursive(&obj->base, name, &owner, 0);
    if (!sym) {
        dl_set_error("dlsym: symbol '%s' not found", name);
        return NULL;
    }

    return (void*)elf_loader_symbol_address(owner, sym);
}

void* dlvsym(void* handle, const char* name, const char* version) {
    (void)version;
    if (g_rtld_api) return g_rtld_api->dlsym(handle, name, __builtin_return_address(0));
    return dlsym(handle, name);
}

int dlclose(void* handle) {
    if (g_rtld_api) return g_rtld_api->dlclose(handle);

    if (!handle) {
        dl_set_error("dlclose: invalid handle", NULL);
        return -1;
    }
    if (handle == (void*)&g_main_program_handle) {
        return 0;
    }

    dl_object_t* obj = (dl_object_t*)handle;
    if (!obj->in_use) {
        dl_set_error("dlclose: stale handle", NULL);
        return -1;
    }

    if (obj->refcount > 1) {
        obj->refcount--;
        return 0;
    }

    elf_loader_run_fini_functions(&obj->base);

    for (uint32_t i = 0; i < obj->base.needed_count; i++) {
        dlclose((void*)obj->base.needed[i]);
    }

    static_scope_remove(&obj->base);
    munmap((void*)obj->base.map_base, (size_t)obj->base.map_size);
    memset(obj, 0, sizeof(*obj));
    return 0;
}

int dladdr(const void* address, Dl_info* info) {
    if (g_rtld_api) return g_rtld_api->dladdr(address, info);

    if (!address || !info) return 0;
    memset(info, 0, sizeof(*info));

    uint64_t addr = (uint64_t)(uintptr_t)address;
    for (int i = 0; i < DL_MAX_LOADED; i++) {
        if (!g_objects[i].in_use) continue;
        if (!elf_loader_contains_addr(&g_objects[i].base, addr)) continue;

        info->dli_fname = g_objects[i].path;
        info->dli_fbase = (void*)g_objects[i].base.map_base;
        const char* sname = NULL;
        uint64_t saddr = 0;
        if (elf_loader_find_nearest_symbol(&g_objects[i].base, addr, &sname, &saddr)) {
            info->dli_sname = sname;
            info->dli_saddr = (void*)saddr;
        }
        return 1;
    }
    return 0;
}

int dl_iterate_phdr(
    int (*callback)(struct dl_phdr_info* info, size_t size, void* data),
    void* data
) {
    if (g_rtld_api) return g_rtld_api->dl_iterate_phdr(callback, data);
    if (!callback) return 0;

    if (g_main_phdr && g_main_phnum > 0) {
        struct dl_phdr_info info;
        memset(&info, 0, sizeof(info));
        info.dlpi_addr = g_main_load_bias;
        info.dlpi_name = "";
        info.dlpi_phdr = g_main_phdr;
        info.dlpi_phnum = g_main_phnum;
        int ret = callback(&info, sizeof(info), data);
        if (ret != 0) return ret;
    }

    for (int i = 0; i < DL_MAX_LOADED; i++) {
        if (!g_objects[i].in_use || !g_objects[i].base.phdrs) continue;
        struct dl_phdr_info info;
        memset(&info, 0, sizeof(info));
        info.dlpi_addr = g_objects[i].base.load_bias;
        info.dlpi_name = g_objects[i].path;
        info.dlpi_phdr = g_objects[i].base.phdrs;
        info.dlpi_phnum = g_objects[i].base.phnum;
        int ret = callback(&info, sizeof(info), data);
        if (ret != 0) return ret;
    }

    return 0;
}
