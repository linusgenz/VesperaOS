// sysexits.h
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

#ifndef _SYSEXITS_H
#define _SYSEXITS_H

#define EX_OK            0    /* successful termination */

#define EX__BASE        64    /* base value for error messages */

#define EX_USAGE        64    /* command line usage error */
#define EX_DATAERR      65    /* data format error */
#define EX_NOINPUT      66    /* cannot open input */
#define EX_NOUSER       67    /* addressee unknown */
#define EX_NOHOST       68    /* host name unknown */
#define EX_UNAVAILABLE  69    /* service unavailable */
#define EX_SOFTWARE     70    /* internal software error */
#define EX_OSERR        71    /* system error (e.g., can't fork) */
#define EX_OSFILE       72    /* critical OS file missing */
#define EX_CANTCREAT    73    /* can't create (user) output file */
#define EX_IOERR        74    /* input/output error */
#define EX_TEMPFAIL     75    /* temp failure; user is invited to retry */
#define EX_PROTOCOL     76    /* remote error in protocol */
#define EX_NOPERM       77    /* permission denied */
#define EX_CONFIG       78    /* configuration error */

#define EX__MAX         78    /* maximum listed value */

#endif //_SYSEXITS_H
