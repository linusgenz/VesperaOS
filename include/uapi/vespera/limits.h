// limits.h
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

#ifndef VESPERAOS_UAPI_LIMITS_H
#define VESPERAOS_UAPI_LIMITS_H

/** Maximum length of a single filename component (excluding NUL terminator). */
#ifndef NAME_MAX
#define NAME_MAX 255
#endif

/** Maximum length of a full path (including NUL terminator). */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/** Buffer size for a single filename component (NAME_MAX + NUL terminator). */
#define VFS_NAME_BUF_SIZE (NAME_MAX + 1)

/** Maximum number of path components in a single path traversal. */
#define VFS_MAX_PATH_COMPONENTS 64

/** Maximum length of a mount point path (including NUL terminator). */
#define VFS_MOUNT_PATH_MAX 256

/** Maximum total bytes of argv + envp string data passed to sys_spawn. */
#ifndef ARG_MAX
#define ARG_MAX (128 * 1024)
#endif

/** Maximum number of arguments in argv (excluding terminating NULL). */
#define EXEC_MAX_ARGS 512

/** Maximum number of environment variables in envp (excluding terminating NULL). */
#define EXEC_MAX_ENVP 512

/** Maximum length of a single argv/envp string (including NUL terminator). */
#define EXEC_MAX_ARG_STRLEN (32 * 1024)

#endif  // VESPERAOS_UAPI_LIMITS_H
