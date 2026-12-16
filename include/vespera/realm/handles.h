// handles.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 14.05.26.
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

#ifndef VESPERAOS_VESPERA_REALM_HANDLES_H
#define VESPERAOS_VESPERA_REALM_HANDLES_H

#include <klib/result.h>
#include <uapi/vespera/capabilities.h>
#include <uapi/vespera/handles.h>
#include <vespera/handle_resource.h>
#include <vespera/types.h>

struct Realm;
struct HandleEntry;

namespace kernel::realm::handles {

    /**
     * @brief RAII reference to an acquired handle in a realm's handle table.
     *
     * Holds a refcount on the underlying HandleEntry until destroyed or reset().
     * Keeps HandleTable and HandleEntry internals encapsulated inside kernel/realm/.
     */
    class HandleRef {
       public:
        HandleRef() = default;
        ~HandleRef();

        HandleRef(const HandleRef&) = delete;
        HandleRef& operator=(const HandleRef&) = delete;

        HandleRef(HandleRef&& other) noexcept;
        HandleRef& operator=(HandleRef&& other) noexcept;

        [[nodiscard]] bool valid() const {
            return realm_ != nullptr && entry_ != nullptr;
        }

        explicit operator bool() const {
            return valid();
        }

        [[nodiscard]] HandleId hid() const {
            return hid_;
        }

        [[nodiscard]] u64 type() const;
        [[nodiscard]] capability_set capabilities() const;
        [[nodiscard]] bool transferable() const;
        [[nodiscard]] HandleResource* resource() const;

        template <typename T>
        [[nodiscard]] T* resource_as() const {
            return static_cast<T*>(resource());
        }

        [[nodiscard]] Pollable* pollable() const {
            HandleResource* res = resource();
            return res ? res->as_pollable() : nullptr;
        }

        [[nodiscard]] Readable* readable() const {
            HandleResource* res = resource();
            return res ? res->as_readable() : nullptr;
        }

        [[nodiscard]] Writable* writable() const {
            HandleResource* res = resource();
            return res ? res->as_writable() : nullptr;
        }

        [[nodiscard]] Ioctlable* ioctlable() const {
            HandleResource* res = resource();
            return res ? res->as_ioctlable() : nullptr;
        }

        [[nodiscard]] Statable* statable() const {
            HandleResource* res = resource();
            return res ? res->as_statable() : nullptr;
        }

        [[nodiscard]] TtyDevice* tty() const {
            HandleResource* res = resource();
            return res ? res->as_tty() : nullptr;
        }

        void reset() noexcept;

       private:
        friend Result<HandleRef> acquire(Realm*, HandleId);
        friend Result<HandleId> transfer(const HandleRef&, Realm*, capability_set);

        Realm* realm_{nullptr};
        HandleEntry* entry_{nullptr};
        HandleId hid_{0u};

        HandleRef(Realm* realm, HandleEntry* entry, HandleId hid)
            : realm_(realm)
            , entry_(entry)
            , hid_(hid) {
        }
    };

    // ── Creation & closing ────────────────────────────────────────────────

    [[nodiscard]] Result<HandleId> add(
        Realm* realm,
        u64 type,
        HandleResource* resource,
        capability_set caps,
        bool transferable,
        void (*destroy)(void*),
        void (*acquire)(void*) = nullptr
    );

    [[nodiscard]] Result<HandleId> add_to_current(
        u64 type,
        HandleResource* resource,
        capability_set caps,
        bool transferable,
        void (*destroy)(void*),
        void (*acquire)(void*) = nullptr
    );

    VoidResult close(Realm* realm, HandleId hid);
    VoidResult close_in_current(HandleId hid);

    // ── Lookup & acquisition ──────────────────────────────────────────────

    [[nodiscard]] Result<HandleRef> acquire(Realm* realm, HandleId hid);
    [[nodiscard]] Result<HandleRef> acquire_from_current(HandleId hid);

    // ── Duplication (dup / dup2 / dup3) ───────────────────────────────────

    [[nodiscard]] Result<HandleId> duplicate(Realm* realm, HandleId src_hid);
    [[nodiscard]] Result<HandleId> duplicate_at(Realm* realm, HandleId src_hid, HandleId dst_hid);
    [[nodiscard]] Result<HandleId> duplicate_in_current(HandleId src_hid);
    [[nodiscard]] Result<HandleId> duplicate_at_in_current(HandleId src_hid, HandleId dst_hid);

    // ── Cross-realm transfer ──────────────────────────────────────────────

    [[nodiscard]] Result<HandleId> transfer(const HandleRef& src, Realm* dst, capability_set caps_mask);
    [[nodiscard]] VoidResult transfer_at(Realm* src, HandleId src_hid, Realm* dst, HandleId dst_fixed_id);

    // In-flight SCM_RIGHTS pinning across realm boundaries
    [[nodiscard]] VoidResult pin_transferable(RealmId realm_id, HandleId hid);
    void unpin(RealmId realm_id, HandleId hid);
    [[nodiscard]] Result<HandleId> transfer_pinned(RealmId src_realm_id, HandleId src_hid, Realm* dst);

    // ── Standard realm handle initialization ──────────────────────────────

    VoidResult setup_stdio(Realm* realm, const char* dev_path);
    VoidResult setup_vbus(Realm* realm);

}  // namespace kernel::realm::handles

#endif  // VESPERAOS_VESPERA_REALM_HANDLES_H
