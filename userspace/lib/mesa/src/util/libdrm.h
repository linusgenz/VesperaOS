/*
 * Copyright © 2023 Google, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * A simple header that either gives you the real libdrm or a no-op shim,
 * depending on whether HAVE_LIBDRM is defined.  This is intended to avoid
 * the proliferation of #ifdef'ery to support environments without libdrm.
 */

#ifndef LIBDRM_H
#define LIBDRM_H

#ifdef HAVE_LIBDRM
#include <xf86drm.h>
#else

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <vespera/dev/lucifer_drm.h>

#define DRM_NODE_PRIMARY 0
#define DRM_NODE_CONTROL 1
#define DRM_NODE_RENDER  2
#define DRM_NODE_MAX     3

#define DRM_BUS_PCI       0
#define DRM_BUS_USB       1
#define DRM_BUS_PLATFORM  2
#define DRM_BUS_HOST1X    3

#ifndef LUCIFER_DRM_NODE_CANDIDATES
#define LUCIFER_DRM_NODE_CANDIDATES \
    "/dev/dri/renderD128", "/dev/dri/renderD129", \
    "/dev/dri/card0", "/dev/dri/card1"
#endif


typedef unsigned int drm_magic_t;

int
drmGetMagic(int fd, drm_magic_t * magic)
{
  (void)fd; (void)magic;
  return -EINVAL;
}

#if 0

typedef struct _drmPciDeviceInfo {
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t subvendor_id;
    uint16_t subdevice_id;
    uint8_t revision_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;

#define DRM_PLATFORM_DEVICE_NAME_LEN 512

typedef struct _drmPlatformBusInfo {
    char fullname[DRM_PLATFORM_DEVICE_NAME_LEN];
} drmPlatformBusInfo, *drmPlatformBusInfoPtr;

typedef struct _drmPlatformDeviceInfo {
    char **compatible; /* NULL terminated list of compatible strings */
} drmPlatformDeviceInfo, *drmPlatformDeviceInfoPtr;

#define DRM_HOST1X_DEVICE_NAME_LEN 512

typedef struct _drmHost1xBusInfo {
    char fullname[DRM_HOST1X_DEVICE_NAME_LEN];
} drmHost1xBusInfo, *drmHost1xBusInfoPtr;

typedef struct _drmPciBusInfo {
   uint16_t domain;
   uint8_t bus;
   uint8_t dev;
   uint8_t func;
} drmPciBusInfo, *drmPciBusInfoPtr;

typedef struct _drmDevice {
    char **nodes; /* DRM_NODE_MAX sized array */
    int available_nodes; /* DRM_NODE_* bitmask */
    int bustype;
    union {
       drmPciBusInfoPtr pci;
       drmPlatformBusInfoPtr platform;
       drmHost1xBusInfoPtr host1x;
    } businfo;
    union {
        drmPciDeviceInfoPtr pci;
    } deviceinfo;
    /* ... */
} drmDevice, *drmDevicePtr;

#define DRM_DEVICE_GET_PCI_REVISION (1 << 0)

typedef struct _drmVersion {
    int     version_major;        /**< Major version */
    int     version_minor;        /**< Minor version */
    int     version_patchlevel;   /**< Patch level */
    int     name_len;             /**< Length of name buffer */
    char    *name;                /**< Name of driver */
    int     date_len;             /**< Length of date buffer */
    char    *date;                /**< User-space buffer to hold date */
    int     desc_len;             /**< Length of desc buffer */
    char    *desc;                /**< User-space buffer to hold desc */
} drmVersion, *drmVersionPtr;

#endif

inline int
drmIoctl(int fd, unsigned long request, void *arg)
{
    int ret;

    do {
        ret = ioctl(fd, request, arg);
    } while (ret == -1 && (errno == EINTR || errno == EAGAIN));
    return ret;
}

/* Zwei-Phasen-Query (size==0 -> Groesse erfragen, dann holen). */
inline int
lucifer_drm_query_pci(int fd, struct lucifer_query_pci_info *info)
{
    struct lucifer_query query;

    if (fd < 0)
        return -EINVAL;

    memset(&query, 0, sizeof(query));
    query.query = LUCIFER_QUERY_PCI_INFO;
    query.size = 0;
    query.data = 0;

    if (drmIoctl(fd, LUCIFER_IOCTL_QUERY, &query) != 0)
        return -errno;

    if (query.size != sizeof(*info))
        return -EINVAL; /* kernel/userspace ABI mismatch */

    memset(info, 0, sizeof(*info));
    query.size = sizeof(*info);
    query.data = (uint64_t)(uintptr_t)info;

    if (drmIoctl(fd, LUCIFER_IOCTL_QUERY, &query) != 0)
        return -errno;

    return 0;
}

/* "/dev/" + name  (name z.B. "dri/card0"), malloc'd; NULL bei leerem Namen. */
inline char *
lucifer_drm_path_from_name(const char *name)
{
    size_t len;
    char *p;

    if (name[0] == '\0')
        return NULL;

    len = strlen("/dev/") + strlen(name) + 1;
    p = malloc(len);
    if (p)
        snprintf(p, len, "/dev/%s", name);
    return p;
}

/* Erster vorhandener GPU-Node, oder -1. */
inline int
lucifer_drm_open_first_node(void)
{
    const char *const candidates[] = { LUCIFER_DRM_NODE_CANDIDATES };
    size_t i;

    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        int fd = open(candidates[i], O_RDWR);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

inline void
drmFreeDevice(drmDevicePtr *device)
{
    drmDevicePtr d;
    int i;

    if (!device || !*device)
        return;

    d = *device;
    if (d->nodes) {
        for (i = 0; i < DRM_NODE_MAX; i++)
            free(d->nodes[i]);
        free(d->nodes);
    }
    free(d->businfo.pci);
    free(d->deviceinfo.pci);
    free(d);
    *device = NULL;
}

inline void
drmFreeDevices(drmDevicePtr devices[], int count)
{
    int i;

    if (!devices)
        return;
    for (i = 0; i < count; i++)
        drmFreeDevice(&devices[i]);
}

inline int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
    struct lucifer_query_pci_info info;
    struct stat sbuf;
    drmDevicePtr d = NULL;
    char *path;
    int ret;

    (void)flags;

    if (device == NULL || fd == -1)
        return -EINVAL;

    if (fstat(fd, &sbuf))
        return -errno;

    if (!S_ISCHR(sbuf.st_mode))
        return -EINVAL;

    ret = lucifer_drm_query_pci(fd, &info);
    if (ret != 0)
        return ret;

    d = calloc(1, sizeof(*d));
    if (!d)
        return -ENOMEM;

    d->businfo.pci = calloc(1, sizeof(*d->businfo.pci));
    d->deviceinfo.pci = calloc(1, sizeof(*d->deviceinfo.pci));
    d->nodes = calloc(DRM_NODE_MAX, sizeof(*d->nodes));
    if (!d->businfo.pci || !d->deviceinfo.pci || !d->nodes) {
        ret = -ENOMEM;
        goto err;
    }

    d->bustype = DRM_BUS_PCI;

    d->businfo.pci->domain = info.domain;
    d->businfo.pci->bus = info.bus;
    d->businfo.pci->dev = info.dev;
    d->businfo.pci->func = info.func;

    d->deviceinfo.pci->vendor_id = info.vendor_id;
    d->deviceinfo.pci->device_id = info.device_id;
    d->deviceinfo.pci->subvendor_id = info.subsystem_vendor_id;
    d->deviceinfo.pci->subdevice_id = info.subsystem_device_id;
    d->deviceinfo.pci->revision_id = info.revision;

    path = lucifer_drm_path_from_name(info.name);
    d->nodes[DRM_NODE_PRIMARY] = path ? path : strdup("");

    path = lucifer_drm_path_from_name(info.render_name);
    if (!path)
        path = lucifer_drm_path_from_name(info.name);
    d->nodes[DRM_NODE_RENDER] = path ? path : strdup("");

    if (!d->nodes[DRM_NODE_PRIMARY] || !d->nodes[DRM_NODE_RENDER]) {
        ret = -ENOMEM;
        goto err;
    }
    d->available_nodes = (1 << DRM_NODE_PRIMARY) | (1 << DRM_NODE_RENDER);

    *device = d;
    return 0;

err:
    drmFreeDevice(&d);
    return ret;
}

inline int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
    drmDevicePtr d = NULL;
    int fd, ret;

    fd = lucifer_drm_open_first_node();
    if (fd < 0)
        return 0;

    ret = drmGetDevice2(fd, flags, &d);
    close(fd);
    if (ret != 0)
        return 0;

    if (devices == NULL || max_devices <= 0) {
        drmFreeDevice(&d);
        return 1;
    }

    devices[0] = d;
    return 1;
}

inline int
drmGetDeviceFromDevId(dev_t dev_id, uint32_t flags, drmDevicePtr *device)
{
    const char *const candidates[] = { LUCIFER_DRM_NODE_CANDIDATES };
    size_t i;

    if (!device)
        return -EINVAL;

    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        struct stat sbuf;
        int fd = open(candidates[i], O_RDWR);
        int ret;

        if (fd < 0)
            continue;

        if (fstat(fd, &sbuf) != 0 ||
            (sbuf.st_rdev != 0 && sbuf.st_rdev != dev_id)) {
            close(fd);
            continue;
        }

        ret = drmGetDevice2(fd, flags, device);
        close(fd);
        return ret;
    }

    return -ENOENT;
}

inline char *
drmGetDeviceNameFromFd2(int fd)
{
    struct lucifer_query_pci_info info;
    struct stat sbuf;

    if (fstat(fd, &sbuf) != 0 || !S_ISCHR(sbuf.st_mode))
        return NULL;
    if (lucifer_drm_query_pci(fd, &info) != 0)
        return NULL;

    if (info.node_type == LUCIFER_NODE_RENDER && info.render_name[0] != '\0')
        return lucifer_drm_path_from_name(info.render_name);
    return lucifer_drm_path_from_name(info.name);
}

inline char *
drmGetRenderDeviceNameFromFd(int fd)
{
    struct lucifer_query_pci_info info;
    struct stat sbuf;

    if (fstat(fd, &sbuf) != 0 || !S_ISCHR(sbuf.st_mode))
        return NULL;
    if (lucifer_drm_query_pci(fd, &info) != 0)
        return NULL;

    if (info.render_name[0] != '\0')
        return lucifer_drm_path_from_name(info.render_name);
    return lucifer_drm_path_from_name(info.name); /* Ein-Node-Kernel */
}

inline int
drmGetNodeTypeFromFd(int fd)
{
    struct lucifer_query_pci_info info;
    struct stat sbuf;

    if (fstat(fd, &sbuf) != 0)
        return -1;
    if (!S_ISCHR(sbuf.st_mode) || lucifer_drm_query_pci(fd, &info) != 0) {
        errno = ENODEV;
        return -1;
    }

    if (info.render_name[0] == '\0')
        return DRM_NODE_RENDER;

    return info.node_type == LUCIFER_NODE_RENDER ? DRM_NODE_RENDER
                                                 : DRM_NODE_PRIMARY;
}

inline struct _drmVersion *
    drmGetVersion(int fd) {
    struct lucifer_version kver;
    drmVersionPtr retval;

    memset(&kver, 0, sizeof(kver));

    if (drmIoctl(fd, LUCIFER_IOCTL_VERSION, &kver))
        return NULL;

    retval = calloc(1, sizeof(*retval));
    if (!retval)
        return NULL;

    retval->version_major = kver.version_major;
    retval->version_minor = kver.version_minor;
    retval->version_patchlevel = kver.version_patchlevel;

    retval->name_len = strlen(kver.name);
    retval->name = calloc(1, retval->name_len + 1);
    if (!retval->name)
        goto err_free_retval;
    memcpy(retval->name, kver.name, retval->name_len + 1);

    retval->date_len = strlen(kver.date);
    retval->date = calloc(1, retval->date_len + 1);
    if (!retval->date)
        goto err_free_name;
    memcpy(retval->date, kver.date, retval->date_len + 1);

    retval->desc_len = strlen(kver.desc);
    retval->desc = calloc(1, retval->desc_len + 1);
    if (!retval->desc)
        goto err_free_date;
    memcpy(retval->desc, kver.desc, retval->desc_len + 1);

    return retval;

    err_free_date:
        free(retval->date);
    err_free_name:
        free(retval->name);
    err_free_retval:
        free(retval);
    return NULL;
}


inline void
drmFreeVersion(struct _drmVersion *v) {
    if (!v)
        return;
    free(v->name);
    free(v->date);
    free(v->desc);
    free(v);
}


#endif

#endif
