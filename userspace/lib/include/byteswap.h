// byteswap.h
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

#ifndef _BYTESWAP_H
#define _BYTESWAP_H

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#  define HAS_BUILTIN_BSWAP 1
#elif defined(__has_builtin)
#  if __has_builtin(__builtin_bswap16) && __has_builtin(__builtin_bswap32) && __has_builtin(__builtin_bswap64)
#    define HAS_BUILTIN_BSWAP 1
#  endif
#endif

static inline uint16_t bswap_16(uint16_t x) {
#ifdef HAS_BUILTIN_BSWAP
    return __builtin_bswap16(x);
#else
    return (uint16_t)((x << 8) | (x >> 8));
#endif
}

static inline uint32_t bswap_32(uint32_t x) {
#ifdef HAS_BUILTIN_BSWAP
    return __builtin_bswap32(x);
#else
    return ((x & 0x000000FFu) << 24) |
           ((x & 0x0000FF00u) <<  8) |
           ((x & 0x00FF0000u) >>  8) |
           ((x & 0xFF000000u) >> 24);
#endif
}

static inline uint64_t bswap_64(uint64_t x) {
#ifdef HAS_BUILTIN_BSWAP
    return __builtin_bswap64(x);
#else
    return ((x & 0x00000000000000FFull) << 56) |
           ((x & 0x000000000000FF00ull) << 40) |
           ((x & 0x0000000000FF0000ull) << 24) |
           ((x & 0x00000000FF000000ull) <<  8) |
           ((x & 0x000000FF00000000ull) >>  8) |
           ((x & 0x0000FF0000000000ull) >> 24) |
           ((x & 0x00FF000000000000ull) >> 40) |
           ((x & 0xFF00000000000000ull) >> 56);
#endif
}

#undef HAS_BUILTIN_BSWAP

#endif //_BYTESWAP_H
