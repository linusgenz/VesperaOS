#ifndef _VESPLIB_SYS_STATVFS_H
#define _VESPLIB_SYS_STATVFS_H

#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct statvfs {
    unsigned long f_bsize;
    unsigned long f_frsize;
    fsblkcnt_t    f_blocks;
    fsblkcnt_t    f_bfree;
    fsblkcnt_t    f_bavail;
    fsfilcnt_t    f_files;
    fsfilcnt_t    f_ffree;
    fsfilcnt_t    f_favail;
    unsigned long f_fsid;
    unsigned long f_flag;
    unsigned long f_namemax;
};

#define ST_RDONLY 1
#define ST_NOSUID 2

int statvfs(const char *__restrict__ path, struct statvfs *__restrict__ buf);
int fstatvfs(int fd, struct statvfs *buf);

#define statvfs64  statvfs
#define fstatvfs64 fstatvfs

#ifdef __cplusplus
}
#endif

#endif /* _VESPLIB_SYS_STATVFS_H */
