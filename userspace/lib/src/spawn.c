// spawn.c
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 06.12.26.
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

#include <spawn.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sysstd.h>
#include <vespera/handles.h>
#include <vespera/spawn.h>

#include "internal/fd_table.h"

enum __posix_spawn_action_type {
    SPAWN_ACTION_OPEN,
    SPAWN_ACTION_CLOSE,
    SPAWN_ACTION_DUP2,
};

struct __posix_spawn_file_action {
    enum __posix_spawn_action_type type;
    int fd;
    union {
        struct {
            char* path;
            int oflag;
            mode_t mode;
        } open_action;
        struct {
            int newfd;
        } dup2_action;
    } u;
};

static int file_actions_reserve(posix_spawn_file_actions_t* fa) {
    if (fa->__used < fa->__allocated) {
        return 0;
    }

    int new_cap = (fa->__allocated == 0) ? 8 : (fa->__allocated * 2);
    struct __posix_spawn_file_action* next = realloc(
        fa->__actions,
        (size_t)new_cap * sizeof(struct __posix_spawn_file_action)
    );
    if (!next) {
        return ENOMEM;
    }

    fa->__actions = next;
    fa->__allocated = new_cap;
    return 0;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t* file_actions) {
    if (!file_actions) {
        return EINVAL;
    }
    file_actions->__allocated = 0;
    file_actions->__used = 0;
    file_actions->__actions = NULL;
    return 0;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* file_actions) {
    if (!file_actions) {
        return EINVAL;
    }
    for (int i = 0; i < file_actions->__used; ++i) {
        if (file_actions->__actions[i].type == SPAWN_ACTION_OPEN) {
            free(file_actions->__actions[i].u.open_action.path);
        }
    }
    free(file_actions->__actions);
    file_actions->__actions = NULL;
    file_actions->__allocated = 0;
    file_actions->__used = 0;
    return 0;
}

int posix_spawn_file_actions_addopen(
    posix_spawn_file_actions_t* restrict file_actions,
    int fildes,
    const char* restrict path,
    int oflag,
    mode_t mode
) {
    if (!file_actions || !path) {
        return EINVAL;
    }
    if (fildes < 0) {
        return EBADF;
    }

    int err = file_actions_reserve(file_actions);
    if (err != 0) {
        return err;
    }

    size_t len = strlen(path) + 1;
    char* path_copy = malloc(len);
    if (!path_copy) {
        return ENOMEM;
    }
    memcpy(path_copy, path, len);

    struct __posix_spawn_file_action* act = &file_actions->__actions[file_actions->__used++];
    act->type = SPAWN_ACTION_OPEN;
    act->fd = fildes;
    act->u.open_action.path = path_copy;
    act->u.open_action.oflag = oflag;
    act->u.open_action.mode = mode;
    return 0;
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* file_actions, int fildes) {
    if (!file_actions) {
        return EINVAL;
    }
    if (fildes < 0) {
        return EBADF;
    }

    int err = file_actions_reserve(file_actions);
    if (err != 0) {
        return err;
    }

    struct __posix_spawn_file_action* act = &file_actions->__actions[file_actions->__used++];
    act->type = SPAWN_ACTION_CLOSE;
    act->fd = fildes;
    return 0;
}

int posix_spawn_file_actions_adddup2(
    posix_spawn_file_actions_t* file_actions,
    int fildes,
    int newfildes
) {
    if (!file_actions) {
        return EINVAL;
    }
    if (fildes < 0 || newfildes < 0) {
        return EBADF;
    }

    int err = file_actions_reserve(file_actions);
    if (err != 0) {
        return err;
    }

    struct __posix_spawn_file_action* act = &file_actions->__actions[file_actions->__used++];
    act->type = SPAWN_ACTION_DUP2;
    act->fd = fildes;
    act->u.dup2_action.newfd = newfildes;
    return 0;
}

int posix_spawnattr_init(posix_spawnattr_t* attr) {
    if (!attr) {
        return EINVAL;
    }
    memset(attr, 0, sizeof(*attr));
    return 0;
}

int posix_spawnattr_destroy(posix_spawnattr_t* attr) {
    if (!attr) {
        return EINVAL;
    }
    return 0;
}

int posix_spawnattr_getflags(const posix_spawnattr_t* restrict attr, short* restrict flags) {
    if (!attr || !flags) {
        return EINVAL;
    }
    *flags = attr->__flags;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t* attr, short flags) {
    if (!attr) {
        return EINVAL;
    }
    attr->__flags = flags;
    return 0;
}

int posix_spawnattr_getpgroup(const posix_spawnattr_t* restrict attr, pid_t* restrict pgroup) {
    if (!attr || !pgroup) {
        return EINVAL;
    }
    *pgroup = attr->__pgrp;
    return 0;
}

int posix_spawnattr_setpgroup(posix_spawnattr_t* attr, pid_t pgroup) {
    if (!attr) {
        return EINVAL;
    }
    attr->__pgrp = pgroup;
    return 0;
}

int posix_spawnattr_getsigdefault(
    const posix_spawnattr_t* restrict attr,
    sigset_t* restrict sigdefault
) {
    if (!attr || !sigdefault) {
        return EINVAL;
    }
    *sigdefault = attr->__sd;
    return 0;
}

int posix_spawnattr_setsigdefault(
    posix_spawnattr_t* restrict attr,
    const sigset_t* restrict sigdefault
) {
    if (!attr || !sigdefault) {
        return EINVAL;
    }
    attr->__sd = *sigdefault;
    return 0;
}

int posix_spawnattr_getsigmask(
    const posix_spawnattr_t* restrict attr,
    sigset_t* restrict sigmask
) {
    if (!attr || !sigmask) {
        return EINVAL;
    }
    *sigmask = attr->__ss;
    return 0;
}

int posix_spawnattr_setsigmask(
    posix_spawnattr_t* restrict attr,
    const sigset_t* restrict sigmask
) {
    if (!attr || !sigmask) {
        return EINVAL;
    }
    attr->__ss = *sigmask;
    return 0;
}

static int is_default_stdio_handle(int fd, FILE_HANDLE h) {
    if (fd == 0 && h == HANDLE_STDIN) return 1;
    if (fd == 1 && h == HANDLE_STDOUT) return 1;
    if (fd == 2 && h == HANDLE_STDERR) return 1;
    return 0;
}

static int record_temp_handle(
    uint64_t** temp_handles,
    size_t* temp_count,
    size_t* temp_cap,
    uint64_t handle
) {
    if (*temp_count >= *temp_cap) {
        size_t new_cap = (*temp_cap == 0) ? 8 : (*temp_cap * 2);
        uint64_t* next = realloc(*temp_handles, new_cap * sizeof(uint64_t));
        if (!next) {
            return ENOMEM;
        }
        *temp_handles = next;
        *temp_cap = new_cap;
    }
    (*temp_handles)[(*temp_count)++] = handle;
    return 0;
}

static void close_temp_handles(uint64_t* temp_handles, size_t temp_count) {
    for (size_t i = 0; i < temp_count; ++i) {
        sys_close(temp_handles[i], 0, 0, 0, 0, 0);
    }
    free(temp_handles);
}

int posix_spawn(
    pid_t* restrict pid,
    const char* restrict path,
    const posix_spawn_file_actions_t* file_actions,
    const posix_spawnattr_t* restrict attrp,
    char* const* restrict argv,
    char* const* restrict envp
) {
    if (!path || !*path) {
        return EINVAL;
    }

    uint64_t stdio_handles[3] = {0, 0, 0};
    uint8_t stdio_overridden[3] = {0, 0, 0};

    // Propagate any parent stdio descriptors that were redirected via dup2().
    for (int fd = 0; fd < 3; ++fd) {
        FILE_HANDLE h = fd_table_get(fd);
        if (h != INVALID_HANDLE && !is_default_stdio_handle(fd, h)) {
            stdio_handles[fd] = (uint64_t)h;
            stdio_overridden[fd] = 1;
        }
    }

    uint64_t* temp_handles = NULL;
    size_t temp_count = 0;
    size_t temp_cap = 0;

    if (file_actions && file_actions->__used > 0) {
        for (int i = 0; i < file_actions->__used; ++i) {
            const struct __posix_spawn_file_action* act = &file_actions->__actions[i];

            switch (act->type) {
                case SPAWN_ACTION_OPEN: {
                    int64_t hret = sys_open(
                        (uint64_t)(uintptr_t)act->u.open_action.path,
                        (uint64_t)act->u.open_action.oflag,
                        (uint64_t)act->u.open_action.mode,
                        0, 0, 0
                    );
                    if (IS_ERR(hret)) {
                        close_temp_handles(temp_handles, temp_count);
                        return GET_ERR(hret);
                    }

                    uint64_t handle = (uint64_t)hret;
                    int rec_err = record_temp_handle(&temp_handles, &temp_count, &temp_cap, handle);
                    if (rec_err != 0) {
                        sys_close(handle, 0, 0, 0, 0, 0);
                        close_temp_handles(temp_handles, temp_count);
                        return rec_err;
                    }

                    if (act->fd >= 0 && act->fd <= 2) {
                        stdio_handles[act->fd] = handle;
                        stdio_overridden[act->fd] = 1;
                    }
                    break;
                }

                case SPAWN_ACTION_DUP2: {
                    int src_fd = act->fd;
                    int dst_fd = act->u.dup2_action.newfd;
                    uint64_t src_handle = 0;

                    if (src_fd >= 0 && src_fd <= 2 && stdio_overridden[src_fd]) {
                        src_handle = stdio_handles[src_fd];
                    } else {
                        FILE_HANDLE h = fd_table_get(src_fd);
                        if (h == INVALID_HANDLE) {
                            close_temp_handles(temp_handles, temp_count);
                            return EBADF;
                        }
                        src_handle = is_default_stdio_handle(src_fd, h) ? 0ULL : (uint64_t)h;
                    }

                    if (dst_fd >= 0 && dst_fd <= 2) {
                        stdio_handles[dst_fd] = src_handle;
                        stdio_overridden[dst_fd] = 1;
                    }
                    break;
                }

                case SPAWN_ACTION_CLOSE: {
                    if (act->fd >= 0 && act->fd <= 2) {
                        int null_flags = (act->fd == 0) ? O_RDONLY : O_WRONLY;
                        int64_t hret = sys_open(
                            (uint64_t)(uintptr_t)"/dev/null",
                            (uint64_t)null_flags,
                            0, 0, 0, 0
                        );
                        if (!IS_ERR(hret)) {
                            uint64_t handle = (uint64_t)hret;
                            int rec_err = record_temp_handle(&temp_handles, &temp_count, &temp_cap, handle);
                            if (rec_err != 0) {
                                sys_close(handle, 0, 0, 0, 0, 0);
                                close_temp_handles(temp_handles, temp_count);
                                return rec_err;
                            }
                            stdio_handles[act->fd] = handle;
                            stdio_overridden[act->fd] = 1;
                        }
                    }
                    break;
                }
            }
        }
    }

    spawn_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stdin_handle  = stdio_handles[0];
    cfg.stdout_handle = stdio_handles[1];
    cfg.stderr_handle = stdio_handles[2];

    if (attrp && (attrp->__flags & POSIX_SPAWN_SETSID)) {
        cfg.bg_realm = 1;
    }

    int use_cfg = (cfg.stdin_handle != 0 || cfg.stdout_handle != 0 ||
                   cfg.stderr_handle != 0 || cfg.bg_realm != 0);

    int64_t ret = sys_spawn(
        (uint64_t)(uintptr_t)path,
        (uint64_t)(uintptr_t)argv,
        (uint64_t)(uintptr_t)envp,
        (uint64_t)(uintptr_t)(use_cfg ? &cfg : NULL),
        0,
        0
    );

    close_temp_handles(temp_handles, temp_count);

    if (ret < 0) {
        return (int)(-ret);
    }

    if (pid) {
        *pid = (pid_t)ret;
    }
    return 0;
}

int posix_spawnp(
    pid_t* restrict pid,
    const char* restrict file,
    const posix_spawn_file_actions_t* file_actions,
    const posix_spawnattr_t* restrict attrp,
    char* const* restrict argv,
    char* const* restrict envp
) {
    if (!file || !*file) {
        return ENOENT;
    }

    if (strchr(file, '/') != NULL) {
        return posix_spawn(pid, file, file_actions, attrp, argv, envp);
    }

    const char* path_env = getenv("PATH");
    if (!path_env || !*path_env) {
        path_env = "/bin:/usr/bin";
    }

    size_t file_len = strlen(file);
    char candidate[PATH_MAX];
    int last_err = ENOENT;

    const char* p = path_env;
    while (1) {
        const char* colon = strchr(p, ':');
        size_t dir_len = colon ? (size_t)(colon - p) : strlen(p);

        size_t total_len = (dir_len == 0 ? 1 : dir_len) + 1 + file_len;
        if (total_len < sizeof(candidate)) {
            if (dir_len == 0) {
                candidate[0] = '.';
                dir_len = 1;
            } else {
                memcpy(candidate, p, dir_len);
            }
            candidate[dir_len] = '/';
            memcpy(candidate + dir_len + 1, file, file_len + 1);

            int err = posix_spawn(pid, candidate, file_actions, attrp, argv, envp);
            if (err == 0) {
                return 0;
            }
            if (err != ENOENT && err != ENOTDIR) {
                last_err = err;
            }
        }

        if (!colon) {
            break;
        }
        p = colon + 1;
    }

    return last_err;
}
