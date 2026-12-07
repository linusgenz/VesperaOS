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

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

size_t wcslen(const wchar_t* str) {
    size_t len = 0;
    while (str[len] != 0) {
        len++;
    }
    return len;
}

wchar_t* wcscpy(wchar_t* dest, const wchar_t* src) {
    wchar_t* d = dest;
    while ((*d++ = *src++) != 0) {}
    return dest;
}

wchar_t* wcsncpy(wchar_t* dest, const wchar_t* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != 0; i++) {
        dest[i] = src[i];
    }
    for (; i < n; i++) {
        dest[i] = 0;
    }
    return dest;
}

wchar_t* wcscat(wchar_t* dest, const wchar_t* src) {
    wcscpy(dest + wcslen(dest), src);
    return dest;
}

wchar_t* wcsncat(wchar_t* dest, const wchar_t* src, size_t n) {
    wchar_t* d = dest + wcslen(dest);
    while (n > 0 && *src != 0) {
        *d++ = *src++;
        n--;
    }
    *d = 0;
    return dest;
}

int wcscmp(const wchar_t* s1, const wchar_t* s2) {
    while (*s1 && *s1 == *s2) {
        s1++;
        s2++;
    }
    if (*s1 < *s2) return -1;
    if (*s1 > *s2) return 1;
    return 0;
}

int wcsncmp(const wchar_t* s1, const wchar_t* s2, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s1[i] != s2[i] || s1[i] == 0) {
            if (s1[i] < s2[i]) return -1;
            if (s1[i] > s2[i]) return 1;
            return 0;
        }
    }
    return 0;
}

int wcscoll(const wchar_t* s1, const wchar_t* s2) {
    return wcscmp(s1, s2);
}

int wcscoll_l(const wchar_t* s1, const wchar_t* s2, locale_t loc) {
    (void)loc;
    return wcscmp(s1, s2);
}

size_t wcsxfrm(wchar_t* __restrict__ dest, const wchar_t* __restrict__ src, size_t n) {
    size_t len = wcslen(src);
    if (dest && n > 0) {
        size_t copy = (len < n) ? len : (n - 1);
        wmemcpy(dest, src, copy);
        dest[copy] = 0;
    }
    return len;
}

size_t wcsxfrm_l(wchar_t* __restrict__ dest, const wchar_t* __restrict__ src, size_t n, locale_t loc) {
    (void)loc;
    return wcsxfrm(dest, src, n);
}

wchar_t* wmemchr(const wchar_t* ptr, wchar_t ch, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (ptr[i] == ch) {
            return (wchar_t*)(ptr + i);
        }
    }
    return NULL;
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

wchar_t* wmemmove(wchar_t* dest, const wchar_t* src, size_t count) {
    if (dest == src || count == 0) {
        return dest;
    }
    if (dest < src) {
        for (size_t i = 0; i < count; i++) {
            dest[i] = src[i];
        }
    } else {
        for (size_t i = count; i > 0; i--) {
            dest[i - 1] = src[i - 1];
        }
    }
    return dest;
}

wchar_t* wmemset(wchar_t* dest, wchar_t ch, size_t count) {
    for (size_t i = 0; i < count; i++) {
        dest[i] = ch;
    }
    return dest;
}

wchar_t* wcschr(const wchar_t* s, wchar_t c) {
    if (!c) return (wchar_t*)s + wcslen(s);
    for (; *s && *s != c; s++) {}
    return *s ? (wchar_t*)s : NULL;
}

wchar_t* wcsrchr(const wchar_t* s, wchar_t c) {
    const wchar_t* p;
    for (p = s + wcslen(s); p >= s && *p != c; p--) {}
    return p >= s ? (wchar_t*)p : NULL;
}

size_t wcscspn(const wchar_t* s1, const wchar_t* s2) {
    const wchar_t* p = s1;
    while (*p && !wcschr(s2, *p)) {
        p++;
    }
    return (size_t)(p - s1);
}

size_t wcsspn(const wchar_t* s1, const wchar_t* s2) {
    const wchar_t* p = s1;
    while (*p && wcschr(s2, *p)) {
        p++;
    }
    return (size_t)(p - s1);
}

wchar_t* wcspbrk(const wchar_t* s1, const wchar_t* s2) {
    s1 += wcscspn(s1, s2);
    return *s1 ? (wchar_t*)s1 : NULL;
}

wchar_t* wcsstr(const wchar_t* haystack, const wchar_t* needle) {
    if (!*needle) {
        return (wchar_t*)haystack;
    }
    size_t nlen = wcslen(needle);
    for (; *haystack; haystack++) {
        if (*haystack == *needle && wcsncmp(haystack, needle, nlen) == 0) {
            return (wchar_t*)haystack;
        }
    }
    return NULL;
}

wchar_t* wcstok(wchar_t* __restrict__ s1, const wchar_t* __restrict__ s2, wchar_t** __restrict__ ptr) {
    if (!s1 && !(s1 = *ptr)) {
        return NULL;
    }
    s1 += wcsspn(s1, s2);
    if (!*s1) {
        *ptr = NULL;
        return NULL;
    }
    wchar_t* tok = s1;
    s1 = wcspbrk(tok, s2);
    if (s1) {
        *s1++ = 0;
        *ptr = s1;
    } else {
        *ptr = NULL;
    }
    return tok;
}

wint_t btowc(int c) {
    if (c == EOF || (unsigned)c >= 0x80U) {
        return WEOF;
    }
    return (wint_t)(unsigned char)c;
}

int wctob(wint_t c) {
    if (c < 0x80U) {
        return (int)c;
    }
    return EOF;
}

int mbsinit(const mbstate_t* ps) {
    return !ps || ps->__opaque2 == 0;
}

size_t mbrtowc(wchar_t* __restrict__ pwc, const char* __restrict__ s, size_t n, mbstate_t* __restrict__ ps) {
    static mbstate_t internal_state;
    if (!ps) {
        ps = &internal_state;
    }

    if (!s) {
        if (ps->__opaque2 != 0) {
            ps->__opaque1 = 0;
            ps->__opaque2 = 0;
            errno = EILSEQ;
            return (size_t)-1;
        }
        return 0;
    }

    if (n == 0) {
        return (size_t)-2;
    }

    const unsigned char* bytes = (const unsigned char*)s;
    size_t consumed = 0;
    unsigned cp = ps->__opaque1;
    unsigned meta = ps->__opaque2;
    unsigned remaining = meta & 0xFU;
    unsigned min_cp = meta >> 4;

    if (remaining == 0) {
        unsigned char b0 = bytes[consumed++];
        if (b0 < 0x80U) {
            if (pwc) *pwc = (wchar_t)b0;
            return (b0 == 0) ? 0 : 1;
        }
        if ((b0 & 0xE0U) == 0xC0U) {
            cp = b0 & 0x1FU;
            remaining = 1;
            min_cp = 0x80U;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            cp = b0 & 0x0FU;
            remaining = 2;
            min_cp = 0x800U;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            cp = b0 & 0x07U;
            remaining = 3;
            min_cp = 0x10000U;
        } else {
            errno = EILSEQ;
            return (size_t)-1;
        }
    }

    while (remaining > 0) {
        if (consumed >= n) {
            ps->__opaque1 = cp;
            ps->__opaque2 = (min_cp << 4) | remaining;
            return (size_t)-2;
        }
        unsigned char bx = bytes[consumed++];
        if ((bx & 0xC0U) != 0x80U) {
            ps->__opaque1 = 0;
            ps->__opaque2 = 0;
            errno = EILSEQ;
            return (size_t)-1;
        }
        cp = (cp << 6) | (bx & 0x3FU);
        remaining--;
    }

    ps->__opaque1 = 0;
    ps->__opaque2 = 0;

    if (cp < min_cp || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        errno = EILSEQ;
        return (size_t)-1;
    }

    if (pwc) {
        *pwc = (wchar_t)cp;
    }
    return (cp == 0) ? 0 : consumed;
}

size_t mbrlen(const char* __restrict__ s, size_t n, mbstate_t* __restrict__ ps) {
    static mbstate_t internal_state;
    return mbrtowc(NULL, s, n, ps ? ps : &internal_state);
}

size_t wcrtomb(char* __restrict__ s, wchar_t wc, mbstate_t* __restrict__ ps) {
    if (ps) {
        ps->__opaque1 = 0;
        ps->__opaque2 = 0;
    }
    if (!s) {
        return 1;
    }

    uint32_t cp = (uint32_t)wc;
    if (cp < 0x80U) {
        s[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800U) {
        s[0] = (char)(0xC0U | (cp >> 6));
        s[1] = (char)(0x80U | (cp & 0x3FU));
        return 2;
    }
    if (cp >= 0xD800U && cp <= 0xDFFFU) {
        errno = EILSEQ;
        return (size_t)-1;
    }
    if (cp < 0x10000U) {
        s[0] = (char)(0xE0U | (cp >> 12));
        s[1] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        s[2] = (char)(0x80U | (cp & 0x3FU));
        return 3;
    }
    if (cp <= 0x10FFFFU) {
        s[0] = (char)(0xF0U | (cp >> 18));
        s[1] = (char)(0x80U | ((cp >> 12) & 0x3FU));
        s[2] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        s[3] = (char)(0x80U | (cp & 0x3FU));
        return 4;
    }

    errno = EILSEQ;
    return (size_t)-1;
}

size_t mbsnrtowcs(wchar_t* __restrict__ dst, const char** __restrict__ src, size_t nmc, size_t len, mbstate_t* __restrict__ ps) {
    static mbstate_t internal_state;
    if (!ps) {
        ps = &internal_state;
    }

    const char* s = *src;
    size_t count = 0;

    while (nmc > 0 && (!dst || count < len)) {
        wchar_t wc = 0;
        size_t res = mbrtowc(&wc, s, nmc, ps);
        if (res == (size_t)-1) {
            if (dst) *src = s;
            return (size_t)-1;
        }
        if (res == (size_t)-2) {
            s += nmc;
            break;
        }
        if (res == 0) {
            if (dst) {
                dst[count] = 0;
                *src = NULL;
            }
            return count;
        }
        if (dst) {
            dst[count] = wc;
        }
        count++;
        s += res;
        nmc -= res;
    }

    if (dst) {
        *src = s;
    }
    return count;
}

size_t mbsrtowcs(wchar_t* __restrict__ dst, const char** __restrict__ src, size_t len, mbstate_t* __restrict__ ps) {
    return mbsnrtowcs(dst, src, SIZE_MAX, len, ps);
}

size_t wcsnrtombs(char* __restrict__ dst, const wchar_t** __restrict__ src, size_t nwc, size_t len, mbstate_t* __restrict__ ps) {
    static mbstate_t internal_state;
    if (!ps) {
        ps = &internal_state;
    }

    const wchar_t* s = *src;
    size_t total = 0;

    while (nwc > 0) {
        char tmp[4];
        size_t bytes = wcrtomb(tmp, *s, ps);
        if (bytes == (size_t)-1) {
            if (dst) *src = s;
            return (size_t)-1;
        }
        if (*s == 0) {
            if (dst) {
                if (total < len) {
                    dst[total] = '\0';
                    *src = NULL;
                } else {
                    *src = s;
                }
            }
            return total;
        }
        if (dst) {
            if (total + bytes > len) {
                *src = s;
                return total;
            }
            memcpy(dst + total, tmp, bytes);
        }
        total += bytes;
        s++;
        nwc--;
    }

    if (dst) {
        *src = s;
    }
    return total;
}

size_t wcsrtombs(char* __restrict__ dst, const wchar_t** __restrict__ src, size_t len, mbstate_t* __restrict__ ps) {
    return wcsnrtombs(dst, src, SIZE_MAX, len, ps);
}

/* Helper: copy leading ASCII prefix of a wide string into a char buffer for strto* delegation. */
static char* wcs_to_ascii_buf(const wchar_t* nptr, char* stack_buf, size_t stack_cap) {
    size_t len = 0;
    while (nptr[len] != 0 && (uint32_t)nptr[len] < 0x80U) {
        len++;
    }
    char* buf = stack_buf;
    if (len + 1 > stack_cap) {
        buf = (char*)malloc(len + 1);
        if (!buf) {
            len = stack_cap - 1;
            buf = stack_buf;
        }
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] = (char)nptr[i];
    }
    buf[len] = '\0';
    return buf;
}

long wcstol(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    long r = strtol(buf, &end, base);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

long long wcstoll(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    long long r = strtoll(buf, &end, base);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

unsigned long wcstoul(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    unsigned long r = strtoul(buf, &end, base);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

unsigned long long wcstoull(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr, int base) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    unsigned long long r = strtoull(buf, &end, base);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

float wcstof(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    float r = strtof(buf, &end);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

double wcstod(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    double r = strtod(buf, &end);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

long double wcstold(const wchar_t* __restrict__ nptr, wchar_t** __restrict__ endptr) {
    char stack_buf[128];
    char* buf = wcs_to_ascii_buf(nptr, stack_buf, sizeof(stack_buf));
    char* end = NULL;
    long double r = strtold(buf, &end);
    if (endptr) {
        *endptr = (wchar_t*)(nptr + (size_t)(end - buf));
    }
    if (buf != stack_buf) free(buf);
    return r;
}

wint_t fgetwc(FILE* stream) {
    if (!stream) return WEOF;
    int first = fgetc(stream);
    if (first == EOF) return WEOF;
    if ((unsigned)first < 0x80U) return (wint_t)first;

    mbstate_t st = {0, 0};
    char byte = (char)first;
    wchar_t wc = 0;
    size_t r = mbrtowc(&wc, &byte, 1, &st);
    while (r == (size_t)-2) {
        int next = fgetc(stream);
        if (next == EOF) {
            errno = EILSEQ;
            return WEOF;
        }
        byte = (char)next;
        r = mbrtowc(&wc, &byte, 1, &st);
    }
    if (r == (size_t)-1) {
        return WEOF;
    }
    return (wint_t)wc;
}

wint_t getwc(FILE* stream) {
    return fgetwc(stream);
}

wint_t ungetwc(wint_t wc, FILE* stream) {
    if (wc == WEOF || !stream) return WEOF;
    if (wc < 0x80U) {
        return (ungetc((int)wc, stream) == EOF) ? WEOF : wc;
    }
    return WEOF;
}

wint_t fputwc(wchar_t wc, FILE* stream) {
    if (!stream) return WEOF;
    char buf[4];
    size_t n = wcrtomb(buf, wc, NULL);
    if (n == (size_t)-1) {
        return WEOF;
    }
    if (fwrite(buf, 1, n, stream) != n) {
        return WEOF;
    }
    return (wint_t)wc;
}

wint_t putwc(wchar_t wc, FILE* stream) {
    return fputwc(wc, stream);
}

int fwide(FILE* stream, int mode) {
    (void)stream;
    (void)mode;
    return 0;
}

int vswprintf(wchar_t* __restrict__ s, size_t n, const wchar_t* __restrict__ format, va_list arg) {
    if (!s || n == 0 || !format) {
        return -1;
    }
    size_t fmt_len = wcstombs(NULL, format, 0);
    if (fmt_len == (size_t)-1) {
        return -1;
    }
    char* mb_fmt = (char*)malloc(fmt_len + 1);
    if (!mb_fmt) {
        return -1;
    }
    wcstombs(mb_fmt, format, fmt_len + 1);

    va_list arg_copy;
    va_copy(arg_copy, arg);
    int needed = vsnprintf(NULL, 0, mb_fmt, arg_copy);
    va_end(arg_copy);
    if (needed < 0) {
        free(mb_fmt);
        return -1;
    }

    char* mb_out = (char*)malloc((size_t)needed + 1);
    if (!mb_out) {
        free(mb_fmt);
        return -1;
    }
    vsnprintf(mb_out, (size_t)needed + 1, mb_fmt, arg);
    free(mb_fmt);

    size_t wlen = mbstowcs(NULL, mb_out, 0);
    if (wlen == (size_t)-1 || wlen >= n) {
        if (wlen != (size_t)-1 && n > 0) {
            mbstowcs(s, mb_out, n - 1);
            s[n - 1] = 0;
        }
        free(mb_out);
        return -1;
    }
    mbstowcs(s, mb_out, n);
    free(mb_out);
    return (int)wlen;
}

int swprintf(wchar_t* __restrict__ s, size_t n, const wchar_t* __restrict__ format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vswprintf(s, n, format, ap);
    va_end(ap);
    return r;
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
