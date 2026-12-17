// intel_luc_file.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 19.09.26.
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

#include "intel_luc_file.h"

#include <klib/string.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/log.h>
#include <vespera/mm/memory.h>
#include <vespera/scheduling.h>
#include <vespera/sys/user_copy.h>
#include <vespera/time.h>

#include "intel_dmabuf.h"
#include "intel_engine.h"
#include "intel_gem_backing.h"
#include "intel_gpu_device.h"
#include "../kernel/units/unit.h"
#include "vespera/debug/chronos.h"
#include "vespera/realm/handles.h"

namespace gpu::intel::core {
    LucFile::~LucFile() {
        // 1. Syncobjs: no other table here depends on them, and nothing
        // downstream needs them intact. SlotTable<T>'s iterator visits
        // every slot including already-free ones -- harmless here since
        // resetting an already-default LucSyncObj{} to LucSyncObj{} again
        // is a no-op.
        for (auto& obj : syncobj_slots_) {
            obj = LucSyncObj{};
        }

        // 2. GEM refs: drop this file's own reference on every handle
        // still open. A concurrent IntelGemBackingObject from an
        // in-progress mmap() holds its own ref (see gem_get_ref()), so the
        // object survives until that mapping is torn down too -- this
        // only ever frees objects nothing else is using.
        for (auto*& obj : gem_slots_) {
            if (obj != nullptr) {
                for (auto& engine_context : engine_contexts_) {
                    if (obj->last_write.ctx == &engine_context) {
                        obj->last_write = GemFenceRef{};
                    }
                }
                obj->dec_ref();
                obj = nullptr;
            }
        }

        for (usize i = 0; i < LUCIFER_NUM_CONTEXTS; i++) {
            const auto& ctx = engine_contexts_[i];
            // sw_context_id == 0 is a valid id (file_id_ 0, idx 0), so the
            // initialized flag is the only reliable marker.
            if (!engine_contexts_initialized_[i]) continue;

            if (const IntelEngine* engine = device_.engine_for_class(static_cast<u32>(i / LUCIFER_QUEUES_PER_CLASS))) {
                device_.forget_submit_ctx(&ctx);
                engine->lrc_free(ctx);
            }
        }

        for (auto*& vm : vm_slots_) {
            if (vm != nullptr) {
                vm->destroy();
                delete vm;
                vm = nullptr;
            }
        }
    }

    u32 LucFile::create_vm() {
        SpinlockGuard guard(handle_lock_);

        if (vm_slots_.capacity() >= MAX_LUCIFER_VMS && !vm_slots_.has_free_slot()) {
            Log::log_dbc("intel-gpu: VM_CREATE failed (no free VM slots)");
            return 0;
        }

        auto* ppgtt = new IntelPpgtt();
        if (!ppgtt->init()) {
            delete ppgtt;
            Log::log_dbc("intel-gpu: VM_CREATE failed (IntelPpgtt::init)");
            return 0;
        }

        return vm_slots_.insert(ppgtt);
    }

    bool LucFile::destroy_vm(const u32 vm_id) {
        SpinlockGuard guard(handle_lock_);

        IntelPpgtt** slot = vm_slots_.get(vm_id);
        if (slot == nullptr || *slot == nullptr) {
            return false;
        }

        (*slot)->destroy();
        delete *slot;
        vm_slots_.remove(vm_id);
        return true;
    }

    IntelPpgtt* LucFile::lookup_vm(const u32 vm_id) const {
        SpinlockGuard guard(handle_lock_);

        // SlotTable<IntelPpgtt*>::get() const returns IntelPpgtt* const*
        // (pointer-to-const-pointer-to-non-const-IntelPpgtt): the slot
        // itself can't be reassigned through this handle, but the
        // IntelPpgtt it points at is still mutable, same as the raw
        // vm_slots_[vm_id - 1] read this replaces.
        IntelPpgtt* const* slot = vm_slots_.get(vm_id);
        return slot ? *slot : nullptr;
    }

    u32 LucFile::gem_create(const lucifer_gem_create& args) {
        SpinlockGuard guard(handle_lock_);

        if (gem_slots_.capacity() >= MAX_LUCIFER_GEM_OBJECTS && !gem_slots_.has_free_slot()) {
            Log::log_dbc("intel-gpu: GEM_CREATE failed (no free GEM slots)");
            return 0;
        }

        const usize page_count = (args.size + kernel::memory::PAGE_SIZE - 1) / kernel::memory::PAGE_SIZE;
        phys_addr_t phys = kernel::memory::request_pages_phys(page_count);
        if (phys_null(phys)) {
            Log::log_dbc("intel-gpu: GEM_CREATE failed (request_pages_phys)");
            return 0;
        }

        u8* p = static_cast<u8*>(virt_ptr(phys_to_virt(phys)));
        memset(p, 0, kernel::memory::PAGE_SIZE * page_count);
        for (usize o = 0; o < kernel::memory::PAGE_SIZE * page_count; o += 64)
            kernel::cpu::clflush(p + o);
        kernel::cpu::memory_fence();

        auto* obj = new GemObject{
            .size        = args.size,
            .placement   = args.placement,
            .flags       = args.flags,
            .cpu_caching = args.cpu_caching,
            .is_userptr  = false,
            .userptr     = 0,
            .phys_addr   = phys,
        };
        obj->inc_ref(); // the handle slot's own reference

        auto t = gem_slots_.insert(obj);

        // Log::log_dbc("gem-create: obj=%p handle_is=%u size=%llu t=%llu",
        //              (void*)obj, t,
        //              (unsigned long long)args.size, (unsigned long long)kernel::time::get_uptime_us());
        return t;
    }

    u32 LucFile::gem_create_userptr(const lucifer_gem_userptr& args) {
        SpinlockGuard guard(handle_lock_);

        if (gem_slots_.capacity() >= MAX_LUCIFER_GEM_OBJECTS && !gem_slots_.has_free_slot()) {
            Log::log_dbc("intel-gpu: GEM_USERPTR failed (no free GEM slots)");
            return 0;
        }

        auto* obj = new GemObject{
            .size        = args.size,
            .placement   = 0,
            .flags       = 0,
            .cpu_caching = LUCIFER_GEM_CPU_CACHING_WB,
            .is_userptr  = true,
            .userptr     = args.ptr,
        };
        obj->inc_ref(); // the handle slot's own reference

        return gem_slots_.insert(obj);
    }

    bool LucFile::gem_close(const u32 handle) {
        SpinlockGuard guard(handle_lock_);

        GemObject** slot = gem_slots_.get(handle);
        if (slot == nullptr || *slot == nullptr) {
            return false;
        }

        // Drop the handle slot's own reference. If an IntelGemBackingObject
        // from a still-open mmap() holds another ref, the object survives
        // this call (see gem_get_ref()) -- its pages are only freed once
        // every ref is gone, dec_ref() handles that.
        (*slot)->dec_ref();
        gem_slots_.remove(handle);
        return true;
    }

    bool LucFile::gem_madvise(const lucifer_gem_madvise& args, bool* out_retained) const {
        if (!out_retained) {
            return false;
        }

        GemObject* obj = gem_get_ref(args.handle);
        if (!obj || obj->is_userptr) {
            if (obj) obj->dec_ref();
            Log::log_dbc("intel-gpu: GEM_MADVISE failed (bad handle)");
            return false;
        }

        switch (args.state) {
            case LUCIFER_MADVICE_DONT_NEED:
            case LUCIFER_MADVICE_WILL_NEED:
                *out_retained = !obj->purged;
                break;
            default:
                obj->dec_ref();
                return false;
        }

        obj->dec_ref();
        return true;
    }

    GemObject* LucFile::lookup_gem(const u32 handle) const {
        SpinlockGuard guard(handle_lock_);

        // SlotTable<GemObject*>::get() const returns GemObject* const*
        // (see lookup_vm()'s comment for why the const-level is correct
        // here): bounds-checks against the table's actual current size,
        // not the MAX_LUCIFER_GEM_OBJECTS cap -- a handle beyond the
        // cap can never have been issued in the first place, so get()'s
        // own out-of-range check already covers it.
        GemObject* const* slot = gem_slots_.get(handle);
        return slot ? *slot : nullptr;
    }

    GemObject* LucFile::gem_get_ref(const u32 handle) const {
        SpinlockGuard guard(handle_lock_);

        GemObject* const* slot = gem_slots_.get(handle);
        if (!slot || !*slot) {
            return nullptr;
        }
        (*slot)->inc_ref();
        return *slot;
    }

    bool LucFile::vm_bind(const lucifer_vm_bind& args) const {
        IntelPpgtt* vm = lookup_vm(args.vm_id);
        if (!vm) {
            Log::log_dbc("intel-gpu: VM_BIND failed (bad vm_id)");
            return false;
        }

        if (args.op == LUCIFER_VM_BIND_OP_UNMAP) {
            // Simple first pass: point the range at the scratch page instead
            // of tearing down PT/PD/PDPT levels. Matches the scratch chain
            // IntelPpgtt already maintains for unmapped ranges elsewhere.
            return vm->insert_range(make_gfx(args.addr), make_phys(vm->scratch_page_phys_addr_bytes()), args.range,
                                    PpgttCaching::NONE, false);
        }

        phys_addr_t phys_start;
        PpgttCaching caching;
        if (args.op == LUCIFER_VM_BIND_OP_MAP_USERPTR) {
            // Bring-up limitation: userptr ranges aren't pinned/translated to
            // physical pages yet (no get_user_pages()-equivalent wired up
            // here), so there is no phys backing to hand insert_range().
            // Fail loudly rather than binding garbage.
            Log::log_dbc("intel-gpu: VM_BIND MAP_USERPTR not yet implemented");
            return false;
        }

        GemObject* obj = gem_get_ref(args.handle);
        if (!obj || obj->is_userptr || obj->purged) {
            if (obj) obj->dec_ref();
            Log::log_dbc("intel-gpu: VM_BIND failed (bad handle)");
            return false;
        }

        // Log::log_dbc("exec: mapping BO handle=%u obj=%p gpu_addr=0x%llx phys=0x%llx offset=0x%llu t=%llu",
        //              args.handle, (void*)obj, (args.addr),
        //              phys_raw(obj->phys_addr), args.obj_offset,
        //              (unsigned long long)kernel::time::get_uptime_us());

        phys_start = phys_add(obj->phys_addr, args.obj_offset);

        // NOTE: args.pat_index is *not* used for caching here. Gen9.5
        // never populates devinfo->pat in Mesa (that table is only
        // filled from GFX12_PAT_ENTRIES onward)
        caching = obj->cpu_caching == LUCIFER_GEM_CPU_CACHING_WC
                      ? PpgttCaching::NONE
                      : PpgttCaching::LLC;

        // Bring-up: everything bound today is writable (matches Mesa's BOs,
        // which are all CPU+GPU read/write). Read-only mappings would need a
        // flag threaded through lucifer_vm_bind first.
        constexpr bool writable = true;

        const bool ok = vm->insert_range(make_gfx(args.addr), phys_start, args.range, caching, writable);
        obj->dec_ref();
        return ok;
    }

    EngineContext* LucFile::context_for_engine(IntelEngine* engine, const u32 engine_enc) {
        SpinlockGuard guard(handle_lock_);
        return context_for_engine_locked(engine, engine_enc);
    }

    /// `engine_enc` is the encoded engine value from lucifer_exec.engine /
    /// LucSyncObj::engine: engine_class | (queue << 8). Every (class, queue)
    /// pair gets its own LRC, so two iris batches that map to the same
    /// hardware engine (RENDER + COMPUTE on gen9.5 RCS) no longer share
    /// (and clobber) one HW context.
    EngineContext* LucFile::context_for_engine_locked(IntelEngine* engine, const u32 engine_enc) {
        const u32 engine_class = engine_class_of(engine_enc);
        const u32 queue = queue_of(engine_enc);
        if (!engine || engine_class >= LUCIFER_NUM_ENGINE_CLASSES || queue >= LUCIFER_QUEUES_PER_CLASS) {
            return nullptr;
        }

        const usize idx = static_cast<usize>(engine_class) * LUCIFER_QUEUES_PER_CLASS + queue;
        EngineContext& ctx = engine_contexts_[idx];
        if (engine_contexts_initialized_[idx]) {
            return &ctx;
        }

        // idx < LUCIFER_NUM_CONTEXTS (6) -> fits into the low 4 bits, so ids
        // stay unique per (file, class, queue).
        const u32 sw_context_id = (file_id_ << 4) | static_cast<u32>(idx);

        if (!engine->ensure_execlist_mode_enabled()) {
            Log::log_dbc("intel-gpu: context_for_engine failed (ensure_execlist_mode_enabled, class=%u queue=%u)",
                         engine_class, queue);
            return nullptr;
        }

        if (!engine->lrc_alloc_and_init(ctx, sw_context_id)) {
            Log::log_dbc("intel-gpu: context_for_engine failed (lrc_alloc_and_init, class=%u queue=%u)", engine_class,
                         queue);
            return nullptr;
        }

        engine_contexts_initialized_[idx] = true;
        return &ctx;
    }

    bool LucFile::exec_submit(lucifer_exec& args) {
        IntelPpgtt* vm = lookup_vm(args.vm_id);
        if (!vm) {
            Log::log_dbc("intel-gpu: EXEC failed (bad vm_id)");
            return false;
        }

        IntelEngine* engine = device_.engine_for_class(engine_class_of(args.engine));
        if (!engine) {
            Log::log_dbc("intel-gpu: EXEC failed (bad or unregistered engine=%u)", args.engine);
            return false;
        }

        EngineContext* ctx = context_for_engine(engine, args.engine); // encoded: class | queue << 8
        if (!ctx) {
            Log::log_dbc("intel-gpu: EXEC failed (context_for_engine)");
            return false;
        }

        constexpr u32 MAX_EXEC_SYNCS = 1024u;
        constexpr u32 MAX_EXEC_HANDLES = 4096u;
        if (args.num_syncs > MAX_EXEC_SYNCS || args.num_handles > MAX_EXEC_HANDLES) {
            Log::log_dbc("intel-gpu: EXEC failed (num_syncs=%u num_handles=%u too large)",
                         args.num_syncs, args.num_handles);
            return false;
        }

        if (args.num_syncs != 0 && args.syncs == 0) {
            Log::log_dbc("intel-gpu: EXEC failed (num_syncs=%u but syncs=NULL)", args.num_syncs);
            return false;
        }

        lucifer_sync inline_syncs[16]{};
        lucifer_sync* heap_syncs = nullptr;
        lucifer_sync* syncs = inline_syncs;
        if (args.num_syncs > 0) {
            if (args.num_syncs > 16u) {
                heap_syncs = static_cast<lucifer_sync*>(
                    kernel::memory::malloc(static_cast<usize>(args.num_syncs) * sizeof(lucifer_sync))
                );
                if (!heap_syncs) return false;
                syncs = heap_syncs;
            }
            if (!syscalls::copy_from_user(
                    syncs, reinterpret_cast<const void*>(args.syncs),
                    static_cast<usize>(args.num_syncs) * sizeof(lucifer_sync))) {
                if (heap_syncs) kernel::memory::free(heap_syncs);
                return false;
            }
        }

        u32 inline_handles[32]{};
        u32* heap_handles = nullptr;
        u32* khandles = inline_handles;
        const bool has_handles = (args.num_handles != 0 && args.handles != 0);
        if (has_handles) {
            if (args.num_handles > 32u) {
                heap_handles = static_cast<u32*>(
                    kernel::memory::malloc(static_cast<usize>(args.num_handles) * sizeof(u32))
                );
                if (!heap_handles) {
                    if (heap_syncs) kernel::memory::free(heap_syncs);
                    return false;
                }
                khandles = heap_handles;
            }
            if (!syscalls::copy_from_user(
                    khandles, reinterpret_cast<const void*>(args.handles),
                    static_cast<usize>(args.num_handles) * sizeof(u32))) {
                if (heap_handles) kernel::memory::free(heap_handles);
                if (heap_syncs) kernel::memory::free(heap_syncs);
                return false;
            }
        }

        auto free_arrays = [&]() {
            if (heap_handles) kernel::memory::free(heap_handles);
            if (heap_syncs) kernel::memory::free(heap_syncs);
        };

        // Validate every sync entry up front -- both WAIT and SIGNAL
        // handles must exist, and SIGNAL handles must currently be
        // fence-less, or we must fail without having submitted anything.
        // Mirrors the old single out_syncobj check, just over an array.
        {
            SpinlockGuard guard(handle_lock_);
            for (u32 i = 0; i < args.num_syncs; ++i) {
                const u32 handle = syncs[i].handle;

                const LucSyncObj* obj = syncobj_slots_.get(handle);
                if (!obj || !obj->in_use) {
                    Log::log_dbc("intel-gpu: EXEC failed (bad sync handle=%u at index %u)", handle, i);
                    free_arrays();
                    return false;
                }

                if ((syncs[i].flags & LUCIFER_SYNC_FLAG_SIGNAL) && obj->has_fence) {
                    Log::log_dbc("intel-gpu: EXEC failed (signal handle=%u already has a fence, reset it first)",
                                 handle);
                    free_arrays();
                    return false;
                }
            }
        }

        // Wait entries block dispatch of this batch -- wait-all semantics,
        // no timeout (submission-time ordering, not a userspace-visible
        // wait with its own deadline). Matches how Mesa/iris only ever
        // passes already-outstanding fences from prior submissions here.
        kernel::chronos::checkpoint("gpu.exec", "wait_deps_begin");
        for (u32 i = 0; i < args.num_syncs; ++i) {
            if (syncs[i].flags & LUCIFER_SYNC_FLAG_SIGNAL) {
                continue;
            }

            const u32 handle = syncs[i].handle;
            if (syncobj_wait(&handle, 1, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 0x7FFF'FFFF'FFFF'FFFFLL, nullptr) != 0) {
                Log::log_dbc("intel-gpu: EXEC failed (wait on sync handle=%u)", handle);
                free_arrays();
                return false;
            }
        }
        kernel::chronos::checkpoint("gpu.exec", "wait_deps_end");

        kernel::chronos::checkpoint("gpu.submit", "submit_begin");
        u32 seqno = 0;
        if (!engine->submit_or_wait(make_gfx(args.batch_addr), args.batch_len, &seqno, vm, *ctx)) {
            Log::log_dbc("intel-gpu: EXEC failed (submit_or_wait)");
            free_arrays();
            return false;
        }
        kernel::chronos::checkpoint("gpu.submit", "submit_end");

        args.out_seqno = seqno;
        device_.note_submit(engine_class_of(args.engine), ctx, seqno);

        if (has_handles) {
            for (u32 i = 0; i < args.num_handles; ++i) {
                GemObject* obj = gem_get_ref(khandles[i]);
                if (!obj) continue;
                obj->last_write = GemFenceRef{
                    .ctx          = ctx,
                    .seqno        = seqno,
                    .engine_class = static_cast<u8>(engine_class_of(args.engine)),
                };
                obj->dec_ref();
            }
        }

        for (u32 i = 0; i < args.num_syncs; ++i) {
            if (syncs[i].flags & LUCIFER_SYNC_FLAG_SIGNAL) {
                if (!syncobj_bind_fence(syncs[i].handle, args.engine, seqno)) {
                    Log::log_dbc("intel-gpu: EXEC failed to bind fence to sync handle=%u", syncs[i].handle);
                }
            }
        }

        free_arrays();
        return true;
    }

    u32 LucFile::syncobj_create(const drm_syncobj_create& args) {
        SpinlockGuard guard(handle_lock_);

        if (syncobj_slots_.capacity() >= MAX_LUCIFER_SYNCOBJS && !syncobj_slots_.has_free_slot()) {
            Log::log_dbc("intel-gpu: SYNCOBJ_CREATE failed (no free syncobj slots)");
            return 0;
        }

        return syncobj_slots_.insert(LucSyncObj{
            .in_use       = true,
            .has_fence    = false,
            .pre_signaled = (args.flags & DRM_SYNCOBJ_CREATE_SIGNALED) != 0,
        });
    }

    bool LucFile::syncobj_destroy(const u32 handle) {
        SpinlockGuard guard(handle_lock_);

        LucSyncObj* obj = syncobj_slots_.get(handle);
        if (!obj || !obj->in_use) {
            return false;
        }

        syncobj_slots_.remove(handle);
        return true;
    }

    bool LucFile::syncobj_bind_fence(const u32 handle, const u32 engine, const u64 target_seqno) {
        SpinlockGuard guard(handle_lock_);

        LucSyncObj* obj = syncobj_slots_.get(handle);
        if (!obj || !obj->in_use || obj->has_fence) {
            return false;
        }

        obj->has_fence = true;
        obj->pre_signaled = false;
        obj->engine = engine;
        obj->target_seqno = target_seqno;
        return true;
    }

    /// True if `obj`'s current state is already signaled without needing to
    /// touch hardware: either force-signaled (SYNCOBJ_SIGNAL / just-created
    /// with DRM_SYNCOBJ_CREATE_SIGNALED), or its bound fence's seqno has
    /// already retired on its engine.
    bool LucFile::syncobj_is_signaled_now(const LucSyncObj& obj, IntelEngine* engine) {
        if (!obj.has_fence) {
            return obj.pre_signaled;
        }

        EngineContext* ctx = engine ? context_for_engine_locked(engine, obj.engine) : nullptr;
        return ctx && static_cast<i32>(*engine->seqno_ptr_for_read(*ctx) - obj.target_seqno) >= 0;
    }

    int LucFile::syncobj_wait_poll_once(
        const u32* handles, const u32 count_handles, const bool wait_all,
        u32* out_first_signaled, u32* out_signaled_count
    ) {
        SpinlockGuard guard(handle_lock_);

        u32 signaled_count = 0;
        for (u32 i = 0; i < count_handles; ++i) {
            const LucSyncObj& obj = *syncobj_slots_.get(handles[i]);
            IntelEngine* engine = obj.has_fence ? device_.engine_for_class(engine_class_of(obj.engine)) : nullptr;

            if (obj.has_fence && engine && engine->is_banned()) {
                Log::log_dbc("intel-gpu: SYNCOBJ_WAIT failed (handle=%u bound to banned engine=%u)",
                             handles[i], obj.engine);
                return -EIO;
            }

            if (syncobj_is_signaled_now(obj, engine)) {
                signaled_count++;
                if (!wait_all) {
                    if (out_first_signaled) *out_first_signaled = i;
                    *out_signaled_count = signaled_count;
                    return 0;
                }
            }
        }

        *out_signaled_count = signaled_count;
        return 0;
    }


    int LucFile::syncobj_wait_poll(
        const u32* handles, const u32 count_handles, const bool wait_all,
        const i64 timeout_ns, u32* out_first_signaled
    ) {
        constexpr i64 SYNCOBJ_WAIT_INFINITE = 0x7FFF'FFFF'FFFF'FFFFLL;
        const bool infinite = (timeout_ns == SYNCOBJ_WAIT_INFINITE);
        const u64 deadline_ns = (timeout_ns <= 0) ? 0ULL : static_cast<u64>(timeout_ns);
        const i64 poll_interval_us = 500;

        while (true) {
            u32 signaled_count = 0;
            const int rc = syncobj_wait_poll_once(handles, count_handles, wait_all, out_first_signaled,
                                                  &signaled_count);
            if (rc != 0) return rc;
            if (!wait_all && signaled_count > 0) return 0;
            if (wait_all && signaled_count == count_handles) return 0;

            if (!infinite && kernel::time::get_uptime_ns() >= deadline_ns) {
                return -ETIME;
            }

            kernel::time::sleep_us(poll_interval_us);
        }
    }

    int LucFile::syncobj_wait(
        const u32* handles, const u32 count_handles, const u32 flags,
        const i64 timeout_ns, u32* out_first_signaled
    ) {
        if (!handles || count_handles == 0) {
            return -1;
        }

        kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_begin");

        {
            SpinlockGuard guard(handle_lock_);
            for (u32 i = 0; i < count_handles; ++i) {
                const LucSyncObj* obj = syncobj_slots_.get(handles[i]);
                if (!obj || !obj->in_use) {
                    Log::log_dbc("intel-gpu: SYNCOBJ_WAIT failed (bad handle=%u)", handles[i]);
                    return -1;
                }
            }
        }

        const bool wait_all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0;
        IntelEngine* wait_engines[LUCIFER_NUM_ENGINE_CLASSES] = {};
        u32 num_wait_engines = 0;

        {
            SpinlockGuard guard(handle_lock_);
            for (u32 i = 0; i < count_handles; ++i) {
                const LucSyncObj& obj = *syncobj_slots_.get(handles[i]);
                if (!obj.has_fence) continue;

                IntelEngine* engine = device_.engine_for_class(engine_class_of(obj.engine));
                if (!engine) continue;

                bool already_have = false;
                for (u32 j = 0; j < num_wait_engines; ++j) {
                    if (wait_engines[j] == engine) {
                        already_have = true;
                        break;
                    }
                }
                if (already_have) continue;

                if (num_wait_engines >= LUCIFER_NUM_ENGINE_CLASSES) {
                    // Shouldn't happen (see comment above), but if the
                    // engine count ever grows past our fixed array,
                    // degrade to polling rather than drop an engine from
                    // the wait set and risk missing its wakeup.
                    return syncobj_wait_poll(handles, count_handles, wait_all, timeout_ns, out_first_signaled);
                }
                wait_engines[num_wait_engines++] = engine;
            }
        }

        Unit* cur = kernel::scheduling::get_current_unit();
        if (!cur || cur->is_idle) {
            kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
            return syncobj_wait_poll(handles, count_handles, wait_all, timeout_ns, out_first_signaled);
        }

        // DRM ABI: drm_syncobj_wait::timeout_nsec is an absolute CLOCK_MONOTONIC
        // timestamp in ns (same epoch as kernel::time::get_uptime_ns()).
        // INT64_MAX = wait forever; <= 0 or <= now = non-blocking busy check.
        constexpr i64 SYNCOBJ_WAIT_INFINITE = 0x7FFF'FFFF'FFFF'FFFFLL;
        const bool infinite = (timeout_ns == SYNCOBJ_WAIT_INFINITE);
        const u64 deadline_ns = (timeout_ns <= 0) ? 0ULL : static_cast<u64>(timeout_ns);
        const u8 cpu_id = cur->cpu_id;

        auto cleanup_wait = [&]() {
            for (u32 j = 0; j < num_wait_engines; ++j) {
                wait_engines[j]->waiters_.remove(cur);
            }
            if (!infinite) {
                kernel::scheduling::remove_blocked_unit(cur);
                cur->sleep_context.wakeup_ns = 0;
            }
            kernel::scheduling::remove_unit(cur);
            cur->state = UnitState::Running;
        };

        while (true) {
            u32 signaled_count = 0;
            int rc = syncobj_wait_poll_once(handles, count_handles, wait_all, out_first_signaled, &signaled_count);
            if (rc != 0) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return rc;
            }
            if (!wait_all && signaled_count > 0) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return 0;
            }
            if (wait_all && signaled_count == count_handles) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return 0;
            }

            // Fast-path for non-blocking checks (iris_bo_busy / expired deadline):
            // return -ETIME immediately without touching waiters_ or yielding.
            if (!infinite && kernel::time::get_uptime_ns() >= deadline_ns) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return -ETIME;
            }

            if (num_wait_engines == 0) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return syncobj_wait_poll(handles, count_handles, wait_all, timeout_ns, out_first_signaled);
            }

            if (!infinite) {
                cur->sleep_context.wakeup_ns = deadline_ns;
                kernel::time::sleep_timer::notify_sleep(cpu_id, deadline_ns);
                kernel::scheduling::add_blocked_unit(cur, cpu_id);
            }

            for (u32 j = 0; j < num_wait_engines; ++j) {
                wait_engines[j]->waiters_.add_wait(cur);
            }

            // Re-check after registering in waiters_ to close the lost-wakeup window
            // if the GPU IRQ fired between poll_once() and add_wait().
            rc = syncobj_wait_poll_once(handles, count_handles, wait_all, out_first_signaled, &signaled_count);
            if (rc != 0 || (!wait_all && signaled_count > 0) || (wait_all && signaled_count == count_handles)) {
                cleanup_wait();
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return (rc != 0) ? rc : 0;
            }

            if (static_cast<UnitState>(
                    __atomic_load_n(reinterpret_cast<const u8*>(&cur->state), __ATOMIC_ACQUIRE)
                ) == UnitState::Blocked) {
                kernel::scheduling::yield();
            }

            // Remove any leftover waiter/timer registrations before re-checking or returning.
            cleanup_wait();

            rc = syncobj_wait_poll_once(handles, count_handles, wait_all, out_first_signaled, &signaled_count);
            if (rc != 0) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return rc;
            }
            if (!wait_all && signaled_count > 0) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return 0;
            }
            if (wait_all && signaled_count == count_handles) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return 0;
            }

            if (!infinite && kernel::time::get_uptime_ns() >= deadline_ns) {
                kernel::chronos::checkpoint("gpu.sync", "syncobj_wait_end");
                return -ETIME;
            }

            // Spurious/unrelated engine wakeup before our seqno retired -- loop and park again.
        }
    }

    bool LucFile::syncobj_reset(const u32* handles, const u32 count_handles) {
        if (!handles) {
            return false;
        }

        SpinlockGuard guard(handle_lock_);

        for (u32 i = 0; i < count_handles; ++i) {
            const LucSyncObj* obj = syncobj_slots_.get(handles[i]);
            if (!obj || !obj->in_use) {
                return false;
            }
        }

        for (u32 i = 0; i < count_handles; ++i) {
            LucSyncObj& obj = *syncobj_slots_.get(handles[i]);
            obj.has_fence = false;
            obj.pre_signaled = false;
            obj.engine = 0;
            obj.target_seqno = 0;
        }
        return true;
    }

    bool LucFile::syncobj_signal(const u32* handles, const u32 count_handles) {
        if (!handles) {
            return false;
        }

        SpinlockGuard guard(handle_lock_);

        for (u32 i = 0; i < count_handles; ++i) {
            const LucSyncObj* obj = syncobj_slots_.get(handles[i]);
            if (!obj || !obj->in_use) {
                return false;
            }
        }

        for (u32 i = 0; i < count_handles; ++i) {
            LucSyncObj& obj = *syncobj_slots_.get(handles[i]);
            obj.has_fence = false;
            obj.pre_signaled = true;
        }
        return true;
    }

    bool LucFile::gem_mmap_offset(const lucifer_gem_mmap_offset& args, u64* out_offset) {
        if (!out_offset) {
            return false;
        }

        GemObject* obj = gem_get_ref(args.handle);
        if (!obj || obj->is_userptr) {
            if (obj) obj->dec_ref();
            Log::log_dbc("intel-gpu: GEM_MMAP_OFFSET failed (bad handle)");
            return false;
        }
        obj->dec_ref();

        *out_offset = static_cast<u64>(args.handle) * kernel::memory::PAGE_SIZE;
        return true;
    }

    u32 LucFile::gem_handle_from_mmap_offset(const u64 offset) const {
        if (offset == 0 || offset % kernel::memory::PAGE_SIZE != 0) {
            return 0;
        }

        const u64 handle = offset / kernel::memory::PAGE_SIZE;
        if (handle == 0 || handle > MAX_LUCIFER_GEM_OBJECTS) {
            return 0;
        }

        return static_cast<u32>(handle);
    }

    kernel::vm::VmBackingObject* LucFile::get_backing_object(const u64 offset) const {
        const u32 handle = gem_handle_from_mmap_offset(offset);
        if (handle == 0) {
            Log::log_dbc("intel-gpu: mmap failed (offset does not decode to a GEM handle)");
            return nullptr;
        }

        GemObject* obj = gem_get_ref(handle);
        if (!obj || obj->is_userptr || obj->purged) {
            if (obj) (void)obj->dec_ref();
            Log::log_dbc("intel-gpu: mmap failed (bad handle, userptr, or purged object)");
            return nullptr;
        }

        auto* backing = new IntelGemBackingObject(obj);
        if (!backing) {
            (void)obj->dec_ref();
            return nullptr;
        }

        return backing;
    }

    int LucFile::prime_handle_to_fd(drm_prime_handle& args) const {
        constexpr u32 SUPPORTED_FLAGS = DRM_CLOEXEC | DRM_RDWR;
        if ((args.flags & ~SUPPORTED_FLAGS) != 0) {
            return -EINVAL;
        }

        GemObject* obj = gem_get_ref(args.handle);
        if (obj == nullptr) {
            return -ENOENT;
        }
        if (obj->is_userptr || obj->purged) {
            obj->dec_ref();
            return -EINVAL;
        }

        auto* dmabuf = new LucDmaBuf(obj, device_);
        kernel::vm::DmaBuf* backing = dmabuf;

        Result<HandleId> res = kernel::realm::handles::add_to_current(
            HANDLE_TYPE_DMABUF, backing, CAP_RW | CAP_DEVICE_ACCESS, /*transferable=*/true,
            kernel::vm::DmaBuf::handle_destroy, kernel::vm::DmaBuf::handle_acquire);
        if (res.is_err()) {
            delete dmabuf;
            return -EMFILE;
        }

        args.fd = res.unwrap();
        // return as uint64 then in ioctl libc handler write into fd table and put into drm_handle struct into fd field
        return 0;
    }

    // todo
    bool LucFile::is_primary_only_ioctl(const u32 request) {
        (void)request;
        return false;
    }

    int LucFile::ioctl_query(lucifer_query& query) const {
        u32 expected_size = 0;

        switch (query.query) {
            case LUCIFER_QUERY_CONFIG:
                expected_size = sizeof(lucifer_query_config);
                break;
            case LUCIFER_QUERY_TOPOLOGY:
                expected_size = sizeof(lucifer_query_topology);
                break;
            case LUCIFER_QUERY_MEM_REGIONS:
                expected_size = sizeof(lucifer_query_mem_regions);
                break;
            case LUCIFER_QUERY_PCI_INFO:
                expected_size = sizeof(lucifer_query_pci_info);
                break;
            default:
                return -EINVAL;
        }

        if (query.data == 0) {
            query.size = expected_size;
            return 0;
        }

        if (query.size < expected_size) {
            return -EINVAL;
        }

        void* user_out = reinterpret_cast<void*>(query.data);

        switch (query.query) {
            case LUCIFER_QUERY_CONFIG: {
                lucifer_query_config out{};

                out.device_id = device_.pci_cfg()->device_id;
                out.revision = device_.pci_cfg()->revision_id;

                const auto topo = device_.fuse_topology();
                if (topo.subslice_count >= 6) {
                    out.gt_level = 3; // GT3 / GT4
                } else if (topo.subslice_count >= 3) {
                    out.gt_level = 2; // GT2
                } else {
                    out.gt_level = 1; // GT1
                }

                out.gtt_size = PPGTT_VA_SPACE_SIZE;
                out.mem_alignment = kernel::memory::PAGE_SIZE;
                out.timestamp_frequency = 12000000;

                if (!syscalls::copy_to_user(user_out, &out, sizeof(out))) return -EFAULT;
                break;
            }
            case LUCIFER_QUERY_TOPOLOGY: {
                lucifer_query_topology out{};

                const auto topo = device_.fuse_topology();

                out.slice_mask = (1u << topo.slice_count) - 1;

                const u32 subs_per_slice = (topo.slice_count > 0) ? (topo.subslice_count / topo.slice_count) : 0;
                out.subslice_mask = (1u << subs_per_slice) - 1;

                const u32 eus_per_sub = (topo.subslice_count > 0) ? (topo.eu_count / topo.subslice_count) : 0;
                out.eu_mask = (1u << eus_per_sub) - 1;

                if (topo.subslice_count >= 6) {
                    out.l3_banks = 4; // GT3 / GT4
                } else if (topo.subslice_count >= 2) {
                    out.l3_banks = 2; // GT2
                } else {
                    out.l3_banks = 1; // GT1
                }

                if (!syscalls::copy_to_user(user_out, &out, sizeof(out))) return -EFAULT;
                break;
            }
            case LUCIFER_QUERY_MEM_REGIONS: {
                lucifer_query_mem_regions out{};

                out.total_size = device_.ggtt().usable_size_bytes();

                const u64 used_pages = static_cast<u64>(device_.ggtt().persistent_used_pages()) +
                    static_cast<u64>(device_.ggtt().transient_used_pages());

                out.used = used_pages * kernel::memory::PAGE_SIZE;

                if (!syscalls::copy_to_user(user_out, &out, sizeof(out))) return -EFAULT;
                break;
            }
            case LUCIFER_QUERY_PCI_INFO: {
                lucifer_query_pci_info out{};

                out.domain = device_.pci_id().domain;
                out.bus = device_.pci_id().bus;
                out.dev = device_.pci_id().device;
                out.func = device_.pci_id().function;

                out.vendor_id = device_.pci_cfg()->vendor_id;
                out.device_id = device_.pci_cfg()->device_id;
                out.subsystem_vendor_id = device_.pci_cfg()->subsystem_vendor_id;
                out.subsystem_device_id = device_.pci_cfg()->subsystem_id;
                out.revision = device_.pci_cfg()->revision_id;

                out.name[0] = '\0';
                if (device_.get_kd() && device_.get_kd()->name) {
                    strncpy(out.name, device_.get_kd()->name, sizeof(out.name) - 1);
                    out.name[sizeof(out.name) - 1] = '\0';
                }

                out.render_name[0] = '\0';
                if (device_.get_render_kd() && device_.get_render_kd()->name) {
                    strncpy(out.render_name, device_.get_render_kd()->name, sizeof(out.render_name) - 1);
                    out.render_name[sizeof(out.render_name) - 1] = '\0';
                }

                out.node_type = (node_kind_ == NodeKind::Render)
                                     ? LUCIFER_NODE_RENDER
                                     : LUCIFER_NODE_PRIMARY;

                if (!syscalls::copy_to_user(user_out, &out, sizeof(out))) return -EFAULT;
                break;
            }
            default:
                return -EINVAL;
        }

        query.size = expected_size;
        return 0;
    }

    int LucFile::ioctl(const u32 request, void* arg) {
        if (node_kind_ == NodeKind::Render && is_primary_only_ioctl(request)) {
            return -EACCES;
        }

        constexpr u32 MAX_SYNCOBJ_HANDLES = 1024u;

        switch (request) {
            case LUCIFER_IOCTL_VERSION: {
                if (!arg) return -EINVAL;
                lucifer_version ver{};

                ver.version_major = 1;
                ver.version_minor = 0;
                ver.version_patchlevel = 0;

                strncpy(ver.name, "lucifer", sizeof(ver.name) - 1);
                ver.name[sizeof(ver.name) - 1] = '\0';

                strncpy(ver.date, "20260826", sizeof(ver.date) - 1);
                ver.date[sizeof(ver.date) - 1] = '\0';

                strncpy(ver.desc, "Lucifer DRM driver for Intel", sizeof(ver.desc) - 1);
                ver.desc[sizeof(ver.desc) - 1] = '\0';

                return syscalls::copy_to_user(arg, &ver, sizeof(ver)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_VM_CREATE: {
                if (!arg) return -EINVAL;
                lucifer_vm_create create{};
                if (!syscalls::copy_from_user(&create, arg, sizeof(create))) return -EFAULT;

                const u32 vm_id = create_vm();
                if (vm_id == 0) return -ENOMEM;

                create.vm_id = vm_id;
                return syscalls::copy_to_user(arg, &create, sizeof(create)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_VM_DESTROY: {
                if (!arg) return -EINVAL;
                lucifer_vm_destroy destroy{};
                if (!syscalls::copy_from_user(&destroy, arg, sizeof(destroy))) return -EFAULT;

                return destroy_vm(destroy.vm_id) ? 0 : -ENOENT;
            }

            case LUCIFER_IOCTL_GEM_CREATE: {
                if (!arg) return -EINVAL;
                lucifer_gem_create create{};
                if (!syscalls::copy_from_user(&create, arg, sizeof(create))) return -EFAULT;

                const u32 handle = gem_create(create);
                if (handle == 0) return -ENOMEM;

                create.handle = handle;
                return syscalls::copy_to_user(arg, &create, sizeof(create)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_GEM_USERPTR: {
                if (!arg) return -EINVAL;
                lucifer_gem_userptr userptr{};
                if (!syscalls::copy_from_user(&userptr, arg, sizeof(userptr))) return -EFAULT;

                const u32 handle = gem_create_userptr(userptr);
                if (handle == 0) return -ENOMEM;

                userptr.handle = handle;
                return syscalls::copy_to_user(arg, &userptr, sizeof(userptr)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_GEM_CLOSE: {
                if (!arg) return -EINVAL;
                lucifer_gem_close close{};
                if (!syscalls::copy_from_user(&close, arg, sizeof(close))) return -EFAULT;

                return gem_close(close.handle) ? 0 : -ENOENT;
            }

            case LUCIFER_IOCTL_GEM_MADVISE: {
                if (!arg) return -EINVAL;
                lucifer_gem_madvise madvise{};
                if (!syscalls::copy_from_user(&madvise, arg, sizeof(madvise))) return -EFAULT;

                bool retained = false;
                if (!gem_madvise(madvise, &retained)) return -ENOENT;

                madvise.retained = retained ? 1 : 0;
                return syscalls::copy_to_user(arg, &madvise, sizeof(madvise)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_VM_BIND: {
                if (!arg) return -EINVAL;
                lucifer_vm_bind bind{};
                if (!syscalls::copy_from_user(&bind, arg, sizeof(bind))) return -EFAULT;

                return vm_bind(bind) ? 0 : -EINVAL;
            }

            case LUCIFER_IOCTL_GEM_MMAP_OFFSET: {
                if (!arg) return -EINVAL;
                lucifer_gem_mmap_offset mmap_offset{};
                if (!syscalls::copy_from_user(&mmap_offset, arg, sizeof(mmap_offset))) return -EFAULT;

                if (!gem_mmap_offset(mmap_offset, &mmap_offset.offset)) return -ENOENT;
                return syscalls::copy_to_user(arg, &mmap_offset, sizeof(mmap_offset)) ? 0 : -EFAULT;
            }

            case LUCIFER_IOCTL_EXEC: {
                if (!arg) return -EINVAL;
                lucifer_exec exec{};
                if (!syscalls::copy_from_user(&exec, arg, sizeof(exec))) return -EFAULT;

                if (!exec_submit(exec)) return -EINVAL;
                return syscalls::copy_to_user(arg, &exec, sizeof(exec)) ? 0 : -EFAULT;
            }

            case DRM_IOCTL_SYNCOBJ_CREATE: {
                if (!arg) return -EINVAL;
                drm_syncobj_create create{};
                if (!syscalls::copy_from_user(&create, arg, sizeof(create))) return -EFAULT;

                const u32 handle = syncobj_create(create);
                if (handle == 0) return -ENOMEM;

                create.handle = handle;
                return syscalls::copy_to_user(arg, &create, sizeof(create)) ? 0 : -EFAULT;
            }

            case DRM_IOCTL_SYNCOBJ_DESTROY: {
                if (!arg) return -EINVAL;
                drm_syncobj_destroy destroy{};
                if (!syscalls::copy_from_user(&destroy, arg, sizeof(destroy))) return -EFAULT;

                return syncobj_destroy(destroy.handle) ? 0 : -ENOENT;
            }

            case DRM_IOCTL_SYNCOBJ_WAIT: {
                if (!arg) return -EINVAL;
                drm_syncobj_wait wait{};
                if (!syscalls::copy_from_user(&wait, arg, sizeof(wait))) return -EFAULT;
                if (wait.count_handles > MAX_SYNCOBJ_HANDLES) return -EINVAL;

                u32 inline_handles[16]{};
                u32* heap_handles = nullptr;
                u32* khandles = inline_handles;
                if (wait.count_handles > 0) {
                    if (wait.count_handles > 16u) {
                        heap_handles = static_cast<u32*>(
                            kernel::memory::malloc(static_cast<usize>(wait.count_handles) * sizeof(u32))
                        );
                        if (!heap_handles) return -ENOMEM;
                        khandles = heap_handles;
                    }
                    if (!syscalls::copy_from_user(
                            khandles, reinterpret_cast<const void*>(wait.handles),
                            static_cast<usize>(wait.count_handles) * sizeof(u32))) {
                        if (heap_handles) kernel::memory::free(heap_handles);
                        return -EFAULT;
                    }
                }

                const int ret = syncobj_wait(khandles, wait.count_handles, wait.flags,
                                             wait.timeout_nsec, &wait.first_signaled);
                if (heap_handles) kernel::memory::free(heap_handles);
                if (ret < 0) return ret;
                return syscalls::copy_to_user(arg, &wait, sizeof(wait)) ? ret : -EFAULT;
            }

            case DRM_IOCTL_SYNCOBJ_RESET: {
                if (!arg) return -EINVAL;
                drm_syncobj_array reset{};
                if (!syscalls::copy_from_user(&reset, arg, sizeof(reset))) return -EFAULT;
                if (!reset.handles || reset.count_handles > MAX_SYNCOBJ_HANDLES) return -EINVAL;

                u32 inline_handles[16]{};
                u32* heap_handles = nullptr;
                u32* khandles = inline_handles;
                if (reset.count_handles > 0) {
                    if (reset.count_handles > 16u) {
                        heap_handles = static_cast<u32*>(
                            kernel::memory::malloc(static_cast<usize>(reset.count_handles) * sizeof(u32))
                        );
                        if (!heap_handles) return -ENOMEM;
                        khandles = heap_handles;
                    }
                    if (!syscalls::copy_from_user(
                            khandles, reinterpret_cast<const void*>(reset.handles),
                            static_cast<usize>(reset.count_handles) * sizeof(u32))) {
                        if (heap_handles) kernel::memory::free(heap_handles);
                        return -EFAULT;
                    }
                }

                const bool ok = syncobj_reset(khandles, reset.count_handles);
                if (heap_handles) kernel::memory::free(heap_handles);
                return ok ? 0 : -ENOENT;
            }

            case DRM_IOCTL_SYNCOBJ_SIGNAL: {
                if (!arg) return -EINVAL;
                drm_syncobj_array signal{};
                if (!syscalls::copy_from_user(&signal, arg, sizeof(signal))) return -EFAULT;
                if (!signal.handles || signal.count_handles > MAX_SYNCOBJ_HANDLES) return -EINVAL;

                u32 inline_handles[16]{};
                u32* heap_handles = nullptr;
                u32* khandles = inline_handles;
                if (signal.count_handles > 0) {
                    if (signal.count_handles > 16u) {
                        heap_handles = static_cast<u32*>(
                            kernel::memory::malloc(static_cast<usize>(signal.count_handles) * sizeof(u32))
                        );
                        if (!heap_handles) return -ENOMEM;
                        khandles = heap_handles;
                    }
                    if (!syscalls::copy_from_user(
                            khandles, reinterpret_cast<const void*>(signal.handles),
                            static_cast<usize>(signal.count_handles) * sizeof(u32))) {
                        if (heap_handles) kernel::memory::free(heap_handles);
                        return -EFAULT;
                    }
                }

                const bool ok = syncobj_signal(khandles, signal.count_handles);
                if (heap_handles) kernel::memory::free(heap_handles);
                return ok ? 0 : -ENOENT;
            }

            case DRM_IOCTL_PRIME_HANDLE_TO_FD: {
                if (!arg) return -EINVAL;
                drm_prime_handle prime{};
                if (!syscalls::copy_from_user(&prime, arg, sizeof(prime))) return -EFAULT;

                const int ret = prime_handle_to_fd(prime);
                if (ret < 0) return ret;
                return syscalls::copy_to_user(arg, &prime, sizeof(prime)) ? ret : -EFAULT;
            }

            case LUCIFER_IOCTL_QUERY: {
                if (!arg) return -EINVAL;
                lucifer_query query{};
                if (!syscalls::copy_from_user(&query, arg, sizeof(query))) return -EFAULT;

                const int ret = ioctl_query(query);
                if (ret < 0) return ret;
                return syscalls::copy_to_user(arg, &query, sizeof(query)) ? ret : -EFAULT;
            }

            /* TODO(lucifer): DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD/FD_TO_HANDLE and
             * timeline-point variants (drm_syncobj_timeline_wait, TRANSFER,
             * eventfd) are declared in drm.h but not dispatched here yet */

            default:
                Log::debug("unknown DRM lucifer ioctl. request=%x", request);
                return -ENOTTY;
        }
    }
} // namespace gpu::intel::core
