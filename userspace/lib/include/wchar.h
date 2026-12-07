// wchar.h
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
#ifndef _WCHAR_H
#define _WCHAR_H

#include <bits/alltypes.h>
#include <stdarg.h>

#ifndef __cplusplus
typedef __WCHAR_TYPE__ wchar_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __FILE_defined
#define __FILE_defined 1
typedef struct FILE FILE;
#endif

#ifndef _WINT_T
#define _WINT_T
    typedef __WINT_TYPE__ wint_t;
#endif

#ifndef WEOF
#define WEOF ((wint_t)-1)
#endif

#ifndef WCHAR_MIN
#define WCHAR_MIN (-__WCHAR_MAX__ - 1)
#endif
#ifndef WCHAR_MAX
#define WCHAR_MAX __WCHAR_MAX__
#endif

    size_t   wcslen(const wchar_t* str);
    wchar_t* wcscpy(wchar_t* dest, const wchar_t* src);
    wchar_t* wcsncpy(wchar_t* dest, const wchar_t* src, size_t n);
    wchar_t* wcscat(wchar_t* dest, const wchar_t* src);
    wchar_t* wcsncat(wchar_t* dest, const wchar_t* src, size_t n);
    int      wcscmp(const wchar_t* s1, const wchar_t* s2);
    int      wcsncmp(const wchar_t* s1, const wchar_t* s2, size_t n);
    int      wcscoll(const wchar_t* s1, const wchar_t* s2);
    int      wcscoll_l(const wchar_t* s1, const wchar_t* s2, locale_t loc);
    size_t   wcsxfrm(wchar_t* __restrict__ dest, const wchar_t* __restrict__ src, size_t n);
    size_t   wcsxfrm_l(wchar_t* __restrict__ dest, const wchar_t* __restrict__ src, size_t n, locale_t loc);

    wchar_t* wmemchr(const wchar_t* ptr, wchar_t ch, size_t count);
    int      wmemcmp(const wchar_t* ptr1, const wchar_t* ptr2, size_t count);
    wchar_t* wmemcpy(wchar_t* dest, const wchar_t* src, size_t count);
    wchar_t* wmemmove(wchar_t* dest, const wchar_t* src, size_t count);
    wchar_t* wmemset(wchar_t* dest, wchar_t ch, size_t count);
    wchar_t* wcschr(const wchar_t* s, wchar_t c);
    wchar_t* wcsrchr(const wchar_t* s, wchar_t c);
    wchar_t* wcspbrk(const wchar_t* s1, const wchar_t* s2);
    wchar_t* wcsstr(const wchar_t* haystack, const wchar_t* needle);
    size_t   wcscspn(const wchar_t* s1, const wchar_t* s2);
    size_t   wcsspn(const wchar_t* s1, const wchar_t* s2);
    wchar_t* wcstok(wchar_t* __restrict__ s1, const wchar_t* __restrict__ s2, wchar_t** __restrict__ ptr);

    wint_t btowc(int c);
    int    wctob(wint_t c);
    int    mbsinit(const mbstate_t* ps);
    size_t mbrlen(const char* __restrict__ s, size_t n, mbstate_t* __restrict__ ps);
    size_t mbrtowc(wchar_t* __restrict__ pwc, const char* __restrict__ s, size_t n, mbstate_t* __restrict__ ps);
    size_t wcrtomb(char* __restrict__ s, wchar_t wc, mbstate_t* __restrict__ ps);
    size_t mbsrtowcs(wchar_t* __restrict__ dst, const char** __restrict__ src, size_t len, mbstate_t* __restrict__ ps);
    size_t wcsrtombs(char* __restrict__ dst, const wchar_t** __restrict__ src, size_t len, mbstate_t* __restrict__ ps);
    size_t mbsnrtowcs(wchar_t* __restrict__ dst, const char** __restrict__ src, size_t nmc, size_t len, mbstate_t* __restrict__ ps);
    size_t wcsnrtombs(char* __restrict__ dst, const wchar_t** __restrict__ src, size_t nwc, size_t len, mbstate_t* __restrict__ ps);

    long               wcstol(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base);
    long long          wcstoll(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base);
    unsigned long      wcstoul(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base);
    unsigned long long wcstoull(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base);
    float              wcstof(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr);
    double             wcstod(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr);
    long double        wcstold(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr);

    wint_t fgetwc(FILE* stream);
    wint_t getwc(FILE* stream);
    wint_t ungetwc(wint_t wc, FILE* stream);
    wint_t fputwc(wchar_t wc, FILE* stream);
    wint_t putwc(wchar_t wc, FILE* stream);
    int    fwide(FILE* stream, int mode);
    int    vswprintf(wchar_t* __restrict__ s, size_t n, const wchar_t* __restrict__ format, va_list arg);
    int    swprintf(wchar_t* __restrict__ s, size_t n, const wchar_t* __restrict__ format, ...);

    struct tm;
    size_t wcsftime(wchar_t* __restrict__ wcs, size_t maxsize,
                    const wchar_t* __restrict__ format, const struct tm* __restrict__ timeptr);
#ifdef __cplusplus
}
#endif

#endif //VESPERAOS_WCHAR_H