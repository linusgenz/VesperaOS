// locale.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 18.04.26.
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
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <stddef.h>
#include <string.h>

struct __locale_struct {
    int dummy;
};

static struct __locale_struct c_locale_obj = { 0 };
static _Thread_local locale_t current_thread_locale = NULL;

static struct lconv c_locale = {
    .decimal_point      = ".",
    .thousands_sep      = "",
    .grouping           = "",
    .int_curr_symbol    = "",
    .currency_symbol    = "",
    .mon_decimal_point  = "",
    .mon_thousands_sep  = "",
    .mon_grouping       = "",
    .positive_sign      = "",
    .negative_sign      = "",
    .int_frac_digits    = CHAR_MAX,
    .frac_digits        = CHAR_MAX,
    .p_cs_precedes      = CHAR_MAX,
    .p_sep_by_space     = CHAR_MAX,
    .n_cs_precedes      = CHAR_MAX,
    .n_sep_by_space     = CHAR_MAX,
    .p_sign_posn        = CHAR_MAX,
    .n_sign_posn        = CHAR_MAX,
    .int_p_cs_precedes  = CHAR_MAX,
    .int_p_sep_by_space = CHAR_MAX,
    .int_n_cs_precedes  = CHAR_MAX,
    .int_n_sep_by_space = CHAR_MAX,
    .int_p_sign_posn    = CHAR_MAX,
    .int_n_sign_posn    = CHAR_MAX,
};

static int is_supported_locale(const char* loc) {
    return strcmp(loc, "") == 0 ||
           strcmp(loc, "C") == 0 ||
           strcmp(loc, "POSIX") == 0 ||
           strcmp(loc, "C.UTF-8") == 0 ||
           strcmp(loc, "C.utf8") == 0;
}

char* setlocale(int category, const char* locale) {
    (void)category;
    if (locale && !is_supported_locale(locale)) {
        return NULL;
    }
    return "C";
}

struct lconv* localeconv(void) {
    return &c_locale;
}

locale_t newlocale(int category_mask, const char* locale, locale_t base) {
    if ((category_mask & ~LC_ALL_MASK) != 0 || !locale) {
        errno = EINVAL;
        return (locale_t)0;
    }
    if (!is_supported_locale(locale)) {
        errno = ENOENT;
        return (locale_t)0;
    }
    (void)base;
    return &c_locale_obj;
}

locale_t duplocale(locale_t locobj) {
    if (locobj == (locale_t)0) {
        errno = EINVAL;
        return (locale_t)0;
    }
    return &c_locale_obj;
}

void freelocale(locale_t locobj) {
    (void)locobj;
}

locale_t uselocale(locale_t newloc) {
    locale_t prev = current_thread_locale ? current_thread_locale : LC_GLOBAL_LOCALE;
    if (newloc == (locale_t)0) {
        return prev;
    }
    if (newloc == LC_GLOBAL_LOCALE) {
        current_thread_locale = NULL;
    } else {
        current_thread_locale = newloc;
    }
    return prev;
}

char* nl_langinfo(nl_item item) {
    switch (item) {
        case CODESET:
            return "UTF-8";
        case D_T_FMT:
            return "%a %b %e %H:%M:%S %Y";
        case D_FMT:
            return "%m/%d/%y";
        case T_FMT:
            return "%H:%M:%S";
        case T_FMT_AMPM:
            return "%I:%M:%S %p";
        case AM_STR:
            return "AM";
        case PM_STR:
            return "PM";
        case RADIXCHAR:
            return ".";
        default:
            return "";
    }
}

char* nl_langinfo_l(nl_item item, locale_t loc) {
    (void)loc;
    return nl_langinfo(item);
}