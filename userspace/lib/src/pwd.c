// pwd.c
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

#include <pwd.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PASSWD_PATH "/etc/passwd"
#define PASSWD_LINE_MAX 1024

static int parse_u32_field(const char* s, uint32_t* out) {
    if (!s || *s == '\0') {
        return -1;
    }
    char* end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (!end || *end != '\0') {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

static int parse_passwd_line(char* line, struct passwd* pwd, char* buf, size_t buflen) {
    // Strip trailing newline / CR.
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }

    // Skip empty lines and comments.
    if (len == 0 || line[0] == '#') {
        return 0;
    }

    // Split into 7 colon-separated fields:
    // name:passwd:uid:gid:gecos:dir:shell
    char* fields[7];
    char* p = line;
    for (int i = 0; i < 6; i++) {
        fields[i] = p;
        char* colon = strchr(p, ':');
        if (!colon) {
            return 0;
        }
        *colon = '\0';
        p = colon + 1;
    }
    fields[6] = p;

    uint32_t uid_val = 0;
    uint32_t gid_val = 0;
    if (parse_u32_field(fields[2], &uid_val) != 0 || parse_u32_field(fields[3], &gid_val) != 0) {
        return 0;
    }

    size_t n_name   = strlen(fields[0]) + 1;
    size_t n_passwd = strlen(fields[1]) + 1;
    size_t n_gecos  = strlen(fields[4]) + 1;
    size_t n_dir    = strlen(fields[5]) + 1;
    size_t n_shell  = strlen(fields[6]) + 1;
    size_t total    = n_name + n_passwd + n_gecos + n_dir + n_shell;

    if (total > buflen) {
        return -ERANGE;
    }

    char* dst = buf;

    pwd->pw_name = dst;
    memcpy(dst, fields[0], n_name);
    dst += n_name;

    pwd->pw_passwd = dst;
    memcpy(dst, fields[1], n_passwd);
    dst += n_passwd;

    pwd->pw_uid = (uid_t)uid_val;
    pwd->pw_gid = (gid_t)gid_val;

    pwd->pw_gecos = dst;
    memcpy(dst, fields[4], n_gecos);
    dst += n_gecos;

    pwd->pw_dir = dst;
    memcpy(dst, fields[5], n_dir);
    dst += n_dir;

    pwd->pw_shell = dst;
    memcpy(dst, fields[6], n_shell);

    return 1;
}

static int lookup_passwd(int by_uid, uid_t uid, const char* name,
                         struct passwd* pwd, char* buf, size_t buflen,
                         struct passwd** result) {
    if (!result) {
        return EINVAL;
    }
    *result = NULL;

    if (!pwd || (!buf && buflen > 0) || (!by_uid && !name)) {
        return EINVAL;
    }

    FILE* f = fopen(PASSWD_PATH, "r");
    if (!f) {
        return (errno == ENOENT) ? 0 : errno;
    }

    char line[PASSWD_LINE_MAX];
    int status = 0;
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        int r = parse_passwd_line(line, pwd, buf, buflen);
        if (r == 0) {
            continue;
        }
        if (r < 0) {
            // Buffer too small: only report ERANGE if this line would have matched.
            // Since parse_passwd_line NUL-terminated fields in-place, fields[0] is at line.
            if (by_uid) {
                char* c1 = strchr(line, '\0') + 1;
                char* c2 = strchr(c1, '\0') + 1;
                uint32_t uid_val = 0;
                if (parse_u32_field(c2, &uid_val) == 0 && (uid_t)uid_val == uid) {
                    status = -r;
                    break;
                }
            } else if (strcmp(line, name) == 0) {
                status = -r;
                break;
            }
            continue;
        }

        if ((by_uid && pwd->pw_uid == uid) || (!by_uid && strcmp(pwd->pw_name, name) == 0)) {
            *result = pwd;
            status = 0;
            break;
        }
    }

    fclose(f);
    return status;
}

int getpwuid_r(uid_t uid, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result) {
    return lookup_passwd(1, uid, NULL, pwd, buf, buflen, result);
}

int getpwnam_r(const char* name, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result) {
    return lookup_passwd(0, 0, name, pwd, buf, buflen, result);
}

static struct passwd g_pw_static;
static char g_pw_buf[PASSWD_LINE_MAX];

struct passwd* getpwuid(uid_t uid) {
    struct passwd* res = NULL;
    int err = getpwuid_r(uid, &g_pw_static, g_pw_buf, sizeof(g_pw_buf), &res);
    if (err != 0) {
        errno = err;
        return NULL;
    }
    return res;
}

struct passwd* getpwnam(const char* name) {
    struct passwd* res = NULL;
    int err = getpwnam_r(name, &g_pw_static, g_pw_buf, sizeof(g_pw_buf), &res);
    if (err != 0) {
        errno = err;
        return NULL;
    }
    return res;
}

static FILE* g_pwent_file = NULL;

void setpwent(void) {
    if (g_pwent_file) {
        rewind(g_pwent_file);
    } else {
        g_pwent_file = fopen(PASSWD_PATH, "r");
    }
}

struct passwd* getpwent(void) {
    if (!g_pwent_file) {
        g_pwent_file = fopen(PASSWD_PATH, "r");
        if (!g_pwent_file) {
            return NULL;
        }
    }

    char line[PASSWD_LINE_MAX];
    while (fgets(line, (int)sizeof(line), g_pwent_file) != NULL) {
        int r = parse_passwd_line(line, &g_pw_static, g_pw_buf, sizeof(g_pw_buf));
        if (r > 0) {
            return &g_pw_static;
        }
        if (r < 0) {
            errno = -r;
            return NULL;
        }
    }
    return NULL;
}

void endpwent(void) {
    if (g_pwent_file) {
        fclose(g_pwent_file);
        g_pwent_file = NULL;
    }
}
