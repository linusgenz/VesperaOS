//
// Created by linus on 04.10.24.
//
#ifndef PAGE_TABLE_MANAGER_H
#define PAGE_TABLE_MANAGER_H

#include <vespera/mm/addr.h>
#include <vespera/sync/spinlock.h>

#include "paging.h"

/**
 * @brief Batches TLB shootdown invalidations and defers physical frame frees
 *        until after the SMP shootdown completes.
 *
 * Ensures that neither unmapped data pages nor unlinked intermediate
 * page-table frames are returned to the page frame allocator while any remote
 * CPU could still hold a stale TLB or paging-structure cache entry.
 */
class TlbShootdownBatch {
   public:
    static constexpr usize MAX_DEFERRED_FRAMES = 64;

    explicit TlbShootdownBatch(phys_addr_t pml4_phys);
    ~TlbShootdownBatch();

    TlbShootdownBatch(const TlbShootdownBatch&) = delete;
    TlbShootdownBatch& operator=(const TlbShootdownBatch&) = delete;

    void record_page(uptr va);
    void defer_free(phys_addr_t phys);
    void flush();

   private:
    struct DeferredFrameBlock {
        static constexpr usize CAPACITY =
            (4096 - sizeof(DeferredFrameBlock*) - sizeof(phys_addr_t) - sizeof(usize)) / sizeof(phys_addr_t);

        DeferredFrameBlock* next;
        phys_addr_t self_phys;
        usize count;
        phys_addr_t frames[CAPACITY];
    };
    static_assert(sizeof(DeferredFrameBlock) <= 4096);

    phys_addr_t pml4_phys_{};
    uptr range_start_{0};
    uptr range_end_{0};
    bool has_pages_{false};
    bool force_full_flush_{false};
    phys_addr_t deferred_[MAX_DEFERRED_FRAMES]{};
    usize deferred_count_{0};
    DeferredFrameBlock* overflow_head_{nullptr};
};

class PageTableManager {
   public:
    constexpr PageTableManager() = default;

    constexpr explicit PageTableManager(PageTable* pml4_address)
        : pml4(pml4_address), spinlock_("page_table_manager") {}

    PageTable* pml4{nullptr};
    /**
     * @brief Maps a single 4K page.
     *
     * @param present When false, the leaf PTE is written with the Present bit
     *        cleared while still recording the given physical_memory address
     *        in the entry.
     * @param batch Optional batch to defer TLB shootdowns when overwriting an
     *        already-present mapping. If nullptr, shoots down immediately.
     */
    void map_memory(
        virt_addr_t virtual_memory,
        phys_addr_t physical_memory,
        u64 flags,
        CacheMode cache_mode = CacheMode::WriteBack,
        bool present = true,
        TlbShootdownBatch* batch = nullptr
    ) const;

    void destroy_userspace() const;

    void map_range(
        virt_addr_t virt_start,
        phys_addr_t phys_start,
        usize size,
        u64 flags,
        CacheMode cache_mode = CacheMode::WriteBack
    ) const;

    void unmap_range(virt_addr_t virt_start, usize size) const;

    void unmap_memory(virt_addr_t virt_addr) const;

    /**
     * @brief Unmaps a single leaf PTE (including non-present PROT_NONE PTEs)
     *        and records TLB invalidations / freed intermediate page-table
     *        frames into @p batch instead of shooting down immediately.
     *
     * @return The previously mapped leaf physical address, or null if unmapped.
     */
    phys_addr_t unmap_memory_batched(virt_addr_t virt_addr, TlbShootdownBatch& batch) const;

    /**
     * @brief Hierarchically unmaps [start, end) under a single page-table lock,
     *        skipping absent PML4/PDP/PD subtrees in O(1) and checking empty
     *        intermediate tables once per table instead of once per page.
     *
     * @param free_leaf_phys When true, unmapped leaf physical frames are queued
     *                       into @p batch for post-shootdown release.
     */
    void unmap_range_batched(uptr start, uptr end, bool free_leaf_phys, TlbShootdownBatch& batch) const;

    [[nodiscard]] bool is_mapped(virt_addr_t virt_addr) const;
    phys_addr_t get_physical_address(virt_addr_t virt_addr) const;

    /**
     * @brief Translates a user-accessible page to its physical address,
     *        verifying Present and UserSuper (and ReadWrite when
     *        @p require_write is true) on every paging level.
     */
    [[nodiscard]] phys_addr_t get_user_physical_address(virt_addr_t virt_addr, bool require_write = false) const;

    /**
     * @brief Like get_physical_address(), but also returns the mapped address
     *        for a leaf PTE whose Present bit is clear.
     */
    phys_addr_t get_physical_address_ignore_present(virt_addr_t virt_addr) const;

   private:
    void destroy_level(PageTable* table, int level) const;

    mutable Spinlock spinlock_;
};

#endif  // PAGE_TABLE_MANAGER_H
