// vm.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 13.05.26.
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

#include <filesystem/devfs.h>
#include <filesystem/vfs_handle.h>
#include <filesystem/vfs_node.h>
#include <klib/string.h>
#include <realm/address_space.h>
#include <uapi/vespera/handles.h>
#include <units/unit.h>
#include <vespera/devices/char_device.h>
#include <vespera/mm/file_backing.h>
#include <vespera/mm/memory.h>
#include <vespera/mm/shm.h>
#include <vespera/mm/vm.h>
#include <vespera/realm/handles.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/realm/realm_types.h>
#include <vespera/realm/user_stack_allocator.h>
#include <vespera/sys/mman.h>
#include <vespera_errno.h>

#include "vespera/mm/dmabuf.h"

namespace kernel::vm {
    namespace {
        constexpr uptr MMAP_BASE = 0x0000'6000'0000'0000ULL;
        // Automatic mmap placement stays strictly below the user stack region.
        constexpr uptr MMAP_ALLOC_END = UserStackAllocator::REGION_BASE;
        // All VMA operations (mmap/mprotect/munmap/page-fault) stay strictly below
        // the global shared read-only trampoline page at TRAMPOLINE_VADDR, while
        // still permitting UnitManager's user stacks in [REGION_BASE, REGION_TOP).
        constexpr uptr MMAP_END = kernel::realm::TRAMPOLINE_VADDR;
        constexpr uptr USER_VA_END = 0x0000'7FFF'FF00'0000ULL;
        constexpr uptr USER_HEAP_MAX = MMAP_BASE;
        constexpr u64 VALID_PROT_MASK = PROT_READ | PROT_WRITE | PROT_EXEC;

        [[nodiscard]] bool overlaps_reserved_user_range(const uptr start, const usize len) {
            if (len == 0 || start > USER_VA_END || len > USER_VA_END - start) {
                return true;
            }
            const uptr end = start + len;
            const uptr tramp_start = kernel::realm::TRAMPOLINE_VADDR;
            const uptr tramp_end = tramp_start + kernel::memory::PAGE_SIZE;
            return (start < tramp_end && end > tramp_start);
        }

        uptr find_free_range(kernel::realm::AddressSpace* as, const usize length) {
            uptr current = MMAP_BASE;
            for (const kernel::units::VmArea* v = as->vma_list().head(); v; v = v->next) {
                const uptr v_start = v->start;
                const uptr v_end =
                    (v->start + v->length + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
                if (v_end <= current) continue;
                if (current + length <= v_start) {
                    return current;
                }
                current = v_end;
                if (current > MMAP_ALLOC_END || length > MMAP_ALLOC_END - current) {
                    return 0;
                }
            }
            return (current <= MMAP_ALLOC_END && length <= MMAP_ALLOC_END - current) ? current : 0;
        }

        kernel::realm::AddressSpace* as_for(const Unit* u) {
            return u ? kernel::realm::address_space(u->parent) : nullptr;
        }

        [[nodiscard]] u64 prot_to_pt_flags(const u64 prot) {
            u64 pt_flags = (1ULL << PtFlag::UserSuper);
            if (prot & PROT_WRITE) {
                pt_flags |= (1ULL << PtFlag::ReadWrite);
            }
            if (!(prot & PROT_EXEC)) {
                pt_flags |= (1ULL << PtFlag::NX);
            }
            return pt_flags;
        }

        struct DroppedBackings {
            static constexpr usize MAX_DROPPED = 128;
            VmBackingObject* items[MAX_DROPPED]{};
            usize count{0};

            void push(VmBackingObject* obj) {
                if (!obj) {
                    return;
                }
                if (count < MAX_DROPPED) {
                    items[count++] = obj;
                }
            }

            void release_all() {
                for (usize i = 0; i < count; ++i) {
                    items[i]->remove_mapping();
                    items[i] = nullptr;
                }
                count = 0;
            }
        };

        i64 munmap_locked(
            kernel::realm::AddressSpace* as,
            const uptr base,
            const uptr end,
            TlbShootdownBatch& batch,
            DroppedBackings& dropped
        ) {
            PageTableManager* ptm = as->page_table();

            kernel::units::VmArea* split_tail = nullptr;
            kernel::units::VmArea* vma_to_split = nullptr;

            // Pass 1: Falls eine VMA [base, end) komplett umschließt, Split-Knoten vorab allokieren
            for (kernel::units::VmArea* vma = as->vma_list().head(); vma; vma = vma->next) {
                if (vma->start >= base) break;
                const uptr vma_end = vma->start + vma->length;
                if (vma_end > end) {
                    split_tail = new kernel::units::VmArea{};
                    if (!split_tail) {
                        return -ENOMEM;
                    }
                    vma_to_split = vma;
                    break;
                }
            }

            kernel::units::VmArea* vma = as->vma_list().head();
            while (vma) {
                if (vma->start >= end) break;
                kernel::units::VmArea* const next_vma = vma->next;
                const uptr vma_end = vma->start + vma->length;

                if (vma_end <= base) {
                    vma = next_vma;
                    continue;
                }

                const uptr unmap_start = (vma->start > base) ? vma->start : base;
                const uptr unmap_end = (vma_end < end) ? vma_end : end;

                ptm->unmap_range_batched(
                    unmap_start, unmap_end, vma->owns_pages || ((vma->flags & MAP_ANONYMOUS) != 0), batch
                );

                if (vma->start >= base && vma_end <= end) {
                    if (!(vma->flags & MAP_ANONYMOUS) && vma->backing_obj) {
                        dropped.push(vma->backing_obj);
                    }
                    as->vma_list().remove(vma->start, vma->length);
                } else if (vma == vma_to_split) {
                    split_tail->start = end;
                    split_tail->length = vma_end - end;
                    split_tail->prot = vma->prot;
                    split_tail->max_prot = vma->max_prot;
                    split_tail->flags = vma->flags;
                    split_tail->file_off = vma->file_off + (end - vma->start);
                    split_tail->handle = vma->handle;
                    split_tail->backing_obj = vma->backing_obj;
                    split_tail->owns_pages = vma->owns_pages;

                    if (!(vma->flags & MAP_ANONYMOUS) && vma->backing_obj) {
                        vma->backing_obj->add_mapping();
                    }

                    as->vma_list().add(split_tail);
                    vma->length = base - vma->start;
                } else if (vma->start >= base) {
                    const usize diff = end - vma->start;
                    vma->length = vma_end - end;
                    vma->start = end;
                    vma->file_off += diff;
                } else {
                    vma->length = base - vma->start;
                }

                vma = next_vma;
            }

            return 0;
        }
    } // namespace

    i64 mmap(Unit* u, uptr addr, usize length, const u64 prot, const u64 flags, const u64 handle, const u64 offset) {
        if (length == 0) return -EINVAL;
        if (!u || !u->is_user) return -EACCES;
        if ((prot & ~VALID_PROT_MASK) != 0) return -EINVAL;
        if ((flags & MAP_SHARED) && (flags & MAP_PRIVATE)) return -EINVAL;

        const usize aligned_len = (length + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
        if (aligned_len == 0 || aligned_len > MMAP_END) return -EINVAL;

        if (flags & MAP_FIXED) {
            if (addr < kernel::memory::PAGE_SIZE || (addr & (kernel::memory::PAGE_SIZE - 1)) != 0) return -EINVAL;
            if (addr > MMAP_END || aligned_len > MMAP_END - addr || overlaps_reserved_user_range(addr, aligned_len)) {
                return -EINVAL;
            }
        } else if (addr != 0) {
            addr = addr & ~(kernel::memory::PAGE_SIZE - 1);
            if (addr < kernel::memory::PAGE_SIZE || addr > MMAP_END || aligned_len > MMAP_END - addr ||
                overlaps_reserved_user_range(addr, aligned_len)) {
                addr = 0;
            }
        }

        length = aligned_len;
        const usize npages = length / kernel::memory::PAGE_SIZE;

        auto* as = as_for(u);
        PageTableManager* ptm = as->page_table();

        kernel::vm::VmBackingObject* backing_obj = nullptr;
        u64 hdl_type = 0;
        u64 max_prot = VALID_PROT_MASK;

        if (!(flags & MAP_ANONYMOUS)) {
            auto ref_res = kernel::realm::handles::acquire(u->parent, handle);
            if (ref_res.is_err()) return -EBADH;
            const auto& ref = ref_res.unwrap();
            hdl_type = ref.type();
            const capability_set caps = ref.capabilities();

            if (hdl_type == HANDLE_TYPE_FILE && !(caps & CAP_READ)) {
                return -EACCES;
            }
            if ((prot & (PROT_READ | PROT_EXEC)) && !(caps & CAP_READ)) {
                return -EACCES;
            }
            if (flags & MAP_SHARED) {
                if ((prot & PROT_WRITE) && !(caps & CAP_WRITE)) {
                    return -EACCES;
                }
                if (!(caps & CAP_WRITE)) {
                    max_prot &= ~static_cast<u64>(PROT_WRITE);
                }
            }

            if (hdl_type == HANDLE_TYPE_SHM) {
                backing_obj = ref.resource_as<ShmObject>();
            } else if (hdl_type == HANDLE_TYPE_FILE) {
                const auto* vfs_handle = ref.resource_as<VfsHandle>();
                if (!vfs_handle || !vfs_handle->node) return -EBADH;
                backing_obj = FileBackingObject::get_or_create(vfs_handle->node);
            } else if (hdl_type == HANDLE_TYPE_DEVICE) {
                const auto* vfs_handle = ref.resource_as<VfsHandle>();
                if (!vfs_handle || !vfs_handle->node) return -EBADH;

                CharFile* cf = DevFs::get_char_file(vfs_handle->context);
                const auto* entry = static_cast<DevfsEntry*>(vfs_handle->node->internal_data);
                if (!cf || !entry || !entry->device || !entry->device->chardev) return -EBADH;

                backing_obj = entry->device->chardev->get_backing_object(cf, offset);
            } else if (hdl_type == HANDLE_TYPE_DMABUF) {
                backing_obj = ref.resource_as<DmaBuf>();
            } else {
                return -EBADH;
            }

            if (!backing_obj) return -EBADH;

            backing_obj->add_mapping();

            const usize backing_size = backing_obj->get_size();
            const usize backing_page_aligned_size = (backing_size + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);

            if (hdl_type == HANDLE_TYPE_DEVICE) {
                if (length > backing_page_aligned_size) {
                    backing_obj->remove_mapping();
                    return -EINVAL;
                }
            } else if (offset > backing_page_aligned_size || length > backing_page_aligned_size - offset) {
                backing_obj->remove_mapping();
                return -EINVAL;
            }
        }

        auto* area = new kernel::units::VmArea{};
        if (!area) {
            if (backing_obj) backing_obj->remove_mapping();
            return -ENOMEM;
        }

        TlbShootdownBatch batch(as->pml4_phys());
        DroppedBackings dropped{};
        uptr base = 0;

        {
            SpinlockGuardIrq guard(as->vm_lock());

            if (addr != 0) {
                if (flags & MAP_FIXED) {
                    base = addr;
                    if (const i64 err = munmap_locked(as, base, base + length, batch, dropped); err < 0) {
                        delete area;
                        if (backing_obj) {
                            backing_obj->remove_mapping();
                        }
                        return err;
                    }
                } else {
                    bool addr_free = true;
                    for (const kernel::units::VmArea* v = as->vma_list().head(); v; v = v->next) {
                        if (v->start >= addr + length) break;
                        const uptr v_end =
                            (v->start + v->length + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
                        if (v_end > addr && v->start < addr + length) {
                            addr_free = false;
                            break;
                        }
                    }
                    base = addr_free ? addr : find_free_range(as, length);
                }
            } else {
                base = find_free_range(as, length);
            }

            if (base == 0) {
                delete area;
                if (backing_obj) {
                    backing_obj->remove_mapping();
                }
                return -ENOMEM;
            }

            const bool eager = (backing_obj && (hdl_type == HANDLE_TYPE_DEVICE || hdl_type == HANDLE_TYPE_DMABUF));

            if (eager) {
                const CacheMode cache_mode = backing_obj->get_cache_mode();
                const usize page_offset = (hdl_type == HANDLE_TYPE_DEVICE) ? 0 : offset;

                for (usize i = 0; i < npages; i++) {
                    const phys_addr_t phys = backing_obj->get_page(page_offset + i * kernel::memory::PAGE_SIZE);
                    if (phys_null(phys)) {
                        for (usize j = 0; j < i; j++) {
                            (void)ptm->unmap_memory_batched(virt_from_raw(base + j * kernel::memory::PAGE_SIZE), batch);
                        }
                        delete area;
                        backing_obj->remove_mapping();
                        return -ENOMEM;
                    }
                    const u64 pt_flags = prot_to_pt_flags(prot);
                    ptm->map_memory(
                        virt_from_raw(base + i * kernel::memory::PAGE_SIZE), phys, pt_flags, cache_mode, prot != PROT_NONE, &batch
                    );
                }
            }

            const bool is_anon = (flags & MAP_ANONYMOUS) != 0;
            const bool private_backing_copy = (!is_anon && backing_obj != nullptr && !eager && !(flags & MAP_SHARED));

            area->start = base;
            area->length = length;
            area->prot = prot;
            area->max_prot = max_prot;
            area->flags = flags;
            area->file_off = offset;
            area->handle = handle;
            area->backing_obj = backing_obj;
            area->owns_pages = is_anon || private_backing_copy;
            as->vma_list().add(area);
        }

        batch.flush();
        dropped.release_all();
        return static_cast<i64>(base);
    }

    i64 brk(Unit* u, const uptr addr) {
        if (!u || !u->is_user) {
            return -EACCES;
        }

        auto* as = as_for(u);
        TlbShootdownBatch batch(as->pml4_phys());
        DroppedBackings dropped{};

        {
            SpinlockGuardIrq guard(as->vm_lock());

            if (as->heap_start() == 0) {
                return -EINVAL;
            }
            if (addr == 0) {
                return static_cast<i64>(as->heap_end());
            }
            if (addr < as->heap_start()) {
                return static_cast<i64>(as->heap_end());
            }
            if (addr > USER_HEAP_MAX) {
                return -ENOMEM;
            }
            if (addr == as->heap_end()) {
                return static_cast<i64>(addr);
            }

            if (addr > as->heap_end()) {
                const uptr aligned_end = (addr + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
                if (aligned_end < addr || aligned_end > USER_HEAP_MAX) {
                    return -ENOMEM;
                }
                const uptr heap_base = as->heap_start();

                kernel::units::VmArea* heap_vma = nullptr;
                for (auto* v = as->vma_list().head(); v; v = v->next) {
                    if (v->start == heap_base) {
                        heap_vma = v;
                        break;
                    }
                }

                const uptr grow_start = heap_vma ? (heap_vma->start + heap_vma->length) : heap_base;
                for (const auto* v = as->vma_list().head(); v; v = v->next) {
                    if (v == heap_vma) continue;
                    const uptr v_end =
                        (v->start + v->length + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
                    if (v_end > grow_start && v->start < aligned_end) {
                        return -ENOMEM;
                    }
                }

                if (heap_vma) {
                    if (aligned_end > grow_start) {
                        heap_vma->length = aligned_end - heap_base;
                    }
                } else {
                    auto* new_vma = new kernel::units::VmArea{};
                    if (!new_vma) {
                        return -ENOMEM;
                    }
                    new_vma->start = heap_base;
                    new_vma->length = aligned_end - heap_base;
                    new_vma->prot = PROT_READ | PROT_WRITE;
                    new_vma->flags = MAP_ANONYMOUS | MAP_PRIVATE;
                    new_vma->file_off = 0;
                    new_vma->handle = 0;
                    new_vma->backing_obj = nullptr;
                    new_vma->owns_pages = true;
                    as->vma_list().add(new_vma);
                }
            } else {
                const uptr start = (addr + kernel::memory::PAGE_MASK) & ~static_cast<uptr>(kernel::memory::PAGE_MASK);
                const uptr end = (as->heap_end() + kernel::memory::PAGE_MASK) & ~static_cast<uptr>(kernel::memory::PAGE_MASK);

                if (start < end) {
                    if (const i64 err = munmap_locked(as, start, end, batch, dropped); err < 0) {
                        return err;
                    }
                }
            }

            as->set_heap_end(addr);
        }

        batch.flush();
        dropped.release_all();
        return static_cast<i64>(addr);
    }

    i64 munmap(Unit* u, const uptr addr, usize length) {
        if (!u || !u->is_user) {
            return -EACCES;
        }
        if (length == 0) {
            return -EINVAL;
        }

        const uptr base = addr & ~(kernel::memory::PAGE_SIZE - 1);
        const usize len = (length + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
        if (len == 0 || base > MMAP_END || len > MMAP_END - base || overlaps_reserved_user_range(base, len)) {
            return -EINVAL;
        }

        auto* as = as_for(u);
        const uptr end = base + len;

        TlbShootdownBatch batch(as->pml4_phys());
        DroppedBackings dropped{};
        i64 err = 0;
        {
            SpinlockGuardIrq guard(as->vm_lock());
            err = munmap_locked(as, base, end, batch, dropped);
        }
        batch.flush();
        dropped.release_all();
        return err;
    }

    i64 mprotect(Unit* u, const uptr addr, usize length, const u64 prot) {
        if (!u || !u->is_user) {
            return -EACCES;
        }
        if (length == 0 || (prot & ~VALID_PROT_MASK) != 0) {
            return -EINVAL;
        }

        const uptr base = addr & ~(kernel::memory::PAGE_SIZE - 1);
        const usize offset_in_page = addr - base;
        if (length > (~usize{0} - offset_in_page)) {
            return -EINVAL;
        }
        const usize len = (length + offset_in_page + kernel::memory::PAGE_SIZE - 1) & ~(kernel::memory::PAGE_SIZE - 1);
        if (len == 0 || base > MMAP_END || len > MMAP_END - base || overlaps_reserved_user_range(base, len)) {
            return -EINVAL;
        }
        const uptr end = base + len;

        auto* as = as_for(u);
        TlbShootdownBatch batch(as->pml4_phys());

        {
            SpinlockGuardIrq guard(as->vm_lock());

            PageTableManager* ptm = as->page_table();

            // Pass 1: Ensure full VMA coverage (holes return -ENOMEM) and enforce max_prot
            {
                uptr covered = base;
                while (covered < end) {
                    kernel::units::VmArea* hit = nullptr;
                    for (kernel::units::VmArea* it = as->vma_list().head(); it; it = it->next) {
                        if (it->start <= covered && it->start + it->length > covered) {
                            hit = it;
                            break;
                        }
                    }
                    if (!hit) {
                        return -ENOMEM;
                    }
                    if ((prot & ~hit->max_prot) != 0) {
                        return -EACCES;
                    }
                    covered = hit->start + hit->length;
                }
            }

            kernel::units::VmArea* vma = as->vma_list().head();
            while (vma) {
                kernel::units::VmArea* const next_vma = vma->next;
                const uptr vma_start = vma->start;
                const uptr vma_end = vma->start + vma->length;

                if (vma_start >= end || vma_end <= base) {
                    vma = next_vma;
                    continue;
                }

                const uptr change_start = (vma_start > base) ? vma_start : base;
                const uptr change_end = (vma_end < end) ? vma_end : end;

                const CacheMode cache_mode = vma->backing_obj
                                                 ? vma->backing_obj->get_cache_mode()
                                                 : CacheMode::WriteBack;

                // Remap mapped pages. PROT_NONE clears Present bit to keep phys mapping without access.
                // ignore_present lookup is required to locate existing PROT_NONE pages.
                const bool make_present = (prot != PROT_NONE);
                for (uptr a = change_start; a < change_end; a += kernel::memory::PAGE_SIZE) {
                    const virt_addr_t va = virt_from_raw(a);
                    if (const phys_addr_t phys = ptm->get_physical_address_ignore_present(va); !phys_null(phys)) {
                        const u64 pt_flags = prot_to_pt_flags(prot);
                        ptm->map_memory(va, phys, pt_flags, cache_mode, make_present, &batch);
                    }
                }

                // Create tail VMA [change_end, vma_end) with old prot if needed
                if (change_end < vma_end) {
                    auto* tail = new kernel::units::VmArea{};
                    if (!tail) {
                        return -ENOMEM;
                    }

                    tail->start = change_end;
                    tail->length = vma_end - change_end;
                    tail->prot = vma->prot;
                    tail->max_prot = vma->max_prot;
                    tail->flags = vma->flags;
                    tail->file_off = vma->file_off + (change_end - vma_start);
                    tail->handle = vma->handle;
                    tail->backing_obj = vma->backing_obj;
                    tail->owns_pages = vma->owns_pages;

                    if (!(vma->flags & MAP_ANONYMOUS) && vma->backing_obj) {
                        vma->backing_obj->add_mapping();
                    }

                    as->vma_list().add(tail);
                }

                // Split head: insert middle VMA for new prot and shrink original VMA to leading remainder
                if (change_start > vma_start) {
                    auto* mid = new kernel::units::VmArea{};
                    if (!mid) {
                        return -ENOMEM;
                    }

                    mid->start = change_start;
                    mid->length = change_end - change_start;
                    mid->prot = prot;
                    mid->max_prot = vma->max_prot;
                    mid->flags = vma->flags;
                    mid->file_off = vma->file_off + (change_start - vma_start);
                    mid->handle = vma->handle;
                    mid->backing_obj = vma->backing_obj;
                    mid->owns_pages = vma->owns_pages;

                    if (!(vma->flags & MAP_ANONYMOUS) && vma->backing_obj) {
                        vma->backing_obj->add_mapping();
                    }

                    as->vma_list().add(mid);

                    vma->length = change_start - vma_start;
                } else {
                    // Update VMA in place if no leading split is required
                    vma->length = change_end - vma_start;
                    vma->prot = prot;
                }

                vma = next_vma;
            }
        }

        batch.flush();
        return 0;
    }

bool handle_page_fault(Unit* u, const uptr fault_addr, const u64 error_code) {
        auto* as = as_for(u);
        if (!as) return false;
        if (fault_addr >= MMAP_END) return false;

        constexpr u64 PF_PRESENT = 1ULL << 0;
        constexpr u64 PF_WRITE   = 1ULL << 1;
        constexpr u64 PF_RSVD    = 1ULL << 3;
        constexpr u64 PF_INSTR   = 1ULL << 4;

        if (error_code & PF_RSVD) return false;

        const bool is_present = (error_code & PF_PRESENT) != 0;
        const bool is_write   = (error_code & PF_WRITE) != 0;
        const bool is_exec    = (error_code & PF_INSTR) != 0;

        if (is_present) return false;

        auto access_allowed = [&](const u64 vma_prot) -> bool {
            if (vma_prot == PROT_NONE) return false;
            if (is_write && !(vma_prot & PROT_WRITE)) return false;
            if (is_exec && !(vma_prot & PROT_EXEC)) return false;
            if (!is_write && !is_exec && !(vma_prot & PROT_READ)) return false;
            return true;
        };

        constexpr usize PREFAULT_PAGES = 8;  // 32 KiB fault-around batch

        const uptr page_addr = fault_addr & ~(kernel::memory::PAGE_SIZE - 1);

        u64 flags = 0;
        usize obj_offset = 0;
        VmBackingObject* backing = nullptr;
        bool owns_pages = false;
        usize want_count = 0;

        // 1. Lock-Block: VMA suchen, Berechtigungen prüfen und ungemappte Folge-Seiten zählen
        {
            SpinlockGuardIrq guard(as->vm_lock());
            kernel::units::VmArea* vma = nullptr;
            for (auto* v = as->vma_list().head(); v; v = v->next) {
                if (v->start > fault_addr) break;
                if (fault_addr >= v->start && fault_addr < v->start + v->length) {
                    vma = v;
                    break;
                }
            }
            if (!vma || !access_allowed(vma->prot)) return false;

            const PageTableManager* ptm = as->page_table();
            const uptr vma_end = vma->start + vma->length;

            // If another thread already mapped page_addr before we got here, we're done.
            if (!phys_null(ptm->get_physical_address_ignore_present(virt_from_raw(page_addr)))) {
                return true;
            }

            want_count = 1;
            for (usize i = 1; i < PREFAULT_PAGES; ++i) {
                const uptr next_va = page_addr + i * kernel::memory::PAGE_SIZE;
                if (next_va < page_addr || next_va + kernel::memory::PAGE_SIZE > vma_end) break;
                if (!phys_null(ptm->get_physical_address_ignore_present(virt_from_raw(next_va)))) break;
                ++want_count;
            }

            flags = vma->flags;
            obj_offset = vma->file_off + (page_addr - vma->start);
            backing = vma->backing_obj;
            owns_pages = vma->owns_pages || ((flags & MAP_ANONYMOUS) != 0);

            if (backing) backing->add_mapping();
        }

        phys_addr_t phys_pages[PREFAULT_PAGES]{};
        usize alloc_count = 0;
        auto cache_mode = CacheMode::WriteBack;
        bool allocated_private = false;

        if (flags & MAP_ANONYMOUS) {
            allocated_private = true;
            for (usize i = 0; i < want_count; ++i) {
                const phys_addr_t p = kernel::memory::request_page_phys();
                if (phys_null(p)) break;
                memset(phys_to_virt(p), 0, kernel::memory::PAGE_SIZE);
                phys_pages[alloc_count++] = p;
            }
            if (alloc_count == 0) {
                if (backing) backing->remove_mapping();
                return false;
            }
        } else if (backing && owns_pages) {
            // MAP_PRIVATE backing mapping: copy backing contents into private physical
            // frames so writes never mutate the shared FileBackingObject / ShmObject cache.
            allocated_private = true;
            for (usize i = 0; i < want_count; ++i) {
                const phys_addr_t src_p = backing->get_page(obj_offset + i * kernel::memory::PAGE_SIZE);
                if (phys_null(src_p)) break;
                const phys_addr_t priv_p = kernel::memory::request_page_phys();
                if (phys_null(priv_p)) break;
                memcpy(virt_ptr(phys_to_virt(priv_p)), virt_ptr(phys_to_virt(src_p)), kernel::memory::PAGE_SIZE);
                phys_pages[alloc_count++] = priv_p;
            }
            if (alloc_count == 0) {
                backing->remove_mapping();
                return false;
            }
        } else if (backing) {
            cache_mode = backing->get_cache_mode();
            for (usize i = 0; i < want_count; ++i) {
                const phys_addr_t p = backing->get_page(obj_offset + i * kernel::memory::PAGE_SIZE);
                if (phys_null(p)) break;
                phys_pages[alloc_count++] = p;
            }
            if (alloc_count == 0) {
                backing->remove_mapping();
                return false;
            }
        } else {
            return false;
        }

        bool success = false;
        {
            SpinlockGuardIrq guard(as->vm_lock());

            kernel::units::VmArea* vma = nullptr;
            for (auto* v = as->vma_list().head(); v; v = v->next) {
                if (v->start > fault_addr) break;
                if (fault_addr >= v->start && fault_addr < v->start + v->length) {
                    vma = v;
                    break;
                }
            }

            if (vma && access_allowed(vma->prot)) {
                const bool vma_is_anon = (vma->flags & MAP_ANONYMOUS) != 0;
                const bool same_anon = vma_is_anon == ((flags & MAP_ANONYMOUS) != 0);
                const bool same_owns = (vma->owns_pages || vma_is_anon) == owns_pages;
                const bool same_backing = (vma->backing_obj == backing) &&
                                          (vma_is_anon || (vma->file_off + (page_addr - vma->start) == obj_offset));

                if (!same_anon || !same_owns || !same_backing) {
                    if (allocated_private) {
                        for (usize i = 0; i < alloc_count; ++i) {
                            kernel::memory::free_page_phys(phys_pages[i]);
                        }
                    }
                    success = true;
                } else {
                    const PageTableManager* ptm = as->page_table();
                    const uptr vma_end = vma->start + vma->length;
                    const u64 pt_flags = prot_to_pt_flags(vma->prot);

                    for (usize i = 0; i < alloc_count; ++i) {
                        const uptr va_raw = page_addr + i * kernel::memory::PAGE_SIZE;
                        const bool in_bounds = (i == 0) || (va_raw + kernel::memory::PAGE_SIZE <= vma_end);
                        const virt_addr_t va = virt_from_raw(va_raw);

                        if (in_bounds && phys_null(ptm->get_physical_address_ignore_present(va))) {
                            ptm->map_memory(va, phys_pages[i], pt_flags, cache_mode, true);
                        } else if (allocated_private) {
                            kernel::memory::free_page_phys(phys_pages[i]);
                        }
                    }
                    success = true;
                }
            } else if (allocated_private) {
                for (usize i = 0; i < alloc_count; ++i) {
                    kernel::memory::free_page_phys(phys_pages[i]);
                }
            }
        }

        if (backing) backing->remove_mapping();
        return success;
    }

    bool copy_to_unit_vm(Unit* u, const uptr user_dst, const void* src, const usize len) {
        if (len == 0) {
            return true;
        }
        auto* as = as_for(u);
        if (!u || !u->is_user || !as || !src) {
            return false;
        }
        if (user_dst >= USER_VA_END || len > USER_VA_END - user_dst) {
            return false;
        }

        const PageTableManager* ptm = as->page_table();
        const auto* src_bytes = static_cast<const u8*>(src);

        usize copied = 0;
        while (copied < len) {
            const uptr cur_va = user_dst + copied;
            const uptr page_va = cur_va & ~(kernel::memory::PAGE_SIZE - 1);
            const usize page_off = cur_va & (kernel::memory::PAGE_SIZE - 1);
            usize chunk = kernel::memory::PAGE_SIZE - page_off;
            if (chunk > len - copied) {
                chunk = len - copied;
            }

            phys_addr_t phys = ptm->get_user_physical_address(virt_from_raw(page_va), /*require_write=*/true);
            if (phys_null(phys)) {
                if (ptm->is_mapped(virt_from_raw(page_va))) {
                    return false;
                }
                constexpr u64 PF_WRITE = 1ULL << 1;
                if (!handle_page_fault(u, page_va, PF_WRITE)) {
                    return false;
                }
                phys = ptm->get_user_physical_address(virt_from_raw(page_va), /*require_write=*/true);
                if (phys_null(phys)) {
                    return false;
                }
            }

            auto* dst_hhdm = static_cast<u8*>(virt_ptr(phys_to_virt(phys))) + page_off;
            memcpy(dst_hhdm, src_bytes + copied, chunk);
            copied += chunk;
        }

        return true;
    }

    bool copy_from_unit_vm(Unit* u, void* dst, const uptr user_src, const usize len) {
        if (len == 0) {
            return true;
        }
        auto* as = as_for(u);
        if (!u || !u->is_user || !as || !dst) {
            return false;
        }
        if (user_src >= USER_VA_END || len > USER_VA_END - user_src) {
            return false;
        }

        const PageTableManager* ptm = as->page_table();
        auto* dst_bytes = static_cast<u8*>(dst);

        usize copied = 0;
        while (copied < len) {
            const uptr cur_va = user_src + copied;
            const uptr page_va = cur_va & ~(kernel::memory::PAGE_SIZE - 1);
            const usize page_off = cur_va & (kernel::memory::PAGE_SIZE - 1);
            usize chunk = kernel::memory::PAGE_SIZE - page_off;
            if (chunk > len - copied) {
                chunk = len - copied;
            }

            phys_addr_t phys = ptm->get_user_physical_address(virt_from_raw(page_va), /*require_write=*/false);
            if (phys_null(phys)) {
                if (ptm->is_mapped(virt_from_raw(page_va))) {
                    return false;
                }
                if (!handle_page_fault(u, page_va, 0)) {
                    return false;
                }
                phys = ptm->get_user_physical_address(virt_from_raw(page_va), /*require_write=*/false);
                if (phys_null(phys)) {
                    return false;
                }
            }

            const auto* src_hhdm = static_cast<const u8*>(virt_ptr(phys_to_virt(phys))) + page_off;
            memcpy(dst_bytes + copied, src_hhdm, chunk);
            copied += chunk;
        }

        return true;
    }
} // namespace kernel::vm
