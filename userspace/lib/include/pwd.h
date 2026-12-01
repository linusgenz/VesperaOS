// pwd.h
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

#ifndef _PWD_H
#define _PWD_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct passwd {
    char* pw_name;    ///< User login name
    char* pw_passwd;  ///< Password placeholder (usually "x")
    uid_t pw_uid;     ///< User ID
    gid_t pw_gid;     ///< Primary group ID
    char* pw_gecos;   ///< User information / full name
    char* pw_dir;     ///< Home directory
    char* pw_shell;   ///< Login shell
};

struct passwd* getpwuid(uid_t uid);
struct passwd* getpwnam(const char* name);

int getpwuid_r(uid_t uid, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result);
int getpwnam_r(const char* name, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result);

void setpwent(void);
struct passwd* getpwent(void);
void endpwent(void);

#ifdef __cplusplus
}
#endif

#endif //_PWD_H
