// netdb.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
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

#ifndef _NETDB_H
#define _NETDB_H

#include <netinet/in.h>
#include <stdint.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

struct addrinfo {
    int              ai_flags;
    int              ai_family;
    int              ai_socktype;
    int              ai_protocol;
    socklen_t        ai_addrlen;
    struct sockaddr* ai_addr;
    char*            ai_canonname;
    struct addrinfo* ai_next;
};

struct hostent {
    char*  h_name;
    char** h_aliases;
    int    h_addrtype;
    int    h_length;
    char** h_addr_list;
};
#define h_addr h_addr_list[0]

struct servent {
    char*  s_name;
    char** s_aliases;
    int    s_port;
    char*  s_proto;
};

struct protoent {
    char*  p_name;
    char** p_aliases;
    int    p_proto;
};

/* Flags for getaddrinfo() */
#define AI_PASSIVE     0x0001
#define AI_CANONNAME   0x0002
#define AI_NUMERICHOST 0x0004
#define AI_V4MAPPED    0x0008
#define AI_ALL         0x0010
#define AI_ADDRCONFIG  0x0020
#define AI_NUMERICSERV 0x0400

/* Flags for getnameinfo() */
#define NI_NUMERICHOST 0x01
#define NI_NUMERICSERV 0x02
#define NI_NOFQDN      0x04
#define NI_NAMEREQD    0x08
#define NI_DGRAM       0x10
#define NI_MAXHOST     255
#define NI_MAXSERV     32

/* Error codes for getaddrinfo() / getnameinfo() */
#define EAI_BADFLAGS   (-1)
#define EAI_NONAME     (-2)
#define EAI_AGAIN      (-3)
#define EAI_FAIL       (-4)
#define EAI_FAMILY     (-6)
#define EAI_SOCKTYPE   (-7)
#define EAI_SERVICE    (-8)
#define EAI_MEMORY     (-10)
#define EAI_SYSTEM     (-11)
#define EAI_OVERFLOW   (-12)

/* Legacy h_errno error codes */
#define HOST_NOT_FOUND 1
#define TRY_AGAIN      2
#define NO_RECOVERY    3
#define NO_DATA        4
#define NO_ADDRESS     NO_DATA

int* __h_errno_location(void);
#define h_errno (*__h_errno_location())

int         getaddrinfo(const char* __restrict__ node, const char* __restrict__ service,
                        const struct addrinfo* __restrict__ hints, struct addrinfo** __restrict__ res);
void        freeaddrinfo(struct addrinfo* res);
const char* gai_strerror(int errcode);
int         getnameinfo(const struct sockaddr* __restrict__ sa, socklen_t salen,
                        char* __restrict__ host, socklen_t hostlen,
                        char* __restrict__ serv, socklen_t servlen, int flags);

struct hostent*  gethostbyname(const char* name);
struct hostent*  gethostbyaddr(const void* addr, socklen_t len, int type);
struct servent*  getservbyname(const char* name, const char* proto);
struct protoent* getprotobyname(const char* name);

#ifdef __cplusplus
}
#endif

#endif // _NETDB_H
