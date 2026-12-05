// intel_ppgtt.cpp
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

#include "intel_ppgtt.h"

#include <klib/string.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/log.h>
#include <vespera/mm/addr.h>
#include <vespera/mm/memory.h>

namespace gpu::intel::core {
    namespace {
        [[nodiscard]] gen_pte_t encode_leaf(u64 phys_bytes, PpgttCaching caching, bool writable) {
            gen_pte_t pte = phys_bytes | PPGTT_PAGE_PRESENT;

            if (writable) {
                pte |= PPGTT_PAGE_RW;
            }

            const u32 pat_index = static_cast<u32>(caching);
            if (pat_index & (1u << 0)) pte |= PPGTT_PAGE_PWT;
            if (pat_index & (1u << 1)) pte |= PPGTT_PAGE_PCD;
            if (pat_index & (1u << 2)) pte |= PPGTT_PAGE_PAT;

            return pte;
        }

        [[nodiscard]] gen_pte_t encode_table_pointer(u64 phys_bytes) {
            return phys_bytes | PPGTT_PAGE_RW | PPGTT_PAGE_PRESENT;
        }
    } // namespace

    IntelPpgtt::PpgttIndexer::PpgttIndexer(const gfx_addr_t addr) {
        u64 a = gfx_raw(addr);

        pt_i = static_cast<u32>((a / kernel::memory::PAGE_SIZE) % PPGTT_ENTRIES_PER_TABLE);
        a /= kernel::memory::PAGE_SIZE * PPGTT_ENTRIES_PER_TABLE;

        pd_i = static_cast<u32>(a % PPGTT_ENTRIES_PER_TABLE);
        a /= PPGTT_ENTRIES_PER_TABLE;

        pdpt_i = static_cast<u32>(a % PPGTT_ENTRIES_PER_TABLE);
        a /= PPGTT_ENTRIES_PER_TABLE;

        pml4_i = static_cast<u32>(a % PPGTT_ENTRIES_PER_TABLE);
    }

    phys_addr_t IntelPpgtt::alloc_table_page() {
        const phys_addr_t phys = kernel::memory::request_page_phys();
        if (phys_null(phys)) {
            return make_phys(0);
        }
        kernel::memory::map_memory(
            phys_to_virt(phys), phys, (1ULL << PtFlag::ReadWrite), CacheMode::Uncacheable
        );
        return phys;
    }

    void IntelPpgtt::free_table_page(const phys_addr_t phys) {
        if (phys_null(phys)) {
            return;
        }
        kernel::memory::map_memory(
            phys_to_virt(phys), phys, (1ULL << PtFlag::ReadWrite), CacheMode::WriteBack
        );
        kernel::memory::free_page_phys(phys);
    }

    gen_pte_t* IntelPpgtt::table_virt(const u64 phys_addr) {
        return static_cast<gen_pte_t*>(virt_ptr(phys_to_virt(make_phys(phys_addr))));
    }

    bool IntelPpgtt::alloc_scratch_chain() {
        // Scratch page: the leaf every unmapped PT entry points at. Present +
        // read-only, matching Fuchsia's "readable because overfetch isn't
        // supposed to fault" rationale.
        const phys_addr_t scratch_page = alloc_table_page();
        if (phys_null(scratch_page)) {
            Log::error("intel-ppgtt: scratch page allocation failed");
            return false;
        }
        scratch_page_phys_addr_ = phys_raw(scratch_page);
        memset(table_virt(scratch_page_phys_addr_), 0, kernel::memory::PAGE_SIZE);

        // Scratch PT: every entry points at the scratch page.
        const phys_addr_t scratch_pt = alloc_table_page();
        if (phys_null(scratch_pt)) {
            Log::error("intel-ppgtt: scratch PT allocation failed");
            return false;
        }
        scratch_pt_phys_addr_ = phys_raw(scratch_pt);
        {
            gen_pte_t* entries = table_virt(scratch_pt_phys_addr_);
            const gen_pte_t leaf = encode_leaf(scratch_page_phys_addr_, PpgttCaching::NONE, false);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = leaf;
            }
        }

        // Scratch PD: every entry points at the scratch PT.
        const phys_addr_t scratch_pd = alloc_table_page();
        if (phys_null(scratch_pd)) {
            Log::error("intel-ppgtt: scratch PD allocation failed");
            return false;
        }
        scratch_pd_phys_addr_ = phys_raw(scratch_pd);
        {
            gen_pte_t* entries = table_virt(scratch_pd_phys_addr_);
            const gen_pte_t ptr = encode_table_pointer(scratch_pt_phys_addr_);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = ptr;
            }
        }

        // Scratch PDPT: every entry points at the scratch PD.
        const phys_addr_t scratch_pdpt = alloc_table_page();
        if (phys_null(scratch_pdpt)) {
            Log::error("intel-ppgtt: scratch PDPT allocation failed");
            return false;
        }
        scratch_pdpt_phys_addr_ = phys_raw(scratch_pdpt);
        {
            gen_pte_t* entries = table_virt(scratch_pdpt_phys_addr_);
            const gen_pte_t ptr = encode_table_pointer(scratch_pd_phys_addr_);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = ptr;
            }
        }

        return true;
    }

    bool IntelPpgtt::alloc_root() {
        const phys_addr_t pml4 = alloc_table_page();
        if (phys_null(pml4)) {
            Log::error("intel-ppgtt: PML4 allocation failed");
            return false;
        }
        pml4_phys_addr_ = phys_raw(pml4);
        pml4_virt_ = table_virt(pml4_phys_addr_);

        const gen_pte_t ptr = encode_table_pointer(scratch_pdpt_phys_addr_);
        for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
            pml4_virt_[i] = ptr;
        }

        return true;
    }

    bool IntelPpgtt::init() {
        if (!alloc_scratch_chain()) {
            destroy();
            return false;
        }
        if (!alloc_root()) {
            destroy();
            return false;
        }

        kernel::cpu::memory_fence();

        Log::info(
            "intel-ppgtt: initialized, PML4 phys=0x%llx (scratch PDPT=0x%llx PD=0x%llx PT=0x%llx page=0x%llx)",
            pml4_phys_addr_, scratch_pdpt_phys_addr_, scratch_pd_phys_addr_, scratch_pt_phys_addr_,
            scratch_page_phys_addr_
        );

        return true;
    }

    gen_pte_t* IntelPpgtt::ensure_pt(const u32 pml4_i, const u32 pdpt_i, const u32 pd_i) {
        // PML4 entry: allocate a real PDPT if this slot still points at scratch.
        const gen_pte_t pml4_entry = pml4_virt_[pml4_i];
        u64 pdpt_phys_addr = pml4_entry & ~static_cast<u64>(kernel::memory::PAGE_MASK);

        if (pdpt_phys_addr == scratch_pdpt_phys_addr_) {
            const phys_addr_t phys = alloc_table_page();
            if (phys_null(phys)) {
                Log::error("intel-ppgtt: PDPT allocation failed (pml4_i=%u)", pml4_i);
                return nullptr;
            }

            pdpt_phys_addr = phys_raw(phys);
            table_pages_.push_back(phys);

            gen_pte_t* entries = table_virt(pdpt_phys_addr);
            const gen_pte_t ptr = encode_table_pointer(scratch_pd_phys_addr_);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = ptr;
            }

            pml4_virt_[pml4_i] = encode_table_pointer(pdpt_phys_addr);
        }

        // PDPT entry: allocate a real PD if this slot still points at scratch.
        gen_pte_t* pdpt_virt = table_virt(pdpt_phys_addr);
        const gen_pte_t pdpt_entry = pdpt_virt[pdpt_i];
        u64 pd_phys_addr = pdpt_entry & ~static_cast<u64>(kernel::memory::PAGE_MASK);

        if (pd_phys_addr == scratch_pd_phys_addr_) {
            const phys_addr_t phys = alloc_table_page();
            if (phys_null(phys)) {
                Log::error("intel-ppgtt: PD allocation failed (pml4_i=%u pdpt_i=%u)", pml4_i, pdpt_i);
                return nullptr;
            }

            pd_phys_addr = phys_raw(phys);
            table_pages_.push_back(phys);

            gen_pte_t* entries = table_virt(pd_phys_addr);
            const gen_pte_t ptr = encode_table_pointer(scratch_pt_phys_addr_);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = ptr;
            }

            pdpt_virt[pdpt_i] = encode_table_pointer(pd_phys_addr);
        }

        // PD entry: allocate a real PT if this slot still points at scratch.
        gen_pte_t* pd_virt = table_virt(pd_phys_addr);
        const gen_pte_t pd_entry = pd_virt[pd_i];
        u64 pt_phys_addr = pd_entry & ~static_cast<u64>(kernel::memory::PAGE_MASK);

        if (pt_phys_addr == scratch_pt_phys_addr_) {
            const phys_addr_t phys = alloc_table_page();
            if (phys_null(phys)) {
                Log::error("intel-ppgtt: PT allocation failed (pml4_i=%u pdpt_i=%u pd_i=%u)", pml4_i, pdpt_i, pd_i);
                return nullptr;
            }

            pt_phys_addr = phys_raw(phys);
            table_pages_.push_back(phys);

            gen_pte_t* entries = table_virt(pt_phys_addr);
            const gen_pte_t leaf = encode_leaf(scratch_page_phys_addr_, PpgttCaching::NONE, false);
            for (usize i = 0; i < PPGTT_ENTRIES_PER_TABLE; i++) {
                entries[i] = leaf;
            }

            pd_virt[pd_i] = encode_table_pointer(pt_phys_addr);
        }

        return table_virt(pt_phys_addr);
    }

    bool IntelPpgtt::insert_range(
        const gfx_addr_t gpu_addr, const phys_addr_t phys_start, const usize size,
        const PpgttCaching caching, const bool writable
    ) {
        if (gfx_raw(gpu_addr) & kernel::memory::PAGE_MASK) {
            Log::error("intel-ppgtt: insert_range gpu_addr not page-aligned: 0x%llx", gfx_raw(gpu_addr));
            return false;
        }
        if (size & kernel::memory::PAGE_MASK) {
            Log::error("intel-ppgtt: insert_range size not page-aligned: 0x%llx", static_cast<u64>(size));
            return false;
        }

        const usize page_count = size / kernel::memory::PAGE_SIZE;
        const u64 phys_base = phys_raw(phys_start);

        for (usize page = 0; page < page_count; page++) {
            const gfx_addr_t page_gpu_addr = gfx_add(gpu_addr, page * kernel::memory::PAGE_SIZE);
            const u64 page_phys = phys_base + page * kernel::memory::PAGE_SIZE;

            const PpgttIndexer indexer(page_gpu_addr);

            gen_pte_t* pt = ensure_pt(indexer.pml4_i, indexer.pdpt_i, indexer.pd_i);
            if (!pt) {
                Log::error("intel-ppgtt: insert_range failed at page %u/%u", static_cast<u32>(page),
                           static_cast<u32>(page_count));
                if (page > 0) {
                    clear_range(gpu_addr, page * kernel::memory::PAGE_SIZE);
                }
                return false;
            }

            pt[indexer.pt_i] = encode_leaf(page_phys, caching, writable);
        }

        kernel::cpu::memory_fence();
        return true;
    }

    bool IntelPpgtt::clear_range(const gfx_addr_t gpu_addr, const usize size) {
        if ((gfx_raw(gpu_addr) & kernel::memory::PAGE_MASK) || (size & kernel::memory::PAGE_MASK)) {
            return false;
        }
        if (!pml4_virt_) {
            return false;
        }

        const usize page_count = size / kernel::memory::PAGE_SIZE;
        const gen_pte_t scratch_pte = encode_leaf(scratch_page_phys_addr_, PpgttCaching::NONE, false);

        for (usize page = 0; page < page_count; page++) {
            const PpgttIndexer idx(gfx_add(gpu_addr, page * kernel::memory::PAGE_SIZE));

            const u64 pdpt_phys = pml4_virt_[idx.pml4_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
            if (pdpt_phys == scratch_pdpt_phys_addr_) {
                continue;
            }

            const u64 pd_phys = table_virt(pdpt_phys)[idx.pdpt_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
            if (pd_phys == scratch_pd_phys_addr_) {
                continue;
            }

            const u64 pt_phys = table_virt(pd_phys)[idx.pd_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
            if (pt_phys == scratch_pt_phys_addr_) {
                continue;
            }

            table_virt(pt_phys)[idx.pt_i] = scratch_pte;
        }

        kernel::cpu::memory_fence();
        return true;
    }

    void* IntelPpgtt::gpu_to_virt(const gfx_addr_t gpu_addr) const {
        if (!pml4_virt_) {
            return nullptr;
        }

        const PpgttIndexer indexer(gpu_addr);

        const u64 pdpt_phys = pml4_virt_[indexer.pml4_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
        const gen_pte_t* pdpt = table_virt(pdpt_phys);

        const u64 pd_phys = pdpt[indexer.pdpt_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
        const gen_pte_t* pd = table_virt(pd_phys);

        const u64 pt_phys = pd[indexer.pd_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
        const gen_pte_t* pt = table_virt(pt_phys);

        const u64 page_phys = pt[indexer.pt_i] & ~static_cast<u64>(kernel::memory::PAGE_MASK);
        const u64 page_off = gfx_raw(gpu_addr) & kernel::memory::PAGE_MASK;

        return static_cast<u8*>(virt_ptr(phys_to_virt(make_phys(page_phys)))) + page_off;
    }

    void IntelPpgtt::destroy() {
        for (usize i = 0; i < table_pages_.size(); i++) {
            free_table_page(table_pages_[i]);
        }
        table_pages_.clear();

        if (pml4_phys_addr_ != 0) {
            free_table_page(make_phys(pml4_phys_addr_));
            pml4_phys_addr_ = 0;
            pml4_virt_ = nullptr;
        }
        if (scratch_pdpt_phys_addr_ != 0) {
            free_table_page(make_phys(scratch_pdpt_phys_addr_));
            scratch_pdpt_phys_addr_ = 0;
        }
        if (scratch_pd_phys_addr_ != 0) {
            free_table_page(make_phys(scratch_pd_phys_addr_));
            scratch_pd_phys_addr_ = 0;
        }
        if (scratch_pt_phys_addr_ != 0) {
            free_table_page(make_phys(scratch_pt_phys_addr_));
            scratch_pt_phys_addr_ = 0;
        }
        if (scratch_page_phys_addr_ != 0) {
            free_table_page(make_phys(scratch_page_phys_addr_));
            scratch_page_phys_addr_ = 0;
        }
    }

    void IntelPpgtt::dump_batch_buffer(const gfx_addr_t batch_addr, const u32 batch_len) const {
        Log::log_dbc("intel-ppgtt: batch dump addr=0x%llx len=%u", gfx_raw(batch_addr), batch_len);

        const u32 dword_count = batch_len / sizeof(u32);
        for (u32 i = 0; i < dword_count; i += 4) {
            const gfx_addr_t line_addr = gfx_add(batch_addr, i * sizeof(u32));

            const u32* w0 = static_cast<const u32*>(gpu_to_virt(line_addr));
            const u32 v0 = w0 ? *w0 : 0xDEADBEEF;
            const u32 v1 = (i + 1 < dword_count)
                               ? *(static_cast<const u32*>(gpu_to_virt(gfx_add(batch_addr, (i + 1) * 4))))
                               : 0;
            const u32 v2 = (i + 2 < dword_count)
                               ? *(static_cast<const u32*>(gpu_to_virt(gfx_add(batch_addr, (i + 2) * 4))))
                               : 0;
            const u32 v3 = (i + 3 < dword_count)
                               ? *(static_cast<const u32*>(gpu_to_virt(gfx_add(batch_addr, (i + 3) * 4))))
                               : 0;

            Log::log_dbc("  [0x%04x] %08x %08x %08x %08x", i * 4, v0, v1, v2, v3);
        }
    }
} // namespace gpu::intel::core
