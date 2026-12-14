// elf_loader.h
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
//
// ---------------------------------------------------------------------------
// Freestanding ELF64 loader core: streaming FD mapping, DT_* scanning,
// DT_GNU_HASH / DT_HASH lookup, global-scope relocations (including TLS,
// COPY, IFUNC, RELR), RELRO protection, and INIT/FINI execution.
// Shared by /lib/ld-vespera.so and libvesp's dlfcn.c.
// ---------------------------------------------------------------------------

#ifndef VESPERA_ELF_LOADER_H
#define VESPERA_ELF_LOADER_H

#include <stddef.h>
#include <stdint.h>

#include "elf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ELF_LOADER_MAX_NEEDED 32
#define ELF_LOADER_MAX_PHDRS  32

extern void* memcpy(void* dst, const void* src, size_t n);
extern void* memset(void* dst, int c, size_t n);

extern void* elf_loader_sys_mmap(void* addr, uint64_t size, int prot, int fixed);
extern int   elf_loader_sys_mprotect(void* addr, uint64_t size, int prot);
extern int   elf_loader_sys_munmap(void* addr, uint64_t size);

typedef struct elf_fd_ops {
    int64_t (*read)(void* ctx, void* buf, uint64_t count);
    int64_t (*seek)(void* ctx, int64_t offset, int whence);
    void*   ctx;
} elf_fd_ops_t;

typedef struct elf_loaded_object {
    uint64_t           load_bias;
    uint64_t           map_base;
    uint64_t           map_size;
    Elf64_Ehdr*        ehdr;

    const Elf64_Phdr*  phdrs;
    uint16_t           phnum;
    uint16_t           phent;
    Elf64_Phdr         phdrs_fallback[ELF_LOADER_MAX_PHDRS];

    const Elf64_Dyn*   dynamic;
    Elf64_Sym*         dynsym;
    const char*        dynstr;
    uint64_t           dynsym_count;

    uint32_t*          hash;       /* DT_HASH, if present */
    uint32_t*          gnu_hash;   /* DT_GNU_HASH, if present */

    const char*        soname;     /* DT_SONAME */
    const char*        rpath;      /* DT_RPATH */
    const char*        runpath;    /* DT_RUNPATH */
    uint64_t           dt_flags;   /* DT_FLAGS */
    uint64_t           dt_flags_1; /* DT_FLAGS_1 */
    int                is_symbolic;

    void*              init_fn;    /* DT_INIT */
    void**             init_array; /* DT_INIT_ARRAY */
    uint64_t           init_array_count;
    void*              fini_fn;    /* DT_FINI */
    void**             fini_array; /* DT_FINI_ARRAY */
    uint64_t           fini_array_count;
    int                init_done;
    int                fini_done;
    int                relocated;

    /* PT_GNU_RELRO */
    uint64_t           relro_vaddr;
    uint64_t           relro_memsz;

    /* PT_TLS */
    int                has_tls;
    int                tls_in_static_block;
    uint64_t           tls_modid;
    uint64_t           tls_vaddr;       /* unadjusted p_vaddr (for alignment mod) */
    uint64_t           tls_image_vaddr; /* runtime address of .tdata template */
    uint64_t           tls_filesz;
    uint64_t           tls_memsz;
    uint64_t           tls_align;
    int64_t            tls_tp_offset;   /* negative offset from %fs:0 if static TLS */

    struct elf_loaded_object* needed[ELF_LOADER_MAX_NEEDED];
    uint32_t           needed_count;
    int                in_global_scope;
    const char*        name;            /* path or "" for main executable */
} elf_loaded_object_t;

typedef struct elf_dyn_scan_result {
    uint64_t rela_addr, rela_size, rela_ent;
    uint64_t jmprel_addr, jmprel_size;
    uint64_t relr_addr, relr_size, relr_ent;
    uint64_t needed_off[ELF_LOADER_MAX_NEEDED];
    uint32_t needed_count;
} elf_dyn_scan_result_t;

typedef int (*elf_fallback_sym_fn)(const char* name, uint64_t* out_addr, void* user);

typedef struct elf_reloc_ctx {
    elf_loaded_object_t** global_scope;
    uint32_t              global_scope_count;
    elf_fallback_sym_fn   fallback_resolver;
    void*                 fallback_user;
} elf_reloc_ctx_t;

uint64_t elf_loader_align_down(uint64_t v, uint64_t align);
uint64_t elf_loader_align_up(uint64_t v, uint64_t align);

int elf_loader_validate_ehdr(const Elf64_Ehdr* eh);

int elf_loader_calc_address_range(const Elf64_Ehdr* eh, const void* file,
                                   uint64_t* min_addr, uint64_t* max_addr);

int elf_loader_calc_phdr_range(const Elf64_Phdr* phdrs, uint16_t phnum,
                                uint64_t* min_addr, uint64_t* max_addr);

Elf64_Phdr* elf_loader_find_dynamic_phdr(const Elf64_Ehdr* eh);
Elf64_Phdr* elf_loader_find_interp_phdr(const Elf64_Ehdr* eh);

/* Scan program headers (for main_obj or mapped objects) to populate PT_DYNAMIC, PT_TLS, PT_GNU_RELRO. */
void elf_loader_scan_phdrs(elf_loaded_object_t* obj, const Elf64_Phdr* phdrs, uint16_t phnum);

/* Map PT_LOAD segments directly from an open file descriptor (no full-file buffer). */
int elf_loader_map_from_fd(const elf_fd_ops_t* ops, elf_loaded_object_t* obj);

/* Legacy in-memory segment mapper (kept for compatibility). */
int elf_loader_map_segments(const Elf64_Ehdr* eh, const void* file,
                             uint64_t load_bias, uint64_t map_base,
                             uint64_t map_size);

/* Apply final PT_LOAD permissions (R/W/X) and PT_GNU_RELRO (PROT_READ) after relocations. */
void elf_loader_apply_protections(const elf_loaded_object_t* obj);

void elf_loader_scan_dynamic(elf_loaded_object_t* obj, const Elf64_Dyn* dyn,
                              uint64_t load_bias, elf_dyn_scan_result_t* out);

/* Fast symbol lookup inside one object (uses DT_GNU_HASH -> DT_HASH -> linear fallback). */
Elf64_Sym* elf_loader_find_symbol_in_object(elf_loaded_object_t* obj, const char* name);

/* Recursive lookup across obj and its needed[] chain (weak-aware). */
Elf64_Sym* elf_loader_find_symbol_recursive(elf_loaded_object_t* obj, const char* name,
                                             elf_loaded_object_t** found_in, int depth);

/* Global-scope lookup (weak-aware, DT_SYMBOLIC-aware, optional skip_self for R_X86_64_COPY). */
Elf64_Sym* elf_loader_resolve_symbol(elf_loaded_object_t* obj, const char* name,
                                      const elf_reloc_ctx_t* ctx, int skip_self,
                                      elf_loaded_object_t** out_owner);

/* Compute resolved runtime address of a symbol (handles SHN_ABS and STT_GNU_IFUNC). */
uint64_t elf_loader_symbol_address(const elf_loaded_object_t* owner, const Elf64_Sym* sym);

/* Apply RELR packed relative relocations. */
void elf_loader_apply_relr(elf_loaded_object_t* obj, uint64_t relr_addr, uint64_t relr_size);

/* Apply RELA/JMPREL relocations against global scope + TLS + COPY + IFUNC. */
void elf_loader_apply_relocations_scoped(elf_loaded_object_t* obj, uint64_t rela_addr,
                                          uint64_t rela_size, uint64_t rela_ent,
                                          const elf_reloc_ctx_t* ctx);

/* Legacy wrapper around elf_loader_apply_relocations_scoped (needed-chain only). */
void elf_loader_apply_relocations(elf_loaded_object_t* obj, uint64_t rela_addr,
                                   uint64_t rela_size, uint64_t rela_ent);

/* Find nearest symbol at or before `addr` inside `obj` (for dladdr). */
int elf_loader_find_nearest_symbol(const elf_loaded_object_t* obj, uint64_t addr,
                                    const char** out_name, uint64_t* out_saddr);

/* Check if `addr` falls within any PT_LOAD segment of `obj`. */
int elf_loader_contains_addr(const elf_loaded_object_t* obj, uint64_t addr);

void elf_loader_run_init_functions(elf_loaded_object_t* obj);
void elf_loader_run_fini_functions(elf_loaded_object_t* obj);

#ifdef __cplusplus
}
#endif

#endif // VESPERA_ELF_LOADER_H
