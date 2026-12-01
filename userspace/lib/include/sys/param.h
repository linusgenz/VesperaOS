// param.h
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

#ifndef _SYS_PARAM_H
#define _SYS_PARAM_H

#include <limits.h>
#include <sys/types.h>

#ifndef MAXPATHLEN
# define MAXPATHLEN PATH_MAX
#endif

#define DEV_BSIZE 512

#ifndef MIN
# define MIN(a,b) (((a)<(b))?(a):(b))
#endif
#ifndef MAX
# define MAX(a,b) (((a)>(b))?(a):(b))
#endif

#define setbit(a,i) ((a)[(i)/8] |= 1<<((i)%8))
#define clrbit(a,i) ((a)[(i)/8] &= ~(1<<((i)%8)))
#define isset(a,i)  ((a)[(i)/8] & (1<<((i)%8)))
#define isclr(a,i)  (((a)[(i)/8] & (1<<((i)%8))) == 0)

#endif /* _SYS_PARAM_H */
