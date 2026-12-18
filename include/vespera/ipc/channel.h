// channel.h
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.10.25.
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

#ifndef VESPERAOS_CHANNEL_H
#define VESPERAOS_CHANNEL_H

#include <vespera/sync/spinlock.h>
#include <vespera/types.h>

#include "klib/result.h"
#include "vespera/handle_resource.h"
#include "vespera/pollable.h"
#include "vespera/readable.h"
#include "vespera/statable.h"
#include "vespera/writable.h"
#include "vespera/sync/wait_queue.h"

struct ChannelEndpoint;
class Unit;

struct PipePair {
    ChannelEndpoint* read_end;
    ChannelEndpoint* write_end;
};


class Channel {
    Spinlock lock_;
    u8* buf_;    // ring buffer
    usize head_; // write index
    usize tail_; // read index

    int reader_count_;
    int writer_count_;

    u32 reader_generation_;
    u32 writer_generation_;

    WaitQueue open_wait_;
    WaitQueue read_wait_;
    WaitQueue write_wait_;

    explicit Channel(usize cap);
    ~Channel();

public:
    usize used;     // wieviel bytes verfügbar sind
    usize capacity; // totale Kapazität in bytes

    static Channel* create(usize cap);
    void add_reader();
    void add_writer();
    [[nodiscard]] bool remove_reader();
    [[nodiscard]] bool remove_writer();
    [[nodiscard]] bool has_writers() const;
    [[nodiscard]] bool has_readers() const;
    static void destroy(void* res);
    //static void ref(void* res);

    WaitQueue& open_wait() { return open_wait_; }

    // Blocks until a writer appears (or has appeared since this call started).
    // Uses a generation counter so even a short-lived writer that opens and
    // closes before re-checking unblocks the call (POSIX fifo open semantics).
    // One-shot per call, takes a new snapshot on each invocation.
    void wait_for_writer(Unit* cur);

    // Same semantics as wait_for_writer(), mirrored for readers via reader_generation_.
    void wait_for_reader(Unit* cur);

    usize free_space();
    int poll(bool is_reader, bool is_writer, PollTable* pt);

    // return: bytes written (>=0) or negative errno
    isize send(const void* data, usize len, bool blocking = false);

    // Atomic all-or-nothing send: writes all `len` bytes under one lock
    // acquisition (blocking until enough space is available if `blocking` is
    // true, or returning -EAGAIN if non-blocking and insufficient space).
    // Returns -EMSGSIZE if `len > capacity`.
    isize send_all(const void* data, usize len, bool blocking = false);

    // Atomic framed stream send (rights_count == 0): writes a 12-byte header
    // {magic, 0, to_write} plus `to_write` payload bytes (up to free space)
    // under one lock acquisition. Returns payload bytes written (>0) or
    // negative errno.
    isize send_framed_stream(u32 magic, const void* payload, usize payload_len, bool blocking = false);

    // return: bytes read (>=0) or negative errno, 0 if empty
    isize recv(void* out, usize len, bool blocking = false);

    static Result<::PipePair> create_pipe(usize capacity);
};

struct ChannelEndpoint final : HandleResource, Pollable, Readable, Writable, Statable {
    Channel* channel{nullptr};
    bool is_reader{false};
    bool is_writer{false};
    bool nonblock{false};
    int refcount{1};

    Pollable* as_pollable() override { return this; }
    Readable* as_readable() override { return is_reader ? this : nullptr; }
    Writable* as_writable() override { return (is_writer && !is_reader) ? this : nullptr; }
    Statable* as_statable() override { return (is_reader != is_writer) ? this : nullptr; }

    int poll(PollTable* pt) override;
    isize read(void* buf, usize count) override;
    isize write(const void* buf, usize count) override;
    VoidResult stat(struct stat* out) override;

    static ChannelEndpoint* create(usize capacity, bool r, bool w);
    static ChannelEndpoint* create_with_channel(Channel* ch, bool r, bool w);
    static void ref(void* res);
    static void destroy(void* res);

    ChannelEndpoint() = default;
    ChannelEndpoint(Channel* ch, const bool r, const bool w) : channel(ch), is_reader(r), is_writer(w) {};
};

#endif  // VESPERAOS_CHANNEL_H