// handles.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 16.12.26.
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

#include <vespera/realm/handles.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/scheduling.h>

#include "handle_table.h"
#include "realm.h"

namespace kernel::realm::handles {

    namespace {

        Result<HandleId> transfer_entry(
            const HandleEntry* src_entry,
            Realm* dst,
            const capability_set caps_mask
        ) {
            if (!src_entry || !dst || !dst->handle_table) return Error::Inval;
            if (!src_entry->transferable) return Error::Acces;

            const capability_set granted = src_entry->capabilities & caps_mask;
            if (granted == 0) return Error::Acces;

            if (!src_entry->acquire || !src_entry->resource) return Error::Inval;
            src_entry->acquire(src_entry->resource);

            const Result<HandleId> result = add(
                dst,
                src_entry->type,
                src_entry->resource,
                granted,
                /*transferable=*/true,
                src_entry->destroy,
                src_entry->acquire
            );

            if (result.is_err()) {
                if (src_entry->destroy) {
                    src_entry->destroy(src_entry->resource);
                }
                return result.error();
            }

            return result;
        }

    }  // namespace

    // ── HandleRef ─────────────────────────────────────────────────────────

    HandleRef::~HandleRef() {
        reset();
    }

    HandleRef::HandleRef(HandleRef&& other) noexcept
        : realm_(other.realm_)
        , entry_(other.entry_)
        , hid_(other.hid_) {
        other.realm_ = nullptr;
        other.entry_ = nullptr;
        other.hid_ = 0u;
    }

    HandleRef& HandleRef::operator=(HandleRef&& other) noexcept {
        if (this != &other) {
            reset();
            realm_ = other.realm_;
            entry_ = other.entry_;
            hid_ = other.hid_;
            other.realm_ = nullptr;
            other.entry_ = nullptr;
            other.hid_ = 0u;
        }
        return *this;
    }

    u64 HandleRef::type() const {
        return entry_ ? (entry_->type & HANDLE_TYPE_MASK) : 0u;
    }

    capability_set HandleRef::capabilities() const {
        return entry_ ? entry_->capabilities : CAP_NONE;
    }

    bool HandleRef::transferable() const {
        return entry_ ? entry_->transferable : false;
    }

    HandleResource* HandleRef::resource() const {
        return entry_ ? entry_->resource : nullptr;
    }

    void HandleRef::reset() noexcept {
        if (realm_ && realm_->handle_table && entry_) {
            realm_->handle_table->release(hid_);
        }
        realm_ = nullptr;
        entry_ = nullptr;
        hid_ = 0u;
    }

    // ── Creation & closing ────────────────────────────────────────────────

    Result<HandleId> add(
        Realm* realm,
        const u64 type,
        HandleResource* resource,
        const capability_set caps,
        const bool transferable,
        void (*destroy)(void*),
        void (*acquire_fn)(void*)
    ) {
        if (!realm || !realm->handle_table) return Error::Inval;
        return realm->handle_table->add(type, resource, caps, transferable, destroy, acquire_fn);
    }

    Result<HandleId> add_to_current(
        const u64 type,
        HandleResource* resource,
        const capability_set caps,
        const bool transferable,
        void (*destroy)(void*),
        void (*acquire_fn)(void*)
    ) {
        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return add(realm, type, resource, caps, transferable, destroy, acquire_fn);
    }

    VoidResult close(Realm* realm, const HandleId hid) {
        if (!realm || !realm->handle_table) return Error::Inval;
        return realm->handle_table->close(hid);
    }

    VoidResult close_in_current(const HandleId hid) {
        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return close(realm, hid);
    }

    // ── Lookup & acquisition ──────────────────────────────────────────────

    Result<HandleRef> acquire(Realm* realm, const HandleId hid) {
        if (!realm || !realm->handle_table) return Error::Srch;

        Result<HandleEntry*> res = realm->handle_table->lookup_and_acquire(hid);
        if (res.is_err()) return res.error();

        return Result<HandleRef>::ok(HandleRef{realm, res.unwrap(), hid});
    }

    Result<HandleRef> acquire_from_current(const HandleId hid) {
        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return acquire(realm, hid);
    }

    // ── Duplication ───────────────────────────────────────────────────────

    Result<HandleId> duplicate(Realm* realm, const HandleId src_hid) {
        if (!realm || !realm->handle_table) return Error::Srch;

        HandleTable* ht = realm->handle_table;
        const Result<HandleEntry*> src_res = ht->lookup_and_acquire(src_hid);
        if (src_res.is_err()) return src_res.error();

        const HandleEntry* src = src_res.unwrap();
        const u64 type = src->type;
        HandleResource* resource = src->resource;
        const capability_set caps = src->capabilities;
        const bool transferable = src->transferable;
        void (*destroy_fn)(void*) = src->destroy;
        void (*acquire_fn)(void*) = src->acquire;

        if (acquire_fn && resource) {
            acquire_fn(resource);
        }

        ht->release(src_hid);

        const Result<HandleId> result = ht->add(
            type, resource, caps, transferable, destroy_fn, acquire_fn
        );
        if (result.is_err()) {
            if (acquire_fn && resource && destroy_fn) {
                destroy_fn(resource);
            }
            return result.error();
        }

        return result;
    }

    Result<HandleId> duplicate_at(Realm* realm, const HandleId src_hid, const HandleId dst_hid) {
        if (!realm || !realm->handle_table) return Error::Srch;

        HandleTable* ht = realm->handle_table;
        const Result<HandleEntry*> src_res = ht->lookup_and_acquire(src_hid);
        if (src_res.is_err()) return src_res.error();

        if (dst_hid == src_hid) {
            ht->release(src_hid);
            return Result<HandleId>::ok(src_hid);
        }

        const HandleEntry* src = src_res.unwrap();
        const u64 type = src->type;
        HandleResource* resource = src->resource;
        const capability_set caps = src->capabilities;
        const bool transferable = src->transferable;
        void (*destroy_fn)(void*) = src->destroy;
        void (*acquire_fn)(void*) = src->acquire;

        if (acquire_fn && resource) {
            acquire_fn(resource);
        }

        ht->release(src_hid);
        ht->close(dst_hid);

        const VoidResult vr = ht->add_at(
            dst_hid, type, resource, caps, transferable, destroy_fn, acquire_fn
        );
        if (vr.is_err()) {
            if (acquire_fn && resource && destroy_fn) {
                destroy_fn(resource);
            }
            return vr.error();
        }

        return Result<HandleId>::ok(dst_hid);
    }

    Result<HandleId> duplicate_in_current(const HandleId src_hid) {
        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return duplicate(realm, src_hid);
    }

    Result<HandleId> duplicate_at_in_current(const HandleId src_hid, const HandleId dst_hid) {
        Realm* realm = kernel::scheduling::get_current_realm();
        if (!realm) return Error::Srch;
        return duplicate_at(realm, src_hid, dst_hid);
    }

    // ── Cross-realm transfer ──────────────────────────────────────────────

    Result<HandleId> transfer(const HandleRef& src, Realm* dst, const capability_set caps_mask) {
        if (!src.valid()) return Error::BadH;
        return transfer_entry(src.entry_, dst, caps_mask);
    }

    VoidResult transfer_at(
        Realm* src,
        const HandleId src_hid,
        Realm* dst,
        const HandleId dst_fixed_id
    ) {
        if (!src || !src->handle_table || !dst || !dst->handle_table) return Error::Inval;

        const Result<HandleEntry*> src_res = src->handle_table->lookup_and_acquire(src_hid);
        if (src_res.is_err()) return src_res.error();

        const HandleEntry* he = src_res.unwrap();
        if (!he->transferable) {
            src->handle_table->release(src_hid);
            return Error::Acces;
        }

        const u64 type = he->type;
        HandleResource* resource = he->resource;
        const capability_set caps = he->capabilities;
        const bool transferable = he->transferable;
        void (*destroy_fn)(void*) = he->destroy;
        void (*acquire_fn)(void*) = he->acquire;

        if (acquire_fn && resource) {
            acquire_fn(resource);
        }

        src->handle_table->release(src_hid);
        dst->handle_table->close(dst_fixed_id);

        const VoidResult vr = dst->handle_table->add_at(
            dst_fixed_id, type, resource, caps, transferable, destroy_fn, acquire_fn
        );
        if (vr.is_err()) {
            if (acquire_fn && resource && destroy_fn) {
                destroy_fn(resource);
            }
            return vr.error();
        }

        return VoidResult::ok();
    }

    VoidResult pin_transferable(const RealmId realm_id, const HandleId hid) {
        Realm* realm = RealmManager::get(realm_id);
        if (!realm || !realm->handle_table) return Error::Srch;

        const Result<HandleEntry*> res = realm->handle_table->lookup_and_acquire(hid);
        if (res.is_err()) return res.error();

        if (!res.unwrap()->transferable) {
            realm->handle_table->release(hid);
            return Error::Acces;
        }

        return VoidResult::ok();
    }

    void unpin(const RealmId realm_id, const HandleId hid) {
        Realm* realm = RealmManager::get(realm_id);
        if (!realm || !realm->handle_table) return;
        realm->handle_table->release(hid);
    }

    Result<HandleId> transfer_pinned(
        const RealmId src_realm_id,
        const HandleId src_hid,
        Realm* dst
    ) {
        Realm* src = RealmManager::get(src_realm_id);
        if (!src || !src->handle_table) return Error::Srch;

        const HandleEntry* src_entry = src->handle_table->lookup_held(src_hid);
        if (!src_entry) {
            src->handle_table->release(src_hid);
            return Error::BadH;
        }

        const Result<HandleId> res = transfer_entry(src_entry, dst, src_entry->capabilities);
        // Always release the sender-side pin acquired by pin_transferable().
        src->handle_table->release(src_hid);
        return res;
    }

    // ── Standard realm handle initialization ──────────────────────────────

    VoidResult setup_stdio(Realm* realm, const char* dev_path) {
        if (!realm || !realm->handle_table) return Error::Inval;
        return realm->handle_table->setup_stdio(dev_path);
    }

    VoidResult setup_vbus(Realm* realm) {
        if (!realm || !realm->handle_table) return Error::Inval;
        return realm->handle_table->setup_vbus();
    }

}  // namespace kernel::realm::handles
