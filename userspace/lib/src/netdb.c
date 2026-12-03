// netdb.c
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

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

static _Thread_local int g_h_errno = 0;

int* __h_errno_location(void) {
    return &g_h_errno;
}

/* Byte-order helpers (x86_64 is little-endian) */

uint32_t htonl(uint32_t hostlong) {
    return __builtin_bswap32(hostlong);
}

uint16_t htons(uint16_t hostshort) {
    return __builtin_bswap16(hostshort);
}

uint32_t ntohl(uint32_t netlong) {
    return __builtin_bswap32(netlong);
}

uint16_t ntohs(uint16_t netshort) {
    return __builtin_bswap16(netshort);
}

/* IPv4 address parsing / formatting*/

static int parse_ipv4(const char* src, uint8_t out[4]) {
    if (!src || !*src) return 0;

    const char* p = src;
    for (int part = 0; part < 4; part++) {
        if (*p < '0' || *p > '9') return 0;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return 0; /* no leading zeros */

        unsigned int val = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10u + (unsigned int)(*p - '0');
            if (val > 255u) return 0;
            p++;
        }
        out[part] = (uint8_t)val;

        if (part < 3) {
            if (*p != '.') return 0;
            p++;
        }
    }

    return (*p == '\0') ? 1 : 0;
}

int inet_pton(int af, const char* __restrict__ src, void* __restrict__ dst) {
    if (!src || !dst) {
        errno = EINVAL;
        return -1;
    }

    if (af == AF_INET) {
        uint8_t octets[4];
        if (!parse_ipv4(src, octets)) {
            return 0;
        }
        memcpy(dst, octets, 4);
        return 1;
    }

    if (af == AF_INET6) {
        if (strcmp(src, "::1") == 0) {
            memcpy(dst, &in6addr_loopback, sizeof(in6addr_loopback));
            return 1;
        }
        if (strcmp(src, "::") == 0) {
            memcpy(dst, &in6addr_any, sizeof(in6addr_any));
            return 1;
        }
        return 0;
    }

    errno = EAFNOSUPPORT;
    return -1;
}

const char* inet_ntop(int af, const void* __restrict__ src, char* __restrict__ dst, socklen_t size) {
    if (!src || !dst) {
        errno = EINVAL;
        return NULL;
    }

    if (af == AF_INET) {
        if (size < INET_ADDRSTRLEN) {
            errno = ENOSPC;
            return NULL;
        }
        const uint8_t* b = (const uint8_t*)src;
        snprintf(dst, (size_t)size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        return dst;
    }

    if (af == AF_INET6) {
        if (size < INET6_ADDRSTRLEN) {
            errno = ENOSPC;
            return NULL;
        }
        const uint16_t* w = (const uint16_t*)src;
        snprintf(dst, (size_t)size, "%x:%x:%x:%x:%x:%x:%x:%x",
                 ntohs(w[0]), ntohs(w[1]), ntohs(w[2]), ntohs(w[3]),
                 ntohs(w[4]), ntohs(w[5]), ntohs(w[6]), ntohs(w[7]));
        return dst;
    }

    errno = EAFNOSUPPORT;
    return NULL;
}

in_addr_t inet_addr(const char* cp) {
    struct in_addr addr;
    if (inet_pton(AF_INET, cp, &addr) != 1) {
        return INADDR_NONE;
    }
    return addr.s_addr;
}

char* inet_ntoa(struct in_addr in) {
    static _Thread_local char buf[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &in, buf, sizeof(buf));
    return buf;
}

/* ── getaddrinfo / getnameinfo / legacy netdb ──────────────────── */

static int parse_port(const char* service, uint16_t* port_out) {
    if (!service || !*service) {
        *port_out = 0;
        return 1;
    }
    char* end = NULL;
    long v = strtol(service, &end, 10);
    if (!end || *end != '\0' || v < 0 || v > 65535) {
        return 0;
    }
    *port_out = (uint16_t)v;
    return 1;
}

static int is_local_hostname(const char* name) {
    if (!name || name[0] == '\0') {
        return 0;
    }
    if (strcmp(name, "localhost") == 0) {
        return 1;
    }
    char host[256];
    if (gethostname(host, sizeof(host)) == 0) {
        host[sizeof(host) - 1] = '\0';
        if (strcmp(name, host) == 0) {
            return 1;
        }
    }
    return 0;
}

int getaddrinfo(const char* __restrict__ node, const char* __restrict__ service,
                const struct addrinfo* __restrict__ hints, struct addrinfo** __restrict__ res) {
    if (!res) return EAI_FAIL;
    *res = NULL;

    if (!node && !service) return EAI_NONAME;

    int family   = hints ? hints->ai_family   : AF_UNSPEC;
    int socktype = hints ? hints->ai_socktype : SOCK_STREAM;
    int protocol = hints ? hints->ai_protocol : 0;
    int flags    = hints ? hints->ai_flags    : 0;

    if (family != AF_UNSPEC && family != AF_INET) {
        return EAI_FAMILY;
    }

    uint16_t port = 0;
    if (service && !parse_port(service, &port)) {
        return EAI_SERVICE;
    }

    struct in_addr ipv4;
    const char* canon = NULL;

    if (!node) {
        ipv4.s_addr = (flags & AI_PASSIVE) ? htonl(INADDR_ANY) : htonl(INADDR_LOOPBACK);
        canon = "localhost";
    } else if (inet_pton(AF_INET, node, &ipv4) == 1) {
        canon = node;
    } else if (!(flags & AI_NUMERICHOST) && is_local_hostname(node)) {
        ipv4.s_addr = htonl(INADDR_LOOPBACK);
        canon = node;
    } else {
        return EAI_NONAME;
    }

    struct addrinfo* ai = (struct addrinfo*)calloc(1, sizeof(struct addrinfo));
    struct sockaddr_in* sa = (struct sockaddr_in*)calloc(1, sizeof(struct sockaddr_in));
    if (!ai || !sa) {
        free(ai);
        free(sa);
        return EAI_MEMORY;
    }

    sa->sin_family = AF_INET;
    sa->sin_port   = htons(port);
    sa->sin_addr   = ipv4;

    ai->ai_family   = AF_INET;
    ai->ai_socktype = socktype ? socktype : SOCK_STREAM;
    ai->ai_protocol = protocol ? protocol : IPPROTO_TCP;
    ai->ai_addrlen  = sizeof(struct sockaddr_in);
    ai->ai_addr     = (struct sockaddr*)sa;
    if ((flags & AI_CANONNAME) && canon) {
        ai->ai_canonname = strdup(canon);
    }

    *res = ai;
    return 0;
}

void freeaddrinfo(struct addrinfo* res) {
    while (res) {
        struct addrinfo* next = res->ai_next;
        free(res->ai_addr);
        free(res->ai_canonname);
        free(res);
        res = next;
    }
}

const char* gai_strerror(int errcode) {
    switch (errcode) {
        case 0:            return "Success";
        case EAI_BADFLAGS: return "Invalid flags";
        case EAI_NONAME:   return "Name or service not known";
        case EAI_AGAIN:    return "Temporary failure in name resolution";
        case EAI_FAIL:     return "Non-recoverable failure in name resolution";
        case EAI_FAMILY:   return "Address family not supported";
        case EAI_SOCKTYPE: return "Socket type not supported";
        case EAI_SERVICE:  return "Service not supported for socket type";
        case EAI_MEMORY:   return "Memory allocation failure";
        case EAI_SYSTEM:   return "System error";
        case EAI_OVERFLOW: return "Argument buffer overflow";
        default:           return "Unknown error";
    }
}

int getnameinfo(const struct sockaddr* __restrict__ sa, socklen_t salen,
                char* __restrict__ host, socklen_t hostlen,
                char* __restrict__ serv, socklen_t servlen, int flags) {
    (void)flags;
    if (!sa || salen < sizeof(struct sockaddr_in) || sa->sa_family != AF_INET) {
        return EAI_FAMILY;
    }

    const struct sockaddr_in* sin = (const struct sockaddr_in*)sa;
    if (host && hostlen > 0) {
        if (!inet_ntop(AF_INET, &sin->sin_addr, host, hostlen)) {
            return EAI_OVERFLOW;
        }
    }
    if (serv && servlen > 0) {
        int n = snprintf(serv, (size_t)servlen, "%u", (unsigned)ntohs(sin->sin_port));
        if (n < 0 || (socklen_t)n >= servlen) {
            return EAI_OVERFLOW;
        }
    }
    return 0;
}

struct hostent* gethostbyname(const char* name) {
    static _Thread_local struct hostent he;
    static _Thread_local struct in_addr addr;
    static _Thread_local char* addr_list[2];
    static _Thread_local char* aliases[1] = { NULL };
    static _Thread_local char host_buf[64];

    if (!name) {
        g_h_errno = HOST_NOT_FOUND;
        return NULL;
    }

    if (is_local_hostname(name)) {
        addr.s_addr = htonl(INADDR_LOOPBACK);
        snprintf(host_buf, sizeof(host_buf), "%s", name);
    } else if (inet_pton(AF_INET, name, &addr) == 1) {
        snprintf(host_buf, sizeof(host_buf), "%s", name);
    } else {
        g_h_errno = HOST_NOT_FOUND;
        return NULL;
    }

    addr_list[0] = (char*)&addr;
    addr_list[1] = NULL;

    he.h_name      = host_buf;
    he.h_aliases   = aliases;
    he.h_addrtype  = AF_INET;
    he.h_length    = sizeof(struct in_addr);
    he.h_addr_list = addr_list;
    g_h_errno = 0;
    return &he;
}

struct hostent* gethostbyaddr(const void* addr, socklen_t len, int type) {
    if (!addr || type != AF_INET || len != sizeof(struct in_addr)) {
        g_h_errno = HOST_NOT_FOUND;
        return NULL;
    }
    char ip[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, addr, ip, sizeof(ip))) {
        g_h_errno = HOST_NOT_FOUND;
        return NULL;
    }
    return gethostbyname(ip);
}

struct servent* getservbyname(const char* name, const char* proto) {
    (void)name;
    (void)proto;
    printf("getservbyname(%s, %s) called, not implemented\n", name, proto);
    abort();
    return NULL;
}

struct protoent* getprotobyname(const char* name) {
    static char* kNoAliases[1] = { NULL };
    static struct protoent kTcp = { "tcp", kNoAliases, IPPROTO_TCP };
    static struct protoent kUdp = { "udp", kNoAliases, IPPROTO_UDP };
    static struct protoent kIp  = { "ip",  kNoAliases, IPPROTO_IP  };

    if (!name) return NULL;
    if (strcmp(name, "tcp") == 0) return &kTcp;
    if (strcmp(name, "udp") == 0) return &kUdp;
    if (strcmp(name, "ip")  == 0) return &kIp;
    return NULL;
}
