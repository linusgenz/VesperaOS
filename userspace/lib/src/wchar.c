// wchar.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 06.06.26.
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

#include <stdlib.h>
#include <time.h>
#include <wchar.h>

size_t wcslen(const wchar_t* str) {
    size_t len = 0;
    while (str[len] != 0) {
        len++;
    }
    return len;
}

int wmemcmp(const wchar_t* ptr1, const wchar_t* ptr2, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (ptr1[i] < ptr2[i]) return -1;
        if (ptr1[i] > ptr2[i]) return 1;
    }
    return 0;
}

wchar_t* wmemcpy(wchar_t* dest, const wchar_t* src, size_t count) {
    for (size_t i = 0; i < count; i++) {
        dest[i] = src[i];
    }
    return dest;
}

wchar_t* wmemset(wchar_t* dest, wchar_t ch, size_t count) {
    for (size_t i = 0; i < count; i++) {
        dest[i] = ch;
    }
    return dest;
}

wchar_t *wcschr(const wchar_t *s, wchar_t c)
{
    if (!c) return (wchar_t *)s + wcslen(s);
    for (; *s && *s != c; s++);
    return *s ? (wchar_t *)s : 0;
}


wchar_t *wcsrchr(const wchar_t *s, wchar_t c)
{
    const wchar_t *p;
    for (p=s+wcslen(s); p>=s && *p!=c; p--);
    return p>=s ? (wchar_t *)p : 0;
}

size_t wcsftime(wchar_t* __restrict__ wcs, size_t maxsize,
                const wchar_t* __restrict__ format, const struct tm* __restrict__ timeptr) {
    if (!wcs || maxsize == 0 || !format || !timeptr) {
        return 0;
    }

    size_t fmt_mb_len = wcstombs(NULL, format, 0);
    if (fmt_mb_len == (size_t)-1) {
        return 0;
    }

    char* mb_fmt = (char*)malloc(fmt_mb_len + 1);
    if (!mb_fmt) {
        return 0;
    }
    wcstombs(mb_fmt, format, fmt_mb_len + 1);

    size_t mb_buf_cap = maxsize * 4 + 1;
    char* mb_out = (char*)malloc(mb_buf_cap);
    if (!mb_out) {
        free(mb_fmt);
        return 0;
    }

    size_t n = strftime(mb_out, mb_buf_cap, mb_fmt, timeptr);
    free(mb_fmt);
    if (n == 0) {
        free(mb_out);
        if (maxsize > 0) {
            wcs[0] = 0;
        }
        return 0;
    }

    size_t needed = mbstowcs(NULL, mb_out, 0);
    if (needed == (size_t)-1 || needed >= maxsize) {
        free(mb_out);
        return 0;
    }

    size_t written = mbstowcs(wcs, mb_out, maxsize);
    free(mb_out);
    return (written == (size_t)-1) ? 0 : written;
}
