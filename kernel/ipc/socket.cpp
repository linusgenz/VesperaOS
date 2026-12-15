// socket.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 22.09.26.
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


#include <vespera/ipc/socket.h>
#include <vespera/log.h>
#include <vespera/scheduling.h>
#include <vespera_errno.h>
#include <klib/string.h>

#include "klib/result.h"
#include "klib/utils.h"
#include "realm/handle_table.h"
#include "realm/handle_transfer.h"
#include "realm/realm.h"
#include "uapi/vespera/poll.h"
#include "vespera/mm/memory.h"
#include "vespera/realm/realm_manager.h"
#include "vespera/sync/poll_table.h"

namespace {
    void unwind_channel(ChannelEndpoint* a_side, ChannelEndpoint* b_side) {
        if (a_side) ChannelEndpoint::destroy(a_side);
        if (b_side) ChannelEndpoint::destroy(b_side);
    }

    class RxLockGuard {
        Spinlock& lock_;
        WaitQueue& waitq_;
        bool& busy_;
        bool acquired_{false};

    public:
        RxLockGuard(Spinlock& lock, WaitQueue& waitq, bool& busy, const bool blocking)
            : lock_(lock), waitq_(waitq), busy_(busy) {
            while (true) {
                lock_.lock();
                if (!busy_) {
                    busy_ = true;
                    acquired_ = true;
                    lock_.unlock();
                    return;
                }
                if (!blocking) {
                    lock_.unlock();
                    return;
                }
                Unit* cur = kernel::scheduling::get_current_unit();
                if (cur) {
                    waitq_.add_wait(cur);
                }
                lock_.unlock();
                kernel::scheduling::yield();
            }
        }

        ~RxLockGuard() {
            if (!acquired_) return;
            lock_.lock();
            busy_ = false;
            waitq_.wake_one();
            lock_.unlock();
        }

        [[nodiscard]] bool acquired() const { return acquired_; }

        RxLockGuard(const RxLockGuard&) = delete;
        RxLockGuard& operator=(const RxLockGuard&) = delete;
    };

    isize recv_exact(Channel* ch, void* out, const usize len) {
        usize got = 0;
        auto* dst = static_cast<u8*>(out);
        while (got < len) {
            const isize r = ch->recv(dst + got, len - got, /*blocking=*/true);
            if (r < 0) return r;
            if (r == 0) return -EPROTO; // unexpected EOF mid-frame
            got += static_cast<usize>(r);
        }
        return static_cast<isize>(got);
    }
}

Result<SocketPair> SocketEndpoint::create_connected_pair(const usize capacity) {
    Channel* ch_a_to_b = Channel::create(capacity);
    if (!ch_a_to_b) return Result<SocketPair>::err(Error::NoMem);

    ChannelEndpoint* a_tx = ChannelEndpoint::create_with_channel(ch_a_to_b, /*r=*/false, /*w=*/true);
    if (!a_tx) {
        Channel::destroy(ch_a_to_b);
        return Result<SocketPair>::err(Error::NoMem);
    }

    ChannelEndpoint* b_rx = ChannelEndpoint::create_with_channel(ch_a_to_b, /*r=*/true, /*w=*/false);
    if (!b_rx) {
        unwind_channel(a_tx, nullptr);
        return Result<SocketPair>::err(Error::NoMem);
    }

    // Direction 2: B -> A (B writes, A reads)
    Channel* ch_b_to_a = Channel::create(capacity);
    if (!ch_b_to_a) {
        unwind_channel(a_tx, b_rx);
        return Result<SocketPair>::err(Error::NoMem);
    }

    ChannelEndpoint* b_tx = ChannelEndpoint::create_with_channel(ch_b_to_a, /*r=*/false, /*w=*/true);
    if (!b_tx) {
        unwind_channel(a_tx, b_rx);
        Channel::destroy(ch_b_to_a);
        return Result<SocketPair>::err(Error::NoMem);
    }

    ChannelEndpoint* a_rx = ChannelEndpoint::create_with_channel(ch_b_to_a, /*r=*/true, /*w=*/false);
    if (!a_rx) {
        unwind_channel(a_tx, b_rx);
        ChannelEndpoint::destroy(b_tx);
        return Result<SocketPair>::err(Error::NoMem);
    }

    auto* a = new SocketEndpoint(a_tx, a_rx);
    if (!a) {
        unwind_channel(a_tx, b_rx);
        unwind_channel(b_tx, a_rx);
        return Result<SocketPair>::err(Error::NoMem);
    }

    auto* b = new SocketEndpoint(b_tx, b_rx);
    if (!b) {
        delete a; // frees the struct only; endpoints already unwound below
        unwind_channel(a_tx, b_rx);
        unwind_channel(b_tx, a_rx);
        return Result<SocketPair>::err(Error::NoMem);
    }

    return Result<SocketPair>::ok({a, b});
}

void SocketEndpoint::ref(void* res) {
    if (!res) return;
    auto* ep = static_cast<SocketEndpoint*>(res);
    __sync_add_and_fetch(&ep->refcount, 1);
}

void SocketEndpoint::destroy(void* res) {
    if (!res) return;
    auto* ep = static_cast<SocketEndpoint*>(res);

    if (__sync_sub_and_fetch(&ep->refcount, 1) != 0)
        return;

    ChannelEndpoint::destroy(ep->tx);
    ChannelEndpoint::destroy(ep->rx);

    delete ep;
}

isize SocketEndpoint::send(const void* data, const usize len, const bool blocking) const {
    if (!tx) return -EBADH;
    return tx->channel->send(data, len, blocking);
}

isize SocketEndpoint::recv(void* out, const usize len, const bool blocking) const {
    if (!rx) return -EBADH;
    return rx->channel->recv(out, len, blocking);
}

isize SocketEndpoint::sendmsg(const msghdr* msg, const unsigned flags, const RealmId sender_realm) const {
    if (!tx) return -EBADH;
    if (!msg) return -EINVAL;

    const bool blocking = !(flags & MSG_DONTWAIT);

    // 1. Gather msg_iov into one contiguous payload buffer.
    usize payload_len = 0;
    for (usize i = 0; i < msg->msg_iovlen; i++) payload_len += msg->msg_iov[i].iov_len;

    // 2. Walk msg_control, collecting SCM_RIGHTS handle ids. Each is
    //    resolved in the SENDER's realm and acquire()'d so it can't be
    //    destroyed out from under a peer that hasn't recvmsg()'d yet.
    //    On any failure below, everything acquired so far is released.
    FrameRight rights[64]; // arbitrary cap; see note below
    usize rights_count = 0;

    Realm* self_realm = RealmManager::get(sender_realm);
    if (!self_realm) return -ESRCH;

    auto release_rights = [&]() {
        for (usize j = 0; j < rights_count; j++) {
            self_realm->handle_table->release(rights[j].src_hid);
        }
    };

    if (msg->msg_control && msg->msg_controllen > 0) {
        auto* mhdr = const_cast<msghdr*>(msg); // CMSG_* macros take non-const
        for (cmsghdr* c = CMSG_FIRSTHDR(mhdr); c; c = CMSG_NXTHDR(mhdr, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;

            const usize hdr_size = CMSG_ALIGN(sizeof(cmsghdr));
            if (c->cmsg_len < hdr_size) {
                release_rights();
                return -EINVAL;
            }
            const usize n = (c->cmsg_len - hdr_size) / sizeof(HandleId);
            const auto* hids = reinterpret_cast<const HandleId*>(CMSG_DATA(c));

            for (usize i = 0; i < n; i++) {
                if (rights_count >= 64) {
                    release_rights();
                    return -ETOOMANYREFS;
                }

                auto res = self_realm->handle_table->lookup_and_acquire(hids[i]);
                if (res.is_err()) {
                    release_rights();
                    return res.to_errno();
                }
                HandleEntry* entry = res.unwrap();

                if (!entry->transferable) {
                    self_realm->handle_table->release(hids[i]);
                    release_rights();
                    return -EACCES;
                }

                rights[rights_count++] = FrameRight{sender_realm, hids[i]};
            }
        }
    }

    // 3. Fast path for data-only SOCK_STREAM sends (rights_count == 0):
    //    supports partial writes when channel space is tight so non-blocking
    //    callers (like libwayland's wl_connection_flush) make forward progress
    //    instead of failing with -EAGAIN.
    if (rights_count == 0 && payload_len > 0) {
        // Find if all payload sits in a single non-empty iovec to avoid copying.
        const void* single_ptr = nullptr;
        usize non_empty_iovs = 0;
        for (usize i = 0; i < msg->msg_iovlen; i++) {
            if (msg->msg_iov[i].iov_len > 0) {
                single_ptr = msg->msg_iov[i].iov_base;
                non_empty_iovs++;
            }
        }

        if (non_empty_iovs == 1 && single_ptr) {
            const isize sent = tx->channel->send_framed_stream(
                SENDMSG_FRAME_MAGIC, single_ptr, payload_len, blocking);
            if (sent < 0 && sent != -EAGAIN) {
                Log::warning("[socket] sendmsg(r%llu): send_framed_stream err=%lld (payload=%zu)",
                             static_cast<unsigned long long>(sender_realm),
                             static_cast<long long>(sent),
                             payload_len);
            }
            return sent;
        }

        constexpr usize hdr_len = sizeof(u32) * 3;
        const usize max_chunk = (tx->channel->capacity > hdr_len) ? (tx->channel->capacity - hdr_len) : 0;
        const usize gather_len = min(payload_len, max_chunk);
        if (gather_len == 0) {
            Log::warning("[socket] sendmsg(r%llu): gather_len=0 (payload=%zu cap=%zu)",
                         static_cast<unsigned long long>(sender_realm), payload_len, tx->channel->capacity);
            return -EMSGSIZE;
        }

        u8 stack_buf[4096];
        u8* heap_buf = nullptr;
        u8* dst_buf = stack_buf;
        if (gather_len > sizeof(stack_buf)) {
            heap_buf = static_cast<u8*>(kernel::memory::malloc(gather_len));
            if (!heap_buf) {
                Log::warning("[socket] sendmsg(r%llu): malloc(%zu) failed",
                             static_cast<unsigned long long>(sender_realm), gather_len);
                return -ENOMEM;
            }
            dst_buf = heap_buf;
        }

        usize copied = 0;
        for (usize i = 0; i < msg->msg_iovlen && copied < gather_len; i++) {
            const usize ilen = msg->msg_iov[i].iov_len;
            if (ilen == 0) continue;
            const usize n = min(ilen, gather_len - copied);
            memcpy(dst_buf + copied, msg->msg_iov[i].iov_base, n);
            copied += n;
        }

        const isize sent = tx->channel->send_framed_stream(
            SENDMSG_FRAME_MAGIC, dst_buf, copied, blocking);
        if (heap_buf) kernel::memory::free(heap_buf);

        if (sent < 0 && sent != -EAGAIN) {
            Log::warning("[socket] sendmsg(r%llu): send_framed_stream err=%lld (payload=%zu)",
                         static_cast<unsigned long long>(sender_realm),
                         static_cast<long long>(sent),
                         copied);
        }
        return sent;
    }

    // 4. Framed all-or-nothing send (for SCM_RIGHTS or zero-length payload).
    u8 header[sizeof(u32) * 2 + sizeof(FrameRight) * 64 + sizeof(u32)];
    usize hoff = 0;

    auto put_u32 = [&](u32 v) { memcpy(header + hoff, &v, sizeof(v)); hoff += sizeof(v); };

    put_u32(SENDMSG_FRAME_MAGIC);
    put_u32(static_cast<u32>(rights_count));
    memcpy(header + hoff, rights, rights_count * sizeof(FrameRight));
    hoff += rights_count * sizeof(FrameRight);
    put_u32(static_cast<u32>(payload_len));

    const usize frame_len = hoff + payload_len;
    if (frame_len > tx->channel->capacity) {
        release_rights();
        Log::warning("[socket] sendmsg(r%llu): frame too large (%zu > %zu)",
                     static_cast<unsigned long long>(sender_realm),
                     frame_len,
                     tx->channel->capacity);
        return -EMSGSIZE;
    }

    u8* frame = static_cast<u8*>(kernel::memory::malloc(frame_len));
    if (!frame) {
        release_rights();
        return -ENOMEM;
    }

    memcpy(frame, header, hoff);
    usize poff = hoff;
    for (usize i = 0; i < msg->msg_iovlen; i++) {
        if (msg->msg_iov[i].iov_len == 0) continue;
        memcpy(frame + poff, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        poff += msg->msg_iov[i].iov_len;
    }

    const isize sent = tx->channel->send_all(frame, frame_len, blocking);
    kernel::memory::free(frame);

    if (sent < 0) {
        if (sent != -EAGAIN) {
            Log::warning("[socket] sendmsg(r%llu): channel->send_all err=%lld (frame=%zu rights=%zu)",
                         static_cast<unsigned long long>(sender_realm),
                         static_cast<long long>(sent),
                         frame_len,
                         rights_count);
        }
        release_rights();
        return sent;
    }

    return static_cast<isize>(payload_len);
}

isize SocketEndpoint::recvmsg(msghdr* msg, const unsigned flags, const RealmId receiver_realm) const {
    if (!rx) return -EBADH;
    if (!msg) return -EINVAL;

    const bool blocking = !(flags & MSG_DONTWAIT);

    // Serialize RX framing and leftover payload continuation per endpoint.
    RxLockGuard rx_guard(rx_lock_, rx_wait_, rx_busy_, blocking);
    if (!rx_guard.acquired()) {
        return -EAGAIN;
    }

    // Stream continuation: if the previous recvmsg() had smaller msg_iov than
    // the frame's payload_len, deliver the remaining payload bytes first before
    // parsing the next SCM1 frame header.
    if (rx_payload_remaining_ > 0) {
        usize total_read = 0;
        for (usize i = 0; i < msg->msg_iovlen && rx_payload_remaining_ > 0; i++) {
            const usize iov_len = msg->msg_iov[i].iov_len;
            if (iov_len == 0) continue;
            const usize want = min(rx_payload_remaining_, iov_len);
            const isize r = rx->channel->recv(msg->msg_iov[i].iov_base, want, blocking && total_read == 0);
            if (r < 0) {
                if (total_read > 0) break;
                return r;
            }
            if (r == 0) break;
            total_read += static_cast<usize>(r);
            rx_payload_remaining_ -= static_cast<usize>(r);
            if (static_cast<usize>(r) < want) break;
        }
        msg->msg_controllen = 0;
        return static_cast<isize>(total_read);
    }

    u32 header[2];
    isize r = rx->channel->recv(header, sizeof(header), blocking);
    if (r == 0) {
        msg->msg_controllen = 0;
        return 0; // EOF
    }
    if (r < 0) return r; // error, propagate as-is
    if (static_cast<usize>(r) < sizeof(header)) {
        const isize rest = recv_exact(
            rx->channel,
            reinterpret_cast<u8*>(header) + r,
            sizeof(header) - static_cast<usize>(r));
        if (rest < 0) {
            Log::warning("[socket] recvmsg(r%llu): -EPROTO short header r=%lld rest=%lld",
                         static_cast<unsigned long long>(receiver_realm),
                         static_cast<long long>(r),
                         static_cast<long long>(rest));
            return -EPROTO;
        }
    }
    if (header[0] != SENDMSG_FRAME_MAGIC) {
        Log::warning("[socket] recvmsg(r%llu): -EPROTO bad header magic=0x%x rc=%u",
                     static_cast<unsigned long long>(receiver_realm),
                     header[0],
                     header[1]);
        return -EPROTO;
    }

    const u32 rights_count = header[1];
    FrameRight rights[64];
    if (rights_count > 64) {
        Log::warning("[socket] recvmsg(r%llu): -EPROTO rights_count=%u > 64",
                     static_cast<unsigned long long>(receiver_realm),
                     rights_count);
        return -EPROTO;
    }

    if (rights_count > 0) {
        r = recv_exact(rx->channel, rights, rights_count * sizeof(FrameRight));
        if (r < 0) {
            Log::warning("[socket] recvmsg(r%llu): -EPROTO short rights read err=%lld (want=%zu)",
                         static_cast<unsigned long long>(receiver_realm),
                         static_cast<long long>(r),
                         rights_count * sizeof(FrameRight));
            return -EPROTO;
        }
    }

    u32 payload_len = 0;
    r = recv_exact(rx->channel, &payload_len, sizeof(payload_len));
    if (r < 0) {
        Log::warning("[socket] recvmsg(r%llu): -EPROTO short payload_len read err=%lld",
                     static_cast<unsigned long long>(receiver_realm),
                     static_cast<long long>(r));
        return -EPROTO;
    }

    // Track remaining bytes of this frame so callers with smaller iovecs
    // continue receiving the stream cleanly on the next recvmsg() call.
    rx_payload_remaining_ = payload_len;

    // Scatter payload into msg_iov.
    usize total_read = 0;
    for (usize i = 0; i < msg->msg_iovlen && rx_payload_remaining_ > 0; i++) {
        const usize iov_len = msg->msg_iov[i].iov_len;
        if (iov_len == 0) continue;
        const usize want = min(rx_payload_remaining_, iov_len);
        r = rx->channel->recv(msg->msg_iov[i].iov_base, want, /*blocking=*/true);
        if (r < 0) {
            Log::warning("[socket] recvmsg(r%llu): payload recv err=%lld (read=%zu/%u)",
                         static_cast<unsigned long long>(receiver_realm),
                         static_cast<long long>(r),
                         total_read,
                         payload_len);
            if (total_read > 0) break;
            return r;
        }
        if (r == 0) break;
        total_read += static_cast<usize>(r);
        rx_payload_remaining_ -= static_cast<usize>(r);
        if (static_cast<usize>(r) < want) break;
    }

    // Transfer each carried handle into the receiver's realm now.
    Realm* dst = RealmManager::get(receiver_realm);
    if (!dst) return -ESRCH;

    usize out_off = 0;
    unsigned char* out_data = msg->msg_control ? CMSG_DATA(static_cast<cmsghdr*>(msg->msg_control)) : nullptr;
    usize out_cap = msg->msg_control ? (msg->msg_controllen > CMSG_ALIGN(sizeof(cmsghdr))
                                          ? msg->msg_controllen - CMSG_ALIGN(sizeof(cmsghdr)) : 0)
                                      : 0;

    usize transferred = 0;
    for (usize i = 0; i < rights_count; i++) {
        Realm* src = RealmManager::get(rights[i].src_realm);
        HandleId new_hid = 0;

        if (src) {
            const HandleEntry* src_entry = src->handle_table->lookup_held(rights[i].src_hid);
            if (src_entry) {
                auto transfer_res = kernel::realm::transfer_handle_to_realm(
                    src_entry, dst, src_entry->capabilities);
                // Release the sender-side hold acquired in sendmsg(),
                // regardless of transfer outcome -- it was only held to
                // survive until this point.
                src->handle_table->release(rights[i].src_hid);

                if (!transfer_res.is_err()) new_hid = transfer_res.unwrap();
            } else {
                src->handle_table->release(rights[i].src_hid); // still balance the acquire
            }
        }

        if (out_data && (out_off + sizeof(HandleId)) <= out_cap) {
            memcpy(out_data + out_off, &new_hid, sizeof(HandleId));
            out_off += sizeof(HandleId);
            transferred++;
        }
        // If out_cap is too small for all rights, remaining new_hids are
        // silently dropped after having been transferred into dst's
        // handle table -- they become unreachable/leaked handles in the
        // receiver's realm. Matches MSG_CTRUNC territory; not signaled
        // to the caller here.
    }

    if (msg->msg_control && transferred > 0) {
        auto* cmsg = static_cast<cmsghdr*>(msg->msg_control);
        cmsg->cmsg_len = static_cast<socklen_t>(CMSG_LEN(transferred * sizeof(HandleId)));
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        msg->msg_controllen = static_cast<socklen_t>(CMSG_SPACE(transferred * sizeof(HandleId)));
    } else {
        msg->msg_controllen = 0;
    }

    return static_cast<isize>(total_read);
}

int SocketEndpoint::poll(PollTable* pt) const {
    int mask = 0;
    if (rx && rx->channel) {
        mask |= rx->channel->poll(/*is_reader=*/true, /*is_writer=*/false, pt);
    }
    if (tx && tx->channel) {
        PollTable* tx_pt = (pt && pt->wants(POLLOUT)) ? pt : nullptr;
        mask |= tx->channel->poll(/*is_reader=*/false, /*is_writer=*/true, tx_pt);
    }
    return mask;
}