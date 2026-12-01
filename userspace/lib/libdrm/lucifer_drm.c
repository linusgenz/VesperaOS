// lucifer_drm.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 02.10.26.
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
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/sysmacros.h>
#include <vespera/dev/lucifer_drm.h>

#include "limits.h"
#include "stdio.h"
#include "stdlib.h"
#include "unistd.h"
#include "xf86drm.h"
#include "sys/ioctl.h"
#include "sys/stat.h"

#ifndef LUCIFER_DRM_NODE_CANDIDATES
#define LUCIFER_DRM_NODE_CANDIDATES \
"/dev/dri/renderD128", "/dev/dri/renderD129", \
"/dev/dri/card0", "/dev/dri/card1"
#endif

#ifndef DRM_MAJOR
#define DRM_MAJOR 226
#endif

#define memclear(s) memset(&s, 0, sizeof(s))

int
drmIoctl(int fd, unsigned long request, void *arg)
{
    int ret;

    do {
        ret = ioctl(fd, request, arg);
    } while (ret == -1 && (errno == EINTR || errno == EAGAIN));
    return ret;
}

/* Zwei-Phasen-Query (size==0 -> Groesse erfragen, dann holen). */
int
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
char *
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
int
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

void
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

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
    int i;

    if (!devices)
        return;
    for (i = 0; i < count; i++)
        drmFreeDevice(&devices[i]);
}

int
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

int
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

int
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

char *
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

char *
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

int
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

struct _drmVersion *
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


void
drmFreeVersion(struct _drmVersion *v) {
    if (!v)
        return;
    free(v->name);
    free(v->date);
    free(v->desc);
    free(v);
}

int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
    struct drm_prime_handle args;
    int ret;

    memclear(args);
    args.fd = prime_fd;
    ret = drmIoctl(fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &args);
    if (ret)
        return ret;

    *handle = args.handle;
    return 0;
}

int drmDevicesEqual(drmDevicePtr a, drmDevicePtr b)
{
    if (a == NULL || b == NULL)
        return 0;

    if (a->bustype != b->bustype)
        return 0;

    switch (a->bustype) {
        case DRM_BUS_PCI:
            return memcmp(a->businfo.pci, b->businfo.pci, sizeof(drmPciBusInfo)) == 0;

        case DRM_BUS_USB:
            return memcmp(a->businfo.usb, b->businfo.usb, sizeof(drmUsbBusInfo)) == 0;

        case DRM_BUS_PLATFORM:
            return memcmp(a->businfo.platform, b->businfo.platform, sizeof(drmPlatformBusInfo)) == 0;

        case DRM_BUS_HOST1X:
            return memcmp(a->businfo.host1x, b->businfo.host1x, sizeof(drmHost1xBusInfo)) == 0;

        case DRM_BUS_FAUX:
            return memcmp(a->businfo.faux, b->businfo.faux, sizeof(drmFauxBusInfo)) == 0;

        default:
            break;
    }

    return 0;
}

static const char *drmGetDeviceName(int type)
{
    switch (type) {
        case DRM_NODE_PRIMARY:
            return DRM_DEV_NAME;
        case DRM_NODE_RENDER:
            return DRM_RENDER_DEV_NAME;
    }
    return NULL;
}

static bool drmNodeIsDRM(int maj, int min)
{
    return maj == DRM_MAJOR;

}


static char *drmGetMinorNameForFD(int fd, int type)
{
    struct stat sbuf;
    char buf[PATH_MAX + 1];
    const char *dev_name = drmGetDeviceName(type);
    unsigned int maj, min;
    int n;

    if (fstat(fd, &sbuf))
        return NULL;

    maj = major(sbuf.st_rdev);
    min = minor(sbuf.st_rdev);

    if (!drmNodeIsDRM(maj, min) || !S_ISCHR(sbuf.st_mode))
        return NULL;

    if (!dev_name)
        return NULL;

    n = snprintf(buf, sizeof(buf), dev_name, DRM_DIR_NAME, min);
    if (n == -1 || n >= sizeof(buf))
        return NULL;

    return strdup(buf);
}

char *drmGetPrimaryDeviceNameFromFd(int fd)
{
    return drmGetMinorNameForFD(fd, DRM_NODE_PRIMARY);
}

int drmCommandWriteRead(int fd, unsigned long drmCommandIndex,
                                   void *data, unsigned long size)
{
    unsigned long request;

    request = DRM_IOC( DRM_IOC_READ|DRM_IOC_WRITE, DRM_IOCTL_BASE,
        DRM_COMMAND_BASE + drmCommandIndex, size);

    if (drmIoctl(fd, request, data))
        return -errno;
    return 0;
}

int drmCommandWrite(int fd, unsigned long drmCommandIndex,
                               void *data, unsigned long size)
{
    unsigned long request;

    request = DRM_IOC( DRM_IOC_WRITE, DRM_IOCTL_BASE,
        DRM_COMMAND_BASE + drmCommandIndex, size);

    if (drmIoctl(fd, request, data)) {
        return -errno;
    }
    return 0;
}