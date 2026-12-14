// elf_loader.c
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

#include "elf_loader.h"

#include "sys/mman.h"

#define PAGE_SIZE_ 4096ULL
#define SEEK_SET_  0

uint64_t elf_loader_align_down(uint64_t v, uint64_t align) {
    return v & ~(align - 1);
}

uint64_t elf_loader_align_up(uint64_t v, uint64_t align) {
    return (v + align - 1) & ~(align - 1);
}

static int elf_loader_strcmp(const char* a, const char* b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static uint32_t elf_gnu_hash(const char* s) {
    uint32_t h = 5381;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h = (h << 5) + h + *p;
    }
    return h;
}

static uint32_t elf_sysv_hash(const char* s) {
    uint32_t h = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h = (h << 4) + *p;
        uint32_t g = h & 0xf0000000U;
        if (g) {
            h ^= g >> 24;
        }
        h &= ~g;
    }
    return h;
}

static int elf_read_exact(const elf_fd_ops_t* ops, void* dst, uint64_t len) {
    uint8_t* p = (uint8_t*)dst;
    uint64_t done = 0;
    while (done < len) {
        int64_t n = ops->read(ops->ctx, p + done, len - done);
        if (n <= 0) return 0;
        done += (uint64_t)n;
    }
    return 1;
}

int elf_loader_validate_ehdr(const Elf64_Ehdr* eh) {
    if (!eh) return 0;
    if (eh->e_ident[EI_MAG0] != ELFMAG0 || eh->e_ident[EI_MAG1] != ELFMAG1 ||
        eh->e_ident[EI_MAG2] != ELFMAG2 || eh->e_ident[EI_MAG3] != ELFMAG3) {
        return 0;
    }
    if (eh->e_ident[EI_CLASS] != ELFCLASS64) return 0;
    if (eh->e_machine != EM_X86_64) return 0;
    if (eh->e_type != ET_DYN && eh->e_type != ET_EXEC) return 0;
    return 1;
}

int elf_loader_calc_phdr_range(const Elf64_Phdr* phdrs, uint16_t phnum,
                                uint64_t* min_addr, uint64_t* max_addr) {
    uint64_t lo = UINT64_MAX;
    uint64_t hi = 0;
    int found = 0;

    for (uint16_t i = 0; i < phnum; i++) {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;
        found = 1;
        uint64_t seg_start = elf_loader_align_down(ph->p_vaddr, PAGE_SIZE_);
        uint64_t seg_end = elf_loader_align_up(ph->p_vaddr + ph->p_memsz, PAGE_SIZE_);
        if (seg_start < lo) lo = seg_start;
        if (seg_end > hi) hi = seg_end;
    }

    if (!found || hi <= lo) return 0;
    *min_addr = lo;
    *max_addr = hi;
    return 1;
}

int elf_loader_calc_address_range(const Elf64_Ehdr* eh, const void* file,
                                   uint64_t* min_addr, uint64_t* max_addr) {
    const Elf64_Phdr* phdrs = (const Elf64_Phdr*)((const uint8_t*)file + eh->e_phoff);
    return elf_loader_calc_phdr_range(phdrs, eh->e_phnum, min_addr, max_addr);
}

Elf64_Phdr* elf_loader_find_dynamic_phdr(const Elf64_Ehdr* eh) {
    Elf64_Phdr* phdrs = (Elf64_Phdr*)((uint8_t*)eh + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (phdrs[i].p_type == PT_DYNAMIC) return &phdrs[i];
    }
    return NULL;
}

Elf64_Phdr* elf_loader_find_interp_phdr(const Elf64_Ehdr* eh) {
    Elf64_Phdr* phdrs = (Elf64_Phdr*)((uint8_t*)eh + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (phdrs[i].p_type == PT_INTERP) return &phdrs[i];
    }
    return NULL;
}

void elf_loader_scan_phdrs(elf_loaded_object_t* obj, const Elf64_Phdr* phdrs, uint16_t phnum) {
    if (!obj || !phdrs) return;
    obj->phdrs = phdrs;
    obj->phnum = phnum;
    obj->phent = sizeof(Elf64_Phdr);

    for (uint16_t i = 0; i < phnum; i++) {
        const Elf64_Phdr* ph = &phdrs[i];
        switch (ph->p_type) {
            case PT_DYNAMIC:
                obj->dynamic = (const Elf64_Dyn*)(ph->p_vaddr + obj->load_bias);
                break;
            case PT_GNU_RELRO:
                obj->relro_vaddr = ph->p_vaddr + obj->load_bias;
                obj->relro_memsz = ph->p_memsz;
                break;
            case PT_TLS:
                if (ph->p_memsz > 0) {
                    obj->has_tls = 1;
                    obj->tls_vaddr = ph->p_vaddr;
                    obj->tls_image_vaddr = ph->p_vaddr + obj->load_bias;
                    obj->tls_filesz = ph->p_filesz;
                    obj->tls_memsz = ph->p_memsz;
                    obj->tls_align = ph->p_align ? ph->p_align : 1;
                }
                break;
            default:
                break;
        }
    }
}

int elf_loader_map_from_fd(const elf_fd_ops_t* ops, elf_loaded_object_t* obj) {
    if (!ops || !ops->read || !ops->seek || !obj) return 0;

    if (ops->seek(ops->ctx, 0, SEEK_SET_) < 0) return 0;

    Elf64_Ehdr eh;
    if (!elf_read_exact(ops, &eh, sizeof(eh))) return 0;
    if (!elf_loader_validate_ehdr(&eh)) return 0;
    if (eh.e_phnum == 0 || eh.e_phnum > ELF_LOADER_MAX_PHDRS) return 0;
    if (eh.e_phentsize != sizeof(Elf64_Phdr)) return 0;

    if (ops->seek(ops->ctx, (int64_t)eh.e_phoff, SEEK_SET_) < 0) return 0;

    Elf64_Phdr phdrs[ELF_LOADER_MAX_PHDRS];
    if (!elf_read_exact(ops, phdrs, (uint64_t)eh.e_phnum * sizeof(Elf64_Phdr))) return 0;

    uint64_t vmin = 0;
    uint64_t vmax = 0;
    if (!elf_loader_calc_phdr_range(phdrs, eh.e_phnum, &vmin, &vmax)) return 0;

    uint64_t map_size = elf_loader_align_up(vmax - vmin, PAGE_SIZE_);
    uint64_t map_base = 0;
    uint64_t load_bias = 0;

    if (eh.e_type == ET_DYN) {
        void* base = elf_loader_sys_mmap(NULL, map_size, PROT_READ | PROT_WRITE, 0);
        if (base == (void*)-1) return 0;
        map_base = (uint64_t)base;
        load_bias = map_base - vmin;
    } else {
        void* base = elf_loader_sys_mmap((void*)vmin, map_size, PROT_READ | PROT_WRITE, 1);
        if (base == (void*)-1) return 0;
        map_base = vmin;
        load_bias = 0;
    }

    const Elf64_Phdr* mapped_phdrs = NULL;
    Elf64_Ehdr* mapped_ehdr = NULL;
    uint64_t phdr_end_off = eh.e_phoff + (uint64_t)eh.e_phnum * sizeof(Elf64_Phdr);

    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;

        uint8_t* dest = (uint8_t*)(ph->p_vaddr + load_bias);
        if (ph->p_filesz > 0) {
            if (ops->seek(ops->ctx, (int64_t)ph->p_offset, SEEK_SET_) < 0) {
                elf_loader_sys_munmap((void*)map_base, map_size);
                return 0;
            }
            if (!elf_read_exact(ops, dest, ph->p_filesz)) {
                elf_loader_sys_munmap((void*)map_base, map_size);
                return 0;
            }
        }
        if (ph->p_memsz > ph->p_filesz) {
            memset(dest + ph->p_filesz, 0, (size_t)(ph->p_memsz - ph->p_filesz));
        }

        if (!mapped_ehdr && ph->p_offset == 0 && ph->p_filesz >= sizeof(Elf64_Ehdr)) {
            mapped_ehdr = (Elf64_Ehdr*)(ph->p_vaddr + load_bias);
        }
        if (!mapped_phdrs && eh.e_phoff >= ph->p_offset &&
            phdr_end_off <= ph->p_offset + ph->p_filesz) {
            mapped_phdrs = (const Elf64_Phdr*)(ph->p_vaddr + load_bias + (eh.e_phoff - ph->p_offset));
        }
    }

    obj->load_bias = load_bias;
    obj->map_base = map_base;
    obj->map_size = map_size;
    obj->ehdr = mapped_ehdr;

    if (mapped_phdrs) {
        elf_loader_scan_phdrs(obj, mapped_phdrs, eh.e_phnum);
    } else {
        memcpy(obj->phdrs_fallback, phdrs, (size_t)eh.e_phnum * sizeof(Elf64_Phdr));
        elf_loader_scan_phdrs(obj, obj->phdrs_fallback, eh.e_phnum);
    }

    return 1;
}

int elf_loader_map_segments(const Elf64_Ehdr* eh, const void* file,
                             uint64_t load_bias, uint64_t map_base,
                             uint64_t map_size) {
    void* reserved = elf_loader_sys_mmap((void*)map_base, map_size,
                                          PROT_READ | PROT_WRITE,
                                          /*fixed=*/map_base ? 1 : 0);
    if (reserved == (void*)-1) return 0;

    const Elf64_Phdr* phdrs = (const Elf64_Phdr*)((const uint8_t*)file + eh->e_phoff);

    for (int i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;

        uint8_t* dest = (uint8_t*)(ph->p_vaddr + load_bias);
        if (ph->p_filesz > 0) {
            memcpy(dest, (const uint8_t*)file + ph->p_offset, ph->p_filesz);
        }
        if (ph->p_memsz > ph->p_filesz) {
            memset(dest + ph->p_filesz, 0, ph->p_memsz - ph->p_filesz);
        }
    }

    for (int i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr* ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;

        uint64_t seg_vaddr = ph->p_vaddr + load_bias;
        uint64_t page_start = elf_loader_align_down(seg_vaddr, PAGE_SIZE_);
        uint64_t page_end = elf_loader_align_up(seg_vaddr + ph->p_memsz, PAGE_SIZE_);

        int prot = PROT_NONE;
        if (ph->p_flags & PF_R) prot |= PROT_READ;
        if (ph->p_flags & PF_W) prot |= PROT_WRITE;
        if (ph->p_flags & PF_X) prot |= PROT_EXEC;

        elf_loader_sys_mprotect((void*)page_start, page_end - page_start, prot);
    }

    return 1;
}

void elf_loader_apply_protections(const elf_loaded_object_t* obj) {
    if (!obj || !obj->phdrs || obj->phnum == 0) return;

    /* Pass 1: apply PT_LOAD protections. If two segments share a boundary page,
     * union their flags so a non-writable segment cannot strip PROT_WRITE from
     * an adjacent writable segment sharing that page. */
    for (uint16_t i = 0; i < obj->phnum; i++) {
        const Elf64_Phdr* ph = &obj->phdrs[i];
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;

        uint64_t seg_start = elf_loader_align_down(ph->p_vaddr + obj->load_bias, PAGE_SIZE_);
        uint64_t seg_end = elf_loader_align_up(ph->p_vaddr + obj->load_bias + ph->p_memsz, PAGE_SIZE_);

        int prot = PROT_NONE;
        if (ph->p_flags & PF_R) prot |= PROT_READ;
        if (ph->p_flags & PF_W) prot |= PROT_WRITE;
        if (ph->p_flags & PF_X) prot |= PROT_EXEC;

        /* Check if any other PT_LOAD overlaps the first or last page. */
        uint64_t inner_start = seg_start;
        uint64_t inner_end = seg_end;
        int first_overlap_prot = prot;
        int last_overlap_prot = prot;
        int has_first_overlap = 0;
        int has_last_overlap = 0;

        for (uint16_t j = 0; j < obj->phnum; j++) {
            if (j == i) continue;
            const Elf64_Phdr* oth = &obj->phdrs[j];
            if (oth->p_type != PT_LOAD || oth->p_memsz == 0) continue;

            uint64_t o_start = elf_loader_align_down(oth->p_vaddr + obj->load_bias, PAGE_SIZE_);
            uint64_t o_end = elf_loader_align_up(oth->p_vaddr + obj->load_bias + oth->p_memsz, PAGE_SIZE_);
            int o_prot = PROT_NONE;
            if (oth->p_flags & PF_R) o_prot |= PROT_READ;
            if (oth->p_flags & PF_W) o_prot |= PROT_WRITE;
            if (oth->p_flags & PF_X) o_prot |= PROT_EXEC;

            if (seg_start >= o_start && seg_start < o_end) {
                has_first_overlap = 1;
                first_overlap_prot |= o_prot;
            }
            if (seg_end > o_start && seg_end <= o_end) {
                has_last_overlap = 1;
                last_overlap_prot |= o_prot;
            }
        }

        if (has_first_overlap && inner_start < inner_end) {
            elf_loader_sys_mprotect((void*)inner_start, PAGE_SIZE_, first_overlap_prot);
            inner_start += PAGE_SIZE_;
        }
        if (has_last_overlap && inner_end > inner_start) {
            inner_end -= PAGE_SIZE_;
            elf_loader_sys_mprotect((void*)inner_end, PAGE_SIZE_, last_overlap_prot);
        }
        if (inner_end > inner_start) {
            elf_loader_sys_mprotect((void*)inner_start, inner_end - inner_start, prot);
        }
    }

    /* PT_GNU_RELRO — mark relocated GOT/data.rel.ro read-only. */
    if (obj->relro_memsz > 0) {
        uint64_t relro_start = elf_loader_align_down(obj->relro_vaddr, PAGE_SIZE_);
        uint64_t relro_end = elf_loader_align_down(obj->relro_vaddr + obj->relro_memsz, PAGE_SIZE_);
        if (relro_end > relro_start) {
            elf_loader_sys_mprotect((void*)relro_start, relro_end - relro_start, PROT_READ);
        }
    }
}

void elf_loader_scan_dynamic(elf_loaded_object_t* obj, const Elf64_Dyn* dyn,
                              uint64_t load_bias, elf_dyn_scan_result_t* out) {
    out->rela_addr = 0;
    out->rela_size = 0;
    out->rela_ent = sizeof(Elf64_Rela);
    out->jmprel_addr = 0;
    out->jmprel_size = 0;
    out->relr_addr = 0;
    out->relr_size = 0;
    out->relr_ent = sizeof(uint64_t);
    out->needed_count = 0;

    uint64_t soname_off = 0;
    uint64_t rpath_off = 0;
    uint64_t runpath_off = 0;
    int has_soname = 0;
    int has_rpath = 0;
    int has_runpath = 0;

    for (int i = 0; dyn[i].d_tag != DT_NULL; i++) {
        switch (dyn[i].d_tag) {
            case DT_SYMTAB:
                obj->dynsym = (Elf64_Sym*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_STRTAB:
                obj->dynstr = (const char*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_HASH:
                obj->hash = (uint32_t*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_GNU_HASH:
                obj->gnu_hash = (uint32_t*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_RELA:
                out->rela_addr = dyn[i].d_un.d_ptr + load_bias;
                break;
            case DT_RELASZ:
                out->rela_size = dyn[i].d_un.d_val;
                break;
            case DT_RELAENT:
                out->rela_ent = dyn[i].d_un.d_val;
                break;
            case DT_JMPREL:
                out->jmprel_addr = dyn[i].d_un.d_ptr + load_bias;
                break;
            case DT_PLTRELSZ:
                out->jmprel_size = dyn[i].d_un.d_val;
                break;
            case DT_RELR:
                out->relr_addr = dyn[i].d_un.d_ptr + load_bias;
                break;
            case DT_RELRSZ:
                out->relr_size = dyn[i].d_un.d_val;
                break;
            case DT_RELRENT:
                out->relr_ent = dyn[i].d_un.d_val;
                break;
            case DT_INIT:
                obj->init_fn = (void*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_INIT_ARRAY:
                obj->init_array = (void**)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_INIT_ARRAYSZ:
                obj->init_array_count = dyn[i].d_un.d_val / sizeof(void*);
                break;
            case DT_FINI:
                obj->fini_fn = (void*)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_FINI_ARRAY:
                obj->fini_array = (void**)(dyn[i].d_un.d_ptr + load_bias);
                break;
            case DT_FINI_ARRAYSZ:
                obj->fini_array_count = dyn[i].d_un.d_val / sizeof(void*);
                break;
            case DT_SONAME:
                soname_off = dyn[i].d_un.d_val;
                has_soname = 1;
                break;
            case DT_RPATH:
                rpath_off = dyn[i].d_un.d_val;
                has_rpath = 1;
                break;
            case DT_RUNPATH:
                runpath_off = dyn[i].d_un.d_val;
                has_runpath = 1;
                break;
            case DT_SYMBOLIC:
                obj->is_symbolic = 1;
                break;
            case DT_FLAGS:
                obj->dt_flags = dyn[i].d_un.d_val;
                if (obj->dt_flags & DF_SYMBOLIC) {
                    obj->is_symbolic = 1;
                }
                break;
            case DT_FLAGS_1:
                obj->dt_flags_1 = dyn[i].d_un.d_val;
                break;
            case DT_NEEDED:
                if (out->needed_count < ELF_LOADER_MAX_NEEDED) {
                    out->needed_off[out->needed_count++] = dyn[i].d_un.d_val;
                }
                break;
            default:
                break;
        }
    }

    if (obj->dynstr) {
        if (has_soname) obj->soname = obj->dynstr + soname_off;
        if (has_rpath) obj->rpath = obj->dynstr + rpath_off;
        if (has_runpath) obj->runpath = obj->dynstr + runpath_off;
    }

    if (obj->hash) {
        obj->dynsym_count = obj->hash[1];
    } else if (obj->gnu_hash) {
        uint32_t nbuckets  = obj->gnu_hash[0];
        uint32_t symoffset = obj->gnu_hash[1];
        uint32_t bloom_sz  = obj->gnu_hash[2];

        uint64_t* bloom   = (uint64_t*)(obj->gnu_hash + 4);
        uint32_t* buckets = (uint32_t*)(bloom + bloom_sz);
        uint32_t* chains  = buckets + nbuckets;

        uint32_t max_sym = 0;
        for (uint32_t i = 0; i < nbuckets; i++) {
            if (buckets[i] > max_sym) {
                max_sym = buckets[i];
            }
        }

        if (max_sym >= symoffset) {
            uint32_t chain_idx = max_sym - symoffset;
            while ((chains[chain_idx] & 1U) == 0) {
                chain_idx++;
            }
            obj->dynsym_count = symoffset + chain_idx + 1;
        } else {
            obj->dynsym_count = symoffset;
        }
    }
}

static int elf_sym_is_defined(const Elf64_Sym* sym) {
    if (!sym || sym->st_name == 0 || sym->st_shndx == SHN_UNDEF) return 0;
    unsigned char bind = ELF64_ST_BIND(sym->st_info);
    if (bind == STB_LOCAL) return 0;
    return 1;
}

Elf64_Sym* elf_loader_find_symbol_in_object(elf_loaded_object_t* obj, const char* name) {
    if (!obj || !obj->dynsym || !obj->dynstr || !name) return NULL;

    /* Fast path 1: DT_GNU_HASH */
    if (obj->gnu_hash) {
        uint32_t nbuckets    = obj->gnu_hash[0];
        uint32_t symoffset   = obj->gnu_hash[1];
        uint32_t bloom_size  = obj->gnu_hash[2];
        uint32_t bloom_shift = obj->gnu_hash[3];

        if (nbuckets == 0 || bloom_size == 0) return NULL;

        uint32_t h = elf_gnu_hash(name);
        uint64_t* bloom = (uint64_t*)(obj->gnu_hash + 4);
        uint64_t word = bloom[(h / 64U) % bloom_size];
        uint64_t mask = (1ULL << (h % 64U)) | (1ULL << ((h >> bloom_shift) % 64U));
        if ((word & mask) != mask) return NULL;

        uint32_t* buckets = (uint32_t*)(bloom + bloom_size);
        uint32_t* chains  = buckets + nbuckets;

        uint32_t idx = buckets[h % nbuckets];
        if (idx < symoffset) return NULL;

        for (;;) {
            uint32_t ch = chains[idx - symoffset];
            if (((ch ^ h) & ~1U) == 0) {
                Elf64_Sym* sym = &obj->dynsym[idx];
                if (elf_sym_is_defined(sym) &&
                    elf_loader_strcmp(obj->dynstr + sym->st_name, name) == 0) {
                    return sym;
                }
            }
            if (ch & 1U) break;
            idx++;
        }
        return NULL;
    }

    /* Fast path 2: SysV DT_HASH */
    if (obj->hash) {
        uint32_t nbucket = obj->hash[0];
        uint32_t nchain  = obj->hash[1];
        if (nbucket == 0) return NULL;

        uint32_t* buckets = obj->hash + 2;
        uint32_t* chains  = buckets + nbucket;

        uint32_t h = elf_sysv_hash(name);
        for (uint32_t idx = buckets[h % nbucket]; idx != 0 && idx < nchain; idx = chains[idx]) {
            Elf64_Sym* sym = &obj->dynsym[idx];
            if (elf_sym_is_defined(sym) &&
                elf_loader_strcmp(obj->dynstr + sym->st_name, name) == 0) {
                return sym;
            }
        }
        return NULL;
    }

    /* Slow fallback: linear scan */
    for (uint64_t i = 0; i < obj->dynsym_count; i++) {
        Elf64_Sym* sym = &obj->dynsym[i];
        if (elf_sym_is_defined(sym) &&
            elf_loader_strcmp(obj->dynstr + sym->st_name, name) == 0) {
            return sym;
        }
    }
    return NULL;
}

static Elf64_Sym* find_recursive_weak(elf_loaded_object_t* obj, const char* name,
                                       int skip_obj_ptr_check, elf_loaded_object_t* skip_obj,
                                       elf_loaded_object_t** out_owner,
                                       Elf64_Sym** weak_sym, elf_loaded_object_t** weak_owner,
                                       int depth) {
    if (depth > 16 || !obj) return NULL;

    if (!skip_obj_ptr_check || obj != skip_obj) {
        Elf64_Sym* sym = elf_loader_find_symbol_in_object(obj, name);
        if (sym) {
            if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                if (!*weak_sym) {
                    *weak_sym = sym;
                    *weak_owner = obj;
                }
            } else {
                *out_owner = obj;
                return sym;
            }
        }
    }

    for (uint32_t i = 0; i < obj->needed_count; i++) {
        Elf64_Sym* found = find_recursive_weak(obj->needed[i], name, skip_obj_ptr_check, skip_obj,
                                                out_owner, weak_sym, weak_owner, depth + 1);
        if (found) return found;
    }

    return NULL;
}

Elf64_Sym* elf_loader_find_symbol_recursive(elf_loaded_object_t* obj, const char* name,
                                             elf_loaded_object_t** found_in, int depth) {
    Elf64_Sym* weak_sym = NULL;
    elf_loaded_object_t* weak_owner = NULL;
    Elf64_Sym* strong = find_recursive_weak(obj, name, 0, NULL, found_in, &weak_sym, &weak_owner, depth);
    if (strong) return strong;
    if (weak_sym) {
        *found_in = weak_owner;
        return weak_sym;
    }
    return NULL;
}

Elf64_Sym* elf_loader_resolve_symbol(elf_loaded_object_t* obj, const char* name,
                                      const elf_reloc_ctx_t* ctx, int skip_self,
                                      elf_loaded_object_t** out_owner) {
    Elf64_Sym* weak_sym = NULL;
    elf_loaded_object_t* weak_owner = NULL;

    /* 1. DT_SYMBOLIC: check defining object itself first. */
    if (!skip_self && obj && obj->is_symbolic) {
        Elf64_Sym* sym = elf_loader_find_symbol_in_object(obj, name);
        if (sym) {
            if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                weak_sym = sym;
                weak_owner = obj;
            } else {
                *out_owner = obj;
                return sym;
            }
        }
    }

    /* 2. Global scope in load order (main -> startup DSOs -> RTLD_GLOBAL DSOs). */
    if (ctx && ctx->global_scope) {
        for (uint32_t i = 0; i < ctx->global_scope_count; i++) {
            elf_loaded_object_t* cand = ctx->global_scope[i];
            if (!cand) continue;
            if (skip_self && cand == obj) continue;

            Elf64_Sym* sym = elf_loader_find_symbol_in_object(cand, name);
            if (sym) {
                if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                    if (!weak_sym) {
                        weak_sym = sym;
                        weak_owner = cand;
                    }
                } else {
                    *out_owner = cand;
                    return sym;
                }
            }
        }
    }

    /* 3. Local dependency tree of obj (covers RTLD_LOCAL dlopen() chains). */
    if (obj) {
        Elf64_Sym* strong = find_recursive_weak(obj, name, skip_self, obj,
                                                 out_owner, &weak_sym, &weak_owner, 0);
        if (strong) return strong;
    }

    /* 4. Return first weak definition if no strong one existed. */
    if (weak_sym) {
        *out_owner = weak_owner;
        return weak_sym;
    }

    return NULL;
}

uint64_t elf_loader_symbol_address(const elf_loaded_object_t* owner, const Elf64_Sym* sym) {
    if (!sym) return 0;
    uint64_t addr = (sym->st_shndx == SHN_ABS) ? sym->st_value : (sym->st_value + owner->load_bias);
    if (ELF64_ST_TYPE(sym->st_info) == STT_GNU_IFUNC) {
        addr = ((uint64_t (*)(void))addr)();
    }
    return addr;
}

void elf_loader_apply_relr(elf_loaded_object_t* obj, uint64_t relr_addr, uint64_t relr_size) {
    if (!obj || !relr_addr || !relr_size) return;

    const uint64_t* relr = (const uint64_t*)relr_addr;
    uint64_t count = relr_size / sizeof(uint64_t);
    uint64_t* where = NULL;

    for (uint64_t i = 0; i < count; i++) {
        uint64_t entry = relr[i];
        if ((entry & 1ULL) == 0) {
            where = (uint64_t*)(obj->load_bias + entry);
            *where++ += obj->load_bias;
        } else {
            uint64_t bit = 0;
            while ((entry >>= 1) != 0) {
                if (entry & 1ULL) {
                    where[bit] += obj->load_bias;
                }
                bit++;
            }
            where += 63;
        }
    }
}

void elf_loader_apply_relocations_scoped(elf_loaded_object_t* obj, uint64_t rela_addr,
                                          uint64_t rela_size, uint64_t rela_ent,
                                          const elf_reloc_ctx_t* ctx) {
    if (!obj || !rela_addr || !rela_size || !rela_ent) return;

    uint64_t count = rela_size / rela_ent;

    for (uint64_t i = 0; i < count; i++) {
        const Elf64_Rela* r = (const Elf64_Rela*)(rela_addr + i * rela_ent);
        uint32_t type = (uint32_t)ELF64_R_TYPE(r->r_info);
        uint64_t sym_idx = ELF64_R_SYM(r->r_info);
        uint64_t target_addr = r->r_offset + obj->load_bias;
        uint64_t* target = (uint64_t*)target_addr;

        switch (type) {
            case R_X86_64_NONE:
                break;

            case R_X86_64_RELATIVE:
            case R_X86_64_RELATIVE64:
                *target = obj->load_bias + (uint64_t)r->r_addend;
                break;

            case R_X86_64_IRELATIVE: {
                uint64_t (*resolver)(void) = (uint64_t (*)(void))(obj->load_bias + (uint64_t)r->r_addend);
                *target = resolver();
                break;
            }

            case R_X86_64_TPOFF64: {
                if (sym_idx == 0) {
                    *target = (uint64_t)(obj->tls_tp_offset + r->r_addend);
                } else if (obj->dynsym && obj->dynstr) {
                    const Elf64_Sym* sym = &obj->dynsym[sym_idx];
                    const Elf64_Sym* def = sym;
                    elf_loaded_object_t* owner = obj;

                    if (ELF64_ST_BIND(sym->st_info) != STB_LOCAL) {
                        const char* sym_name = obj->dynstr + sym->st_name;
                        elf_loaded_object_t* resolved_owner = NULL;
                        Elf64_Sym* found = elf_loader_resolve_symbol(obj, sym_name, ctx, 0, &resolved_owner);
                        if (found) {
                            def = found;
                            owner = resolved_owner;
                        }
                    }
                    *target = (uint64_t)(owner->tls_tp_offset + (int64_t)def->st_value + r->r_addend);
                }
                break;
            }

            case R_X86_64_DTPMOD64: {
                if (sym_idx == 0) {
                    *target = obj->tls_modid;
                } else if (obj->dynsym && obj->dynstr) {
                    const Elf64_Sym* sym = &obj->dynsym[sym_idx];
                    elf_loaded_object_t* owner = obj;

                    if (ELF64_ST_BIND(sym->st_info) != STB_LOCAL) {
                        const char* sym_name = obj->dynstr + sym->st_name;
                        elf_loaded_object_t* resolved_owner = NULL;
                        Elf64_Sym* found = elf_loader_resolve_symbol(obj, sym_name, ctx, 0, &resolved_owner);
                        if (found) {
                            owner = resolved_owner;
                        }
                    }
                    *target = owner->tls_modid;
                }
                break;
            }

            case R_X86_64_DTPOFF64: {
                if (sym_idx == 0) {
                    *target = (uint64_t)r->r_addend;
                } else if (obj->dynsym && obj->dynstr) {
                    const Elf64_Sym* sym = &obj->dynsym[sym_idx];
                    const Elf64_Sym* def = sym;

                    if (ELF64_ST_BIND(sym->st_info) != STB_LOCAL) {
                        const char* sym_name = obj->dynstr + sym->st_name;
                        elf_loaded_object_t* resolved_owner = NULL;
                        Elf64_Sym* found = elf_loader_resolve_symbol(obj, sym_name, ctx, 0, &resolved_owner);
                        if (found) {
                            def = found;
                        }
                    }
                    *target = def->st_value + (uint64_t)r->r_addend;
                }
                break;
            }

            case R_X86_64_COPY: {
                if (!obj->dynsym || !obj->dynstr || sym_idx == 0) break;
                const Elf64_Sym* sym = &obj->dynsym[sym_idx];
                const char* sym_name = obj->dynstr + sym->st_name;
                elf_loaded_object_t* owner = NULL;
                Elf64_Sym* found = elf_loader_resolve_symbol(obj, sym_name, ctx, /*skip_self=*/1, &owner);
                if (found && sym->st_size > 0) {
                    uint64_t src_addr = elf_loader_symbol_address(owner, found);
                    memcpy((void*)target_addr, (const void*)src_addr, (size_t)sym->st_size);
                }
                break;
            }

            case R_X86_64_GLOB_DAT:
            case R_X86_64_JUMP_SLOT:
            case R_X86_64_64:
            case R_X86_64_PC32:
            case R_X86_64_PC64:
            case R_X86_64_32:
            case R_X86_64_32S: {
                if (!obj->dynsym || !obj->dynstr || sym_idx == 0) {
                    if (type == R_X86_64_GLOB_DAT || type == R_X86_64_JUMP_SLOT || type == R_X86_64_64) {
                        *target = 0;
                    }
                    break;
                }

                const Elf64_Sym* sym = &obj->dynsym[sym_idx];
                uint64_t resolved = 0;

                if (ELF64_ST_BIND(sym->st_info) == STB_LOCAL && sym->st_shndx != SHN_UNDEF) {
                    resolved = elf_loader_symbol_address(obj, sym);
                } else {
                    const char* sym_name = obj->dynstr + sym->st_name;
                    elf_loaded_object_t* owner = NULL;
                    Elf64_Sym* found = elf_loader_resolve_symbol(obj, sym_name, ctx, 0, &owner);
                    if (found) {
                        resolved = elf_loader_symbol_address(owner, found);
                    } else if (ctx && ctx->fallback_resolver) {
                        uint64_t fb = 0;
                        if (ctx->fallback_resolver(sym_name, &fb, ctx->fallback_user)) {
                            resolved = fb;
                        }
                    } else if (sym->st_shndx != SHN_UNDEF) {
                        resolved = elf_loader_symbol_address(obj, sym);
                    }
                }

                switch (type) {
                    case R_X86_64_GLOB_DAT:
                    case R_X86_64_JUMP_SLOT:
                        *target = resolved;
                        break;
                    case R_X86_64_64:
                        *target = resolved + (uint64_t)r->r_addend;
                        break;
                    case R_X86_64_PC64:
                        *target = resolved + (uint64_t)r->r_addend - target_addr;
                        break;
                    case R_X86_64_PC32:
                        *(uint32_t*)target_addr = (uint32_t)(resolved + (uint64_t)r->r_addend - target_addr);
                        break;
                    case R_X86_64_32:
                        *(uint32_t*)target_addr = (uint32_t)(resolved + (uint64_t)r->r_addend);
                        break;
                    case R_X86_64_32S:
                        *(int32_t*)target_addr = (int32_t)(int64_t)(resolved + (uint64_t)r->r_addend);
                        break;
                    default:
                        break;
                }
                break;
            }

            default:
                break;
        }
    }
}

void elf_loader_apply_relocations(elf_loaded_object_t* obj, uint64_t rela_addr,
                                   uint64_t rela_size, uint64_t rela_ent) {
    elf_reloc_ctx_t empty_ctx = { NULL, 0, NULL, NULL };
    elf_loader_apply_relocations_scoped(obj, rela_addr, rela_size, rela_ent, &empty_ctx);
}

int elf_loader_contains_addr(const elf_loaded_object_t* obj, uint64_t addr) {
    if (!obj) return 0;
    if (obj->phdrs && obj->phnum > 0) {
        for (uint16_t i = 0; i < obj->phnum; i++) {
            const Elf64_Phdr* ph = &obj->phdrs[i];
            if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
            uint64_t start = ph->p_vaddr + obj->load_bias;
            uint64_t end = start + ph->p_memsz;
            if (addr >= start && addr < end) return 1;
        }
        return 0;
    }
    if (obj->map_size > 0 && addr >= obj->map_base && addr < obj->map_base + obj->map_size) {
        return 1;
    }
    return 0;
}

int elf_loader_find_nearest_symbol(const elf_loaded_object_t* obj, uint64_t addr,
                                    const char** out_name, uint64_t* out_saddr) {
    if (!obj || !obj->dynsym || !obj->dynstr || obj->dynsym_count == 0) return 0;

    const char* best_name = NULL;
    uint64_t best_addr = 0;

    for (uint64_t i = 0; i < obj->dynsym_count; i++) {
        const Elf64_Sym* sym = &obj->dynsym[i];
        if (!elf_sym_is_defined(sym)) continue;
        unsigned char st_type = ELF64_ST_TYPE(sym->st_info);
        if (st_type == STT_TLS || st_type == STT_FILE || st_type == STT_SECTION) continue;

        uint64_t saddr = (sym->st_shndx == SHN_ABS) ? sym->st_value : (sym->st_value + obj->load_bias);
        if (saddr > addr) continue;
        if (sym->st_size > 0 && addr >= saddr + sym->st_size) continue;

        if (!best_name || saddr > best_addr) {
            best_addr = saddr;
            best_name = obj->dynstr + sym->st_name;
        }
    }

    if (!best_name) return 0;
    if (out_name) *out_name = best_name;
    if (out_saddr) *out_saddr = best_addr;
    return 1;
}

void elf_loader_run_init_functions(elf_loaded_object_t* obj) {
    if (!obj || obj->init_done) return;
    obj->init_done = 1;

    if (obj->init_fn) {
        ((void (*)(void))obj->init_fn)();
    }
    for (uint64_t i = 0; i < obj->init_array_count; i++) {
        void* fn = obj->init_array[i];
        if (fn && (uintptr_t)fn != (uintptr_t)-1) {
            ((void (*)(void))fn)();
        }
    }
}

void elf_loader_run_fini_functions(elf_loaded_object_t* obj) {
    if (!obj || obj->fini_done || !obj->init_done) return;
    obj->fini_done = 1;

    for (uint64_t i = obj->fini_array_count; i > 0; i--) {
        void* fn = obj->fini_array[i - 1];
        if (fn && (uintptr_t)fn != (uintptr_t)-1) {
            ((void (*)(void))fn)();
        }
    }
    if (obj->fini_fn) {
        ((void (*)(void))obj->fini_fn)();
    }
}
