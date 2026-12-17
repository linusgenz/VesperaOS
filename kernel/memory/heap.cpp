#include "heap.h"

#include <vespera/log.h>
#include <vespera/mm/memory.h>
#include <klib/string.h>

static virt_addr_t heap_start{};
static virt_addr_t heap_end{};
static HeapSegHdr* last_hdr{nullptr};
static bool heap_initialized{false};

// Statistics
static usize total_allocated{0};
static usize total_freed{0};
static usize peak_usage{0};

static uptr align_up(const uptr x) {
    return (x + MIN_ALIGNMENT - 1) & ~(MIN_ALIGNMENT - 1);
}

bool HeapSegHdr::is_valid() const {
    return (magic == HEAP_MAGIC_FREE || magic == HEAP_MAGIC_USED) && length > 0 && length < 0x100000000ULL;
}

void HeapSegHdr::set_guard_bytes() {
    guard_start = HEAP_GUARD_PATTERN;

    if (!next) {
        if (auto* end_guard = reinterpret_cast<u8*>(reinterpret_cast<uptr>(this) + HEAP_HEADER_SIZE + length);
            reinterpret_cast<uptr>(end_guard) < virt_raw(heap_end)) {
            *end_guard = HEAP_GUARD_PATTERN;
        }
    }

    checksum = magic ^ static_cast<u32>(length) ^ static_cast<u32>(reinterpret_cast<uptr>(next) >> 32) ^
               static_cast<u32>(reinterpret_cast<uptr>(next));
}

bool HeapSegHdr::check_guard_bytes() const {
    if (guard_start != HEAP_GUARD_PATTERN) return false;

    const u32 expected_checksum = magic ^ static_cast<u32>(length) ^
                                       static_cast<u32>(reinterpret_cast<uptr>(next) >> 32) ^
                                       static_cast<u32>(reinterpret_cast<uptr>(next));
    if (checksum != expected_checksum) return false;

    if (!next) {
        const auto* end_guard =
            reinterpret_cast<const u8*>(reinterpret_cast<uptr>(this) + HEAP_HEADER_SIZE + length);
        if (reinterpret_cast<uptr>(end_guard) < virt_raw(heap_end)) return *end_guard == HEAP_GUARD_PATTERN;
    }

    return true;
}

HeapSegHdr* HeapSegHdr::split(const usize split_length) {
    if (!is_valid()) [[unlikely]] {
      //  Log::error("Split failed: invalid segment header at %p", this);
        return nullptr;
    }
    if (!free) [[unlikely]] {
      //  Log::error("Split failed: can only split free segments");
        return nullptr;
    }
    if (split_length < MIN_ALLOC_SIZE) [[unlikely]] {
    //    Log::error("Split failed: split length %zu too small (min: %u)", split_length, MIN_ALLOC_SIZE);
        return nullptr;
    }

    if (length < split_length + HEAP_HEADER_SIZE + MIN_ALLOC_SIZE) {
      //  Log::debug("Split not possible: remaining would be too small (seg len=%zu, req=%zu)", length, split_length);
        return nullptr;
    }

    const uptr new_seg_addr = align_up(reinterpret_cast<uptr>(this) + HEAP_HEADER_SIZE + split_length);
    auto* new_seg = reinterpret_cast<HeapSegHdr*>(new_seg_addr);

    const usize remaining_length =
        reinterpret_cast<uptr>(this) + HEAP_HEADER_SIZE + this->length - new_seg_addr - HEAP_HEADER_SIZE;

    if (remaining_length < MIN_ALLOC_SIZE) {
     //   Log::error("Split failed: remaining length %zu too small after split", remaining_length);
        return nullptr;
    }

    new_seg->magic = HEAP_MAGIC_FREE;
    new_seg->length = remaining_length;
    new_seg->free = true;
    new_seg->last = this;
    new_seg->next = this->next;
    new_seg->set_guard_bytes();

    if (new_seg->next) {
        new_seg->next->last = new_seg;
    }

    this->length = new_seg_addr - reinterpret_cast<uptr>(this) - HEAP_HEADER_SIZE;
    this->next = new_seg;
    this->set_guard_bytes();

    if (last_hdr == this) {
        last_hdr = new_seg;
    }

    return new_seg;
}

void HeapSegHdr::combine_forward() {
    if (!next || !next->free || !is_valid() || !next->is_valid()) {
        return;
    }

    if (next == last_hdr) {
        last_hdr = this;
    }

    this->length += HEAP_HEADER_SIZE + next->length;

    HeapSegHdr* after = next->next;
    this->next = after;
    if (after) {
        after->last = this;
    }

    this->set_guard_bytes();
}

void HeapSegHdr::combine_backward() const {
    if (last && last->free && last->is_valid()) {
        last->combine_forward();
    }
}

bool initialize_heap(const virt_addr_t heap_address, const usize page_count) {
    if (heap_initialized) {
       // Log::error("Heap already initialized");
        return false;
    }
    if (virt_null(heap_address)) {
     //   Log::error("Invalid heap address (null pointer)");
        return false;
    }
    if (page_count == 0) {
     //   Log::error("Invalid page count (zero pages)");
        return false;
    }

    virt_addr_t pos = heap_address;
    for (usize i = 0; i < page_count; i++) {
        const phys_addr_t phys = kernel::memory::request_page_phys();
        kernel::memory::map_memory(
            pos, phys, (1ULL << PtFlag::ReadWrite) | (1ULL << PtFlag::NX) | (1ULL << PtFlag::Global)
        );
        memset(pos, 0, kernel::memory::PAGE_SIZE);
        pos = virt_add(pos, kernel::memory::PAGE_SIZE);
    }

    usize heap_length = page_count * kernel::memory::PAGE_SIZE;

    const uptr aligned_start = align_up(virt_raw(heap_address));
    const usize adjustment = aligned_start - virt_raw(heap_address);

    heap_start = virt_from_raw(aligned_start);
    heap_end = virt_add(heap_address, heap_length);
    heap_length -= adjustment;

    auto* start_seg = static_cast<HeapSegHdr*>(virt_ptr(heap_start));
    start_seg->magic = HEAP_MAGIC_FREE;
    start_seg->length = heap_length - HEAP_HEADER_SIZE;
    start_seg->next = nullptr;
    start_seg->last = nullptr;
    start_seg->free = true;
    start_seg->set_guard_bytes();

    last_hdr = start_seg;
    heap_initialized = true;

    total_allocated = 0;
    total_freed = 0;
    peak_usage = 0;

    return true;
}

usize align_size(usize size) {
    if (size == 0) return MIN_ALLOC_SIZE;

    if (size % MIN_ALIGNMENT != 0) {
        size = (size + MIN_ALIGNMENT - 1) & ~(MIN_ALIGNMENT - 1);
    }

    return size < MIN_ALLOC_SIZE ? MIN_ALLOC_SIZE : size;
}

HeapSegHdr* find_free_segment(const usize size) {
    if (!heap_initialized) return nullptr;

    auto* current_seg = virt_as<HeapSegHdr>(heap_start);

    while (current_seg) {
        if (!current_seg->is_valid()) [[unlikely]] {
        //    Log::error("Heap segment is not valid");
            return nullptr;
        }

        if (current_seg->free && current_seg->length >= size) {
            return current_seg;
        }

        current_seg = current_seg->next;
    }

    return nullptr;
}

void* allocate_from_segment(HeapSegHdr* seg, const usize size) {
    if (!seg || !seg->free || seg->length < size) {
        return nullptr;
    }

    if (seg->length >= size + HEAP_HEADER_SIZE + MIN_ALLOC_SIZE) {
        if (const HeapSegHdr* new_seg = seg->split(size); !new_seg) {
        //    Log::warning("Split failed, taking whole segment");
        }
    }

    seg->free = false;
    seg->magic = HEAP_MAGIC_USED;
    seg->set_guard_bytes();

    total_allocated += seg->length;
    if (total_allocated - total_freed > peak_usage) {
        peak_usage = total_allocated - total_freed;
    }

    return seg->get_data_ptr();
}

void* kmalloc(usize size) {
    if (!heap_initialized || size == 0) [[unlikely]] {
        return nullptr;
    }

    size = align_size(size);

    HeapSegHdr* seg = find_free_segment(size);
    if (seg) [[likely]] {
        return allocate_from_segment(seg, size);
    }

    expand_heap(size);
    seg = find_free_segment(size);
    if (seg) [[likely]] {
        return allocate_from_segment(seg, size);
    }

    return nullptr;
}

void* kalloc_aligned(usize size, usize alignment, const usize boundary) {
    if (!heap_initialized || size == 0 || alignment == 0) {
        return nullptr;
    }

    if ((alignment & (alignment - 1)) != 0) {
     //   Log::error("Alignment must be a power of 2: %u", alignment);
        return nullptr;
    }

    if (boundary != 0 && (boundary & (boundary - 1)) != 0) {
     //   Log::error("Bounds must be a power of 2");
        return nullptr;
    }

    if (alignment < MIN_ALIGNMENT) {
        alignment = MIN_ALIGNMENT;
    }

    size = align_size(size);

    const usize header_size = sizeof(AlignedSegHdr);
    const usize max_padding = alignment - 1 + header_size;
    usize total_size = size + max_padding;

    if (boundary > 0) {
        total_size += boundary;
    }

    void* raw_ptr = kmalloc(total_size);
    if (!raw_ptr) {
        //Log::error("Aligned alloc failed: could not allocate %u bytes for aligned allocation", total_size);
        return nullptr;
    }

    HeapSegHdr* raw_seg = HeapSegHdr::from_data_ptr(raw_ptr);

    const auto raw_addr = reinterpret_cast<uptr>(raw_ptr);
    uptr aligned_addr = (raw_addr + header_size + alignment - 1) & ~(alignment - 1);

    if (boundary > 0) {
        const uptr end_addr = raw_addr + total_size;

        bool found = false;
        for (uptr candidate = aligned_addr; candidate + size <= end_addr; candidate += alignment) {
            const uptr start_boundary = candidate & ~(boundary - 1);

            if (const uptr end_boundary = (candidate + size - 1) & ~(boundary - 1);
                start_boundary == end_boundary) {
                aligned_addr = candidate;
                found = true;
                break;
            }
        }

        if (!found) {
          //  Log::error("Aligned alloc failed: could not satisfy boundary constraint %u", boundary);
            kfree(raw_ptr);
            return nullptr;
        }
    }

    auto* aligned_hdr = reinterpret_cast<AlignedSegHdr*>(aligned_addr - sizeof(AlignedSegHdr));
    aligned_hdr->magic = HEAP_MAGIC_ALIGNED;
    aligned_hdr->raw_segment = raw_seg;
    aligned_hdr->user_size = size;
    aligned_hdr->alignment = alignment;
    aligned_hdr->set_guard_bytes();

    return reinterpret_cast<void*>(aligned_addr);
}

constexpr u64 poison = 0xDEADC0DE;
void kfree(void* ptr) {
    if (!ptr || !heap_initialized) [[unlikely]] {
        return;
    }

    HeapSegHdr* seg = HeapSegHdr::from_data_ptr(ptr);

    if (!seg->is_valid() || seg->magic != HEAP_MAGIC_USED || seg->free) [[unlikely]] {
      //  Log::error("Invalid free or double free at %p", ptr);
        return;
    }

    if (!seg->check_guard_bytes()) [[unlikely]] {
      //  Log::error("Buffer overflow detected at %p", ptr);
        return;
    }

    if (seg->length > 0) {
        memset(ptr, poison, seg->length);
    }
    ptr = (void*)poison;

    seg->free = true;
    seg->magic = HEAP_MAGIC_FREE;
    seg->set_guard_bytes();

    total_freed += seg->length;

    seg->combine_forward();
    seg->combine_backward();
}

void kfree_aligned(void* ptr) {
    if (!ptr || !heap_initialized) {
        return;
    }

    const auto* aligned_hdr = reinterpret_cast<AlignedSegHdr*>(reinterpret_cast<uptr>(ptr) - sizeof(AlignedSegHdr));

    if (!aligned_hdr->is_valid()) {
     //   Log::error("Tried to free invalid memory");
        return;
    }

    void* raw_ptr = aligned_hdr->raw_segment->get_data_ptr();
    kfree(raw_ptr);
}

void* krealloc(void* ptr, const usize old_size, usize new_size) {
    if (!heap_initialized) {
        return nullptr;
    }

    if (!ptr) {
        return kmalloc(new_size);
    }

    if (new_size == 0) {
        kfree(ptr);
        return nullptr;
    }

    new_size = align_size(new_size);
    const HeapSegHdr* seg = HeapSegHdr::from_data_ptr(ptr);

    if (!seg->is_valid() || seg->magic != HEAP_MAGIC_USED || seg->free) {
        return nullptr;
    }

    if (new_size <= seg->length) {
        return ptr;
    }

    void* new_ptr = kmalloc(new_size);
    if (!new_ptr) {
    //    Log::error("Realloc failed: could not allocate %u bytes", new_size);
        return nullptr;
    }

    usize copy_size = (old_size < seg->length) ? old_size : seg->length;
    copy_size = (copy_size < new_size) ? copy_size : new_size;

    memcpy(new_ptr, ptr, copy_size);
    kfree(ptr);

    return new_ptr;
}

void expand_heap(usize length) {
    if (!heap_initialized) {
     //   Log::error("Expand heap called before heap initialization");
        return;
    }

    if (length % kernel::memory::PAGE_SIZE) {
        length = (length + kernel::memory::PAGE_MASK) & ~kernel::memory::PAGE_MASK;
    }

    const usize page_count = length / kernel::memory::PAGE_SIZE;
    auto* new_segment = static_cast<HeapSegHdr*>(virt_ptr(heap_end));

    for (usize i = 0; i < page_count; i++) {
        const phys_addr_t phys = kernel::memory::request_page_phys();
        if (phys_null(phys)) {
            length = i * kernel::memory::PAGE_SIZE;
            break;
        }
        kernel::memory::map_memory(
            heap_end, phys, (1ULL << PtFlag::ReadWrite) | (1ULL << PtFlag::NX) | (1ULL << PtFlag::Global)
        );
        memset(heap_end, 0, kernel::memory::PAGE_SIZE);
        heap_end = virt_add(heap_end, kernel::memory::PAGE_SIZE);
    }

    new_segment->magic = HEAP_MAGIC_FREE;
    new_segment->free = true;
    new_segment->last = last_hdr;
    new_segment->next = nullptr;
    new_segment->length = length - HEAP_HEADER_SIZE - 1;
    new_segment->set_guard_bytes();

    if (last_hdr) {
        last_hdr->next = new_segment;
    }
    last_hdr = new_segment;

  //  Log::print_ln("Heap expanded by %u bytes (%u pages)", length, page_count);

    new_segment->combine_backward();
}

bool validate_heap() {
    if (!heap_initialized) return false;

    const auto* current = virt_as<HeapSegHdr>(heap_start);
    usize segment_count = 0;

    while (current) {
        if (++segment_count > 10000) {
            return false;
        }

        if (!current->is_valid()) {
            return false;
        }

        if (!current->check_guard_bytes()) {
            return false;
        }

        if (current->next && current->next->last != current) {
            return false;
        }

        if (current->last && current->last->next != current) {
            return false;
        }

        current = current->next;
    }

    return true;
}

bool is_valid_pointer(void* ptr) {
    if (!ptr || !heap_initialized) return false;

    if (const uptr addr = reinterpret_cast<uptr>(ptr);
        addr < virt_raw(heap_start) || addr >= virt_raw(heap_end))
        return false;

    const HeapSegHdr* seg = HeapSegHdr::from_data_ptr(ptr);
    return seg->is_valid() && seg->magic == HEAP_MAGIC_USED && !seg->free;
}

usize get_heap_usage() {
    return total_allocated - total_freed;
}

usize get_free_space() {
    if (!heap_initialized) return 0;

    usize free_space = 0;
    const auto* current = static_cast<HeapSegHdr*>(virt_ptr(heap_start));

    while (current) {
        if (current->free) free_space += current->length;
        current = current->next;
    }

    return free_space;
}

void print_heap_stats() {
    if (!heap_initialized) return;

    Log::print_ln("Heap Statistics:");
    Log::print_ln("Total Allocated: %lu bytes", total_allocated);
    Log::print_ln("Total Freed: %lu bytes", total_freed);
    Log::print_ln("Current Usage: %lu bytes", get_heap_usage());
    Log::print_ln("Peak Usage: %lu bytes", peak_usage);
    Log::print_ln("Free Space: %lu bytes", get_free_space());
    Log::print_ln("Heap Range: %p - %p", virt_ptr(heap_start), virt_ptr(heap_end));
}

#ifdef UNIT_TEST
HeapTestState heap_test_get_state() {
    return HeapTestState{
        .heap_start = heap_start,
        .heap_end = heap_end,
        .last_hdr = last_hdr,
        .heap_initialized = heap_initialized,
        .total_allocated = total_allocated,
        .total_freed = total_freed,
        .peak_usage = peak_usage,
    };
}

void heap_test_set_state(const HeapTestState& state) {
    heap_start = state.heap_start;
    heap_end = state.heap_end;
    last_hdr = state.last_hdr;
    heap_initialized = state.heap_initialized;
    total_allocated = state.total_allocated;
    total_freed = state.total_freed;
    peak_usage = state.peak_usage;
}
#endif