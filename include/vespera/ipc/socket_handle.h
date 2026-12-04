// socket_handle.h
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

#ifndef VESPERAOS_IPC_SOCKET_HANDLE_H
#define VESPERAOS_IPC_SOCKET_HANDLE_H

#include <vespera/ipc/socket.h>
#include <vespera/ipc/socket_listener.h>
#include <vespera/readable.h>
#include <vespera/writable.h>
#include <vespera/types.h>

struct VfsNode;

enum class SocketState : u8 {
    UNBOUND,
    BOUND,
    LISTENING,
    CONNECTED,
};

struct SocketHandle final : HandleResource, Pollable, Readable, Writable {
    SocketState state{SocketState::UNBOUND};
    SocketListener* listener{nullptr}; // valid once BOUND/LISTENING
    SocketEndpoint* endpoint{nullptr}; // valid once CONNECTED
    VfsNode* bound_node{nullptr};
    bool nonblock{false};
    i32 refcount{1};

    Pollable* as_pollable() override { return this; }
    Readable* as_readable() override { return this; }
    Writable* as_writable() override { return this; }

    int poll(PollTable* pt) override;
    isize read(void* buf, usize count) override;
    isize write(const void* buf, usize count) override;

    static SocketHandle* create(bool nonblock = false);

    static void ref(void* res);
    static void destroy(void* res);

private:
    explicit SocketHandle(const bool nonblock = false) : nonblock(nonblock) {}
};

#endif //VESPERAOS_IPC_SOCKET_HANDLE_H
