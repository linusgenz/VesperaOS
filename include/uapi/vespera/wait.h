// wait.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 24.06.26.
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
#ifndef VESPERAOS_UAPI_WAIT_H
#define VESPERAOS_UAPI_WAIT_H

#define WNOHANG    0x00000001  /* Return immediately if no child has exited */
#define WUNTRACED  0x00000002  /* Also return if a child has stopped        */
#define WSTOPPED   WUNTRACED
#define WEXITED    0x00000004  /* Wait for exited children                  */
#define WCONTINUED 0x00000008  /* Also return if a stopped child continued  */
#define WNOWAIT    0x01000000  /* Don't reap; keep child in waitable state  */

#endif //VESPERAOS_UAPI_WAIT_H
