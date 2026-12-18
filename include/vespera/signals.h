// signals.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 18.03.26.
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
#ifndef VESPERAOS_SIGNALS_H
#define VESPERAOS_SIGNALS_H

#include <vespera/types.h>

#include "uapi/vespera/signal.h"

struct sigaction;
struct TrapFrame;
class Unit;
struct Realm;

enum class Signal : u32 {
    SIGHUP = 1,
    SIGINT = 2,
    SIGILL = 4,
    SIGTRAP = 5,
    SIGBUS = 7,
    SIGFPE = 8,
    SIGKILL = 9,
    SIGSEGV = 11,
    SIGPIPE = 13,
    SIGALRM = 14,
    SIGTERM = 15,
    SIGCHLD = 17,
    SIGCONT = 18,
    SIGSTOP = 19,
    SIGTSTP = 20,
    SIGUSR1 = 10,
    SIGUSR2 = 12,
    SIGTTOU = 22,
    SIGTTIN = 21,
    SIGVTALRM = 26,
    SIGPROF = 27,
    SIGWINCH = 28,
    SIGSYS  = 31,
};

struct SignalFrame {
    u64 ucontext_addr;
    u64 fpu_addr;
    u32 fpu_size;
    i32 signum;
    u64 saved_sigmask;
    u64 prev_frame_addr;
};

struct UserStackT {
    void* ss_sp;
    int   ss_flags;
    usize ss_size;
};

static constexpr usize USER_NGREG = 23;

enum UserGregIndex : usize {
    UREG_R8 = 0,
    UREG_R9,
    UREG_R10,
    UREG_R11,
    UREG_R12,
    UREG_R13,
    UREG_R14,
    UREG_R15,
    UREG_RDI,
    UREG_RSI,
    UREG_RBP,
    UREG_RBX,
    UREG_RDX,
    UREG_RAX,
    UREG_RCX,
    UREG_RSP,
    UREG_RIP,
    UREG_EFL,
    UREG_CSGSFS,
    UREG_ERR,
    UREG_TRAPNO,
    UREG_OLDMASK,
    UREG_CR2
};

struct UserMcontext {
    i64   gregs[USER_NGREG];
    void* fpregs;
    u64   __reserved1[8];
};

struct UserUcontext {
    u64           uc_flags;
    UserUcontext* uc_link;
    UserStackT    uc_stack;
    UserMcontext  uc_mcontext;
    sigset_t      uc_sigmask;
};

static_assert(sizeof(UserStackT) == 24);
static_assert(sizeof(UserMcontext) == 256);
static_assert(sizeof(UserUcontext) == 304);

#ifndef SEGV_MAPERR
#define SEGV_MAPERR 1
#endif
#ifndef SEGV_ACCERR
#define SEGV_ACCERR 2
#endif
#ifndef FPE_INTDIV
#define FPE_INTDIV 1
#endif
#ifndef FPE_INTOVF
#define FPE_INTOVF 2
#endif
#ifndef FPE_FLTDIV
#define FPE_FLTDIV 3
#endif
#ifndef FPE_FLTOVF
#define FPE_FLTOVF 4
#endif
#ifndef FPE_FLTUND
#define FPE_FLTUND 5
#endif
#ifndef FPE_FLTRES
#define FPE_FLTRES 6
#endif
#ifndef FPE_FLTINV
#define FPE_FLTINV 7
#endif
#ifndef ILL_ILLOPC
#define ILL_ILLOPC 1
#endif
#ifndef BUS_ADRALN
#define BUS_ADRALN 1
#endif
#ifndef BUS_ADRERR
#define BUS_ADRERR 2
#endif
#ifndef TRAP_BRKPT
#define TRAP_BRKPT 1
#endif
#ifndef TRAP_TRACE
#define TRAP_TRACE 2
#endif

struct SignalAction {
    enum class Disposition : u8 { Default, Ignore, Handler } disposition;
    union {
        void (*handler)(int);
        void (*sigaction)(int, siginfo_t*, void*);
    };
    u32 flags;
    u64 saved_mask;
};

bool is_valid_signal(i32 signum);
void signal_send_realm(Realm* r, Signal sig);
void signal_send_unit(Unit* u, Signal sig);
void signal_dispatch(Unit* u, TrapFrame* trap);
bool signal_deliver_sync(Unit* u, Signal sig, TrapFrame* trap, void* fault_addr, i32 si_code);
void signal_default(Unit* unit, Signal sig);

i64 signal_update_mask(Unit* u, int how, const u64* new_set, u64* old_set);

/**
 * @brief Installs or queries a signal action for the unit's realm (process-wide).
 *
 * Validates @p signum, rejects SIGKILL, optionally returns the previous action
 * in @p oldact, and updates the realm's signal_actions table from @p act.
 *
 * @return 0 on success, negative errno on failure.
 */
[[nodiscard]] i64 signal_set_action(Unit* u, i32 signum, const sigaction* act, sigaction* oldact = nullptr);

/**
 * @brief Restores the pre-signal register state (including handler modifications
 *        to ucontext_t and FPU/SSE state) after a handler returns via sigreturn.
 *
 * @return 0 on success (restored context resumes via iretq).
 * @return -EINVAL if the unit has no current trap frame.
 * @return -EFAULT if the frame address is invalid.
 */
[[nodiscard]] i64 signal_restore_frame(Unit* u);

#endif  // VESPERAOS_SIGNALS_H
