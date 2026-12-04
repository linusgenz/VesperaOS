// intel_ppgtt.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 28.08.26.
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

#ifndef VESPERAOS_GPU_INTEL_CORE_INTEL_PPGTT_H
#define VESPERAOS_GPU_INTEL_CORE_INTEL_PPGTT_H

#include <klib/vector.h>
#include <vespera/mm/addr.h>
#include <vespera/mm/memory.h>
#include <vespera/types.h>

// Ref: https://kiwitree.net/~lina/intel-gfx-docs/prm/kbl/intel-gfx-prm-osrc-kbl-vol05-memory_views.pdf (Chapter "Graphics Translation Tables")

namespace gpu::intel::core {
    // Gen9 48-bit canonical PPGTT layout (matches CONTEXT_DESCRIPTOR::LEGACY_64BIT_PPGTT):
    //   PML4 (1 table, 512 entries, 512GB each)
    //    -> PDPT (512 entries, 1GB each)
    //        -> PD (512 entries, 2MB each)
    //            -> PT (512 entries, 4KB each)
    //
    // All four levels are single 4KB physical RAM pages mapped UC in the HHDM
    // so CPU table writes are immediately visible to the GPU page walker without
    // consuming any GGTT entries.
    constexpr usize PPGTT_ENTRIES_PER_TABLE = 512;
    constexpr usize PPGTT_PT_COVERAGE = kernel::memory::PAGE_SIZE * PPGTT_ENTRIES_PER_TABLE;               // 2MB
    constexpr usize PPGTT_PD_COVERAGE = PPGTT_PT_COVERAGE * PPGTT_ENTRIES_PER_TABLE;     // 1GB
    constexpr usize PPGTT_PDPT_COVERAGE = PPGTT_PD_COVERAGE * PPGTT_ENTRIES_PER_TABLE;   // 512GB
    constexpr usize PPGTT_VA_SPACE_SIZE = PPGTT_PDPT_COVERAGE * PPGTT_ENTRIES_PER_TABLE; // 2^48 = 256TB
    using gen_pte_t = u64;

    constexpr u64 PPGTT_PAGE_PRESENT = 1ull << 0;
    constexpr u64 PPGTT_PAGE_RW = 1ull << 1;
    constexpr u64 PPGTT_PAGE_PWT = 1ull << 3;
    constexpr u64 PPGTT_PAGE_PCD = 1ull << 4;
    constexpr u64 PPGTT_PAGE_PAT = 1ull << 7;

    // PAT index selection mirrors InitPrivatePat()'s table: index 3 = uncacheable,
    // index 4 = LLC write-back. Only these two are used until display/media caching
    // modes are needed.
    enum class PpgttCaching : u32 {
        WRITE_THROUGH = 2,
        NONE          = 3,
        LLC           = 4,
    };

    class IntelPpgtt {
    public:
        IntelPpgtt() = default;

        ~IntelPpgtt() {
            destroy();
        }

        IntelPpgtt(const IntelPpgtt&) = delete;
        IntelPpgtt& operator=(const IntelPpgtt&) = delete;
        [[nodiscard]] bool init();

        /// Releases every page-table allocation this PPGTT made.
        void destroy();

        [[nodiscard]] bool insert_range(
            gfx_addr_t gpu_addr, phys_addr_t phys_start, usize size,
            PpgttCaching caching, bool writable
        );
        bool clear_range(gfx_addr_t gpu_addr, usize size);
        void* gpu_to_virt(gfx_addr_t gpu_addr) const;
        void dump_batch_buffer(gfx_addr_t batch_addr, u32 batch_len) const;

        [[nodiscard]] u64 pml4_phys_addr_bytes() const {
            return pml4_phys_addr_;
        }

        [[nodiscard]] u64 scratch_page_phys_addr_bytes() const {
            return scratch_page_phys_addr_;
        }

    private:
        struct PpgttIndexer {
            explicit PpgttIndexer(gfx_addr_t addr);

            u32 pml4_i;
            u32 pdpt_i;
            u32 pd_i;
            u32 pt_i;
        };

        [[nodiscard]] static phys_addr_t alloc_table_page();
        static void free_table_page(phys_addr_t phys);
        [[nodiscard]] static gen_pte_t* table_virt(u64 phys_addr);

        [[nodiscard]] bool alloc_scratch_chain();
        [[nodiscard]] bool alloc_root();

        // Returns the PT for (pml4_i, pdpt_i, pd_i), allocating any missing PDPT/
        // PD/PT level along the way. Returns nullptr on allocation failure.
        [[nodiscard]] gen_pte_t* ensure_pt(u32 pml4_i, u32 pdpt_i, u32 pd_i);

        // Dynamically allocated PDPT/PD/PT pages owned by this PPGTT.
        Vector<phys_addr_t> table_pages_;

        u64 scratch_page_phys_addr_ = 0;
        u64 scratch_pt_phys_addr_ = 0;
        u64 scratch_pd_phys_addr_ = 0;
        u64 scratch_pdpt_phys_addr_ = 0;

        u64 pml4_phys_addr_ = 0;
        gen_pte_t* pml4_virt_ = nullptr;
    };
} // namespace gpu::intel::core

#endif  // VESPERAOS_GPU_INTEL_CORE_INTEL_PPGTT_H
