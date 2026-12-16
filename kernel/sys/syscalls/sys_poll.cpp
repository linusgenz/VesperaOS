// sys_poll.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 19.03.26.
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

#include <sys/user_copy.h>
#include <uapi/vespera/poll.h>
#include <vespera/mm/memory.h>
#include <vespera/pollable.h>
#include <vespera/realm/handles.h>
#include <vespera/scheduling.h>
#include <vespera/sync/poll_table.h>
#include <vespera/time.h>
#include <vespera/types.h>
#include <vespera_errno.h>

#include "units/unit.h"

namespace syscalls::internal {
    namespace {
        struct PinnedSlot {
            kernel::realm::handles::HandleRef ref{};
            Pollable* pollable{nullptr};
        };

        class PinnedHandles {
            static constexpr usize INLINE_CAP = 16;

           public:
            PinnedHandles(Realm* realm, const pollhdl* hdls, const usize nhdls)
                : count_(nhdls) {
                if (nhdls > INLINE_CAP) {
                    heap_slots_ = static_cast<PinnedSlot*>(
                        kernel::memory::malloc(nhdls * sizeof(PinnedSlot))
                    );
                    if (!heap_slots_) {
                        ok_ = false;
                        return;
                    }
                    for (usize i = 0; i < nhdls; ++i) {
                        new (&heap_slots_[i]) PinnedSlot();
                    }
                    slots_ = heap_slots_;
                }

                for (usize i = 0; i < nhdls; ++i) {
                    if (auto result = kernel::realm::handles::acquire(realm, hdls[i].hdl); result.is_ok()) {
                        slots_[i].ref = result.take();
                        slots_[i].pollable = slots_[i].ref.pollable();
                    }
                }
            }

            ~PinnedHandles() {
                if (heap_slots_) {
                    for (usize i = 0; i < count_; ++i) {
                        heap_slots_[i].~PinnedSlot();
                    }
                    kernel::memory::free(heap_slots_);
                }
            }

            PinnedHandles(const PinnedHandles&) = delete;
            PinnedHandles& operator=(const PinnedHandles&) = delete;

            [[nodiscard]] bool ok() const {
                return ok_;
            }

            const PinnedSlot& operator[](const usize i) const {
                return slots_[i];
            }

           private:
            usize count_{0u};
            bool ok_{true};
            PinnedSlot inline_slots_[INLINE_CAP]{};
            PinnedSlot* heap_slots_{nullptr};
            PinnedSlot* slots_{inline_slots_};
        };

        int check_all(const PinnedHandles& pinned, pollhdl* hdls, const usize nhdls, PollTable* pt) {
            int ready = 0;

            for (usize i = 0; i < nhdls; ++i) {
                hdls[i].revents = 0;

                if (!pinned[i].ref.valid() || !pinned[i].pollable) {
                    hdls[i].revents = POLLNVAL;
                    ready++;
                    continue;
                }

                if (pt) pt->set_events(hdls[i].events);
                const int mask = pinned[i].pollable->poll(pt);
                const int always_reported = mask & (POLLERR | POLLHUP | POLLNVAL);
                const int requested = mask & hdls[i].events & ~(POLLERR | POLLHUP | POLLNVAL);

                hdls[i].revents = static_cast<i16>(always_reported | requested);
                if (hdls[i].revents) ready++;
            }

            return ready;
        }
    }  // namespace

    i64 sys_poll(u64 arg0, u64 arg1, u64 arg2, u64, u64, u64) {
        auto* user_hdls = reinterpret_cast<pollhdl*>(arg0);
        const usize nhdls = arg1;
        const i32 timeout_ms = static_cast<i32>(arg2);

        constexpr usize MAX_POLL_HANDLES = 4096;
        if (nhdls > MAX_POLL_HANDLES) return -EINVAL;
        if (!user_hdls && nhdls > 0) return -EFAULT;

        Unit* cur = kernel::scheduling::get_current_unit();
        Realm* realm = cur ? cur->parent : nullptr;
        if (!cur || !realm) return -ESRCH;

        pollhdl inline_hdls[16]{};
        pollhdl* heap_hdls = nullptr;
        pollhdl* hdls = inline_hdls;

        if (nhdls > 16) {
            heap_hdls = static_cast<pollhdl*>(kernel::memory::malloc(nhdls * sizeof(pollhdl)));
            if (!heap_hdls) return -ENOMEM;
            hdls = heap_hdls;
        }

        if (nhdls > 0 && !copy_from_user(hdls, user_hdls, nhdls * sizeof(pollhdl))) {
            if (heap_hdls) kernel::memory::free(heap_hdls);
            return -EFAULT;
        }

        const u64 deadline_ns = (timeout_ms >= 0)
                                    ? kernel::time::get_uptime_ns() + static_cast<u64>(timeout_ms) * 1'000'000ULL
                                    : U64_MAX;

        i64 ret = 0;
        {
            PinnedHandles pinned(realm, hdls, nhdls);
            if (!pinned.ok()) {
                if (heap_hdls) kernel::memory::free(heap_hdls);
                return -ENOMEM;
            }

            PollTable pt(cur);

            while (true) {
                int ready = check_all(pinned, hdls, nhdls, nullptr);
                if (ready > 0) {
                    ret = ready;
                    break;
                }
                if (timeout_ms == 0) {
                    ret = 0;
                    break;
                }
                if (deadline_ns != U64_MAX && kernel::time::get_uptime_ns() >= deadline_ns) {
                    ret = 0;
                    break;
                }

                pt.reset();
                ready = check_all(pinned, hdls, nhdls, &pt);
                if (ready > 0) {
                    ret = ready;
                    break;
                }
                if (deadline_ns != U64_MAX && kernel::time::get_uptime_ns() >= deadline_ns) {
                    ret = 0;
                    break;
                }

                pt.sleep(deadline_ns);
                pt.unregister_all();
            }
        }

        if (nhdls > 0 && !copy_to_user(user_hdls, hdls, nhdls * sizeof(pollhdl))) {
            ret = -EFAULT;
        }

        if (heap_hdls) kernel::memory::free(heap_hdls);
        return ret;
    }
}  // namespace syscalls::internal
