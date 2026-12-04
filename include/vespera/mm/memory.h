//
// Created by linus on 19.09.24.
//

#ifndef MEMORY_H
#define MEMORY_H


#include <vespera/boot/boot.h>

#include "addr.h"
#include "efi_memory.h"

inline u64 g_hhdm_offset = 0;
inline u64 g_kernel_phys_base = 0;
inline u64 g_kernel_virt_base = 0;

struct PageTable;

u64 get_memory_size(EFI_MEMORY_DESCRIPTOR* m_map, usize m_map_entries, usize m_map_desc_size);

virt_addr_t phys_to_virt(phys_addr_t addr);
phys_addr_t virt_to_phys(virt_addr_t addr);

enum PtFlag {
    Present = 0,
    ReadWrite = 1,
    UserSuper = 2,
    PWT = 3,
    PCD = 4,
    Accessed = 5,
    Dirty = 6,
    PatOrPs = 7,
    Global = 8,
    Custom0 = 9,
    Custom1 = 10,
    Custom2 = 11,
    NX = 63  // only if supported
};

enum class CacheMode {
    WriteBack = 0,       // PAT0 (PWT=0, PCD=0, PAT=0) -> WB
    WriteCombining = 1,  // PAT1 (PWT=1, PCD=0, PAT=0) -> WC
    UncacheableMinus = 2,// PAT2 (PWT=0, PCD=1, PAT=0) -> UC-
    Uncacheable = 3      // PAT3 (PWT=1, PCD=1, PAT=0) -> UC
};

namespace kernel::memory {
    constexpr usize PAGE_SIZE = 0x1000;
    constexpr usize PAGE_MASK = PAGE_SIZE - 1;
    constexpr usize PAGE_SHIFT = 12;

    void initialize_memory(BootInfo* boot_info);

    void initialize_pat();

    // Page Table Management
    void initialize_page_table_manager(BootInfo* boot_info);

    void map_memory(virt_addr_t virtual_addr, phys_addr_t physical_addr, u64 flags = 0, CacheMode cache_mode = CacheMode::WriteBack);

    // void set_user_flags(void* virtual_memory, usize size);

    void map_range(virt_addr_t virt_start, phys_addr_t phys_start, usize size, u64 flags = 0, CacheMode cache_mode = CacheMode::WriteBack);

    void unmap_range(virt_addr_t virt_start, usize size);

    void unmap_memory(virt_addr_t virtual_addr);

    bool is_mapped(virt_addr_t virtual_addr);

    uptr get_pagetable_address();

    phys_addr_t get_physical_address(virt_addr_t virtual_addr);

    // Page Frame Allocator
    void initialize_page_frame_allocator(void* efi_memory_map, usize map_size, usize desc_size);

    void free_page(virt_addr_t virtual_addr);

    void free_page_phys(phys_addr_t phys_addr);

    void free_pages(virt_addr_t virtual_addr, u64 page_count);

    void free_pages_phys(phys_addr_t phys_addr, u64 page_count);

    void lock_page(phys_addr_t phys_addr);

    void lock_pages(phys_addr_t phys_addr, u64 page_count);

    void relocate_bitmap_to_hhdm();

    [[nodiscard]] virt_addr_t request_page();

    [[nodiscard]] phys_addr_t request_page_phys();

    [[nodiscard]] virt_addr_t request_pages(usize page_count);

    [[nodiscard]] phys_addr_t request_pages_phys(usize page_count);

    [[nodiscard]] u64 get_free_ram();

    [[nodiscard]] u64 get_used_ram();

    [[nodiscard]] u64 get_reserved_ram();

    [[nodiscard]] u64 get_total_ram();

    // Heap Allocator
    void initialize_heap(virt_addr_t heap_start, usize page_count);

    [[nodiscard]] void* alloc_aligned(usize size, usize alignment, usize boundary = 0);

    void free_aligned(void* aligned_ptr);

    [[nodiscard]] void* malloc(usize size);

    void free(void* addr);

    [[nodiscard]] void* realloc(void* old_ptr, usize old_size, usize new_size);

    void print_heap_stats();
}  // namespace kernel::memory

void* operator new(usize size);
void* operator new[](usize size);
inline void* operator new(usize, void* ptr) noexcept {
    return ptr;
}
void operator delete(void* p) noexcept;
void operator delete(void* p, usize) noexcept;
void operator delete[](void* p) noexcept;
void operator delete[](void* p, usize) noexcept;

#endif  // MEMORY_H
