// stdlib.c
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 23.09.25.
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

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <stdbool.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include "internal/fd_table.h"
#include "internal/internal.h"
#include "internal/locale_impl.h"
#include "vespera_rtld.h"
#include "../../../../VesperaSysroot/usr/include/stdio.h"

char** environ = NULL;
size_t env_count = 0;
size_t env_capacity = 0;

int* __errno_location(void) {
    return &errno;
}

size_t __ctype_get_mb_cur_max(void) {
    return 1; // 4 for UTF-8
}


static unsigned int gather_seed(void) {
    unsigned int seed = 0;

    const FILE_HANDLE hdl = vopen("/dev/urandom", O_RDONLY);
    if ((int64_t)hdl >= 0) {
        const bool ok = vread(hdl, &seed, sizeof(seed)) == sizeof(seed);
        vclose(hdl);
        if (ok && seed != 0) return seed;
    }

    seed ^= (unsigned int)getpid();
    seed ^= (unsigned int)(uintptr_t)&seed;
    seed ^= (unsigned int)(uintptr_t)gather_seed;

    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) seed ^= ts.tv_sec;

    return seed ? seed : 1;
}

void init_environ(char** envp) {
    // Discover auxv and /lib/ld-vespera.so runtime API before copying envp off the stack.
    __vespera_auxv_init(envp);

    // Expose the initial kernel-provided envp immediately so early allocators
    // (e.g. mimalloc during the first allocation) see a valid, NULL-terminated environ.
    environ = envp;

    srand(gather_seed());
    fd_table_init();

    size_t count = 0;
    if (envp) {
        while (envp[count]) count++;
    }

    size_t capacity = count + 16; // more space for variables by default
    char** new_env = calloc(capacity, sizeof(char*));
    if (!new_env) return;

    for (size_t i = 0; i < count; i++) {
        size_t len = strlen(envp[i]) + 1;
        new_env[i] = malloc(len);
        if (!new_env[i]) {
            for (size_t j = 0; j < i; j++) free(new_env[j]);
            free(new_env);
            return;
        }
        memcpy(new_env[i], envp[i], len);
    }

    new_env[count] = NULL;
    environ = new_env;
    env_count = count;
    env_capacity = capacity;
}

char* getenv(const char* name) {
    if (!name || !environ) return NULL;
    size_t name_len = strlen(name);

    for (size_t i = 0; environ[i]; i++) {
        if (strncmp(environ[i], name, name_len) == 0 && environ[i][name_len] == '=') {
            return environ[i] + name_len + 1;
        }
    }
    return NULL;
}

int setenv(const char* name, const char* value, int overwrite) {
    if (!name || !value || strchr(name, '=')) return -1;
    size_t name_len = strlen(name);

    for (size_t i = 0; i < env_count; i++) {
        if (strncmp(environ[i], name, name_len) == 0 && environ[i][name_len] == '=') {
            if (!overwrite) return 0;

            size_t new_len = name_len + 1 + strlen(value) + 1;
            char* new_entry = malloc(new_len);
            if (!new_entry) return -1;

            snprintf(new_entry, new_len, "%s=%s", name, value);

            free(environ[i]);
            environ[i] = new_entry;
            return 0;
        }
    }

    if (env_count + 1 >= env_capacity) {
        env_capacity = env_capacity * 2;
        char** new_environ = realloc(environ, env_capacity * sizeof(char*));
        if (!new_environ) return -1;
        environ = new_environ;
    }

    size_t new_len = name_len + 1 + strlen(value) + 1;
    char* new_entry = malloc(new_len);
    if (!new_entry) return -1;

    snprintf(new_entry, new_len, "%s=%s", name, value);

    environ[env_count] = new_entry;
    env_count++;
    environ[env_count] = NULL; // environ must be null-terminated

    return 0;
}

int unsetenv(const char* name) {
    if (!name || strchr(name, '=')) return -1;
    size_t name_len = strlen(name);

    for (size_t i = 0; i < env_count; i++) {
        if (strncmp(environ[i], name, name_len) == 0 && environ[i][name_len] == '=') {
            free(environ[i]);

            for (size_t j = i; j < env_count - 1; j++) {
                environ[j] = environ[j + 1];
            }

            env_count--;
            environ[env_count] = NULL;

            return 0;
        }
    }
    return -1;
}

/* GETENV_S(buffer, size, name) */
static inline int GETENV_S(char* buffer, size_t buffer_size, const char* name) {
    char* val = getenv(name);
    if (!val) {
        errno = 22; /* EINVAL */
        return errno;
    }
    /* kopiere ins buffer */
    size_t i = 0;
    while (i < buffer_size - 1 && val[i]) {
        buffer[i] = val[i];
        i++;
    }
    buffer[i] = 0;
    return 0;
}

/* PUTENV_S(name, value) */
static inline int PUTENV_S(const char* name, const char* value) {
    if (!name || !value) {
        errno = 22; /* EINVAL */
        return errno;
    }
    int res = setenv(name, value, 1);
    if (res != 0) {
        errno = 12; /* ENOMEM, fallback */
        return errno;
    }
    return 0;
}

int atoi(const char* s) {
    if (!s) return 0;

    // Skip leading whitespace
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f' || *s == '\v') {
        s++;
    }

    int sign = 1;
    if (*s == '-') {
        sign = -1;
        s++;
    } else if (*s == '+') {
        s++;
    }

    int result = 0;
    while (*s >= '0' && *s <= '9') {
        result = result * 10 + (*s - '0');
        s++;
    }

    return sign * result;
}

long atol(const char* s) {
    if (!s) return 0L;

    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f' || *s == '\v') {
        s++;
    }

    long sign = 1L;
    if (*s == '-') {
        sign = -1L;
        s++;
    } else if (*s == '+') {
        s++;
    }

    long result = 0L;
    while (*s >= '0' && *s <= '9') {
        result = result * 10L + (long)(*s - '0');
        s++;
    }

    return sign * result;
}

double strtod(const char* str, char** endptr) {
    if (!str) {
        if (endptr) *endptr = (char*)str;
        return 0.0;
    }

    // skip whitespace
    while (*str == ' ' || *str == '\t' || *str == '\n' || *str == '\r' || *str == '\f' || *str == '\v') str++;

    double result = 0.0;
    double sign = 1.0;

    // Sign
    if (*str == '-') {
        sign = -1.0;
        str++;
    } else if (*str == '+') {
        str++;
    }

    // NaN / Inf
    if (str[0] == 'i' || str[0] == 'I') {
        if (endptr) *endptr = (char*)str + 3;
        return sign * __builtin_inf();
    }
    if (str[0] == 'n' || str[0] == 'N') {
        if (endptr) *endptr = (char*)str + 3;
        return __builtin_nan("");
    }

    // Hex: 0x...
    if (str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
        str += 2;
        double hex = 0.0;
        while ((*str >= '0' && *str <= '9') || (*str >= 'a' && *str <= 'f') || (*str >= 'A' && *str <= 'F')) {
            int digit;
            if (*str >= '0' && *str <= '9')
                digit = *str - '0';
            else if (*str >= 'a' && *str <= 'f')
                digit = *str - 'a' + 10;
            else
                digit = *str - 'A' + 10;
            hex = hex * 16.0 + digit;
            str++;
        }
        if (*str == '.') {
            str++;
            double frac = 1.0 / 16.0;
            while ((*str >= '0' && *str <= '9') || (*str >= 'a' && *str <= 'f') || (*str >= 'A' && *str <= 'F')) {
                int digit;
                if (*str >= '0' && *str <= '9')
                    digit = *str - '0';
                else if (*str >= 'a' && *str <= 'f')
                    digit = *str - 'a' + 10;
                else
                    digit = *str - 'A' + 10;
                hex += digit * frac;
                frac /= 16.0;
                str++;
            }
        }
        if (*str == 'p' || *str == 'P') {
            str++;
            int esign = 1;
            if (*str == '-') {
                esign = -1;
                str++;
            } else if (*str == '+')
                str++;
            int exp = 0;
            while (*str >= '0' && *str <= '9') exp = exp * 10 + (*str++ - '0');
            // scalbn: hex * 2^(esign*exp)
            hex = __builtin_scalbn(hex, esign * exp);
        }
        if (endptr) *endptr = (char*)str;
        return sign * hex;
    }

    // decimal part
    while (*str >= '0' && *str <= '9') result = result * 10.0 + (*str++ - '0');

    // decimal places
    if (*str == '.') {
        str++;
        double frac = 0.1;
        while (*str >= '0' && *str <= '9') {
            result += (*str++ - '0') * frac;
            frac *= 0.1;
        }
    }

    // exponent
    if (*str == 'e' || *str == 'E') {
        str++;
        int esign = 1;
        if (*str == '-') {
            esign = -1;
            str++;
        } else if (*str == '+')
            str++;
        int exp = 0;
        while (*str >= '0' && *str <= '9') exp = exp * 10 + (*str++ - '0');
        // result * 10^exp
        double base = 10.0;
        int e = esign * exp;
        if (e < 0) {
            base = 0.1;
            e = -e;
        }
        double factor = 1.0;
        for (int i = 0; i < e; i++) factor *= base;
        result *= factor;
    }

    if (endptr) *endptr = (char*)str;
    return sign * result;
}

double atof(const char* nptr) {
    return strtod(nptr, NULL);
}

float strtof(const char* str, char** endptr) {
    return (float)strtod(str, endptr);
}

long double strtold(const char* str, char** endptr) {
    return (long double)strtod(str, endptr);
}

unsigned long strtoul(const char* nptr, char** endptr, int base) {
    const char* s = nptr;
    unsigned long result = 0;
    int neg = 0;

    while (isspace((unsigned char)*s)) s++;

    if (*s == '+' || *s == '-') {
        if (*s == '-') neg = 1;
        s++;
    }

    if (base == 0) {
        if (*s == '0') {
            if ((s[1] == 'x' || s[1] == 'X') && isxdigit(s[2])) {
                base = 16;
                s += 2;
            } else {
                base = 8;
                s++;
            }
        } else {
            base = 10;
        }
    } else if (base == 16) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
        }
    }

    int any = 0;
    while (*s) {
        int digit;

        if (*s >= '0' && *s <= '9')
            digit = *s - '0';
        else if (*s >= 'a' && *s <= 'z')
            digit = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z')
            digit = *s - 'A' + 10;
        else
            break;

        if (digit >= base) break;

        if (result > (ULONG_MAX - digit) / base) {
            errno = ERANGE;
            result = ULONG_MAX;
            any = 1;
            break;
        }

        result = result * base + digit;
        any = 1;
        s++;
    }

    if (!any) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    if (endptr) *endptr = (char*)s;

    if (neg) return (unsigned long)(-(long)result);

    return result;
}

long strtol(const char* nptr, char** endptr, int base) {
    const char* s = nptr;
    unsigned long result = 0;
    int neg = 0;
    int any = 0;

    while (isspace((unsigned char)*s)) s++;

    if (*s == '+' || *s == '-') {
        if (*s == '-') neg = 1;
        s++;
    }

    if (base == 0) {
        if (*s == '0') {
            if ((s[1] == 'x' || s[1] == 'X') && isxdigit((unsigned char)s[2])) {
                base = 16;
                s += 2;
            } else {
                base = 8;
                s++;
            }
        } else {
            base = 10;
        }
    } else if (base == 16) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
        }
    }

    if (base < 2 || base > 36) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    unsigned long cutoff = neg ? (unsigned long)-(LONG_MIN) : LONG_MAX;
    int cutlim = cutoff % base;
    cutoff /= base;

    while (*s) {
        int digit;

        if (*s >= '0' && *s <= '9')
            digit = *s - '0';
        else if (*s >= 'a' && *s <= 'z')
            digit = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z')
            digit = *s - 'A' + 10;
        else
            break;

        if (digit >= base) break;

        if (any >= 0) {
            if (result > cutoff || (result == cutoff && digit > cutlim)) {
                any = -1;
                errno = ERANGE;
                result = neg ? (unsigned long)LONG_MIN : (unsigned long)LONG_MAX;
            } else {
                any = 1;
                result = result * base + digit;
            }
        }
        s++;
    }

    if (any == 0) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    if (endptr) {
        *endptr = (char*)s;
    }

    if (any < 0) {
        return (long)result;
    }

    return neg ? -(long)result : (long)result;
}

unsigned long long strtoull(const char* __restrict__ nptr, char** __restrict__ endptr, int base) {
    const char* s = nptr;
    unsigned long long result = 0;
    int neg = 0;
    int overflowed = 0;

    while (isspace((unsigned char)*s)) s++;

    if (*s == '+' || *s == '-') {
        if (*s == '-') neg = 1;
        s++;
    }

    if (base == 0) {
        if (*s == '0') {
            if ((s[1] == 'x' || s[1] == 'X') && isxdigit((unsigned char)s[2])) {
                base = 16;
                s += 2;
            } else {
                base = 8;
                s++;
            }
        } else {
            base = 10;
        }
    } else if (base == 16) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
        }
    }

    int any = 0;
    while (*s) {
        int digit;

        if (*s >= '0' && *s <= '9')
            digit = *s - '0';
        else if (*s >= 'a' && *s <= 'z')
            digit = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z')
            digit = *s - 'A' + 10;
        else
            break;

        if (digit >= base) break;

        if (!overflowed && result > (ULLONG_MAX - (unsigned long long)digit) / (unsigned long long)base) {
            overflowed = 1;
        }

        if (overflowed) {
            result = ULLONG_MAX;
        } else {
            result = result * (unsigned long long)base + (unsigned long long)digit;
        }

        any = 1;
        s++;
    }

    if (!any) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    if (endptr) *endptr = (char*)s;

    if (overflowed) {
        errno = ERANGE;
        return ULLONG_MAX;
    }

    if (neg) return (unsigned long long)(-(long long)result);

    return result;
}

long long int strtoll(const char* __restrict__ nptr, char** __restrict__ endptr, int base) {
    const char* s = nptr;
    unsigned long long result = 0;
    int neg = 0;
    int overflowed = 0;
    int any = 0;

    while (isspace((unsigned char)*s)) s++;

    if (*s == '+' || *s == '-') {
        if (*s == '-') neg = 1;
        s++;
    }

    if (base == 0) {
        if (*s == '0') {
            if ((s[1] == 'x' || s[1] == 'X') && isxdigit((unsigned char)s[2])) {
                base = 16;
                s += 2;
            } else {
                base = 8;
                s++;
            }
        } else {
            base = 10;
        }
    } else if (base == 16) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
        }
    }

    if (base < 2 || base > 36) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    const unsigned long long cutoff = neg ? (unsigned long long)LLONG_MAX + 1ULL : (unsigned long long)LLONG_MAX;
    const int cutlim = (int)(cutoff % (unsigned long long)base);
    const unsigned long long cutoff_div = cutoff / (unsigned long long)base;

    while (*s) {
        int digit;

        if (*s >= '0' && *s <= '9')
            digit = *s - '0';
        else if (*s >= 'a' && *s <= 'z')
            digit = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z')
            digit = *s - 'A' + 10;
        else
            break;

        if (digit >= base) break;

        if (!overflowed) {
            if (result > cutoff_div || (result == cutoff_div && digit > cutlim)) {
                overflowed = 1;
            } else {
                result = result * (unsigned long long)base + (unsigned long long)digit;
            }
        }

        any = 1;
        s++;
    }

    if (!any) {
        errno = EINVAL;
        if (endptr) *endptr = (char*)nptr;
        return 0;
    }

    if (endptr) *endptr = (char*)s;

    if (overflowed) {
        errno = ERANGE;
        return neg ? LLONG_MIN : LLONG_MAX;
    }

    return neg ? -(long long)result : (long long)result;
}


long strtol_l(const char *nptr, char **endptr, int base, locale_t loc) {
    (void)loc;
    return strtol(nptr, endptr, base);
}

long long strtoll_l(const char *nptr, char **endptr, int base, locale_t loc) {
    (void)loc;
    return strtoll(nptr, endptr, base);
}

unsigned long strtoul_l(const char *nptr, char **endptr, int base, locale_t loc) {
    (void)loc;
    return strtoul(nptr, endptr, base);
}

unsigned long long strtoull_l(const char *nptr, char **endptr, int base, locale_t loc) {
    (void)loc;
    return strtoull(nptr, endptr, base);
}

float strtof_l(const char *nptr, char **endptr, locale_t loc) {
    (void)loc;
    return strtof(nptr, endptr);
}

double strtod_l(const char *nptr, char **endptr, locale_t loc) {
    (void)loc;
    return strtod(nptr, endptr);
}

long double strtold_l(const char *nptr, char **endptr, locale_t loc) {
    (void)loc;
    return strtold(nptr, endptr);
}

_Thread_local static unsigned long next = 0;

void srand(const unsigned int seed) {
    next = seed ? seed : 1;
}

int rand(void) {
    if (next == 0) {
        const FILE_HANDLE hdl = vopen("/dev/urandom", O_RDONLY);
        if ((int64_t)hdl >= 0) {
            unsigned int kernel_seed = 0;
            if (vread(hdl, &kernel_seed, sizeof(kernel_seed)) == sizeof(kernel_seed))
                next = kernel_seed ? kernel_seed : 1;
            vclose(hdl);
        }
        if (next == 0) next = 1;
    }

    next = next * 1103515245 + 12345;
    return (unsigned int)(next / 65536) % 2147483648;
}

_Noreturn void abort(void) {
    raise(SIGABRT);
    sys_exit(134, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}

int system(const char* cmd) {
    if (!cmd) return 1;

    const char* argv[] = {cmd, NULL};
    int64_t rid = sys_spawn((uint64_t)cmd, (uint64_t)argv, 0, 0, 0, 0);
    if (rid < 0) return -1;

    int status = 0;
    sys_wait((uint64_t)rid, (uint64_t)&status, 0, 0, 0, 0);
    return status;
}

char* tmpnam(char* buf) {
    static char internal[L_tmpnam];
    static int counter = 0;

    char* dst = buf ? buf : internal;
    snprintf(dst, L_tmpnam, "/tmp/tmp%d", counter++);
    return dst;
}

#define MKSTEMP_RETRIES 100

static const char mkstemp_chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

static int mkstemps_impl(char* tmpl, int suffixlen) {
    if (!tmpl || suffixlen < 0) {
        errno = EINVAL;
        return -1;
    }

    const size_t len = strlen(tmpl);

    if (len < (size_t)suffixlen + 6) {
        errno = EINVAL;
        return -1;
    }

    // Last 6 chars must be XXXXXX;
    char* const suffix = tmpl + len - (size_t)suffixlen - 6;
    if (strncmp(suffix, "XXXXXX", 6) != 0) {
        errno = EINVAL;
        return -1;
    }

    for (int attempt = 0; attempt < MKSTEMP_RETRIES; attempt++) {
        for (int i = 0; i < 6; i++) {
            const int r = rand() % (int)(sizeof(mkstemp_chars) - 1);
            suffix[i] = mkstemp_chars[r];
        }

        const int fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
        if (fd >= 0) return fd;

        if (errno != EEXIST) return -1;
    }

    errno = EEXIST;
    return -1;
}

int mkstemp(char* tmpl) {
    return mkstemps_impl(tmpl, 0);
}

int mkstemps(char* tmpl, int suffixlen) {
    return mkstemps_impl(tmpl, suffixlen);
}

#define ATEXIT_MAX 48

static void (*atexit_funcs[ATEXIT_MAX])(void);
static size_t atexit_count = 0;
static bool atexit_lock = false;

static void lock_atexit(void) {
    while (__atomic_test_and_set(&atexit_lock, __ATOMIC_ACQUIRE)) {
        __asm__ __volatile__("pause");
    }
}

static void unlock_atexit(void) {
    __atomic_clear(&atexit_lock, __ATOMIC_RELEASE);
}

int atexit(void (*func)(void)) {
    if (!func) {
        return -1;
    }

    lock_atexit();

    if (atexit_count >= ATEXIT_MAX) {
        unlock_atexit();
        return -1;
    }

    atexit_funcs[atexit_count++] = func;

    unlock_atexit();
    return 0;
}

__NORETURN void _Exit(int status) {
    sys_exit_group((uint64_t)status, 0, 0, 0, 0, 0);

    for (;;) {
        __asm__ __volatile__("ud2");
    }
}

__NORETURN void exit(int status) {
    while (1) {
        void (*func)(void) = NULL;

        lock_atexit();
        if (atexit_count > 0) {
            func = atexit_funcs[--atexit_count];
        }
        unlock_atexit();

        if (!func) {
            break;
        }

        func();
    }

    __vespera_rtld_fini();

    fflush(NULL);

    _Exit(status);
}

#define MAX_THRESH 8
#define STACK_SIZE (8 * sizeof(size_t))

static void swap_bytes(char *a, char *b, size_t size) {
    if ((uintptr_t)a % sizeof(size_t) == 0 &&
        (uintptr_t)b % sizeof(size_t) == 0 &&
        size % sizeof(size_t) == 0)
    {
        size_t *wa = (size_t *)a;
        size_t *wb = (size_t *)b;
        size_t wsize = size / sizeof(size_t);
        while (wsize--) {
            size_t tmp = *wa;
            *wa++ = *wb;
            *wb++ = tmp;
        }
        return;
    }

    while (size--) {
        char tmp = *a;
        *a++ = *b;
        *b++ = tmp;
    }
}

typedef struct {
    char *lo;
    char *hi;
} stack_node;

void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *))
{
    if (nmemb < 2 || size == 0) return;

    char *base_ptr = (char *)base;
    char *max_ptr = base_ptr + size * (nmemb - 1);

    if (nmemb > MAX_THRESH) {
        stack_node stack[STACK_SIZE];
        stack_node *top = stack;

        top->lo = base_ptr;
        top->hi = max_ptr;
        top++;

        while (top > stack) {
            top--;
            char *lo = top->lo;
            char *hi = top->hi;

            char *mid = lo + size * (((hi - lo) / size) >> 1);

            if (compar(mid, lo) < 0)  swap_bytes(mid, lo, size);
            if (compar(hi, mid) < 0)  swap_bytes(hi, mid, size);
            else goto pivot_ok;
            if (compar(mid, lo) < 0)  swap_bytes(mid, lo, size);

        pivot_ok:;
            char *left_ptr = lo + size;
            char *right_ptr = hi - size;

            while (1) {
                while (compar(left_ptr, mid) < 0)  left_ptr += size;
                while (compar(mid, right_ptr) < 0) right_ptr -= size;

                if (left_ptr < right_ptr) {
                    swap_bytes(left_ptr, right_ptr, size);
                    if (mid == left_ptr)       mid = right_ptr;
                    else if (mid == right_ptr) mid = left_ptr;
                    left_ptr += size;
                    right_ptr -= size;
                } else {
                    break;
                }
            }

            size_t left_len = (right_ptr - lo) / size;
            size_t right_len = (hi - left_ptr) / size;

            if (left_len <= MAX_THRESH) {
                if (right_len > MAX_THRESH) {
                    top->lo = left_ptr;
                    top->hi = hi;
                    top++;
                }
            } else if (right_len <= MAX_THRESH) {
                top->lo = lo;
                top->hi = right_ptr;
                top++;
            } else if (left_len > right_len) {
                top->lo = lo;
                top->hi = right_ptr;
                top++;
                top->lo = left_ptr;
                top->hi = hi;
                top++;
            } else {
                top->lo = left_ptr;
                top->hi = hi;
                top++;
                top->lo = lo;
                top->hi = right_ptr;
                top++;
            }
        }
    }

    for (char* run_ptr = base_ptr + size; run_ptr <= max_ptr; run_ptr += size) {
        char *tmp_ptr = run_ptr;
        while (tmp_ptr > base_ptr && compar(tmp_ptr - size, tmp_ptr) > 0) {
            swap_bytes(tmp_ptr - size, tmp_ptr, size);
            tmp_ptr -= size;
        }
    }
}


void* bsearch(
    const void* key,
    const void* base,
    size_t num,
    size_t size,
    __compar_fn_t __compar
) {
    const char* p = (const char*)base;
    size_t half;
    int cmp;

    while (num > 0) {
        half = num >> 1;

        const char* mid = p + (half * size);

        cmp = __compar(key, mid);

        if (cmp == 0) {
            return (void*)mid;
        } else if (cmp > 0) {
            p = mid + size;
            num = num - half - 1;
        } else {
            num = half;
        }
    }

    return NULL;
}

int mbtowc(wchar_t *__restrict__ wc, const char *__restrict__ src, size_t n) {
    unsigned c;
    const unsigned char *s = (const void *)src;
    wchar_t dummy;

    if (!s) return 0;
    if (!n) goto ilseq;
    if (!wc) wc = &dummy;

    if (*s < 0x80) return !!(*wc = *s);
    if (*s-SA > SB-SA) goto ilseq;
    c = bittab[*s++-SA];

    /* Avoid excessive checks against n: If shifting the state n-1
     * times does not clear the high bit, then the value of n is
     * insufficient to read a character */
    if (n<4 && ((c<<(6*n-6)) & (1U<<31))) goto ilseq;

    if (OOB(c,*s)) goto ilseq;
    c = c<<6 | *s++-0x80;
    if (!(c&(1U<<31))) {
        *wc = c;
        return 2;
    }

    if (*s-0x80u >= 0x40) goto ilseq;
    c = c<<6 | *s++-0x80;
    if (!(c&(1U<<31))) {
        *wc = c;
        return 3;
    }

    if (*s-0x80u >= 0x40) goto ilseq;
    *wc = c<<6 | *s++-0x80;
    return 4;

    ilseq:
        errno = EILSEQ;
    return -1;
}

size_t wcstombs(char *__restrict__ dest, const wchar_t *__restrict__ src, size_t n) {
    if (!src) {
        return 0;
    }

    size_t out_len = 0;
    while (*src != 0) {
        uint32_t wc = (uint32_t)*src;
        char tmp[4];
        size_t bytes = 0;

        if (wc <= 0x7FU) {
            tmp[0] = (char)wc;
            bytes = 1;
        } else if (wc <= 0x7FFU) {
            tmp[0] = (char)(0xC0U | (wc >> 6));
            tmp[1] = (char)(0x80U | (wc & 0x3FU));
            bytes = 2;
        } else if (wc >= 0xD800U && wc <= 0xDFFFU) {
            errno = EILSEQ;
            return (size_t)-1;
        } else if (wc <= 0xFFFFU) {
            tmp[0] = (char)(0xE0U | (wc >> 12));
            tmp[1] = (char)(0x80U | ((wc >> 6) & 0x3FU));
            tmp[2] = (char)(0x80U | (wc & 0x3FU));
            bytes = 3;
        } else if (wc <= 0x10FFFFU) {
            tmp[0] = (char)(0xF0U | (wc >> 18));
            tmp[1] = (char)(0x80U | ((wc >> 12) & 0x3FU));
            tmp[2] = (char)(0x80U | ((wc >> 6) & 0x3FU));
            tmp[3] = (char)(0x80U | (wc & 0x3FU));
            bytes = 4;
        } else {
            errno = EILSEQ;
            return (size_t)-1;
        }

        if (dest) {
            if (out_len + bytes > n) {
                break;
            }
            for (size_t i = 0; i < bytes; i++) {
                dest[out_len + i] = tmp[i];
            }
        }
        out_len += bytes;
        src++;
    }

    if (dest && *src == 0 && out_len < n) {
        dest[out_len] = '\0';
    }
    return out_len;
}

size_t mbstowcs(wchar_t *__restrict__ dest, const char *__restrict__ src, size_t n) {
    if (!src) {
        return 0;
    }

    size_t count = 0;
    while (*src != '\0') {
        if (dest && count >= n) {
            break;
        }
        wchar_t wc = 0;
        int len = mbtowc(&wc, src, MB_LEN_MAX);
        if (len < 0) {
            return (size_t)-1;
        }
        if (dest) {
            dest[count] = wc;
        }
        count++;
        src += (len > 0) ? len : 1;
    }

    if (dest && *src == '\0' && count < n) {
        dest[count] = 0;
    }
    return count;
}

/* Already defined by mimalloc
int posix_memalign(void **res, size_t align, size_t len)
{
    if (align < sizeof(void *)) return EINVAL;
    void *mem = aligned_alloc(align, len);
    if (!mem) return errno;
    *res = mem;
    return 0;
}
*/

char* realpath(const char* __restrict__ file_name, char* __restrict__ resolved_name) {
    if (!file_name) {
        errno = EINVAL;
        return NULL;
    }
    if (file_name[0] == '\0') {
        errno = ENOENT;
        return NULL;
    }

    char combined[PATH_MAX];
    const char* src = file_name;
    size_t file_len = strlen(file_name);
    bool trailing_slash = (file_len > 1 && file_name[file_len - 1] == '/');

    if (file_name[0] != '/') {
        if (!getcwd(combined, sizeof(combined))) {
            return NULL;
        }
        size_t cwd_len = strlen(combined);
        bool need_sep = (cwd_len == 0 || combined[cwd_len - 1] != '/');
        if (cwd_len + (need_sep ? 1 : 0) + file_len >= sizeof(combined)) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        if (need_sep) {
            combined[cwd_len++] = '/';
        }
        memcpy(combined + cwd_len, file_name, file_len + 1);
        src = combined;
    }

    char canonical[PATH_MAX];
    size_t out_len = 0;
    canonical[out_len++] = '/';

    const char* p = src;
    while (*p) {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        const char* comp = p;
        while (*p && *p != '/') {
            p++;
        }
        size_t comp_len = (size_t)(p - comp);

        if (comp_len == 1 && comp[0] == '.') {
            continue;
        }
        if (comp_len == 2 && comp[0] == '.' && comp[1] == '.') {
            if (out_len > 1) {
                while (out_len > 1 && canonical[out_len - 1] != '/') {
                    out_len--;
                }
                if (out_len > 1) {
                    out_len--;
                }
            }
            continue;
        }

        size_t add_sep = (out_len > 1) ? 1 : 0;
        if (out_len + add_sep + comp_len >= sizeof(canonical)) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        if (add_sep) {
            canonical[out_len++] = '/';
        }
        memcpy(canonical + out_len, comp, comp_len);
        out_len += comp_len;
    }
    canonical[out_len] = '\0';

    struct stat st;
    if (stat(canonical, &st) != 0) {
        return NULL;
    }
    if (trailing_slash && !S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return NULL;
    }

    char* result = resolved_name;
    if (!result) {
        result = (char*)malloc(out_len + 1);
        if (!result) {
            errno = ENOMEM;
            return NULL;
        }
    }
    memcpy(result, canonical, out_len + 1);
    return result;
}

int getloadavg(double loadavg[], int nelem) {
    if (!loadavg || nelem < 0) {
        errno = EINVAL;
        return -1;
    }
    errno = ENOSYS;
    return -1;
}


/*
int posix_memalign(void** memptr, size_t alignment, size_t size) {
    if (alignment % sizeof(void*) != 0) {
        return EINVAL;
    }
    if ((alignment & (alignment - 1)) != 0) {
        return EINVAL;
    }
    if (size == 0) {
        *memptr = NULL;
        return 0;
    }

    size_t total = size + alignment - 1 + sizeof(void*);

    void* raw = malloc(total);
    if (!raw) {
        return ENOMEM;
    }

    uintptr_t raw_addr = (uintptr_t)raw + sizeof(void*);
    uintptr_t aligned_addr = (raw_addr + alignment - 1) & ~(uintptr_t)(alignment - 1);

    ((void**)aligned_addr)[-1] = raw;

    *memptr = (void*)aligned_addr;
    return 0;
}*/

ldiv_t ldiv(long numer, long denom) {
    ldiv_t res;
    res.quot = numer / denom;
    res.rem = numer % denom;
    return res;
}

lldiv_t lldiv(long long numer, long long denom) {
    lldiv_t res;
    res.quot = numer / denom;
    res.rem = numer % denom;
    return res;
}
