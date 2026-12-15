// ext4.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.08.25.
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

#include "ext4.h"

#include <klib/string.h>
#include <klib/vector.h>
#include <vespera/mm/memory.h>
#include <vespera/security/credentials.h>
#include <uapi/vespera/time.h>

#include "ext4_time.h"
#include <vespera/log.h>
#include "klib/result.h"
#include "uapi/vespera/stat.h"

constexpr usize bytes_to_pages(usize bytes) {
    return (bytes + kernel::memory::PAGE_MASK) / kernel::memory::PAGE_SIZE;
}

namespace ext4 {
    FileSystem::FileSystem(BlockDevice* device)
        : device_(device)
          , sector_size_(device->get_sector_size())
          , valid_(false)
          , lru_counter_(0) {
        fs_lock_.init();
        constexpr usize inode_cache_pages = bytes_to_pages(sizeof(InodeCacheEntry) * EXT4_INODE_CACHE_SIZE);
        constexpr usize block_cache_pages = bytes_to_pages(sizeof(BlockCacheEntry) * EXT4_BLOCK_CACHE_SIZE);

        inode_cache_ = static_cast<InodeCacheEntry*>(virt_ptr(kernel::memory::request_pages(inode_cache_pages)));
        block_cache_ = static_cast<BlockCacheEntry*>(virt_ptr(kernel::memory::request_pages(block_cache_pages)));

        if (inode_cache_) {
            for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
                new(&inode_cache_[i]) InodeCacheEntry();
            }
        }
        if (block_cache_) {
            memset(block_cache_, 0, sizeof(BlockCacheEntry) * EXT4_BLOCK_CACHE_SIZE);
        }

        valid_ = read_superblock();

        if (valid_) {
            const u32 bsize = get_block_size();
            const usize slab_pages = bytes_to_pages(static_cast<usize>(EXT4_BLOCK_CACHE_SIZE) * bsize);
            block_data_slab_ = static_cast<u8*>(virt_ptr(kernel::memory::request_pages(slab_pages)));

            if (block_data_slab_) {
                memset(block_data_slab_, 0, static_cast<usize>(EXT4_BLOCK_CACHE_SIZE) * bsize);
                for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
                    block_cache_[i].data = block_data_slab_ + static_cast<usize>(i) * bsize;
                    block_cache_[i].valid = false;
                    block_cache_[i].dirty = false;
                    block_cache_[i].block_no = 0;
                    block_cache_[i].lru_seq = 0;
                }
            }
        }
    }

    FileSystem::~FileSystem() {
        if (!device_lost_) {
            sync();
        }

        if (block_cache_) {
            constexpr usize block_cache_pages = bytes_to_pages(sizeof(BlockCacheEntry) * EXT4_BLOCK_CACHE_SIZE);
            kernel::memory::free_pages(make_virt(block_cache_), block_cache_pages);
            block_cache_ = nullptr;
        }

        if (block_data_slab_) {
            const u32 bsize = get_block_size();
            const usize slab_pages = bytes_to_pages(static_cast<usize>(EXT4_BLOCK_CACHE_SIZE) * bsize);
            kernel::memory::free_pages(make_virt(block_data_slab_), slab_pages);
            block_data_slab_ = nullptr;
        }

        if (inode_cache_) {
            for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
                inode_cache_[i].~InodeCacheEntry();
            }
            constexpr usize inode_cache_pages = bytes_to_pages(sizeof(InodeCacheEntry) * EXT4_INODE_CACHE_SIZE);
            kernel::memory::free_pages(make_virt(inode_cache_), inode_cache_pages);
            inode_cache_ = nullptr;
        }
    }

    VoidResult FileSystem::sync() const {
        kernel::MutexGuard guard(fs_lock_);
        flush_inode_cache_locked();
        flush_block_cache();
        return VoidResult::ok();
    }

    void FileSystem::flush_inode_cache() const {
        kernel::MutexGuard guard(fs_lock_);
        flush_inode_cache_locked();
    }

    void FileSystem::flush_inode_cache_locked() const {
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && inode_cache_[i].dirty) {
                write_inode_raw(inode_cache_[i].inode_no, inode_cache_[i].inode);
                inode_cache_[i].dirty = false;
            }
        }
    }

    void FileSystem::flush_block_cache() const {
        for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
            if (block_cache_[i].valid && block_cache_[i].dirty) {
                write_block_raw(block_cache_[i].block_no, block_cache_[i].data, get_block_size());
                block_cache_[i].dirty = false;
            }
        }
    }

    // superblock

    bool FileSystem::read_superblock() {
        const u32 start_sector = SUPERBLOCK_OFFSET / sector_size_;
        const u32 sector_count = (sizeof(Ext4Superblock) + sector_size_ - 1) / sector_size_;
        const u32 buf_size = sector_count * sector_size_;

        auto* buf = static_cast<u8*>(kernel::memory::malloc(buf_size));
        if (!buf) return false;

        const bool ok = device_->read(start_sector, sector_count, buf, buf_size);
        if (ok) memcpy(&superblock_, buf, sizeof(Ext4Superblock));
        kernel::memory::free(buf);

        if (!ok) return false;

        if (superblock_.s_magic != EXT4_MAGIC) {
            return false;
        }

        return true;
    }

    bool FileSystem::write_superblock() const {
        const u32 bsize = get_block_size();
        const u64 sb_block = SUPERBLOCK_OFFSET / bsize;
        const u32 sb_off_in_block = SUPERBLOCK_OFFSET % bsize;

        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return false;

        // Read-modify-write so we don't clobber the rest of the block (only
        // matters when bsize > 1024, i.e. the superblock shares its block
        // with other data).
        bool ok = read_block(sb_block, buf, bsize);
        if (ok) {
            memcpy(buf + sb_off_in_block, &superblock_, sizeof(Ext4Superblock));
            ok = write_block(sb_block, buf, bsize);
        }

        kernel::memory::free(buf);
        return ok;
    }

    // block io (Cached & Raw)

    bool FileSystem::read_block_raw(u64 block, void* buf, u32 buf_size) const {
        const u64 bsize = get_block_size();
        const u64 start_byte = block * bsize;
        const u64 start_sector = start_byte / sector_size_;
        const u32 count = (bsize + sector_size_ - 1) / sector_size_;
        if (!device_->read(start_sector, count, buf, buf_size)) {
            Log::error("ext4: read of block %llu failed", static_cast<unsigned long long>(block));
            return false;
        }
        return true;
    }

    bool FileSystem::write_block_raw(u64 block, const void* buf, u32 buf_size) const {
        const u64 bsize = get_block_size();
        const u64 start_byte = block * bsize;
        const u64 start_sector = start_byte / sector_size_;
        const u32 count = (bsize + sector_size_ - 1) / sector_size_;
        if (!device_->write(start_sector, count, buf, buf_size)) {
            Log::error("ext4: write of block %llu failed", static_cast<unsigned long long>(block));
            return false;
        }
        return true;
    }

    bool FileSystem::read_block(u64 block, void* buf, u32 buf_size) const {
        // 1. Suche im Block-Cache
        for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
            if (block_cache_[i].valid && block_cache_[i].block_no == block) {
                block_cache_[i].lru_seq = ++lru_counter_;
                const u32 copy_size = (buf_size < get_block_size()) ? buf_size : get_block_size();
                memcpy(buf, block_cache_[i].data, copy_size);
                return true;
            }
        }

        // 2. Cache-Miss: Finde freien Slot oder evictiere ältesten (LRU)
        u32 victim_idx = 0;
        u32 min_lru = 0xFFFFFFFF;
        bool found_empty = false;

        for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
            if (!block_cache_[i].valid) {
                victim_idx = i;
                found_empty = true;
                break;
            }
            if (block_cache_[i].lru_seq < min_lru) {
                min_lru = block_cache_[i].lru_seq;
                victim_idx = i;
            }
        }

        if (!found_empty && block_cache_[victim_idx].dirty) {
            if (!write_block_raw(block_cache_[victim_idx].block_no, block_cache_[victim_idx].data, get_block_size())) {
                return false;
            }
            block_cache_[victim_idx].dirty = false;
        }

        if (!read_block_raw(block, block_cache_[victim_idx].data, get_block_size())) {
            return false;
        }

        block_cache_[victim_idx].block_no = block;
        block_cache_[victim_idx].valid = true;
        block_cache_[victim_idx].dirty = false;
        block_cache_[victim_idx].lru_seq = ++lru_counter_;

        const u32 copy_size = (buf_size < get_block_size()) ? buf_size : get_block_size();
        memcpy(buf, block_cache_[victim_idx].data, copy_size);
        return true;
    }

    bool FileSystem::write_block(u64 block, const void* buf, u32 buf_size) const {
        // 1. Suche im Block-Cache
        for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
            if (block_cache_[i].valid && block_cache_[i].block_no == block) {
                block_cache_[i].lru_seq = ++lru_counter_;
                const u32 copy_size = (buf_size < get_block_size()) ? buf_size : get_block_size();
                memcpy(block_cache_[i].data, buf, copy_size);
                block_cache_[i].dirty = true;
                return true;
            }
        }

        // 2. Cache-Miss: Finde freien Slot oder evictiere ältesten (LRU)
        u32 victim_idx = 0;
        u32 min_lru = 0xFFFFFFFF;
        bool found_empty = false;

        for (u32 i = 0; i < EXT4_BLOCK_CACHE_SIZE; ++i) {
            if (!block_cache_[i].valid) {
                victim_idx = i;
                found_empty = true;
                break;
            }
            if (block_cache_[i].lru_seq < min_lru) {
                min_lru = block_cache_[i].lru_seq;
                victim_idx = i;
            }
        }

        // Falls Slot dirty ist, wegschreiben
        if (!found_empty && block_cache_[victim_idx].dirty) {
            if (!write_block_raw(block_cache_[victim_idx].block_no, block_cache_[victim_idx].data, get_block_size())) {
                return false;
            }
            block_cache_[victim_idx].dirty = false;
        }

        // Bei einem unvollständigen Block-Schreibvorgang lesen wir zuerst den alten Block ein
        if (buf_size < get_block_size()) {
            if (!read_block_raw(block, block_cache_[victim_idx].data, get_block_size())) {
                return false;
            }
        }

        const u32 copy_size = (buf_size < get_block_size()) ? buf_size : get_block_size();
        memcpy(block_cache_[victim_idx].data, buf, copy_size);
        block_cache_[victim_idx].block_no = block;
        block_cache_[victim_idx].valid = true;
        block_cache_[victim_idx].dirty = true;
        block_cache_[victim_idx].lru_seq = ++lru_counter_;

        return true;
    }

    // group descriptor

    // Actual on-disk size of a single group descriptor.
    u32 FileSystem::group_desc_stride() const {
        if ((superblock_.s_feature_incompat & EXT4_INCOMPAT_64BIT) && superblock_.s_desc_size != 0) {
            return superblock_.s_desc_size;
        }
        return 32;
    }

    static u64 group_desc_offset(u32 group, u32 bsize, u32 desc_stride) {
        const u64 gd_table_block = (bsize == 1024) ? 2 : 1;
        return gd_table_block * bsize + static_cast<u64>(group) * desc_stride;
    }

    bool FileSystem::read_group_desc(u32 group, GroupDesc& out_gd) const {
        const u32 bsize = get_block_size();
        const u32 desc_stride = group_desc_stride();
        const u64 gd_offset = group_desc_offset(group, bsize, desc_stride);
        const u64 gd_block = gd_offset / bsize;
        const u32 off_in_block = static_cast<u32>(gd_offset % bsize);

        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return false;

        const bool ok = read_block(gd_block, buf, bsize);
        if (ok) {
            out_gd = GroupDesc{};
            // Only copy as many bytes as actually exist on disk for this
            // descriptor (32 on legacy filesystems, 64 with the 64bit
            // feature) - never read past what's really there.
            const u32 copy_size = desc_stride < sizeof(GroupDesc) ? desc_stride : sizeof(GroupDesc);
            memcpy(&out_gd, buf + off_in_block, copy_size);
        }

        kernel::memory::free(buf);
        return ok;
    }

    bool FileSystem::write_group_desc(u32 group, const GroupDesc& gd) const {
        const u32 bsize = get_block_size();
        const u32 desc_stride = group_desc_stride();
        const u64 gd_offset = group_desc_offset(group, bsize, desc_stride);
        const u64 gd_block = gd_offset / bsize;
        const u32 off_in_block = static_cast<u32>(gd_offset % bsize);

        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return false;

        // Read-modify-write um benachbarte Deskriptoren im selben Block nicht
        // zu beschädigen.
        bool ok = read_block(gd_block, buf, bsize);
        if (ok) {
            const u32 copy_size = desc_stride < sizeof(GroupDesc) ? desc_stride : sizeof(GroupDesc);
            memcpy(buf + off_in_block, &gd, copy_size);
            ok = write_block(gd_block, buf, bsize);
        }

        kernel::memory::free(buf);
        return ok;
    }

    // inode (Cached & Raw)

    u64 FileSystem::inode_disk_offset(u32 inode_no, u32& out_inode_size) const {
        if (inode_no == 0) return 0;

        const u32 inodes_per_group = superblock_.s_inodes_per_group;
        const u32 group = (inode_no - 1) / inodes_per_group;
        const u32 index = (inode_no - 1) % inodes_per_group;

        GroupDesc gd{};
        if (!read_group_desc(group, gd)) return 0;

        u64 inode_table_block = gd.bg_inode_table_lo;
        if (inode_table_block == 0) {
            inode_table_block = (get_block_size() == 1024) ? 5 : 1;
        }

        out_inode_size = (superblock_.s_inode_size == 0) ? DEFAULT_INODE_SIZE : superblock_.s_inode_size;
        return inode_table_block * get_block_size() + static_cast<u64>(index) * out_inode_size;
    }

    bool FileSystem::read_inode_raw(u32 inode_no, Inode& out_inode) const {
        if (inode_no == 0) return false;

        u32 inode_size = 0;
        const u64 inode_offset = inode_disk_offset(inode_no, inode_size);
        if (inode_offset == 0) return false;

        const u64 start_sector = inode_offset / sector_size_;
        const u32 count = (inode_size + sector_size_ - 1) / sector_size_;
        const u32 buf_size = count * sector_size_;

        auto* buf = static_cast<u8*>(kernel::memory::malloc(buf_size));
        if (!buf) return false;

        const bool ok = device_->read(start_sector, count, buf, buf_size);
        if (ok) {
            memcpy(&out_inode, buf + (inode_offset % sector_size_), sizeof(Inode));
        }

        kernel::memory::free(buf);
        return ok;
    }

    bool FileSystem::write_inode_raw(u32 inode_no, const Inode& inode) const {
        u32 inode_size = 0;
        const u64 inode_offset = inode_disk_offset(inode_no, inode_size);
        if (inode_offset == 0) return false;

        const u64 start_sector = inode_offset / sector_size_;
        const u32 count = (inode_size + sector_size_ - 1) / sector_size_;
        const u32 buf_size = count * sector_size_;

        auto* buf = static_cast<u8*>(kernel::memory::malloc(buf_size));
        if (!buf) return false;

        // Read-modify-write um zusätzliche Inode-Felder zu erhalten.
        bool ok = device_->read(start_sector, count, buf, buf_size);
        if (ok) {
            memcpy(buf + (inode_offset % sector_size_), &inode, sizeof(Inode));
            ok = device_->write(start_sector, count, buf, buf_size);
        }

        kernel::memory::free(buf);
        return ok;
    }

    bool FileSystem::read_inode(u32 inode_no, Inode& out_inode) const {
        if (inode_no == 0) return false;

        // 1. Suche im Inode-Cache
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && inode_cache_[i].inode_no == inode_no) {
                inode_cache_[i].lru_seq = ++lru_counter_;
                out_inode = inode_cache_[i].inode;
                return true;
            }
        }

        // 2. Cache-Miss: Finde freien Slot oder evictiere ältesten (LRU)
        u32 victim_idx = 0;
        u32 min_lru = 0xFFFFFFFF;
        bool found_empty = false;

        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (!inode_cache_[i].valid) {
                victim_idx = i;
                found_empty = true;
                break;
            }
            if (inode_cache_[i].lru_seq < min_lru) {
                min_lru = inode_cache_[i].lru_seq;
                victim_idx = i;
            }
        }

        // Wenn der evictierte Slot dirty ist, schreiben wir ihn auf Platte zurück
        if (!found_empty && inode_cache_[victim_idx].dirty) {
            if (!write_inode_raw(inode_cache_[victim_idx].inode_no, inode_cache_[victim_idx].inode)) {
                return false;
            }
            inode_cache_[victim_idx].dirty = false;
        }

        // Raw-Lesevorgang von Platte
        Inode disk_inode{};
        if (!read_inode_raw(inode_no, disk_inode)) {
            return false;
        }

        // Cache füllen
        inode_cache_[victim_idx].inode_no = inode_no;
        inode_cache_[victim_idx].inode = disk_inode;
        inode_cache_[victim_idx].valid = true;
        inode_cache_[victim_idx].dirty = false;
        inode_cache_[victim_idx].lru_seq = ++lru_counter_;

        // Extent-Cache parallel füllen
        inode_cache_[victim_idx].extents.clear();
        if (!parse_extents_raw(disk_inode, inode_cache_[victim_idx].extents)) {
            inode_cache_[victim_idx].extents.clear();
        }

        out_inode = disk_inode;
        return true;
    }

    bool FileSystem::write_inode(u32 inode_no, const Inode& inode) const {
        if (inode_no == 0) return false;

        // 1. Suche im Inode-Cache und aktualisiere ihn (Lazy atime profitiert hier direkt!)
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && inode_cache_[i].inode_no == inode_no) {
                inode_cache_[i].inode = inode;
                inode_cache_[i].dirty = true;
                inode_cache_[i].lru_seq = ++lru_counter_;

                // Extent-Cache aktualisieren, da sich Inode geändert haben könnte
                inode_cache_[i].extents.clear();
                if (!parse_extents_raw(inode, inode_cache_[i].extents)) {
                    inode_cache_[i].extents.clear();
                }
                return true;
            }
        }

        // 2. Cache-Miss: LRU-Verdrängung
        u32 victim_idx = 0;
        u32 min_lru = 0xFFFFFFFF;
        bool found_empty = false;

        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (!inode_cache_[i].valid) {
                victim_idx = i;
                found_empty = true;
                break;
            }
            if (inode_cache_[i].lru_seq < min_lru) {
                min_lru = inode_cache_[i].lru_seq;
                victim_idx = i;
            }
        }

        // Falls dirty wegschreiben
        if (!found_empty && inode_cache_[victim_idx].dirty) {
            if (!write_inode_raw(inode_cache_[victim_idx].inode_no, inode_cache_[victim_idx].inode)) {
                return false;
            }
            inode_cache_[victim_idx].dirty = false;
        }

        inode_cache_[victim_idx].inode_no = inode_no;
        inode_cache_[victim_idx].inode = inode;
        inode_cache_[victim_idx].valid = true;
        inode_cache_[victim_idx].dirty = true; // Später wegschreiben (Write-Back)
        inode_cache_[victim_idx].lru_seq = ++lru_counter_;

        inode_cache_[victim_idx].extents.clear();
        if (!parse_extents_raw(inode, inode_cache_[victim_idx].extents)) {
            inode_cache_[victim_idx].extents.clear();
        }

        return true;
    }

    Result<u32> FileSystem::alloc_inode(u32 preferred_group) {
        const u32 bsize = get_block_size();
        const u32 inodes_per_group = superblock_.s_inodes_per_group;
        const u32 total_groups = (superblock_.s_inodes_count + inodes_per_group - 1) / inodes_per_group;

        auto* bitmap = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!bitmap) return Result<u32>::err(Error::NoMem);

        bool io_error = false;

        for (u32 pass = 0; pass < total_groups; ++pass) {
            const u32 group = (preferred_group + pass) % total_groups;

            GroupDesc gd{};
            if (!read_group_desc(group, gd)) {
                io_error = true;
                continue;
            }
            if (gd.bg_free_inodes_count_lo == 0) continue;
            if (!read_block(gd.bg_inode_bitmap_lo, bitmap, bsize)) {
                io_error = true;
                continue;
            }

            const u32 inodes_in_group = (group == total_groups - 1)
                                            ? ((superblock_.s_inodes_count - 1) % inodes_per_group + 1)
                                            : inodes_per_group;

            for (u32 byte = 0; byte < (inodes_in_group + 7) / 8; ++byte) {
                if (bitmap[byte] == 0xFF) continue;

                for (u32 bit = 0; bit < 8; ++bit) {
                    if (bitmap[byte] & (1u << bit)) continue;

                    const u32 inode_no = group * inodes_per_group + byte * 8 + bit + 1;
                    if (inode_no < EXT4_FIRST_INODE) continue; // Reservierte Inodes

                    bitmap[byte] |= (1u << bit);
                    if (!write_block(gd.bg_inode_bitmap_lo, bitmap, bsize)) {
                        Log::error("ext4: alloc_inode: cannot write inode bitmap of group %u", group);
                        kernel::memory::free(bitmap);
                        return Result<u32>::err(Error::Io);
                    }

                    gd.bg_free_inodes_count_lo--;
                    if (!write_group_desc(group, gd)) {
                        Log::error("ext4: alloc_inode: cannot write group descriptor %u, rolling back", group);
                        bitmap[byte] &= ~(1u << bit);
                        (void) write_block(gd.bg_inode_bitmap_lo, bitmap, bsize);
                        kernel::memory::free(bitmap);
                        return Result<u32>::err(Error::Io);
                    }

                    superblock_.s_free_inodes_count--;
                    if (!write_superblock()) {
                        Log::error("ext4: alloc_inode: cannot write superblock, rolling back");
                        superblock_.s_free_inodes_count++;
                        gd.bg_free_inodes_count_lo++;
                        (void) write_group_desc(group, gd);
                        bitmap[byte] &= ~(1u << bit);
                        (void) write_block(gd.bg_inode_bitmap_lo, bitmap, bsize);
                        kernel::memory::free(bitmap);
                        return Result<u32>::err(Error::Io);
                    }

                    kernel::memory::free(bitmap);
                    return Result<u32>::ok(inode_no);
                }
            }
        }

        kernel::memory::free(bitmap);
        return Result<u32>::err(io_error ? Error::Io : Error::NoSpc);
    }

    VoidResult FileSystem::init_inode(u32 inode_no, u16 mode) const {
        Inode inode{};
        memset(&inode, 0, sizeof(Inode));

        inode.i_mode = mode;
        inode.i_links_count = 1;
        time::set_creation(inode);

        auto cred = kernel::security::current_credentials();
        if (!cred) return VoidResult::err(Error::Perm);

        inode.i_uid = static_cast<u16>(cred->uid);
        inode.i_gid = static_cast<u16>(cred->gid);
        inode.i_uid_high = static_cast<u16>(cred->uid >> 16);
        inode.i_gid_high = static_cast<u16>(cred->gid >> 16);

        auto* eh = reinterpret_cast<ExtentHeader*>(&inode.i_block[0]);
        eh->eh_magic = EXT4_EXTENT_MAGIC;
        eh->eh_entries = 0;
        eh->eh_max = EXT4_MAX_INLINE_EXTENTS;
        eh->eh_depth = 0;
        eh->eh_generation = 0;

        inode.i_flags |= 0x00080000u; // EXT4_EXTENTS_FL

        if (!write_inode(inode_no, inode)) return VoidResult::err(Error::Io);
        return VoidResult::ok();
    }

    VoidResult FileSystem::free_inode(u32 inode_no) {
        if (inode_no == 0) return VoidResult::err(Error::Inval);

        // Ungültig machen im Inode-Cache falls vorhanden
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && inode_cache_[i].inode_no == inode_no) {
                inode_cache_[i].valid = false;
                inode_cache_[i].dirty = false;
                inode_cache_[i].extents.clear();
            }
        }

        const u32 bsize = get_block_size();
        const u32 inodes_per_group = superblock_.s_inodes_per_group;
        const u32 group = (inode_no - 1) / inodes_per_group;
        const u32 index = (inode_no - 1) % inodes_per_group;

        GroupDesc gd{};
        if (!read_group_desc(group, gd)) return VoidResult::err(Error::Io);

        auto* bitmap = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!bitmap) return VoidResult::err(Error::NoMem);

        if (!read_block(gd.bg_inode_bitmap_lo, bitmap, bsize)) {
            kernel::memory::free(bitmap);
            return VoidResult::err(Error::Io);
        }

        const u32 byte = index / 8;
        const u32 bit = index % 8;

        if (!(bitmap[byte] & (1u << bit))) {
            kernel::memory::free(bitmap);
            return VoidResult::ok(); // Bereits frei
        }

        bitmap[byte] &= ~(1u << bit);

        if (!write_block(gd.bg_inode_bitmap_lo, bitmap, bsize)) {
            Log::error("ext4: free_inode: cannot write inode bitmap of group %u", group);
            kernel::memory::free(bitmap);
            return VoidResult::err(Error::Io);
        }

        kernel::memory::free(bitmap);

        gd.bg_free_inodes_count_lo++;
        if (!write_group_desc(group, gd)) {
            Log::error("ext4: free_inode: cannot write group descriptor %u", group);
            return VoidResult::err(Error::Io);
        }

        superblock_.s_free_inodes_count++;
        if (!write_superblock()) {
            Log::error("ext4: free_inode: cannot write superblock");
            return VoidResult::err(Error::Io);
        }

        return VoidResult::ok();
    }

    void FileSystem::free_inode_best_effort(u32 inode_no) {
        const VoidResult r = free_inode(inode_no);
        if (r.is_err()) Log::warning("ext4: inode %u leaked, cleanup after an earlier error failed", inode_no);
    }

    // directory entry insert

    VoidResult FileSystem::dir_add_entry(u32 dir_inode_no, const char* name, u32 child_inode, DirEntryType type) {
        const u32 bsize = get_block_size();
        const u8 name_len = static_cast<u8>(strlen(name));
        const u16 needed = static_cast<u16>((sizeof(DirEntry) + name_len + 3u) & ~3u);

        Inode dir_inode{};
        if (!read_inode(dir_inode_no, dir_inode)) return VoidResult::err(Error::Io);

        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) return VoidResult::err(Error::NoMem);

        const u64 dir_size = inode_get_size(dir_inode);
        const u32 block_count = static_cast<u32>((dir_size + bsize - 1) / bsize);

        // Pass 1: Suche nach Slack-Space in bestehendem Verzeichnis-Block
        for (u32 lblock = 0; lblock < block_count; ++lblock) {
            u64 pblock = 0;
            if (!map_logical_to_physical(dir_inode, lblock, pblock)) continue;
            if (!read_block(pblock, block_buf, bsize)) continue;

            usize offset = 0;
            while (offset + sizeof(DirEntry) <= bsize) {
                auto* de = reinterpret_cast<DirEntry*>(block_buf + offset);
                if (de->rec_len == 0) break;

                const u16 de_min = static_cast<u16>((sizeof(DirEntry) + de->name_len + 3u) & ~3u);
                const u16 slack = de->rec_len - de_min;

                if (de->inode == 0) {
                    if (de->rec_len >= needed) {
                        de->inode = child_inode;
                        de->file_type = static_cast<u8>(type);
                        de->name_len = name_len;
                        memcpy(de->name, name, name_len);

                        const bool ok = write_block(pblock, block_buf, bsize);
                        kernel::memory::free(block_buf);
                        return ok ? VoidResult::ok() : VoidResult::err(Error::Io);
                    }
                } else if (slack >= needed) {
                    const u16 old_rec = de->rec_len;
                    de->rec_len = de_min;

                    auto* ne = reinterpret_cast<DirEntry*>(block_buf + offset + de_min);
                    ne->inode = child_inode;
                    ne->rec_len = old_rec - de_min;
                    ne->name_len = name_len;
                    ne->file_type = static_cast<u8>(type);
                    memcpy(ne->name, name, name_len);

                    const bool ok = write_block(pblock, block_buf, bsize);
                    kernel::memory::free(block_buf);
                    return ok ? VoidResult::ok() : VoidResult::err(Error::Io);
                }

                offset += de->rec_len;
            }
        }

        // Pass 2: Kein Slack-Space gefunden -> neuen Verzeichnis-Block allokieren
        const Result<u64> new_block = alloc_block(0);
        if (new_block.is_err()) {
            kernel::memory::free(block_buf);
            return VoidResult::err(new_block.error());
        }
        const u64 new_pblock = new_block.unwrap();

        memset(block_buf, 0, bsize);
        auto* de = reinterpret_cast<DirEntry*>(block_buf);
        de->inode = child_inode;
        de->rec_len = static_cast<u16>(bsize);
        de->name_len = name_len;
        de->file_type = static_cast<u8>(type);
        memcpy(de->name, name, name_len);

        if (!write_block(new_pblock, block_buf, bsize)) {
            kernel::memory::free(block_buf);
            free_block_best_effort(new_pblock);
            return VoidResult::err(Error::Io);
        }

        kernel::memory::free(block_buf);

        const u32 new_lblock = block_count;
        const VoidResult appended = extent_tree_append(dir_inode, new_lblock, new_pblock);
        if (appended.is_err()) {
            free_block_best_effort(new_pblock);
            return appended;
        }

        const u64 old_blocks_512 =
            static_cast<u64>(dir_inode.i_blocks_lo) | (static_cast<u64>(dir_inode.i_blocks_high) << 32);
        const u64 new_blocks_512 = old_blocks_512 + bsize / 512;
        dir_inode.i_blocks_lo = static_cast<u32>(new_blocks_512 & 0xFFFFFFFFu);
        dir_inode.i_blocks_high = static_cast<u16>(new_blocks_512 >> 32);

        inode_set_size(dir_inode, dir_size + bsize);

        if (!write_inode(dir_inode_no, dir_inode)) return VoidResult::err(Error::Io);
        return VoidResult::ok();
    }

    u32 FileSystem::dir_find_entry(const u32 dir_inode_no, const char* name) const {
        const auto name_len = static_cast<u8>(strlen(name));

        Inode dir_inode{};
        if (!read_inode(dir_inode_no, dir_inode)) return 0;

        const u32 bsize = get_block_size();
        const u32 block_count = static_cast<u32>((inode_get_size(dir_inode) + bsize - 1) / bsize);

        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) return 0;

        for (u32 lblock = 0; lblock < block_count; ++lblock) {
            u64 pblock = 0;
            if (!map_logical_to_physical(dir_inode, lblock, pblock)) continue;
            if (!read_block(pblock, block_buf, bsize)) continue;

            usize offset = 0;
            while (offset + sizeof(DirEntry) <= bsize) {
                const auto* de = reinterpret_cast<const DirEntry*>(block_buf + offset);
                if (de->rec_len == 0) break;

                if (de->inode != 0 && de->name_len == name_len && memcmp(de->name, name, name_len) == 0) {
                    const u32 found = de->inode;
                    kernel::memory::free(block_buf);
                    return found;
                }
                offset += de->rec_len;
            }
        }

        kernel::memory::free(block_buf);
        return 0;
    }

    VoidResult FileSystem::dir_remove_entry(u32 dir_inode_no, const char* name) const {
        const u32 bsize = get_block_size();
        const u8 name_len = static_cast<u8>(strlen(name));

        Inode dir_inode{};
        if (!read_inode(dir_inode_no, dir_inode)) return VoidResult::err(Error::Io);

        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) return VoidResult::err(Error::NoMem);

        const u64 dir_size = inode_get_size(dir_inode);
        const u32 block_count = static_cast<u32>((dir_size + bsize - 1) / bsize);

        for (u32 lblock = 0; lblock < block_count; ++lblock) {
            u64 pblock = 0;
            if (!map_logical_to_physical(dir_inode, lblock, pblock)) continue;
            if (!read_block(pblock, block_buf, bsize)) continue;

            usize offset = 0;
            DirEntry* prev = nullptr;

            while (offset + sizeof(DirEntry) <= bsize) {
                auto* de = reinterpret_cast<DirEntry*>(block_buf + offset);
                if (de->rec_len == 0) break;

                if (de->inode != 0 && de->name_len == name_len && memcmp(de->name, name, name_len) == 0) {
                    if (prev) {
                        prev->rec_len += de->rec_len;
                    } else {
                        de->inode = 0;
                    }

                    const bool ok = write_block(pblock, block_buf, bsize);
                    kernel::memory::free(block_buf);
                    return ok ? VoidResult::ok() : VoidResult::err(Error::Io);
                }

                prev = de;
                offset += de->rec_len;
            }
        }

        kernel::memory::free(block_buf);
        return VoidResult::err(Error::NoEnt);
    }

    bool FileSystem::dir_is_empty(u32 inode_no) const {
        usize count = 0;
        Result<FileEntry*> entries_result = read_directory_locked(inode_no, count);
        if (entries_result.is_err()) return true;
        FileEntry* entries = entries_result.unwrap();

        bool empty = true;
        for (usize i = 0; i < count; ++i) {
            const char* n = entries[i].name;
            if (strcmp(n, ".") != 0 && strcmp(n, "..") != 0) {
                empty = false;
                break;
            }
        }

        kernel::memory::free(entries);
        return empty;
    }

    // extend tree

    // Decodes the on-disk `ee_len` field of an ext4 Extent per the ext4 extent-format spec
    static u32 extent_len_and_unwritten(u16 raw_ee_len, bool& out_unwritten) {
        out_unwritten = raw_ee_len > 32768;
        return out_unwritten ? static_cast<u32>(raw_ee_len - 32768) : static_cast<u32>(raw_ee_len);
    }

    bool FileSystem::parse_extents_node(u64 phys_block, u16 depth, Vector<ExtentMap>& out_extents) const {
        const u32 bsize = get_block_size();
        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return false;

        if (!read_block(phys_block, buf, bsize)) {
            kernel::memory::free(buf);
            return false;
        }

        ExtentHeader eh{};
        memcpy(&eh, buf, sizeof(ExtentHeader));

        if (eh.eh_magic != EXT4_EXTENT_MAGIC) {
            kernel::memory::free(buf);
            return false;
        }

        const u8* base = buf + sizeof(ExtentHeader);
        bool ok = true;

        if (eh.eh_depth == 0) {
            for (u16 i = 0; i < eh.eh_entries; ++i) {
                Extent ex{};
                memcpy(&ex, base + i * sizeof(Extent), sizeof(Extent));

                const u64 phys_start = (static_cast<u64>(ex.ee_start_hi) << 32) | ex.ee_start_lo;
                bool unwritten = false;
                const u32 len = extent_len_and_unwritten(ex.ee_len, unwritten);
                if (len == 0) continue; // defensive: skip degenerate zero-length entries

                out_extents.push_back({ex.ee_block, len, phys_start});
            }
        } else {
            for (u16 i = 0; i < eh.eh_entries && ok; ++i) {
                ExtentIdx idx{};
                memcpy(&idx, base + i * sizeof(ExtentIdx), sizeof(ExtentIdx));

                const u64 child_phys = (static_cast<u64>(idx.ei_leaf_hi) << 32) | idx.ei_leaf_lo;
                ok = parse_extents_node(child_phys, eh.eh_depth - 1, out_extents);
            }
        }

        kernel::memory::free(buf);
        return ok;
    }

    bool FileSystem::parse_extents_raw(const Inode& inode, Vector<ExtentMap>& out_extents) const {
        ExtentHeader eh{};
        memcpy(&eh, &inode.i_block[0], sizeof(ExtentHeader));

        if (eh.eh_magic != EXT4_EXTENT_MAGIC) return false;

        const auto* base = reinterpret_cast<const u8*>(&inode.i_block[0]) + sizeof(ExtentHeader);

        if (eh.eh_depth == 0) {
            for (u16 i = 0; i < eh.eh_entries; ++i) {
                Extent ex{};
                memcpy(&ex, base + i * sizeof(Extent), sizeof(Extent));

                const u64 phys_start = (static_cast<u64>(ex.ee_start_hi) << 32) | ex.ee_start_lo;
                bool unwritten = false;
                const u32 len = extent_len_and_unwritten(ex.ee_len, unwritten);
                if (len == 0) continue; // defensive: skip degenerate zero-length entries

                out_extents.push_back({ex.ee_block, len, phys_start});
            }
            return true;
        }

        // Root node has depth > 0: the entries inline in the inode are
        // ExtentIdx, pointing at on-disk child nodes - not leaf Extents.
        bool ok = true;
        for (u16 i = 0; i < eh.eh_entries && ok; ++i) {
            ExtentIdx idx{};
            memcpy(&idx, base + i * sizeof(ExtentIdx), sizeof(ExtentIdx));

            const u64 child_phys = (static_cast<u64>(idx.ei_leaf_hi) << 32) | idx.ei_leaf_lo;
            ok = parse_extents_node(child_phys, eh.eh_depth - 1, out_extents);
        }
        return ok;
    }

    bool FileSystem::parse_extents(const Inode& inode, Vector<ExtentMap>& out_extents) const {
        return parse_extents_raw(inode, out_extents);
    }

    // Counterpart to parse_extents_node(): instead of collecting data
    // extents, collects the physical block number of every metadata node
    // visited below phys_block (i.e. phys_block itself, plus recursively any
    // children it indexes). Leaf nodes (depth == 0) are metadata blocks too
    // - they hold the Extent array - so they're recorded here even though
    // parse_extents_node() doesn't descend further into them.
    bool FileSystem::collect_metadata_blocks_node(u64 phys_block, u16 depth, Vector<u64>& out_blocks) const {
        out_blocks.push_back(phys_block);

        if (depth == 0) return true; // leaf: no children, nothing more to walk

        const u32 bsize = get_block_size();
        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return false;

        if (!read_block(phys_block, buf, bsize)) {
            kernel::memory::free(buf);
            return false;
        }

        ExtentHeader eh{};
        memcpy(&eh, buf, sizeof(ExtentHeader));

        if (eh.eh_magic != EXT4_EXTENT_MAGIC) {
            kernel::memory::free(buf);
            return false;
        }

        const u8* base = buf + sizeof(ExtentHeader);
        bool ok = true;
        for (u16 i = 0; i < eh.eh_entries && ok; ++i) {
            ExtentIdx idx{};
            memcpy(&idx, base + i * sizeof(ExtentIdx), sizeof(ExtentIdx));
            const u64 child_phys = (static_cast<u64>(idx.ei_leaf_hi) << 32) | idx.ei_leaf_lo;
            ok = collect_metadata_blocks_node(child_phys, eh.eh_depth - 1, out_blocks);
        }

        kernel::memory::free(buf);
        return ok;
    }

    bool FileSystem::collect_metadata_blocks(const Inode& inode, Vector<u64>& out_blocks) const {
        ExtentHeader eh{};
        memcpy(&eh, &inode.i_block[0], sizeof(ExtentHeader));

        if (eh.eh_magic != EXT4_EXTENT_MAGIC) return false;
        if (eh.eh_depth == 0) return true; // inline extents only: no metadata blocks on disk

        const auto* base = reinterpret_cast<const u8*>(&inode.i_block[0]) + sizeof(ExtentHeader);
        bool ok = true;
        for (u16 i = 0; i < eh.eh_entries && ok; ++i) {
            ExtentIdx idx{};
            memcpy(&idx, base + i * sizeof(ExtentIdx), sizeof(ExtentIdx));
            const u64 child_phys = (static_cast<u64>(idx.ei_leaf_hi) << 32) | idx.ei_leaf_lo;
            ok = collect_metadata_blocks_node(child_phys, eh.eh_depth - 1, out_blocks);
        }
        return ok;
    }

    bool FileSystem::map_logical_to_physical(const Inode& inode, u32 lblock, u64& out_pblock) const {
        // An inode using the extent format stores an ExtentHeader in the first
        // 12 bytes of i_block[], not direct block pointers. If we fall through to
        // treating i_block[lblock] as a raw block number for such an inode (e.g.
        // because its extent list happens to be empty for this lblock), we'd be
        // reinterpreting extent-header/entry bytes as a physical block number —
        // silently corrupting the read/write instead of correctly reporting "no
        // mapping yet". The i_block[] fallback below is only valid for inodes
        // that never used the extent format to begin with.
        ExtentHeader eh_probe{};
        memcpy(&eh_probe, &inode.i_block[0], sizeof(ExtentHeader));
        const bool uses_extents = (eh_probe.eh_magic == EXT4_EXTENT_MAGIC);

        // 1. Versuche die Extents aus dem Inode-Cache direkt abzugreifen
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && memcmp(&inode_cache_[i].inode, &inode, sizeof(Inode)) == 0) {
                // Cache-Hit: Durchsuche den bereits geparsten Extent-Cache
                for (const ExtentMap& ext : inode_cache_[i].extents) {
                    if (lblock >= ext.logical_start && lblock < ext.logical_start + ext.length) {
                        out_pblock = ext.phys_start + (lblock - ext.logical_start);
                        return true;
                    }
                }
                if (!uses_extents && lblock < 12) {
                    const u32 p = inode_cache_[i].inode.i_block[lblock];
                    if (p == 0) return false;
                    out_pblock = p;
                    return true;
                }
                return false;
            }
        }

        // 2. Cache-Miss (Fallback, falls der Inode ausnahmsweise nicht im Cache liegt)
        Vector<ExtentMap> extents;
        if (parse_extents_raw(inode, extents)) {
            for (const ExtentMap& ext : extents) {
                if (lblock >= ext.logical_start && lblock < ext.logical_start + ext.length) {
                    out_pblock = ext.phys_start + (lblock - ext.logical_start);
                    return true;
                }
            }
            return false;
        }

        if (!uses_extents && lblock < 12) {
            const u32 p = inode.i_block[lblock];
            if (p == 0) return false;
            out_pblock = p;
            return true;
        }

        return false;
    }

    // block allocation

    // Allocates one block, preferably close to `near_block`.
    // Errors: NoMem, NoSpc (no free block), Io (see alloc_inode()).
    Result<u64> FileSystem::alloc_block(u64 near_block) {
        const u32 bsize = get_block_size();
        const u32 blocks_per_group = superblock_.s_blocks_per_group;
        const u32 total_groups = (superblock_.s_blocks_count_lo + blocks_per_group - 1) / blocks_per_group;

        const u32 preferred_group =
            (near_block > 0) ? static_cast<u32>((near_block - superblock_.s_first_data_block) / blocks_per_group) : 0;

        auto* bitmap = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!bitmap) return Result<u64>::err(Error::NoMem);

        bool io_error = false;

        for (u32 pass = 0; pass < total_groups; ++pass) {
            const u32 group = (preferred_group + pass) % total_groups;

            GroupDesc gd{};
            if (!read_group_desc(group, gd)) {
                io_error = true;
                continue;
            }
            if (gd.bg_free_blocks_count_lo == 0) continue;

            if (!read_block(gd.bg_block_bitmap_lo, bitmap, bsize)) {
                io_error = true;
                continue;
            }

            for (u32 byte = 0; byte < blocks_per_group / 8; ++byte) {
                if (bitmap[byte] == 0xFF) continue;

                for (u32 bit = 0; bit < 8; ++bit) {
                    if (bitmap[byte] & (1u << bit)) continue;

                    bitmap[byte] |= (1u << bit);
                    if (!write_block(gd.bg_block_bitmap_lo, bitmap, bsize)) {
                        Log::error("ext4: alloc_block: cannot write block bitmap of group %u", group);
                        kernel::memory::free(bitmap);
                        return Result<u64>::err(Error::Io);
                    }

                    // See alloc_inode(): roll back on accounting failure.
                    gd.bg_free_blocks_count_lo--;
                    if (!write_group_desc(group, gd)) {
                        Log::error("ext4: alloc_block: cannot write group descriptor %u, rolling back", group);
                        bitmap[byte] &= ~(1u << bit);
                        (void) write_block(gd.bg_block_bitmap_lo, bitmap, bsize);
                        kernel::memory::free(bitmap);
                        return Result<u64>::err(Error::Io);
                    }

                    superblock_.s_free_blocks_count_lo--;
                    if (!write_superblock()) {
                        Log::error("ext4: alloc_block: cannot write superblock, rolling back");
                        superblock_.s_free_blocks_count_lo++;
                        gd.bg_free_blocks_count_lo++;
                        (void) write_group_desc(group, gd);
                        bitmap[byte] &= ~(1u << bit);
                        (void) write_block(gd.bg_block_bitmap_lo, bitmap, bsize);
                        kernel::memory::free(bitmap);
                        return Result<u64>::err(Error::Io);
                    }

                    const u64 phys_block = static_cast<u64>(superblock_.s_first_data_block) +
                        static_cast<u64>(group) * blocks_per_group + byte * 8 + bit;

                    kernel::memory::free(bitmap);
                    return Result<u64>::ok(phys_block);
                }
            }
        }

        kernel::memory::free(bitmap);
        return Result<u64>::err(io_error ? Error::Io : Error::NoSpc);
    }

    VoidResult FileSystem::free_block(u64 phys_block) {
        const u32 bsize = get_block_size();
        const u32 blocks_per_group = superblock_.s_blocks_per_group;

        if (phys_block < superblock_.s_first_data_block) {
            Log::error("ext4: free_block: block %llu is below the first data block",
                       static_cast<unsigned long long>(phys_block));
            return VoidResult::err(Error::Inval);
        }

        const u64 relative = phys_block - superblock_.s_first_data_block;
        const u32 group = static_cast<u32>(relative / blocks_per_group);
        const u32 index = static_cast<u32>(relative % blocks_per_group);

        GroupDesc gd{};
        if (!read_group_desc(group, gd)) return VoidResult::err(Error::Io);

        auto* bitmap = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!bitmap) return VoidResult::err(Error::NoMem);

        if (!read_block(gd.bg_block_bitmap_lo, bitmap, bsize)) {
            kernel::memory::free(bitmap);
            return VoidResult::err(Error::Io);
        }

        const u32 byte = index / 8;
        const u32 bit = index % 8;

        if (!(bitmap[byte] & (1u << bit))) {
            kernel::memory::free(bitmap);
            return VoidResult::ok();
        }

        bitmap[byte] &= ~(1u << bit);

        if (!write_block(gd.bg_block_bitmap_lo, bitmap, bsize)) {
            Log::error("ext4: free_block: cannot write block bitmap of group %u", group);
            kernel::memory::free(bitmap);
            return VoidResult::err(Error::Io);
        }

        kernel::memory::free(bitmap);

        gd.bg_free_blocks_count_lo++;
        if (!write_group_desc(group, gd)) {
            Log::error("ext4: free_block: cannot write group descriptor %u", group);
            return VoidResult::err(Error::Io);
        }

        superblock_.s_free_blocks_count_lo++;
        if (!write_superblock()) {
            Log::error("ext4: free_block: cannot write superblock");
            return VoidResult::err(Error::Io);
        }

        return VoidResult::ok();
    }

    void FileSystem::free_block_best_effort(u64 phys_block) {
        const VoidResult r = free_block(phys_block);
        if (r.is_err()) {
            Log::warning("ext4: block %llu leaked, cleanup after an earlier error failed",
                         static_cast<unsigned long long>(phys_block));
        }
    }

    // Frees all data and extent-tree blocks of an inode. Keeps going if a single
    // block cannot be freed (the remaining blocks would leak otherwise) and
    // returns the first error afterwards; leaked blocks are logged here, so
    // callers that can no longer roll back may treat the result as non-fatal.
    VoidResult FileSystem::free_blocks_for_inode(const Inode& inode) {
        Error first_err = Error::Ok;
        u32 failed = 0;
        auto release = [&](u64 block) {
            const VoidResult r = free_block(block);
            if (r.is_err()) {
                if (first_err == Error::Ok) first_err = r.error();
                ++failed;
            }
        };

        Vector<ExtentMap> extents;
        if (!parse_extents_raw(inode, extents)) {
            for (u32 i = 0; i < 12; ++i) {
                if (inode.i_block[i] != 0) release(inode.i_block[i]);
            }
        } else {
            for (const ExtentMap& em : extents) {
                for (u32 i = 0; i < em.length; ++i) release(em.phys_start + i);
            }

            // The extent tree's own leaf/index blocks (allocated by
            // extent_alloc_leaf() once the 4 inline slots are exhausted) are
            // metadata, not file data, so parse_extents_raw() above never
            // touches them - without this they'd stay marked "allocated" in the
            // block bitmap forever after the inode is freed.
            Vector<u64> meta_blocks;
            if (collect_metadata_blocks(inode, meta_blocks)) {
                for (u64 b : meta_blocks) release(b);
            }
        }

        if (failed > 0) {
            Log::error("ext4: free_blocks_for_inode: %u block(s) could not be freed and are leaked", failed);
            return VoidResult::err(first_err);
        }
        return VoidResult::ok();
    }

    // append new leaf extent

    // Appends one Extent entry into a leaf block's ExtentHeader/Extent array,
    // merging with the last entry if it's contiguous.
    // Errors: NoSpc if the leaf is full (callers use this to allocate a new
    // leaf), NoMem, Io (device error or corrupt leaf).
    VoidResult FileSystem::extent_leaf_append(u64 leaf_phys, u32 logical_block, u64 phys_block) {
        const u32 bsize = get_block_size();
        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) return VoidResult::err(Error::NoMem);

        if (!read_block(leaf_phys, buf, bsize)) {
            kernel::memory::free(buf);
            return VoidResult::err(Error::Io);
        }

        auto* eh = reinterpret_cast<ExtentHeader*>(buf);

        if (eh->eh_magic != EXT4_EXTENT_MAGIC || eh->eh_depth != 0) {
            Log::error("ext4: extent leaf %llu is corrupt (magic 0x%x, depth %u)",
                       static_cast<unsigned long long>(leaf_phys), static_cast<unsigned>(eh->eh_magic),
                       static_cast<unsigned>(eh->eh_depth));
            kernel::memory::free(buf);
            return VoidResult::err(Error::Io);
        }

        if (eh->eh_entries > 0) {
            auto* last = reinterpret_cast<Extent*>(buf + sizeof(ExtentHeader) + (eh->eh_entries - 1) * sizeof(Extent));

            bool last_unwritten = false;
            const u32 last_len = extent_len_and_unwritten(last->ee_len, last_unwritten);
            const u64 last_phys_end = ((static_cast<u64>(last->ee_start_hi) << 32) | last->ee_start_lo) + last_len;
            const u32 last_log_end = last->ee_block + last_len;

            if (last_log_end == logical_block && last_phys_end == phys_block && !last_unwritten &&
                last_len < 32768) {
                last->ee_len++;
                const bool ok = write_block(leaf_phys, buf, bsize);
                kernel::memory::free(buf);
                return ok ? VoidResult::ok() : VoidResult::err(Error::Io);
            }
        }

        if (eh->eh_entries >= eh->eh_max) {
            kernel::memory::free(buf);
            return VoidResult::err(Error::NoSpc);
        }

        auto* ex = reinterpret_cast<Extent*>(buf + sizeof(ExtentHeader) + eh->eh_entries * sizeof(Extent));
        ex->ee_block = logical_block;
        ex->ee_len = 1;
        ex->ee_start_hi = static_cast<u16>(phys_block >> 32);
        ex->ee_start_lo = static_cast<u32>(phys_block & 0xFFFFFFFFu);
        eh->eh_entries++;

        const bool ok = write_block(leaf_phys, buf, bsize);
        kernel::memory::free(buf);
        return ok ? VoidResult::ok() : VoidResult::err(Error::Io);
    }

    // Allocates a fresh leaf block, formats it as an empty depth-0 extent
    // node sized for this block size, and writes it out.
    Result<u64> FileSystem::extent_alloc_leaf(u64 near_block) {
        const u32 bsize = get_block_size();
        const Result<u64> leaf = alloc_block(near_block);
        if (leaf.is_err()) return leaf;
        const u64 leaf_phys = leaf.unwrap();

        auto* buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!buf) {
            free_block_best_effort(leaf_phys);
            return Result<u64>::err(Error::NoMem);
        }
        memset(buf, 0, bsize);

        auto* eh = reinterpret_cast<ExtentHeader*>(buf);
        eh->eh_magic = EXT4_EXTENT_MAGIC;
        eh->eh_entries = 0;
        eh->eh_max = static_cast<u16>((bsize - sizeof(ExtentHeader)) / sizeof(Extent));
        eh->eh_depth = 0;
        eh->eh_generation = 0;

        const bool ok = write_block(leaf_phys, buf, bsize);
        kernel::memory::free(buf);

        if (!ok) {
            free_block_best_effort(leaf_phys);
            return Result<u64>::err(Error::Io);
        }
        return Result<u64>::ok(leaf_phys);
    }

    // Errors: whatever alloc_block()/extent_leaf_append() report, FBig if the
    // extent tree has reached the (currently supported) maximum size.
    VoidResult FileSystem::extent_tree_append(Inode& inode, u32 logical_block, u64 phys_block) {
        auto* eh = reinterpret_cast<ExtentHeader*>(&inode.i_block[0]);

        if (eh->eh_magic != EXT4_EXTENT_MAGIC) {
            eh->eh_magic = EXT4_EXTENT_MAGIC;
            eh->eh_entries = 0;
            eh->eh_max = EXT4_MAX_INLINE_EXTENTS;
            eh->eh_depth = 0;
            eh->eh_generation = 0;
        }

        // --- Depth 0: entries are inline Extent structs in i_block[] ---
        if (eh->eh_depth == 0) {
            if (eh->eh_entries > 0) {
                auto* last = reinterpret_cast<Extent*>(
                    reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader) + (eh->eh_entries - 1) * sizeof(Extent)
                );

                bool last_unwritten = false;
                const u32 last_len = extent_len_and_unwritten(last->ee_len, last_unwritten);

                const u64 last_phys_end =
                    ((static_cast<u64>(last->ee_start_hi) << 32) | last->ee_start_lo) + last_len;
                const u32 last_log_end = last->ee_block + last_len;

                if (last_log_end == logical_block && last_phys_end == phys_block && !last_unwritten &&
                    last_len < 32768) {
                    last->ee_len++;
                    return VoidResult::ok();
                }
            }

            if (eh->eh_entries < EXT4_MAX_INLINE_EXTENTS) {
                auto* ex = reinterpret_cast<Extent*>(
                    reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader) + eh->eh_entries * sizeof(Extent)
                );

                ex->ee_block = logical_block;
                ex->ee_len = 1;
                ex->ee_start_hi = static_cast<u16>(phys_block >> 32);
                ex->ee_start_lo = static_cast<u32>(phys_block & 0xFFFFFFFFu);
                eh->eh_entries++;
                return VoidResult::ok();
            }

            const Result<u64> leaf = extent_alloc_leaf(phys_block);
            if (leaf.is_err()) return VoidResult::err(leaf.error());
            const u64 leaf_phys = leaf.unwrap();

            const u16 old_entries = eh->eh_entries;
            const auto* old_extents = reinterpret_cast<const Extent*>(reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader));

            for (u16 i = 0; i < old_entries; ++i) {
                bool unwritten = false;
                const u32 len = extent_len_and_unwritten(old_extents[i].ee_len, unwritten);
                const u64 pstart = (static_cast<u64>(old_extents[i].ee_start_hi) << 32) | old_extents[i].ee_start_lo;
                // Re-insert one block at a time via extent_leaf_append so
                // that contiguous runs merge back into single leaf entries.
                for (u32 b = 0; b < len; ++b) {
                    const VoidResult r = extent_leaf_append(leaf_phys, old_extents[i].ee_block + b, pstart + b);
                    if (r.is_err()) {
                        free_block_best_effort(leaf_phys);
                        return r;
                    }
                }
            }

            eh->eh_magic = EXT4_EXTENT_MAGIC;
            eh->eh_entries = 1;
            eh->eh_max = EXT4_MAX_INLINE_EXTENTS; // max ExtentIdx entries inline
            eh->eh_depth = 1;
            eh->eh_generation = 0;

            auto* idx = reinterpret_cast<ExtentIdx*>(reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader));
            idx->ei_block = 0; // this leaf covers logical blocks starting at 0
            idx->ei_leaf_lo = static_cast<u32>(leaf_phys & 0xFFFFFFFFu);
            idx->ei_leaf_hi = static_cast<u16>(leaf_phys >> 32);
            idx->ei_unused = 0;

            return extent_leaf_append(leaf_phys, logical_block, phys_block);
        }

        // --- Depth 1: entries are ExtentIdx structs, each pointing at a leaf ---
        if (eh->eh_depth == 1) {
            // Try the last (highest logical range) leaf first - the common
            // case is sequential append.
            if (eh->eh_entries > 0) {
                auto* last_idx = reinterpret_cast<ExtentIdx*>(
                    reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader) + (eh->eh_entries - 1) * sizeof(ExtentIdx)
                );
                const u64 leaf_phys = (static_cast<u64>(last_idx->ei_leaf_hi) << 32) | last_idx->ei_leaf_lo;
                const VoidResult r = extent_leaf_append(leaf_phys, logical_block, phys_block);
                // Only "leaf full" means: allocate another leaf. Any other
                // error is real and must not be papered over.
                if (r.is_ok() || r.error() != Error::NoSpc) return r;
            }

            // Last leaf is full (or there were no entries yet): allocate a
            // new leaf and, if there's room, add another ExtentIdx slot.
            if (eh->eh_entries >= eh->eh_max) {
                Log::warning("ext4: extent tree is full (%u index entries)", static_cast<unsigned>(eh->eh_entries));
                return VoidResult::err(Error::FBig);
            }

            const Result<u64> new_leaf = extent_alloc_leaf(phys_block);
            if (new_leaf.is_err()) return VoidResult::err(new_leaf.error());
            const u64 new_leaf_phys = new_leaf.unwrap();

            const VoidResult r = extent_leaf_append(new_leaf_phys, logical_block, phys_block);
            if (r.is_err()) {
                free_block_best_effort(new_leaf_phys);
                return r;
            }

            auto* idx = reinterpret_cast<ExtentIdx*>(
                reinterpret_cast<u8*>(eh) + sizeof(ExtentHeader) + eh->eh_entries * sizeof(ExtentIdx)
            );
            idx->ei_block = logical_block;
            idx->ei_leaf_lo = static_cast<u32>(new_leaf_phys & 0xFFFFFFFFu);
            idx->ei_leaf_hi = static_cast<u16>(new_leaf_phys >> 32);
            idx->ei_unused = 0;
            eh->eh_entries++;

            return VoidResult::ok();
        }

        // Depth >= 2 TODO, not implemented
        Log::warning("ext4: extent tree depth %u is not supported", static_cast<unsigned>(eh->eh_depth));
        return VoidResult::err(Error::FBig);
    }

    // fs ops

    Result<FileEntry*> FileSystem::read_directory(
        const u32 inode_number, usize& out_count, const char* find_name
    ) const {
        kernel::MutexGuard guard(fs_lock_);
        return read_directory_locked(inode_number, out_count, find_name);
    }

    Result<FileEntry*> FileSystem::read_directory_locked(
        const u32 inode_number, usize& out_count, const char* find_name
    ) const {
        out_count = 0;

        Inode dir_inode{};
        if (!read_inode(inode_number, dir_inode)) return Result<FileEntry*>::err(Error::Io);

        if (inode_get_type(dir_inode) != InodeType::Directory) return Result<FileEntry*>::err(Error::NotDir);

        auto* entries = static_cast<FileEntry*>(kernel::memory::malloc(sizeof(FileEntry) * EXT4_MAX_DIR_ENTRIES));
        if (!entries) return Result<FileEntry*>::err(Error::NoMem);
        for (usize i = 0; i < EXT4_MAX_DIR_ENTRIES; i++) {
            new(&entries[i]) FileEntry();
        }

        const u32 bsize = get_block_size();
        const u64 dir_size = inode_get_size(dir_inode);
        const u32 block_count = static_cast<u32>((dir_size + bsize - 1) / bsize);

        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) {
            kernel::memory::free(entries);
            return Result<FileEntry*>::err(Error::NoMem);
        }

        for (u32 lblock = 0; lblock < block_count && out_count < EXT4_MAX_DIR_ENTRIES; ++lblock) {
            u64 pblock = 0;
            if (!map_logical_to_physical(dir_inode, lblock, pblock)) continue;
            if (!read_block(pblock, block_buf, bsize)) continue;

            usize offset = 0;
            while (offset + sizeof(DirEntry) <= bsize && out_count < EXT4_MAX_DIR_ENTRIES) {
                const auto* de = reinterpret_cast<const DirEntry*>(block_buf + offset);

                if (de->rec_len == 0) break;
                if (de->inode == 0) {
                    offset += de->rec_len;
                    continue;
                }

                FileEntry& fe = entries[out_count++];
                fe.inode = de->inode;
                fe.type = static_cast<DirEntryType>(de->file_type);
                fe.set_name(de->name, de->name_len);
                fe.size = 0;

                if (find_name && strcmp(fe.name, find_name) == 0) {
                    if (Inode file_inode{}; read_inode(de->inode, file_inode))
                        fe.size = inode_get_size(file_inode);

                    kernel::memory::free(block_buf);
                    return Result<FileEntry*>::ok(entries);
                }

                offset += de->rec_len;
            }
        }

        kernel::memory::free(block_buf);
        return Result<FileEntry*>::ok(entries);
    }

    Result<usize> FileSystem::read_file(u32 inode_number, u64 offset, usize size, void* buf, bool update_atime) const {
        kernel::MutexGuard guard(fs_lock_);
        Inode inode{};
        if (!read_inode(inode_number, inode)) return Result<usize>::err(Error::Io);
        if (inode_get_type(inode) != InodeType::RegularFile) return Result<usize>::err(Error::IsDir);

        const u64 file_size = inode_get_size(inode);
        if (offset >= file_size) return Result<usize>::ok(0);
        if (offset + size > file_size) size = static_cast<usize>(file_size - offset);

        const u32 bsize = get_block_size();
        auto* out = static_cast<u8*>(buf);
        usize bytes_read = 0;

        // Hole Extent-Liste aus dem Inode-Cache
        const Vector<ExtentMap>* extents = nullptr;
        for (u32 i = 0; i < EXT4_INODE_CACHE_SIZE; ++i) {
            if (inode_cache_[i].valid && inode_cache_[i].inode_no == inode_number) {
                extents = &inode_cache_[i].extents;
                break;
            }
        }

        // Fallback: kein Extent-Cache → Block-für-Block (alter Pfad)
        if (!extents || extents->empty()) {
            auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
            if (!block_buf) return Result<usize>::err(Error::NoMem);

            usize remaining = size;
            u64 cur_off = offset;
            while (remaining > 0) {
                const u32 lblock = static_cast<u32>(cur_off / bsize);
                const u32 block_off = static_cast<u32>(cur_off % bsize);
                const usize chunk = (remaining < bsize - block_off) ? remaining : (bsize - block_off);
                u64 pblock = 0;
                if (!map_logical_to_physical(inode, lblock, pblock)) {
                    memset(out, 0, chunk);
                } else {
                    if (!read_block(pblock, block_buf, bsize)) {
                        kernel::memory::free(block_buf);
                        return Result<usize>::err(Error::Io);
                    }
                    memcpy(out, block_buf + block_off, chunk);
                }
                out += chunk;
                cur_off += chunk;
                remaining -= chunk;
                bytes_read += chunk;
            }
            kernel::memory::free(block_buf);
            if (update_atime) {
                time::update_access(inode);
                // A failed atime update must not turn a successful read() into an
                // error (POSIX/Linux: atime is best effort).
                if (!write_inode(inode_number, inode)) {
                    Log::warning("ext4: atime update of inode %u failed", inode_number);
                }
            }
            return Result<usize>::ok(bytes_read);
        }

        // Batched-Pfad: iteriere über Extents
        auto* tmp = static_cast<u8*>(kernel::memory::malloc(bsize)); // für unaligned Ränder
        if (!tmp) return Result<usize>::err(Error::NoMem);

        memset(out, 0, size);

        const u64 read_end = offset + size;

        for (usize ei = 0; ei < extents->size() && bytes_read < size; ++ei) {
            const ExtentMap& em = (*extents)[ei];

            const u64 ext_start = static_cast<u64>(em.logical_start) * bsize;
            const u64 ext_end = ext_start + static_cast<u64>(em.length) * bsize;

            // Kein Overlap mit angefordertem Bereich
            if (ext_end <= offset || ext_start >= read_end) continue;

            const u64 overlap_start = (offset > ext_start) ? offset : ext_start;
            const u64 overlap_end = (read_end < ext_end) ? read_end : ext_end;

            u64 cur = overlap_start;
            u8* dst = out + (overlap_start - offset);

            // Leading unaligned section (first block)
            if (cur % bsize != 0) {
                const u32 lb = static_cast<u32>(cur / bsize);
                const u32 block_off = static_cast<u32>(cur % bsize);
                const u64 pb = em.phys_start + (lb - em.logical_start);
                const usize to_copy = (bsize - block_off < static_cast<usize>(overlap_end - cur))
                                          ? bsize - block_off
                                          : static_cast<usize>(overlap_end - cur);

                if (!read_block(pb, tmp, bsize)) {
                    kernel::memory::free(tmp);
                    return Result<usize>::err(Error::Io);
                }
                memcpy(dst, tmp + block_off, to_copy);
                dst += to_copy;
                cur += to_copy;
                bytes_read += to_copy;
            }

            // Aligned middle section: directly via device_->read() in chunks
            {
                const u64 aligned_end = overlap_end & ~static_cast<u64>(bsize - 1);
                const usize full_run_bytes = (aligned_end > cur)
                                                 ? static_cast<usize>(aligned_end - cur)
                                                 : 0;

                if (full_run_bytes > 0) {
                    const u64 phys_block = em.phys_start + (cur / bsize - em.logical_start);
                    const u64 start_sect = phys_block * bsize / sector_size_;
                    const u32 total_sectors = static_cast<u32>(full_run_bytes / sector_size_);

                    // flush dirty cache blocks
                    const u64 run_phys_last = phys_block + (full_run_bytes / bsize) - 1;
                    for (u32 ci = 0; ci < EXT4_BLOCK_CACHE_SIZE; ++ci) {
                        if (!block_cache_[ci].valid) continue;
                        const u64 cb = block_cache_[ci].block_no;
                        if (cb < phys_block || cb > run_phys_last) continue;
                        if (block_cache_[ci].dirty) {
                            write_block_raw(cb, block_cache_[ci].data, bsize);
                            block_cache_[ci].dirty = false;
                        }
                        block_cache_[ci].valid = false;
                    }

                    if (!device_->read(start_sect, total_sectors, dst, full_run_bytes)) {
                        kernel::memory::free(tmp);
                        return Result<usize>::err(Error::Io);
                    }

                    dst += full_run_bytes;
                    cur += full_run_bytes;
                    bytes_read += full_run_bytes;
                }
            }

            // Final unaligned section (last block)
            if (cur < overlap_end) {
                const u32 lb = static_cast<u32>(cur / bsize);
                const u64 pb = em.phys_start + (lb - em.logical_start);
                const usize to_copy = static_cast<usize>(overlap_end - cur);

                if (!read_block(pb, tmp, bsize)) {
                    kernel::memory::free(tmp);
                    return Result<usize>::err(Error::Io);
                }
                memcpy(dst, tmp, to_copy);
                bytes_read += to_copy;
            }
        }

        kernel::memory::free(tmp);

        if (update_atime) {
            time::update_access(inode);
            // Best effort, see above.
            if (!write_inode(inode_number, inode)) {
                Log::warning("ext4: atime update of inode %u failed", inode_number);
            }
        }

        // The whole [offset, offset+size) range was accounted for above:
        // extent-backed bytes were copied from disk, any uncovered bytes
        // were already zeroed by the memset before the loop.
        return Result<usize>::ok(size);
    }

    Result<usize> FileSystem::write_file(u32 inode_number, u64 offset, usize size, const void* buf) {
        kernel::MutexGuard guard(fs_lock_);
        Inode inode{};
        if (!read_inode(inode_number, inode)) return Result<usize>::err(Error::Io);

        if (inode_get_type(inode) != InodeType::RegularFile) return Result<usize>::err(Error::IsDir);

        const u32 bsize = get_block_size();
        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) return Result<usize>::err(Error::NoMem);

        const auto* src = static_cast<const u8*>(buf);
        usize remaining = size;
        u64 cur_off = offset;
        u64 last_phys = 0;
        Error stop_err = Error::Ok; // why the loop ended early (NoSpc, FBig, ...)

        while (remaining > 0) {
            const u32 lblock = static_cast<u32>(cur_off / bsize);
            const u32 block_off = static_cast<u32>(cur_off % bsize);
            const usize chunk = (remaining < bsize - block_off) ? remaining : (bsize - block_off);

            u64 pblock = 0;

            if (!map_logical_to_physical(inode, lblock, pblock)) {
                const Result<u64> blk = alloc_block(last_phys);
                if (blk.is_err()) {
                    stop_err = blk.error();
                    break;
                }
                pblock = blk.unwrap();

                memset(block_buf, 0, bsize);
                if (!write_block(pblock, block_buf, bsize)) {
                    kernel::memory::free(block_buf);
                    return Result<usize>::err(Error::Io);
                }

                const VoidResult appended = extent_tree_append(inode, lblock, pblock);
                if (appended.is_err()) {
                    free_block_best_effort(pblock);
                    stop_err = appended.error();
                    break;
                }

                const u64 blocks_512 =
                    static_cast<u64>(inode.i_blocks_lo) | (static_cast<u64>(inode.i_blocks_high) << 32);
                const u64 new_blocks = blocks_512 + bsize / 512;
                inode.i_blocks_lo = static_cast<u32>(new_blocks & 0xFFFFFFFFu);
                inode.i_blocks_high = static_cast<u16>(new_blocks >> 32);
            }

            if (block_off != 0 || chunk != bsize) {
                if (!read_block(pblock, block_buf, bsize)) {
                    kernel::memory::free(block_buf);
                    return Result<usize>::err(Error::Io);
                }
            }

            memcpy(block_buf + block_off, src, chunk);

            if (!write_block(pblock, block_buf, bsize)) {
                kernel::memory::free(block_buf);
                return Result<usize>::err(Error::Io);
            }

            last_phys = pblock;
            src += chunk;
            cur_off += chunk;
            remaining -= chunk;
        }

        kernel::memory::free(block_buf);

        // POSIX: on ENOSPC a partial write returns the bytes written so far;
        // the error is only reported if nothing could be written at all.
        const usize written = size - remaining;
        if (written == 0 && stop_err != Error::Ok) return Result<usize>::err(stop_err);

        // Size and inode must reflect what was actually written, otherwise the
        // blocks allocated above would be unreachable. If the inode cannot be
        // persisted the new blocks are lost, so report EIO.
        const u64 new_end = offset + written;
        if (new_end > inode_get_size(inode)) inode_set_size(inode, new_end);

        time::update_write(inode);

        if (!write_inode(inode_number, inode)) return Result<usize>::err(Error::Io);

        return Result<usize>::ok(written);
    }

    namespace {
        struct Ext4NodeKind {
            InodeType inode_type;
            DirEntryType dirent_type;
        };

        Ext4NodeKind classify_create_mode(mode_t mode) {
            switch (mode & 0xF000u) {
                case static_cast<u32>(InodeType::Fifo):
                    return {InodeType::Fifo, DirEntryType::Fifo};
                case static_cast<u32>(InodeType::Socket):
                    return {InodeType::Socket, DirEntryType::Socket};
                default:
                    return {InodeType::RegularFile, DirEntryType::RegularFile};
            }
        }
    } // namespace

    Result<u32> FileSystem::create_file(u32 dir_inode_no, const char* name, mode_t mode) {
        kernel::MutexGuard guard(fs_lock_);
        if (!name || name[0] == '\0') return Result<u32>::err(Error::Inval);
        if (strlen(name) > EXT4_NAME_LEN) return Result<u32>::err(Error::NameTooLong);

        const u32 existing = dir_find_entry(dir_inode_no, name);
        if (existing != 0) return Result<u32>::err(Error::Exist);

        const u32 parent_group = (dir_inode_no - 1) / superblock_.s_inodes_per_group;
        const u32 new_inode = TRY(alloc_inode(parent_group));

        const Ext4NodeKind kind = classify_create_mode(mode);

        const u16 perm_bits = static_cast<u16>(mode & 07777u);
        const u16 inode_mode = static_cast<u16>(kind.inode_type) | perm_bits;

        const VoidResult init = init_inode(new_inode, inode_mode);
        if (init.is_err()) {
            free_inode_best_effort(new_inode);
            return Result<u32>::err(init.error());
        }

        const VoidResult added = dir_add_entry(dir_inode_no, name, new_inode, kind.dirent_type);
        if (added.is_err()) {
            free_inode_best_effort(new_inode);
            return Result<u32>::err(added.error());
        }

        return Result<u32>::ok(new_inode);
    }

    Result<u32> FileSystem::create_dir(u32 dir_inode_no, const char* name, mode_t mode) {
        kernel::MutexGuard guard(fs_lock_);
        if (!name || name[0] == '\0') return Result<u32>::err(Error::Inval);
        if (strlen(name) > EXT4_NAME_LEN) return Result<u32>::err(Error::NameTooLong);

        const u32 existing = dir_find_entry(dir_inode_no, name);
        if (existing != 0) return Result<u32>::err(Error::Exist);

        const u32 parent_group = (dir_inode_no - 1) / superblock_.s_inodes_per_group;
        const u32 new_inode = TRY(alloc_inode(parent_group));

        const u16 perm_bits = static_cast<u16>(mode & 07777u);
        const u16 inode_mode = static_cast<u16>(InodeType::Directory) | perm_bits;

        const VoidResult init = init_inode(new_inode, inode_mode);
        if (init.is_err()) {
            free_inode_best_effort(new_inode);
            return Result<u32>::err(init.error());
        }

        const u32 bsize = get_block_size();
        const Result<u64> blk = alloc_block(0);
        if (blk.is_err()) {
            free_inode_best_effort(new_inode);
            return Result<u32>::err(blk.error());
        }
        const u64 new_pblock = blk.unwrap();

        // Undo everything allocated so far if a later step fails.
        auto rollback = [&] {
            free_block_best_effort(new_pblock);
            free_inode_best_effort(new_inode);
        };

        auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
        if (!block_buf) {
            rollback();
            return Result<u32>::err(Error::NoMem);
        }
        memset(block_buf, 0, bsize);

        // "." — zeigt auf neue Inode
        constexpr u16 dot_rec = (sizeof(DirEntry) + 1u + 3u) & ~3u;
        auto* dot = reinterpret_cast<DirEntry*>(block_buf);
        dot->inode = new_inode;
        dot->rec_len = dot_rec;
        dot->name_len = 1;
        dot->file_type = static_cast<u8>(DirEntryType::Directory);
        dot->name[0] = '.';

        // ".." — zeigt auf Eltern-Inode
        auto* dotdot = reinterpret_cast<DirEntry*>(block_buf + dot_rec);
        dotdot->inode = dir_inode_no;
        dotdot->rec_len = static_cast<u16>(bsize - dot_rec);
        dotdot->name_len = 2;
        dotdot->file_type = static_cast<u8>(DirEntryType::Directory);
        dotdot->name[0] = '.';
        dotdot->name[1] = '.';

        if (!write_block(new_pblock, block_buf, bsize)) {
            kernel::memory::free(block_buf);
            rollback();
            return Result<u32>::err(Error::Io);
        }
        kernel::memory::free(block_buf);

        Inode new_dir_inode{};
        if (!read_inode(new_inode, new_dir_inode)) {
            rollback();
            return Result<u32>::err(Error::Io);
        }

        const VoidResult appended = extent_tree_append(new_dir_inode, 0, new_pblock);
        if (appended.is_err()) {
            rollback();
            return Result<u32>::err(appended.error());
        }

        const u64 blocks_512 = bsize / 512;
        new_dir_inode.i_blocks_lo = static_cast<u32>(blocks_512);
        new_dir_inode.i_blocks_high = 0;
        new_dir_inode.i_links_count = 2;
        inode_set_size(new_dir_inode, bsize);

        if (!write_inode(new_inode, new_dir_inode)) {
            rollback();
            return Result<u32>::err(Error::Io);
        }

        const VoidResult added = dir_add_entry(dir_inode_no, name, new_inode, DirEntryType::Directory);
        if (added.is_err()) {
            rollback();
            return Result<u32>::err(added.error());
        }

        Inode parent_inode{};
        if (!read_inode(dir_inode_no, parent_inode)) return Result<u32>::err(Error::Io);
        parent_inode.i_links_count++;
        if (!write_inode(dir_inode_no, parent_inode)) return Result<u32>::err(Error::Io);

        const u32 new_inode_group = (new_inode - 1) / superblock_.s_inodes_per_group;
        GroupDesc gd{};
        if (!read_group_desc(new_inode_group, gd)) return Result<u32>::err(Error::Io);
        gd.bg_used_dirs_count_lo++;
        if (!write_group_desc(new_inode_group, gd)) return Result<u32>::err(Error::Io);

        return Result<u32>::ok(new_inode);
    }

    VoidResult FileSystem::unlink(u32 dir_inode_no, const char* name) {
        kernel::MutexGuard guard(fs_lock_);
        usize count = 0;
        auto dir_res = read_directory_locked(dir_inode_no, count);
        if (dir_res.is_err()) return VoidResult::err(dir_res.error());

        FileEntry* entries = dir_res.unwrap();
        u32 target_inode = 0;

        for (usize i = 0; i < count; ++i) {
            if (strcmp(entries[i].name, name) == 0) {
                if (entries[i].is_dir()) {
                    kernel::memory::free(entries);
                    return VoidResult::err(Error::IsDir);
                }
                target_inode = entries[i].inode;
                break;
            }
        }
        kernel::memory::free(entries);

        if (target_inode == 0) return VoidResult::err(Error::NoEnt);

        TRY_VOID(dir_remove_entry(dir_inode_no, name));

        Inode inode{};
        if (!read_inode(target_inode, inode)) return VoidResult::err(Error::Io);

        if (inode.i_links_count > 0) inode.i_links_count--;

        if (inode.i_links_count == 0) {
            (void) free_blocks_for_inode(inode); // failures are logged inside, the entry is already gone
            inode.i_dtime = 0;
            if (!write_inode(target_inode, inode)) return VoidResult::err(Error::Io);
            TRY_VOID(free_inode(target_inode));
        } else {
            if (!write_inode(target_inode, inode)) return VoidResult::err(Error::Io);
        }

        return VoidResult::ok();
    }

    VoidResult FileSystem::rmdir(u32 dir_inode_no, const char* name) {
        kernel::MutexGuard guard(fs_lock_);
        usize count = 0;
        auto dir_res = read_directory_locked(dir_inode_no, count);
        if (dir_res.is_err()) return VoidResult::err(dir_res.error());

        FileEntry* entries = dir_res.unwrap();
        u32 target_inode = 0;

        for (usize i = 0; i < count; ++i) {
            if (strcmp(entries[i].name, name) == 0) {
                if (!entries[i].is_dir()) {
                    kernel::memory::free(entries);
                    return VoidResult::err(Error::NotDir);
                }
                target_inode = entries[i].inode;
                break;
            }
        }
        kernel::memory::free(entries);

        if (target_inode == 0) return VoidResult::err(Error::NoEnt);

        if (!dir_is_empty(target_inode)) return VoidResult::err(Error::NotEmpty);

        TRY_VOID(dir_remove_entry(dir_inode_no, name));

        Inode target{};
        if (!read_inode(target_inode, target)) return VoidResult::err(Error::Io);
        (void) free_blocks_for_inode(target); // failures are logged inside, the entry is already gone
        TRY_VOID(free_inode(target_inode));

        Inode parent{};
        if (!read_inode(dir_inode_no, parent)) return VoidResult::err(Error::Io);
        if (parent.i_links_count > 0) parent.i_links_count--;
        if (!write_inode(dir_inode_no, parent)) return VoidResult::err(Error::Io);

        const u32 group = (target_inode - 1) / superblock_.s_inodes_per_group;
        GroupDesc gd{};
        if (!read_group_desc(group, gd)) return VoidResult::err(Error::Io);
        if (gd.bg_used_dirs_count_lo > 0) gd.bg_used_dirs_count_lo--;
        if (!write_group_desc(group, gd)) return VoidResult::err(Error::Io);

        return VoidResult::ok();
    }

    VoidResult FileSystem::rename(u32 old_dir_inode, const char* old_name, u32 new_dir_inode, const char* new_name) {
        kernel::MutexGuard guard(fs_lock_);
        usize src_count = 0;
        auto src_res = read_directory_locked(old_dir_inode, src_count);
        if (src_res.is_err()) return VoidResult::err(src_res.error());

        FileEntry* src_entries = src_res.unwrap();
        u32 src_inode = 0;
        bool src_is_dir = false;
        auto src_type = DirEntryType::Unknown;

        for (usize i = 0; i < src_count; ++i) {
            if (strcmp(src_entries[i].name, old_name) == 0) {
                src_inode = src_entries[i].inode;
                src_is_dir = src_entries[i].is_dir();
                src_type = src_entries[i].type;
                break;
            }
        }
        kernel::memory::free(src_entries);

        if (src_inode == 0) return VoidResult::err(Error::NoEnt);

        usize dst_count = 0;
        auto dst_res = read_directory_locked(new_dir_inode, dst_count);

        u32 dst_inode = 0;
        bool dst_is_dir = false;

        if (dst_res.is_ok()) {
            FileEntry* dst_entries = dst_res.unwrap();
            for (usize i = 0; i < dst_count; ++i) {
                if (strcmp(dst_entries[i].name, new_name) == 0) {
                    dst_inode = dst_entries[i].inode;
                    dst_is_dir = dst_entries[i].is_dir();
                    break;
                }
            }
            kernel::memory::free(dst_entries);
        }

        if (src_inode == dst_inode && old_dir_inode == new_dir_inode) return VoidResult::ok();

        if (dst_inode != 0) {
            if (src_is_dir && !dst_is_dir) return VoidResult::err(Error::NotDir);
            if (!src_is_dir && dst_is_dir) return VoidResult::err(Error::IsDir);
            if (dst_is_dir && !dir_is_empty(dst_inode)) return VoidResult::err(Error::NotEmpty);
        }

        if (dst_inode != 0) {
            TRY_VOID(dir_remove_entry(new_dir_inode, new_name));

            if (dst_is_dir) {
                Inode dst_inode_data{};
                if (!read_inode(dst_inode, dst_inode_data)) return VoidResult::err(Error::Io);
                (void) free_blocks_for_inode(dst_inode_data); // failures are logged inside, the entry is already gone
                TRY_VOID(free_inode(dst_inode));

                Inode new_dir{};
                if (!read_inode(new_dir_inode, new_dir)) return VoidResult::err(Error::Io);
                if (new_dir.i_links_count > 0) new_dir.i_links_count--;
                if (!write_inode(new_dir_inode, new_dir)) return VoidResult::err(Error::Io);

                const u32 group = (dst_inode - 1) / superblock_.s_inodes_per_group;
                GroupDesc gd{};
                if (!read_group_desc(group, gd)) return VoidResult::err(Error::Io);
                if (gd.bg_used_dirs_count_lo > 0) gd.bg_used_dirs_count_lo--;
                if (!write_group_desc(group, gd)) return VoidResult::err(Error::Io);
            } else {
                Inode dst_inode_data{};
                if (!read_inode(dst_inode, dst_inode_data)) return VoidResult::err(Error::Io);
                if (dst_inode_data.i_links_count > 0) dst_inode_data.i_links_count--;
                if (dst_inode_data.i_links_count == 0) {
                    (void) free_blocks_for_inode(dst_inode_data); // failures are logged inside, the entry is already gone
                    if (!write_inode(dst_inode, dst_inode_data)) return VoidResult::err(Error::Io);
                    TRY_VOID(free_inode(dst_inode));
                } else {
                    if (!write_inode(dst_inode, dst_inode_data)) return VoidResult::err(Error::Io);
                }
            }
        }

        TRY_VOID(dir_add_entry(new_dir_inode, new_name, src_inode, src_type));

        const VoidResult removed_old = dir_remove_entry(old_dir_inode, old_name);
        if (removed_old.is_err()) {
            // Undo the new entry so the file is not reachable under both names.
            if (dir_remove_entry(new_dir_inode, new_name).is_err()) {
                Log::error("ext4: rename: rollback failed, inode %u is linked under both names", src_inode);
            }
            return removed_old;
        }

        if (src_is_dir && old_dir_inode != new_dir_inode) {
            const u32 bsize = get_block_size();
            auto* block_buf = static_cast<u8*>(kernel::memory::malloc(bsize));
            if (!block_buf) return VoidResult::err(Error::NoMem);

            Inode src_inode_data{};
            if (!read_inode(src_inode, src_inode_data)) {
                kernel::memory::free(block_buf);
                return VoidResult::err(Error::Io);
            }

            u64 pblock = 0;
            if (!map_logical_to_physical(src_inode_data, 0, pblock) || !read_block(pblock, block_buf, bsize)) {
                kernel::memory::free(block_buf);
                return VoidResult::err(Error::Io);
            }

            auto* dot = reinterpret_cast<DirEntry*>(block_buf);
            auto* dotdot = reinterpret_cast<DirEntry*>(block_buf + dot->rec_len);
            dotdot->inode = new_dir_inode;
            const bool dotdot_ok = write_block(pblock, block_buf, bsize);
            kernel::memory::free(block_buf);
            if (!dotdot_ok) return VoidResult::err(Error::Io);

            Inode old_parent{};
            if (!read_inode(old_dir_inode, old_parent)) return VoidResult::err(Error::Io);
            if (old_parent.i_links_count > 0) old_parent.i_links_count--;
            if (!write_inode(old_dir_inode, old_parent)) return VoidResult::err(Error::Io);

            Inode new_parent{};
            if (!read_inode(new_dir_inode, new_parent)) return VoidResult::err(Error::Io);
            new_parent.i_links_count++;
            if (!write_inode(new_dir_inode, new_parent)) return VoidResult::err(Error::Io);
        }

        // The directory entries have already been switched at this point. The
        // ctime update is purely cosmetic, so a failure here must not report the
        // (completed) rename as failed - callers would retry a rename that
        // already happened.
        Inode src_inode_data{};
        if (read_inode(src_inode, src_inode_data)) {
            time::update_write(src_inode_data);
            if (!write_inode(src_inode, src_inode_data)) {
                Log::warning("ext4: rename: ctime update of inode %u failed", src_inode);
            }
        }

        return VoidResult::ok();
    }

    VoidResult FileSystem::stat(u32 inode_no, struct stat* out, u32 dev_id) const {
        kernel::MutexGuard guard(fs_lock_);
        if (!out || inode_no == 0) return VoidResult::err(Error::Inval);

        Inode inode{};
        if (!read_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        memset(out, 0, sizeof(struct stat));

        out->st_ino = inode_no;
        out->st_dev = dev_id;
        out->st_mode = inode.i_mode;
        out->st_nlink = inode.i_links_count;
        out->st_uid = static_cast<u32>(inode.i_uid) | (static_cast<u32>(inode.i_uid_high) << 16);
        out->st_gid = static_cast<u32>(inode.i_gid) | (static_cast<u32>(inode.i_gid_high) << 16);

        out->st_size = inode_get_size(inode);
        out->st_blksize = get_block_size();

        out->st_blocks = static_cast<u64>(inode.i_blocks_lo) | (static_cast<u64>(inode.i_blocks_high) << 32);

        const auto node_type = inode_get_type(inode);
        if (node_type == InodeType::CharDevice || node_type == InodeType::BlockDevice) {
            out->st_rdev = inode.i_block[0];
        } else {
            out->st_rdev = 0;
        }

        out->st_atim.tv_sec = inode.i_atime;
        out->st_mtim.tv_sec = inode.i_mtime;
        out->st_ctim.tv_sec = inode.i_ctime;
        out->v_crtime = inode.i_crtime;

        if (inode_get_size(inode) > 128) {
            out->st_atim.tv_nsec = (inode.i_atime_extra & 0x3FFFFFFFu) >> 2;
            out->st_mtim.tv_nsec = (inode.i_mtime_extra & 0x3FFFFFFFu) >> 2;
            out->st_ctim.tv_nsec = (inode.i_ctime_extra & 0x3FFFFFFFu) >> 2;
        } else {
            out->st_atim.tv_nsec = 0;
            out->st_mtim.tv_nsec = 0;
            out->st_ctim.tv_nsec = 0;
        }

        out->v_flags = VSTAT_FLAG_READABLE;
        if (inode.i_mode & 0x0080u) {
            // S_IWUSR
            out->v_flags |= VSTAT_FLAG_WRITABLE;
        }

        switch (node_type) {
            case InodeType::RegularFile:
                if (inode.i_mode & 0x0040u) out->v_flags |= VSTAT_FLAG_EXEC; // S_IXUSR
                out->v_node_type = VSTAT_TYPE_FILE;
                break;
            case InodeType::Directory:
                out->v_node_type = VSTAT_TYPE_DIR;
                break;
            case InodeType::SymbolicLink:
                out->v_node_type = VSTAT_TYPE_SYMLINK;
                break;
            case InodeType::CharDevice:
                out->v_node_type = VSTAT_TYPE_CHARDEV;
                break;
            case InodeType::BlockDevice:
                out->v_node_type = VSTAT_TYPE_BLOCKDEV;
                break;
            default:
                out->v_node_type = VSTAT_TYPE_UNKNOWN;
                break;
        }

        return VoidResult::ok();
    }

    VoidResult FileSystem::truncate(u32 inode_no, u64 new_size) {
        kernel::MutexGuard guard(fs_lock_);
        Inode inode{};
        if (!read_inode(inode_no, inode)) return VoidResult::err(Error::Io);
        if (inode_get_type(inode) != InodeType::RegularFile) return VoidResult::err(Error::IsDir);

        const u64 old_size = inode_get_size(inode);
        const u32 bsize = get_block_size();

        if (new_size == old_size) return VoidResult::ok();

        if (new_size < old_size) {
            const u32 new_last_lblock = (new_size == 0) ? 0 : static_cast<u32>((new_size - 1) / bsize);

            Vector<ExtentMap> extents;
            if (!parse_extents_raw(inode, extents)) return VoidResult::err(Error::Io);

            for (const ExtentMap& em : extents) {
                for (u32 i = 0; i < em.length; ++i) {
                    if (new_size == 0 || (em.logical_start + i) > new_last_lblock) {
                        free_block_best_effort(em.phys_start + i);
                    }
                }
            }

            Vector<u64> old_meta_blocks;
            if (collect_metadata_blocks(inode, old_meta_blocks)) {
                for (u64 b : old_meta_blocks) free_block_best_effort(b);
            }

            auto* eh = reinterpret_cast<ExtentHeader*>(&inode.i_block[0]);
            eh->eh_magic = EXT4_EXTENT_MAGIC;
            eh->eh_entries = 0;
            eh->eh_max = EXT4_MAX_INLINE_EXTENTS;
            eh->eh_depth = 0;
            eh->eh_generation = 0;

            if (new_size > 0) {
                for (const ExtentMap& em : extents) {
                    u32 surviving = 0;
                    for (u32 i = 0; i < em.length; ++i)
                        if (em.logical_start + i <= new_last_lblock) ++surviving;
                    for (u32 i = 0; i < surviving; ++i) {
                        const VoidResult r = extent_tree_append(inode, em.logical_start + i, em.phys_start + i);
                        if (r.is_err()) {
                            // The blocks beyond the new size are already freed, so this
                            // cannot be undone. Do not write a half-built tree.
                            Log::error("ext4: truncate: inode %u: rebuilding the extent tree failed", inode_no);
                            return r;
                        }
                    }
                }
            }

            const u32 surviving_blocks = (new_size == 0) ? 0 : (new_last_lblock + 1);
            const u64 new_blocks_512 = static_cast<u64>(surviving_blocks) * (bsize / 512);
            inode.i_blocks_lo = static_cast<u32>(new_blocks_512 & 0xFFFFFFFFu);
            inode.i_blocks_high = static_cast<u16>(new_blocks_512 >> 32);
        }

        inode_set_size(inode, new_size);
        time::update_write(inode);

        if (!write_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        return VoidResult::ok();
    }

    VoidResult FileSystem::chown(u32 inode_no, u32 uid, u32 gid) const {
        kernel::MutexGuard guard(fs_lock_);
        if (inode_no == 0) return VoidResult::err(Error::Inval);

        Inode inode{};
        if (!read_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        inode.i_uid = static_cast<u16>(uid & 0xFFFFu);
        inode.i_uid_high = static_cast<u16>(uid >> 16);
        inode.i_gid = static_cast<u16>(gid & 0xFFFFu);
        inode.i_gid_high = static_cast<u16>(gid >> 16);

        time::update_change(inode);

        if (!write_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        return VoidResult::ok();
    }

    VoidResult FileSystem::chmod(u32 inode_no, u16 new_mode) const {
        kernel::MutexGuard guard(fs_lock_);
        if (inode_no == 0) return VoidResult::err(Error::Inval);

        Inode inode{};
        if (!read_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        constexpr u16 type_mask = 0xF000u;
        constexpr u16 perm_mask = 0x0FFFu;
        inode.i_mode = (inode.i_mode & type_mask) | (new_mode & perm_mask);

        time::update_change(inode);

        if (!write_inode(inode_no, inode)) return VoidResult::err(Error::Io);

        return VoidResult::ok();
    }
} // namespace ext4
