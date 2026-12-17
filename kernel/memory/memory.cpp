#include <vespera/kernel_utils.h>
#include <vespera/log.h>
#include <vespera/mm/addr.h>
#include <vespera/mm/memory.h>

#include "../paging/page_frame_allocator.h"
#include "../paging/page_table_manager.h"
#include "heap.h"
#include "klib/string.h"

u64 get_memory_size(EFI_MEMORY_DESCRIPTOR* m_map, const usize m_map_entries, const usize m_map_desc_size) {
    static u64 memory_size_bytes = 0;
    if (memory_size_bytes > 0) return memory_size_bytes;

    for (usize i = 0; i < m_map_entries; i++) {
        const auto* desc =
            reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(reinterpret_cast<u64>(m_map) + (i * m_map_desc_size));
        memory_size_bytes += desc->num_pages * kernel::memory::PAGE_SIZE;
    }

    return memory_size_bytes;
}

virt_addr_t phys_to_virt(const phys_addr_t addr) {
    return virt_from_raw(addr.raw + g_hhdm_offset);
}

phys_addr_t virt_to_phys(const virt_addr_t addr) {
    return make_phys(virt_raw(addr) - g_hhdm_offset);
}
        extern Framebuffer* target_framebuffer;

namespace kernel::memory {
    static PageFrameAllocator page_frame_allocator;
    static PageTableManager page_table_manager{};

    void initialize_page_frame_allocator(void* efi_memory_map, const usize map_size, const usize desc_size) {
        page_frame_allocator.read_efi_memory_map(
            static_cast<EFI_MEMORY_DESCRIPTOR*>(efi_memory_map), map_size, desc_size
        );
    }

    void initialize_page_table_manager(BootInfo* boot_info) {
        g_kernel_phys_base = boot_info->kernel_phys_base;
        g_kernel_virt_base = boot_info->kernel_virt_base;

        auto* pml4 = reinterpret_cast<PageTable*>(phys_raw(request_page_phys()));
        memset(pml4, 0, PAGE_SIZE);

        page_table_manager = PageTableManager(pml4);

        u64 max_phys = 0;
        const u64 entries = boot_info->m_map_size / boot_info->m_map_desc_size;
        for (u64 i = 0; i < entries; i++) {
            const auto* desc = reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(
                reinterpret_cast<u64>(boot_info->m_map) + i * boot_info->m_map_desc_size
            );

            switch (desc->type) {
                case 1:   // EfiLoaderCode
                case 2:   // EfiLoaderData
                case 3:   // EfiBootServicesCode
                case 4:   // EfiBootServicesData
                case 7:   // EfiConventionalMemory
                case 9:   // EfiACPIReclaimMemory
                case 10:  // EfiACPIMemoryNVS
                    break;
                default:
                    continue;  // MMIO, Reserved, etc.
            }

            if (const u64 end = desc->phys_addr + desc->num_pages * PAGE_SIZE; end > max_phys)
                max_phys = end;
        }
        max_phys = (max_phys + 0x1FFFFF) & ~0x1FFFFFULL;

        constexpr u64 hhdm_flags = (1ULL << PtFlag::ReadWrite) | (1ULL << PtFlag::NX) | (1ULL << PtFlag::Global);
        for (u64 phys = 0; phys < max_phys; phys += PAGE_SIZE) {
            page_table_manager.map_memory(virt_from_raw(boot_info->hhdm_offset + phys), make_phys(phys), hhdm_flags);
        }

        auto map_kernel_segment = [&](const void* seg_start, const void* seg_end, const u64 flags) {
            const u64 start = reinterpret_cast<u64>(seg_start) & ~PAGE_MASK;
            const u64 end = (reinterpret_cast<u64>(seg_end) + PAGE_MASK) & ~PAGE_MASK;
            for (u64 virt = start; virt < end; virt += PAGE_SIZE) {
                const u64 phys = virt - g_kernel_virt_base + g_kernel_phys_base;
                page_table_manager.map_memory(virt_from_raw(virt), make_phys(phys), flags);
            }
        };

        constexpr u64 rx_flags = (1ULL << PtFlag::Global);
        constexpr u64 ro_flags = (1ULL << PtFlag::NX) | (1ULL << PtFlag::Global);
        constexpr u64 rw_flags = (1ULL << PtFlag::ReadWrite) | (1ULL << PtFlag::NX) | (1ULL << PtFlag::Global);

        map_kernel_segment(__requests_start, __requests_end, ro_flags);
        map_kernel_segment(__text_start, __text_end, rx_flags);
        map_kernel_segment(__rodata_start, __rodata_end, ro_flags);
        map_kernel_segment(__data_start, __data_end, rw_flags);
    }

    // Page Table Manager

    void map_memory(virt_addr_t virt_addr, phys_addr_t phys_addr, const u64 flags, CacheMode cache_mode) {
        page_table_manager.map_memory(virt_addr, phys_addr, flags, cache_mode);
    }

    void map_range(const virt_addr_t virt_start, const phys_addr_t phys_start, const usize size, const u64 flags, CacheMode cache_mode) {
        page_table_manager.map_range(virt_start, phys_start, size, flags, cache_mode);
    }

    void unmap_memory(virt_addr_t virt_addr) {
        page_table_manager.unmap_memory(virt_addr);
    }

    void unmap_range(const virt_addr_t virt_start, const usize size) {
        page_table_manager.unmap_range(virt_start, size);
    }

    bool is_mapped(virt_addr_t virt_addr) {
        return page_table_manager.is_mapped(virt_addr);
    }

    phys_addr_t get_physical_address(virt_addr_t virt_addr) {
        return page_table_manager.get_physical_address(virt_addr);
    }

    uptr get_pagetable_address() {
        return reinterpret_cast<uptr>(page_table_manager.pml4);
    }

    // Page Frame Allocator

    void lock_page(const phys_addr_t phys_addr) {
        page_frame_allocator.lock_page(reinterpret_cast<void*>(phys_raw(phys_addr)));
    }

    void lock_pages(const phys_addr_t phys_addr, const u64 page_count) {
        page_frame_allocator.lock_pages(reinterpret_cast<void*>(phys_raw(phys_addr)), page_count);
    }

    phys_addr_t request_page_phys() {
        return make_phys(page_frame_allocator.request_page());
    }

    virt_addr_t request_page() {
        const u64 phys = page_frame_allocator.request_page();
        if (!phys) return make_virt(nullptr);
        return phys_to_virt(make_phys(phys));
    }

    phys_addr_t request_pages_phys(const usize page_count) {
        return make_phys(page_frame_allocator.request_pages(page_count));
    }

    virt_addr_t request_pages(const usize page_count) {
        const u64 phys = page_frame_allocator.request_pages(page_count);
        if (!phys) [[unlikely]]
            return make_virt(nullptr);
        return phys_to_virt(make_phys(phys));
    }

    void free_page(virt_addr_t virt_addr) {
        page_frame_allocator.free_page(phys_raw(virt_to_phys(virt_addr)));
    }

    void free_page_phys(const phys_addr_t phys_addr) {
        page_frame_allocator.free_page(phys_raw(phys_addr));
    }

    void free_pages(const virt_addr_t virt_addr, const u64 page_count) {
        page_frame_allocator.free_pages(phys_raw(virt_to_phys(virt_addr)), page_count);
    }

    void free_pages_phys(const phys_addr_t phys_addr, const u64 page_count) {
        page_frame_allocator.free_pages(phys_raw(phys_addr), page_count);
    }

    void relocate_bitmap_to_hhdm() {
        page_frame_allocator.relocate_bitmap_to_hhdm();
    }

    // Memory Statistics
    u64 get_total_ram() {
        return page_frame_allocator.get_total_ram();
    }
    u64 get_free_ram() {
        return page_frame_allocator.get_free_ram();
    }
    u64 get_used_ram() {
        return page_frame_allocator.get_used_ram();
    }
    u64 get_reserved_ram() {
        return page_frame_allocator.get_reserved_ram();
    }

    // Heap
    static bool heap_initialized = false;
    static Spinlock heap_lock;

    void initialize_heap(const virt_addr_t heap_start, const usize page_count) {
        ::initialize_heap(heap_start, page_count);
        heap_lock.init("kernel_heap_lock");
        heap_initialized = true;
    }

    void* malloc(const usize size) {
        if (!heap_initialized) return nullptr;
        SpinlockGuardIrq guard(heap_lock);
        return ::kmalloc(size);
    }

    void free(void* addr) {
        if (!heap_initialized) return;
        SpinlockGuardIrq guard(heap_lock);
        ::kfree(addr);
    }

    void* alloc_aligned(const usize size, const usize alignment, const usize boundary) {
        if (!heap_initialized) return nullptr;
        SpinlockGuardIrq guard(heap_lock);
        return ::kalloc_aligned(size, alignment, boundary);
    }

    void free_aligned(void* aligned_ptr) {
        if (!heap_initialized) return;
        SpinlockGuardIrq guard(heap_lock);
        return ::kfree_aligned(aligned_ptr);
    }

    void print_heap_stats() {
        ::print_heap_stats();
    }

    void* realloc(void* old_ptr, const usize old_size, const usize new_size) {
        if (!heap_initialized) return nullptr;
        SpinlockGuardIrq guard(heap_lock);
        return ::krealloc(old_ptr, old_size, new_size);
    }
}  // namespace kernel::memory
