// sigsetjmp.c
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

#include <setjmp.h>
#include <signal.h>
#include <stddef.h>

_Static_assert(sizeof(jmp_buf) == 64, "jmp_buf size mismatch with setjmp.asm");

void __sigsetjmp_save_mask(sigjmp_buf env) {
    sigprocmask(SIG_SETMASK, NULL, &env[0].sigmask);
}

_Noreturn void siglongjmp(sigjmp_buf env, int val) {
    if (env[0].savemask) {
        sigprocmask(SIG_SETMASK, &env[0].sigmask, NULL);
    }
    longjmp(env[0].jb, val);
}
