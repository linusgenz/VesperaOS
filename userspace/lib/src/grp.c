// grp.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// This file is part of VesperaOS.

#include <grp.h>

#include <errno.h>
#include <string.h>

static int fill_default_group(gid_t gid, const char *name, struct group *grp,
                              char *buf, size_t buflen, struct group **result) {
    const char *gname = name ? name : (gid == 0 ? "root" : "vespera");
    size_t nlen = strlen(gname) + 1;
    size_t plen = 2; /* "x\0" */
    size_t ptr_off = (nlen + plen + sizeof(char *) - 1) & ~(sizeof(char *) - 1);
    size_t need = ptr_off + sizeof(char *);

    if (need > buflen) {
        *result = NULL;
        return ERANGE;
    }

    memcpy(buf, gname, nlen);
    memcpy(buf + nlen, "x", plen);
    char **mem = (char **)(buf + ptr_off);
    mem[0] = NULL;

    grp->gr_name = buf;
    grp->gr_passwd = buf + nlen;
    grp->gr_gid = gid;
    grp->gr_mem = mem;
    *result = grp;
    return 0;
}

int getgrgid_r(gid_t gid, struct group *grp, char *buf, size_t buflen, struct group **result) {
    if (!grp || !buf || !result) {
        if (result) {
            *result = NULL;
        }
        return EINVAL;
    }
    if (gid == 0 || gid == 1000) {
        return fill_default_group(gid, NULL, grp, buf, buflen, result);
    }
    *result = NULL;
    return 0;
}

int getgrnam_r(const char *name, struct group *grp, char *buf, size_t buflen, struct group **result) {
    if (!name || !grp || !buf || !result) {
        if (result) {
            *result = NULL;
        }
        return EINVAL;
    }
    if (strcmp(name, "root") == 0) {
        return fill_default_group(0, "root", grp, buf, buflen, result);
    }
    if (strcmp(name, "vespera") == 0) {
        return fill_default_group(1000, "vespera", grp, buf, buflen, result);
    }
    *result = NULL;
    return 0;
}

static struct group g_static_grp;
static char g_static_buf[128];

struct group *getgrgid(gid_t gid) {
    struct group *res = NULL;
    int err = getgrgid_r(gid, &g_static_grp, g_static_buf, sizeof(g_static_buf), &res);
    if (err != 0) {
        errno = err;
        return NULL;
    }
    return res;
}

struct group *getgrnam(const char *name) {
    struct group *res = NULL;
    int err = getgrnam_r(name, &g_static_grp, g_static_buf, sizeof(g_static_buf), &res);
    if (err != 0) {
        errno = err;
        return NULL;
    }
    return res;
}

void setgrent(void) {}
struct group *getgrent(void) { return NULL; }
void endgrent(void) {}
