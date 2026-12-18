#include "page_table_manager.h"

#include <arch/x86_64/tlb.h>
#include <klib/string.h>
#include <vespera/cpu/cpu.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/mm/addr.h>
#include <vespera/mm/memory.h>
#include <vespera/sys/user_copy.h>

#include "page_map_indexer.h"

TlbShootdownBatch::TlbShootdownBatch(const phys_addr_t pml4_phys)
    : pml4_phys_(pml4_phys) {
}

TlbShootdownBatch::~TlbShootdownBatch() {
    flush();
}

void TlbShootdownBatch::record_page(const uptr va) {
    const uptr page_va = va & ~(kernel::memory::PAGE_SIZE - 1);
    const uptr page_end = page_va + kernel::memory::PAGE_SIZE;

    if (!has_pages_) {
        range_start_ = page_va;
        range_end_ = page_end;
        has_pages_ = true;
        return;
    }

    if (page_end < page_va) {
        force_full_flush_ = true;
        return;
    }

    if (page_va < range_start_) {
        range_start_ = page_va;
    }
    if (page_end > range_end_) {
        range_end_ = page_end;
    }
}

void TlbShootdownBatch::defer_free(const phys_addr_t phys) {
    if (phys_null(phys)) {
        return;
    }
    if (deferred_count_ < MAX_DEFERRED_FRAMES) {
        deferred_[deferred_count_++] = phys;
        return;
    }
    if (overflow_head_ && overflow_head_->count < DeferredFrameBlock::CAPACITY) {
        overflow_head_->frames[overflow_head_->count++] = phys;
        return;
    }
    const phys_addr_t blk_phys = kernel::memory::request_page_phys();
    if (!phys_null(blk_phys)) {
        auto* blk = static_cast<DeferredFrameBlock*>(virt_ptr(phys_to_virt(blk_phys)));
        blk->next = overflow_head_;
        blk->self_phys = blk_phys;
        blk->count = 1;
        blk->frames[0] = phys;
        overflow_head_ = blk;
        return;
    }
    // Extreme OOM fallback: only flush if interrupts are enabled to avoid
    // calling an SMP TLB shootdown under an IRQ-disabled spinlock.
    constexpr u64 RFLAGS_IF = 1ULL << 9;
    if ((kernel::cpu::read_rflags() & RFLAGS_IF) != 0) {
        flush();
        deferred_[deferred_count_++] = phys;
    }
}

void TlbShootdownBatch::flush() {
    if (has_pages_) {
        if (force_full_flush_ || range_end_ <= range_start_) {
            arch::x86_64::tlb::shootdown_all(pml4_phys_);
        } else {
            const usize page_count = (range_end_ - range_start_) / kernel::memory::PAGE_SIZE;
            arch::x86_64::tlb::shootdown(pml4_phys_, range_start_, page_count);
        }
        has_pages_ = false;
        force_full_flush_ = false;
        range_start_ = 0;
        range_end_ = 0;
    }

    for (usize i = 0; i < deferred_count_; ++i) {
        kernel::memory::free_page_phys(deferred_[i]);
    }
    deferred_count_ = 0;

    DeferredFrameBlock* blk = overflow_head_;
    overflow_head_ = nullptr;
    while (blk) {
        DeferredFrameBlock* const next = blk->next;
        const phys_addr_t self_phys = blk->self_phys;
        const usize count = blk->count;
        for (usize i = 0; i < count; ++i) {
            kernel::memory::free_page_phys(blk->frames[i]);
        }
        kernel::memory::free_page_phys(self_phys);
        blk = next;
    }
}

void PageTableManager::map_range(
    const virt_addr_t virt_start,
    const phys_addr_t phys_start,
    const usize size,
    const u64 flags,
    const CacheMode cache_mode
) const {
    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    TlbShootdownBatch batch(pml4_phys);
    for (usize offset = 0; offset < size; offset += kernel::memory::PAGE_SIZE) {
        map_memory(virt_add(virt_start, offset), phys_add(phys_start, offset), flags, cache_mode, true, &batch);
    }
    batch.flush();
}

void PageTableManager::map_memory(
    const virt_addr_t virt_addr,
    const phys_addr_t phys_addr,
    u64 flags,
    const CacheMode cache_mode,
    const bool present,
    TlbShootdownBatch* batch
) const {
    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    bool was_present = false;

    {
        SpinlockGuard guard(spinlock_);
        const PageMapIndexer indexer(virt_addr);

        const bool allow_user = (virt_raw(virt_addr) <= syscalls::USER_ADDR_MAX);

        auto ensure_table = [&](PageTable* parent, const u16 index, const bool can_be_huge) -> PageTable* {
            PageDirectoryEntry snap{};
            snap.value = __atomic_load_n(&parent->entries[index].value, __ATOMIC_ACQUIRE);

            if (!snap.get_flag(PtFlag::Present)) {
                const phys_addr_t new_phys = kernel::memory::request_page_phys();
                if (phys_null(new_phys)) return nullptr;

                auto* new_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(new_phys)));
                memset(new_virt, 0, kernel::memory::PAGE_SIZE);

                PageDirectoryEntry new_e{};
                new_e.value = 0;
                new_e.set_address(new_phys);
                new_e.set_flag(PtFlag::Present, true);
                new_e.set_flag(PtFlag::ReadWrite, true);
                new_e.set_flag(PtFlag::UserSuper, allow_user);

                __atomic_store_n(&parent->entries[index].value, new_e.value, __ATOMIC_RELEASE);
                return new_virt;
            }

            if (can_be_huge && snap.get_flag(PtFlag::PatOrPs)) {
                return nullptr;
            }

            return static_cast<PageTable*>(virt_ptr(phys_to_virt(snap.get_address())));
        };

        auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

        PageTable* pdp = ensure_table(pml4_virt, indexer.pdp_i, false);
        if (!pdp) return;

        PageTable* pd = ensure_table(pdp, indexer.pd_i, true);
        if (!pd) return;

        PageTable* pt = ensure_table(pd, indexer.pt_i, true);
        if (!pt) return;

        if (present) flags |= (1ULL << PtFlag::Present);

        if (!kernel::cpu::is_nx_enabled()) {
            flags &= ~(1ULL << PtFlag::NX);
        }

        if (static_cast<u32>(cache_mode) & 1) flags |= (1ULL << PtFlag::PWT);
        else flags &= ~(1ULL << PtFlag::PWT);

        if (static_cast<u32>(cache_mode) & 2) flags |= (1ULL << PtFlag::PCD);
        else flags &= ~(1ULL << PtFlag::PCD);

        if (static_cast<u32>(cache_mode) & 4) flags |= (1ULL << PtFlag::PatOrPs);
        else flags &= ~(1ULL << PtFlag::PatOrPs);

        PageDirectoryEntry new_pte{};
        new_pte.set_address(phys_addr);
        for (int bit = 0; bit < 64; ++bit) {
            if (flags & (1ULL << bit))
                new_pte.set_flag(static_cast<PtFlag>(bit), true);
        }

        PageDirectoryEntry old_pte{};
        old_pte.value = __atomic_load_n(&pt->entries[indexer.p_i].value, __ATOMIC_ACQUIRE);
        was_present = old_pte.get_flag(PtFlag::Present);

        __atomic_store_n(&pt->entries[indexer.p_i].value, new_pte.value, __ATOMIC_RELEASE);
    }

    // x86_64 CPUs never cache non-present PTEs in the TLB; only overwriting an
    // already-present mapping (e.g. mprotect, cache-mode change, remap) needs
    // a TLB shootdown.
    if (was_present) {
        const uptr page_va = virt_raw(virt_addr) & ~(kernel::memory::PAGE_SIZE - 1);
        if (batch) {
            batch->record_page(page_va);
        } else {
            arch::x86_64::tlb::shootdown(pml4_phys, page_va, 1);
        }
    }
}

static bool is_table_empty(const PageTable* table) {
    if (!table) return true;

    for (const auto& entry : table->entries) {
        // Check value != 0 rather than Present so non-present PROT_NONE leaf
        // PTEs still keep their enclosing page table alive.
        if (entry.value != 0) {
            return false;
        }
    }
    return true;
}

phys_addr_t PageTableManager::unmap_memory_batched(const virt_addr_t virt_addr, TlbShootdownBatch& batch) const {
    phys_addr_t leaf_phys = make_phys(0);
    bool needs_shootdown = false;
    phys_addr_t freed_tables[3]{};
    usize freed_table_count = 0;

    {
        SpinlockGuard guard(spinlock_);
        const PageMapIndexer indexer(virt_addr);

        const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
        auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

        PageDirectoryEntry& pml4_entry = pml4_virt->entries[indexer.pdp_i];
        if (!pml4_entry.get_flag(PtFlag::Present)) return make_phys(0);

        auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_entry.get_address())));
        PageDirectoryEntry& pdp_entry = pdp->entries[indexer.pd_i];
        if (!pdp_entry.get_flag(PtFlag::Present) || pdp_entry.get_flag(PtFlag::PatOrPs)) return make_phys(0);

        auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pdp_entry.get_address())));
        PageDirectoryEntry& pd_entry = pd->entries[indexer.pt_i];
        if (!pd_entry.get_flag(PtFlag::Present) || pd_entry.get_flag(PtFlag::PatOrPs)) return make_phys(0);

        auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pd_entry.get_address())));
        PageDirectoryEntry& page_entry = pt->entries[indexer.p_i];
        if (page_entry.value == 0) return make_phys(0);

        leaf_phys = page_entry.get_address();
        needs_shootdown = page_entry.get_flag(PtFlag::Present);

        // Clear the leaf PTE atomically before any TLB shootdown.
        __atomic_store_n(&page_entry.value, 0ULL, __ATOMIC_RELEASE);

        // Unlink empty intermediate tables BEFORE freeing them; actual frame
        // release is deferred until after the TLB shootdown completes so no
        // remote CPU's paging-structure cache can reference a recycled frame.
        if (is_table_empty(pt)) {
            freed_tables[freed_table_count++] = pd_entry.get_address();
            __atomic_store_n(&pd_entry.value, 0ULL, __ATOMIC_RELEASE);
            needs_shootdown = true;

            if (is_table_empty(pd)) {
                freed_tables[freed_table_count++] = pdp_entry.get_address();
                __atomic_store_n(&pdp_entry.value, 0ULL, __ATOMIC_RELEASE);

                if (is_table_empty(pdp)) {
                    freed_tables[freed_table_count++] = pml4_entry.get_address();
                    __atomic_store_n(&pml4_entry.value, 0ULL, __ATOMIC_RELEASE);
                }
            }
        }
    }

    if (needs_shootdown)
        batch.record_page(virt_raw(virt_addr));

    for (usize i = 0; i < freed_table_count; ++i) {
        batch.defer_free(freed_tables[i]);
    }

    return leaf_phys;
}

void PageTableManager::unmap_range_batched(
    const uptr start, const uptr end, const bool free_leaf_phys, TlbShootdownBatch& batch
) const {
    if (start >= end) return;

    constexpr uptr PAGE_SZ = kernel::memory::PAGE_SIZE;
    constexpr uptr PT_SPAN = 512ULL * PAGE_SZ;   // 2 MiB
    constexpr uptr PD_SPAN = 512ULL * PT_SPAN;   // 1 GiB
    constexpr uptr PDP_SPAN = 512ULL * PD_SPAN;  // 512 GiB

    const uptr aligned_start = start & ~(PAGE_SZ - 1);
    const uptr aligned_end = (end + PAGE_SZ - 1) & ~(PAGE_SZ - 1);
    if (aligned_start >= aligned_end) return;

    SpinlockGuard guard(spinlock_);

    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    uptr va = aligned_start;
    while (va < aligned_end) {
        const u64 pml4_i = (va >> 39) & 0x1FFULL;
        const uptr pml4_next = (va & ~(PDP_SPAN - 1)) + PDP_SPAN;
        const uptr pml4_limit = (pml4_next > va && pml4_next < aligned_end) ? pml4_next : aligned_end;

        PageDirectoryEntry& pml4_entry = pml4_virt->entries[pml4_i];
        if (!pml4_entry.get_flag(PtFlag::Present)) {
            va = pml4_limit;
            continue;
        }

        const phys_addr_t pdp_phys = pml4_entry.get_address();
        auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pdp_phys)));
        bool pdp_modified = false;

        while (va < pml4_limit) {
            const u64 pdp_i = (va >> 30) & 0x1FFULL;
            const uptr pdp_next = (va & ~(PD_SPAN - 1)) + PD_SPAN;
            const uptr pdp_limit = (pdp_next > va && pdp_next < pml4_limit) ? pdp_next : pml4_limit;

            PageDirectoryEntry& pdp_entry = pdp->entries[pdp_i];
            if (!pdp_entry.get_flag(PtFlag::Present) || pdp_entry.get_flag(PtFlag::PatOrPs)) {
                va = pdp_limit;
                continue;
            }

            const phys_addr_t pd_phys = pdp_entry.get_address();
            auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pd_phys)));
            bool pd_modified = false;

            while (va < pdp_limit) {
                const u64 pd_i = (va >> 21) & 0x1FFULL;
                const uptr pd_next = (va & ~(PT_SPAN - 1)) + PT_SPAN;
                const uptr pd_limit = (pd_next > va && pd_next < pdp_limit) ? pd_next : pdp_limit;

                PageDirectoryEntry& pd_entry = pd->entries[pd_i];
                if (!pd_entry.get_flag(PtFlag::Present) || pd_entry.get_flag(PtFlag::PatOrPs)) {
                    va = pd_limit;
                    continue;
                }

                const phys_addr_t pt_phys = pd_entry.get_address();
                auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pt_phys)));
                bool pt_modified = false;
                const uptr pt_first_va = va;

                while (va < pd_limit) {
                    const u64 pt_i = (va >> 12) & 0x1FFULL;
                    PageDirectoryEntry& pte = pt->entries[pt_i];
                    if (pte.value != 0) {
                        const phys_addr_t leaf_phys = pte.get_address();
                        const bool was_present = pte.get_flag(PtFlag::Present);
                        __atomic_store_n(&pte.value, 0ULL, __ATOMIC_RELEASE);
                        pt_modified = true;

                        if (was_present) {
                            batch.record_page(va);
                        }
                        if (free_leaf_phys && !phys_null(leaf_phys)) {
                            batch.defer_free(leaf_phys);
                        }
                    }
                    va += PAGE_SZ;
                }

                if (pt_modified && is_table_empty(pt)) {
                    __atomic_store_n(&pd_entry.value, 0ULL, __ATOMIC_RELEASE);
                    batch.record_page(pt_first_va);
                    batch.defer_free(pt_phys);
                    pd_modified = true;
                }
            }

            if (pd_modified && is_table_empty(pd)) {
                __atomic_store_n(&pdp_entry.value, 0ULL, __ATOMIC_RELEASE);
                batch.defer_free(pd_phys);
                pdp_modified = true;
            }
        }

        if (pdp_modified && is_table_empty(pdp)) {
            __atomic_store_n(&pml4_entry.value, 0ULL, __ATOMIC_RELEASE);
            batch.defer_free(pdp_phys);
        }
    }
}

void PageTableManager::unmap_range(const virt_addr_t virt_start, const usize size) const {
    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    TlbShootdownBatch batch(pml4_phys);
    unmap_range_batched(virt_raw(virt_start), virt_raw(virt_start) + size, /*free_leaf_phys=*/false, batch);
    batch.flush();
}

void PageTableManager::unmap_memory(const virt_addr_t virt_addr) const {
    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    TlbShootdownBatch batch(pml4_phys);
    unmap_memory_batched(virt_addr, batch);
    batch.flush();
}

bool PageTableManager::is_mapped(const virt_addr_t virt_addr) const {
    SpinlockGuard guard(spinlock_);
    const PageMapIndexer indexer(virt_addr);

    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    const auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    PageDirectoryEntry pde = pml4_virt->entries[indexer.pdp_i];
    if (!pde.get_flag(PtFlag::Present)) return false;

    const auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pdp->entries[indexer.pd_i];
    if (!pde.get_flag(PtFlag::Present)) return false;
    if (pde.get_flag(PtFlag::PatOrPs)) return true;

    const auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pd->entries[indexer.pt_i];
    if (!pde.get_flag(PtFlag::Present)) return false;
    if (pde.get_flag(PtFlag::PatOrPs)) return true;

    const auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pt->entries[indexer.p_i];
    return pde.get_flag(PtFlag::Present);
}

phys_addr_t PageTableManager::get_physical_address(const virt_addr_t virt_addr) const {
    SpinlockGuard guard(spinlock_);
    const PageMapIndexer indexer(virt_addr);

    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    const auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    PageDirectoryEntry pde = pml4_virt->entries[indexer.pdp_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);

    const auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pdp->entries[indexer.pd_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffc0000000ULL) + (virt_raw(virt_addr) & 0x3FFFFFFFULL));
    }

    const auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pd->entries[indexer.pt_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffffe00000ULL) + (virt_raw(virt_addr) & 0x1FFFFFULL));
    }

    const auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pt->entries[indexer.p_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);

    const u64 offset = virt_raw(virt_addr) & kernel::memory::PAGE_MASK;
    return phys_add(pde.get_address(), offset);
}

phys_addr_t PageTableManager::get_user_physical_address(const virt_addr_t virt_addr, const bool require_write) const {
    if (virt_raw(virt_addr) > syscalls::USER_ADDR_MAX) {
        return make_phys(0);
    }

    auto entry_ok = [&](const PageDirectoryEntry& e) -> bool {
        if (!e.get_flag(PtFlag::Present) || !e.get_flag(PtFlag::UserSuper)) {
            return false;
        }
        if (require_write && !e.get_flag(PtFlag::ReadWrite)) {
            return false;
        }
        return true;
    };

    SpinlockGuard guard(spinlock_);
    const PageMapIndexer indexer(virt_addr);

    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    const auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    PageDirectoryEntry pde = pml4_virt->entries[indexer.pdp_i];
    if (!entry_ok(pde)) return make_phys(0);

    const auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pdp->entries[indexer.pd_i];
    if (!entry_ok(pde)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffc0000000ULL) + (virt_raw(virt_addr) & 0x3FFFFFFFULL));
    }

    const auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pd->entries[indexer.pt_i];
    if (!entry_ok(pde)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffffe00000ULL) + (virt_raw(virt_addr) & 0x1FFFFFULL));
    }

    const auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pt->entries[indexer.p_i];
    if (!entry_ok(pde)) return make_phys(0);

    const u64 offset = virt_raw(virt_addr) & kernel::memory::PAGE_MASK;
    return phys_add(pde.get_address(), offset);
}

phys_addr_t PageTableManager::get_physical_address_ignore_present(const virt_addr_t virt_addr) const {
    SpinlockGuard guard(spinlock_);
    const PageMapIndexer indexer(virt_addr);

    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));
    const auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    // Intermediate levels must still be present — if the PDP/PD/PT itself
    // doesn't exist, there is no PTE to read at all, ignore_present or not.
    PageDirectoryEntry pde = pml4_virt->entries[indexer.pdp_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);

    const auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pdp->entries[indexer.pd_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffc0000000ULL) + (virt_raw(virt_addr) & 0x3FFFFFFFULL));
    }

    const auto* pd = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pd->entries[indexer.pt_i];
    if (!pde.get_flag(PtFlag::Present)) return make_phys(0);
    if (pde.get_flag(PtFlag::PatOrPs)) {
        return make_phys((pde.value & 0x000fffffffe00000ULL) + (virt_raw(virt_addr) & 0x1FFFFFULL));
    }

    const auto* pt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pde.get_address())));
    pde = pt->entries[indexer.p_i];
    // Leaf level: deliberately NOT checking Present here. A PTE written by
    // map_memory(..., present=false) (see PROT_NONE in mprotect()) still has
    // its address field populated — only the Present bit is clear. If the
    // leaf address is zero, treat it the same as "not mapped" regardless of
    // the Present bit, since a zero address was never a valid mapping.
    if (phys_null(pde.get_address())) return make_phys(0);

    const u64 offset = virt_raw(virt_addr) & kernel::memory::PAGE_MASK;
    return phys_add(pde.get_address(), offset);
}

void PageTableManager::destroy_userspace() const {
    const phys_addr_t pml4_phys = make_phys(reinterpret_cast<u64>(pml4));

    // Ensure no remote CPU still holds stale TLB / paging-structure entries for
    // this address space before releasing user pages and page-table frames.
    arch::x86_64::tlb::shootdown_all(pml4_phys);

    SpinlockGuard guard(spinlock_);
    auto* pml4_virt = static_cast<PageTable*>(virt_ptr(phys_to_virt(pml4_phys)));

    // only lower half (userspace)
    for (usize i = 0; i < 256; ++i) {
        PageDirectoryEntry& entry = pml4_virt->entries[i];

        if (!entry.get_flag(PtFlag::Present))
            continue;

        auto* pdp = static_cast<PageTable*>(virt_ptr(phys_to_virt(entry.get_address())));

        destroy_level(pdp, 3);

        kernel::memory::free_page_phys(entry.get_address());

        entry.value = 0;
    }

    kernel::memory::free_page_phys(pml4_phys);
}

void PageTableManager::destroy_level(PageTable* table, const int level) const {
    if (!table) return;

    for (auto& entry : table->entries) {
        if (!entry.get_flag(PtFlag::Present))
            continue;


        const phys_addr_t phys = entry.get_address();

        if (level == 1) {
            // PT level -> actual mapped user page
            kernel::memory::free_page_phys(phys);
        } else if (!entry.get_flag(PtFlag::PatOrPs)) {
            auto* next = static_cast<PageTable*>(virt_ptr(phys_to_virt(phys)));

            destroy_level(next, level - 1);

            kernel::memory::free_page_phys(phys);
        }

        entry.value = 0;
    }
}
