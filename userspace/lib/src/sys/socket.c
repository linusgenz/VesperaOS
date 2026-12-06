// socket.c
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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <sys/socket.h>
#include <sys/ucred.h>
#include <sys/un.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sysstd.h>
#include <unistd.h>
#include <vespera/handles.h>

#include "../internal/fd_table.h"

int socket(int domain, int type, int protocol) {
    int64_t ret = sys_socket((uint64_t)domain, (uint64_t)type, (uint64_t)protocol, 0, 0, 0);
    if (IS_ERR(ret)) {
        errno = GET_ERR(ret);
        return -1;
    }

    int fd = fd_table_insert((FILE_HANDLE)ret);
    if (fd < 0) {
        sys_close((uint64_t)ret, 0, 0, 0, 0, 0);
        errno = EMFILE;
        return -1;
    }
    return fd;
}

int socketpair(int domain, int type, int protocol, int sv[2]) {
    FILE_HANDLE handles[2];

    int64_t ret = sys_socketpair((uint64_t)domain, (uint64_t)type,
                                  (uint64_t)protocol, (uint64_t)(uintptr_t)handles,
                                  0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }

    int fd0 = fd_table_insert(handles[0]);
    if (fd0 < 0) {
        sys_close((uint64_t)handles[0], 0, 0, 0, 0, 0);
        sys_close((uint64_t)handles[1], 0, 0, 0, 0, 0);
        errno = EMFILE;
        return -1;
    }

    int fd1 = fd_table_insert(handles[1]);
    if (fd1 < 0) {
        sys_close((uint64_t)handles[1], 0, 0, 0, 0, 0);
        fd_table_remove(fd0);   // falls es sowas gibt – sonst close(fd0) über den fd-Pfad
        sys_close((uint64_t)handles[0], 0, 0, 0, 0, 0);
        errno = EMFILE;
        return -1;
    }

    sv[0] = fd0;
    sv[1] = fd1;
    return 0;
}

int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t ret = sys_bind((uint64_t)handle, (uint64_t)(uintptr_t)addr, (uint64_t)addrlen, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int listen(int sockfd, int backlog) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t ret = sys_listen((uint64_t)handle, (uint64_t)backlog, 0, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int accept4(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen, int flags) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t ret = sys_accept4((uint64_t)handle, (uint64_t)(uintptr_t)addr, (uint64_t)(uintptr_t)addrlen, flags, 0, 0);
    if (IS_ERR(ret)) {
        errno = GET_ERR(ret);
        return -1;
    }

    int new_fd = fd_table_insert((FILE_HANDLE)ret);
    if (new_fd < 0) {
        sys_close((uint64_t)ret, 0, 0, 0, 0, 0);
        errno = EMFILE;
        return -1;
    }
    return new_fd;
}

int accept(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen) {
    return accept4(sockfd, addr, addrlen, 0);
}

int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    int64_t ret = sys_connect((uint64_t)handle, (uint64_t)(uintptr_t)addr, (uint64_t)addrlen, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

ssize_t send(int sockfd, const void *buf, size_t len, int flags) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    if (flags & MSG_OOB) {
        errno = EOPNOTSUPP;
        return -1;
    }

    if (len == 0) {
        return 0;
    }
    if (!buf) {
        errno = EFAULT;
        return -1;
    }

    // Use raw stream sys_write() rather than sys_sendmsg() because VesperaOS's
    // sendmsg/recvmsg path currently uses a framed SCM1 wire protocol.
    // MSG_NOSIGNAL is inherently satisfied (SIGPIPE is not raised on write).
    int64_t ret = sys_write((uint64_t)handle, (uint64_t)(uintptr_t)buf, (uint64_t)len, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return (ssize_t)ret;
}

ssize_t recv(int sockfd, void *buf, size_t len, int flags) {
    FILE_HANDLE handle = fd_table_get(sockfd);
    if (handle == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }

    if (flags & (MSG_PEEK | MSG_OOB)) {
        errno = EOPNOTSUPP;
        return -1;
    }

    if (len == 0) {
        return 0;
    }
    if (!buf) {
        errno = EFAULT;
        return -1;
    }

    // Use raw stream sys_read() matching send() above.
    int64_t ret = sys_read((uint64_t)handle, (uint64_t)(uintptr_t)buf, (uint64_t)len, 0, 0, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return (ssize_t)ret;
}

ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen) {
    if (dest_addr != NULL && addrlen > 0) {
        if (fd_table_get(sockfd) == INVALID_HANDLE) {
            errno = EBADH;
            return -1;
        }
        // Unconnected datagram addressing is not yet supported by the kernel.
        errno = EOPNOTSUPP;
        return -1;
    }
    return send(sockfd, buf, len, flags);
}

ssize_t recvfrom(int sockfd, void *restrict buf, size_t len, int flags,
                 struct sockaddr *restrict src_addr, socklen_t *restrict addrlen) {
    ssize_t ret = recv(sockfd, buf, len, flags);
    if (ret >= 0 && src_addr != NULL && addrlen != NULL) {
        *addrlen = 0;
    }
    return ret;
}

int shutdown(int sockfd, int how) {
    if (fd_table_get(sockfd) == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }
    if (how != SHUT_RD && how != SHUT_WR && how != SHUT_RDWR) {
        errno = EINVAL;
        return -1;
    }
    // TODO: Wire to a dedicated kernel sys_shutdown syscall once half-close
    // and waking blocked readers on shutdown are implemented.
    return 0;
}

int getsockname(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen) {
    if (fd_table_get(sockfd) == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }
    if (!addr || !addrlen) {
        errno = EFAULT;
        return -1;
    }
    // TODO: Wire to a kernel syscall once sockets track local addresses.
    errno = EOPNOTSUPP;
    return -1;
}

int getpeername(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen) {
    if (fd_table_get(sockfd) == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }
    if (!addr || !addrlen) {
        errno = EFAULT;
        return -1;
    }
    // TODO: Wire to a kernel syscall once sockets track peer addresses.
    errno = EOPNOTSUPP;
    return -1;
}

int getsockopt(int sockfd, int level, int optname, void *optval, socklen_t *optlen) {
    if (fd_table_get(sockfd) == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }
    if (level == SOL_LOCAL && optname == LOCAL_PEERCRED) {
        if (!optval || !optlen || *optlen < sizeof(struct xucred)) {
            errno = EINVAL;
            return -1;
        }
        struct xucred *c = (struct xucred *)optval;
        c->cr_version = XUCRED_VERSION;
        c->cr_uid = 0;
        c->cr_ngroups = 0;
        *optlen = sizeof(struct xucred);
        return 0;
    }
    if (level == SOL_SOCKET) {
        if (!optval || !optlen) {
            errno = EINVAL;
            return -1;
        }
        if (optname == SO_PEERCRED) {
            if (*optlen < sizeof(struct ucred)) {
                errno = EINVAL;
                return -1;
            }
            struct ucred *u = (struct ucred *)optval;
            u->pid = getpid();
            u->uid = geteuid();
            u->gid = getegid();
            *optlen = sizeof(struct ucred);
            return 0;
        }
        if (*optlen < sizeof(int)) {
            errno = EINVAL;
            return -1;
        }
        if (optname == SO_ERROR) {
            *(int *)optval = 0;
            *optlen = sizeof(int);
            return 0;
        }
        if (optname == SO_TYPE) {
            *(int *)optval = SOCK_STREAM;
            *optlen = sizeof(int);
            return 0;
        }
    }
    errno = ENOPROTOOPT;
    return -1;
}

int setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen) {
    if (fd_table_get(sockfd) == INVALID_HANDLE) {
        errno = EBADH;
        return -1;
    }
    if (!optval && optlen > 0) {
        errno = EFAULT;
        return -1;
    }
    if (level == SOL_SOCKET) {
        switch (optname) {
            case SO_REUSEADDR:
            case SO_REUSEPORT:
            case SO_KEEPALIVE:
            case SO_BROADCAST:
            case SO_SNDBUF:
            case SO_RCVBUF:
            case SO_LINGER:
            case SO_RCVTIMEO:
            case SO_SNDTIMEO:
                return 0;
            default:
                break;
        }
    }
    errno = ENOPROTOOPT;
    return -1;
}