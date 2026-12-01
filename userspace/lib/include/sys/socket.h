// socket.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 23.09.26.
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
#ifndef _SYS_SOCKET_H
#define _SYS_SOCKET_H
#include "bits/alltypes.h"
#include <vespera/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SOCK_DGRAM
#define SOCK_DGRAM  2
#endif
#ifndef SOCK_RAW
#define SOCK_RAW    3
#endif

#ifndef SHUT_RD
#define SHUT_RD     0
#define SHUT_WR     1
#define SHUT_RDWR   2
#endif

#ifndef MSG_OOB
#define MSG_OOB     0x1
#endif
#ifndef MSG_PEEK
#define MSG_PEEK    0x2
#endif
#ifndef MSG_WAITALL
#define MSG_WAITALL 0x100
#endif

#ifndef SO_DEBUG
#define SO_DEBUG      1
#define SO_REUSEADDR  2
#define SO_TYPE       3
#define SO_ERROR      4
#define SO_DONTROUTE  5
#define SO_BROADCAST  6
#define SO_SNDBUF     7
#define SO_RCVBUF     8
#define SO_KEEPALIVE  9
#define SO_OOBINLINE  10
#define SO_LINGER     13
#define SO_REUSEPORT  15
#define SO_PEERCRED   17
#define SO_RCVTIMEO   20
#define SO_SNDTIMEO   21
#endif

#ifdef _GNU_SOURCE
struct ucred {
    pid_t pid;
    uid_t uid;
    gid_t gid;
};
#endif

struct linger {
    int l_onoff;
    int l_linger;
};

struct sockaddr_storage {
    sa_family_t ss_family;
    char __ss_padding[128 - sizeof(sa_family_t) - sizeof(unsigned long)];
    unsigned long __ss_align;
};

int socket(int domain, int type, int protocol);

int socketpair(int domain, int type, int protocol, int sv[2]);

int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen);

int listen(int sockfd, int backlog);

int accept4(int sockfd, struct sockaddr *__restrict__ addr, socklen_t *__restrict__ addrlen, int flags);

int accept(int sockfd, struct sockaddr *__restrict__ addr, socklen_t *__restrict__ addrlen);

int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen);

ssize_t send(int sockfd, const void *buf, size_t len, int flags);

ssize_t recv(int sockfd, void *buf, size_t len, int flags);

ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen);

ssize_t recvfrom(int sockfd, void *__restrict__ buf, size_t len, int flags,
                 struct sockaddr *__restrict__ src_addr, socklen_t *__restrict__ addrlen);

ssize_t recvmsg(int sockfd, struct msghdr *msg, int flags);

ssize_t sendmsg(int sockfd, const struct msghdr *msg, int flags);

int shutdown(int sockfd, int how);

int getsockname(int sockfd, struct sockaddr *__restrict__ addr, socklen_t *__restrict__ addrlen);

int getpeername(int sockfd, struct sockaddr *__restrict__ addr, socklen_t *__restrict__ addrlen);

int getsockopt(int sockfd, int level, int optname, void *optval, socklen_t *optlen);

int setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen);

#ifdef __cplusplus
}
#endif

#endif //_SYS_SOCKET_H
