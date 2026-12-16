// shm.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 27.05.26.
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
#ifndef VESPERAOS_SHM_H
#define VESPERAOS_SHM_H

#include <vespera/types.h>
#include <vespera/mm/addr.h>
#include <vespera/mm/vm_backing.h>
#include <vespera/sync/spinlock.h>
struct Realm;

class ShmObject final : public kernel::vm::VmBackingObject {
public:
    static ShmObject* create(const char* name, usize initial_size);

    phys_addr_t get_page(usize offset_in_bytes) override;
    void sync_page(usize offset_in_bytes, phys_addr_t phys, bool is_dirty) override;
    void add_mapping() override;
    void remove_mapping() override;
    usize get_size() const override;

    void acquire_handle();
    void release_handle();
    void release_mapping();
    void mark_unlinked();
    i64 resize(usize new_size);
    const char* get_name() const { return name_; }

    ~ShmObject() override = default;

private:
    char name_[64]{};
    phys_addr_t* pages_{nullptr};
    usize page_count_{0u};
    usize size_{0u};

    u32 handle_count_{0u};
    u32 mapping_count_{0u};
    bool unlinked_{false};
    mutable Spinlock lock_{"shm_obj_lock"};

    void check_and_destroy() const;
    explicit ShmObject(const char* name);
};


namespace kernel::shm {
    // Syscall Backends
    i64 shm_open(const char* name, int oflag, u32 mode, Realm* current_realm);
    i64 shm_unlink(const char* name);
    i64 shm_truncate(HandleId hid, usize length, Realm* current_realm);
    i64 memfd_create(const char* name, u32 flags, Realm* current_realm);
}

#endif  // VESPERAOS_SHM_H
