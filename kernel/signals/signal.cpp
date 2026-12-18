// signal.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 22.03.26.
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

#include <scheduling/termination.h>
#include <uapi/vespera/signal.h>
#include <units/unit.h>
#include <vespera/cpu/simd.h>
#include <vespera/interrupts.h>
#include <vespera/mm/memory.h>
#include <vespera/mm/vm.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/realm/realm_types.h>
#include <vespera/signals.h>
#include <vespera/types.h>
#include <vespera_errno.h>


static constexpr u64 UNMASKABLE_SIGNALS =
    (1ULL << static_cast<u32>(Signal::SIGKILL)) | (1ULL << static_cast<u32>(Signal::SIGSTOP));

enum class DefaultAction : u8 {
    Terminate,
    TerminateCore,
    Ignore,
    Stop, // TODO
};

static DefaultAction default_action_for(Signal sig) {
    switch (sig) {
        case Signal::SIGFPE:
        case Signal::SIGILL:
        case Signal::SIGTRAP:
        case Signal::SIGSEGV:
        case Signal::SIGBUS:
        case Signal::SIGSYS:
            return DefaultAction::TerminateCore;
        case Signal::SIGHUP:
        case Signal::SIGINT:
        case Signal::SIGKILL:
        case Signal::SIGTERM:
            return DefaultAction::Terminate;
        case Signal::SIGPIPE:
        case Signal::SIGCHLD:
        case Signal::SIGWINCH:
            return DefaultAction::Ignore;
        case Signal::SIGSTOP:
        case Signal::SIGTSTP:
            return DefaultAction::Stop;
        default:
            return DefaultAction::Terminate;
    }
}

static const char* signal_name(Signal sig) {
    switch (sig) {
        case Signal::SIGHUP:
            return "hangup";
        case Signal::SIGFPE:
            return "floating point exception";
        case Signal::SIGILL:
            return "illegal instruction";
        case Signal::SIGTRAP:
            return "trace/breakpoint trap";
        case Signal::SIGSEGV:
            return "segmentation fault";
        case Signal::SIGBUS:
            return "bus error";
        case Signal::SIGKILL:
            return "killed";
        case Signal::SIGTERM:
            return "terminated";
        case Signal::SIGPIPE:
            return "broken pipe";
        case Signal::SIGCHLD:
            return "child exited";
        case Signal::SIGSTOP:
            return "stopped";
        case Signal::SIGALRM:
            return "alarm";
        case Signal::SIGVTALRM:
            return "virtual alarm";
        case Signal::SIGPROF:
            return "profiling timer";
        case Signal::SIGUSR1:
            return "user 1";
        case Signal::SIGUSR2:
            return "user 2";
        case Signal::SIGWINCH:
            return "window changed";
        case Signal::SIGSYS:
            return "bad system call";
        default:
            return "signal";
    }
}

bool is_valid_signal(i32 signum) {
    switch (static_cast<Signal>(signum)) {
        case Signal::SIGHUP:
        case Signal::SIGINT:
        case Signal::SIGFPE:
        case Signal::SIGKILL:
        case Signal::SIGSEGV:
        case Signal::SIGBUS:
        case Signal::SIGILL:
        case Signal::SIGTRAP:
        case Signal::SIGTERM:
        case Signal::SIGCHLD:
        case Signal::SIGSTOP:
        case Signal::SIGALRM:
        case Signal::SIGVTALRM:
        case Signal::SIGPROF:
        case Signal::SIGPIPE:
        case Signal::SIGUSR1:
        case Signal::SIGUSR2:
        case Signal::SIGWINCH:
        case Signal::SIGSYS:
            return true;
        default:
            return false;
    }
}

void signal_send_unit(Unit* u, Signal sig) {
    const u32 n = static_cast<u32>(sig);

    if (sig == Signal::SIGKILL) {
        kernel::scheduling::kill_current_realm(sig, "killed");
    }

    __sync_or_and_fetch(&u->signals_pending, 1ULL << n);
    if (u->state == UnitState::Blocked) {
        u->sleep_context.interrupted = true;
        u->state = UnitState::Ready;
    }
}

void signal_send_realm(Realm* r, Signal sig) {
    const u32 n = static_cast<u32>(sig);

    if (sig == Signal::SIGKILL) {
        kernel::scheduling::kill_realm(r, sig);
        return;
    }

    kernel::realm::signals::add_pending(r, n);

    Unit* u = kernel::realm::units::list_head(r);
    while (u) {
        if (!(u->signals_masked & (1ULL << n))) {
            if (u->state == UnitState::Blocked) {
                u->sleep_context.interrupted = true;
                u->state = UnitState::Ready;
            }
            break;
        }
        u = u->realm_next;
    }

    kernel::realm::signals::notify_signalfds(r, sig);
}

static constexpr uptr USER_ADDR_MIN = 0x10000ULL;
static constexpr uptr USER_ADDR_MAX = 0x0000'7FFF'FF00'0000ULL;
static constexpr u64  USER_RFLAGS_MASK = 0x0000000000240DD5ULL;

[[nodiscard]] static bool is_valid_user_buf(const uptr addr, const usize len) {
    if (addr < USER_ADDR_MIN || len == 0 || addr > USER_ADDR_MAX) {
        return false;
    }
    return len <= USER_ADDR_MAX - addr;
}

[[nodiscard]] static bool is_valid_user_addr(const u64 addr) {
    return addr <= USER_ADDR_MAX;
}

static bool signal_setup_userframe(
    Unit* u, Signal sig, const SignalAction& action,
    TrapFrame* trap, void* fault_addr, i32 si_code, u64 saved_sigmask
) {
    if (!u || !trap) {
        return false;
    }

    const bool use_siginfo = (action.flags & SA_SIGINFO) != 0;

    const uptr handler_rip = use_siginfo
                                 ? reinterpret_cast<uptr>(action.sigaction)
                                 : reinterpret_cast<uptr>(action.handler);
    if (handler_rip == 0 || !is_valid_user_addr(handler_rip)) {
        return false;
    }

    uptr usp = trap->rsp;
    if (usp < USER_ADDR_MIN + kernel::memory::PAGE_SIZE || usp > USER_ADDR_MAX) {
        return false;
    }

    // Preserve the 128-byte System V AMD64 ABI red zone below user RSP.
    usp -= 128;

    // 1. Save FPU/SSE/AVX state (64-byte aligned for XSAVE/FXSAVE).
    uptr fpu_addr = 0;
    u32 fpu_size = simd::fpu_area_size();
    if (fpu_size > simd::MAX_FPU_AREA_SIZE) {
        fpu_size = static_cast<u32>(simd::MAX_FPU_AREA_SIZE);
    }
    if (fpu_size > 0 && simd::fpu_mode() != simd::FpuMode::Disabled) {
        if (usp < USER_ADDR_MIN + fpu_size + 64) {
            return false;
        }
        usp -= fpu_size;
        usp &= ~63ULL;
        fpu_addr = usp;

        if (trap->fpu_state != nullptr) {
            if (!kernel::vm::copy_to_unit_vm(u, fpu_addr, trap->fpu_state, fpu_size)) {
                return false;
            }
        } else {
            simd::FpuState tmp_fpu{};
            simd::save_state(tmp_fpu);
            if (!kernel::vm::copy_to_unit_vm(u, fpu_addr, tmp_fpu.area, fpu_size)) {
                return false;
            }
        }
    }

    // 2. Push POSIX ucontext_t onto the user stack.
    if (usp < USER_ADDR_MIN + sizeof(UserUcontext) + 16) {
        return false;
    }
    usp -= sizeof(UserUcontext);
    usp &= ~15ULL;
    const uptr ucontext_addr = usp;

    UserUcontext uc{};
    uc.uc_flags = 0;
    uc.uc_link = nullptr;
    uc.uc_stack.ss_sp = reinterpret_cast<void*>(virt_raw(u->context.user_stack_virt_base));
    uc.uc_stack.ss_flags = 0;
    uc.uc_stack.ss_size = u->context.user_stack_size;
    uc.uc_mcontext.gregs[UREG_R8]      = static_cast<i64>(trap->r8);
    uc.uc_mcontext.gregs[UREG_R9]      = static_cast<i64>(trap->r9);
    uc.uc_mcontext.gregs[UREG_R10]     = static_cast<i64>(trap->r10);
    uc.uc_mcontext.gregs[UREG_R11]     = static_cast<i64>(trap->r11);
    uc.uc_mcontext.gregs[UREG_R12]     = static_cast<i64>(trap->r12);
    uc.uc_mcontext.gregs[UREG_R13]     = static_cast<i64>(trap->r13);
    uc.uc_mcontext.gregs[UREG_R14]     = static_cast<i64>(trap->r14);
    uc.uc_mcontext.gregs[UREG_R15]     = static_cast<i64>(trap->r15);
    uc.uc_mcontext.gregs[UREG_RDI]     = static_cast<i64>(trap->rdi);
    uc.uc_mcontext.gregs[UREG_RSI]     = static_cast<i64>(trap->rsi);
    uc.uc_mcontext.gregs[UREG_RBP]     = static_cast<i64>(trap->rbp);
    uc.uc_mcontext.gregs[UREG_RBX]     = static_cast<i64>(trap->rbx);
    uc.uc_mcontext.gregs[UREG_RDX]     = static_cast<i64>(trap->rdx);
    uc.uc_mcontext.gregs[UREG_RAX]     = static_cast<i64>(trap->rax);
    uc.uc_mcontext.gregs[UREG_RCX]     = static_cast<i64>(trap->rcx);
    uc.uc_mcontext.gregs[UREG_RSP]     = static_cast<i64>(trap->rsp);
    uc.uc_mcontext.gregs[UREG_RIP]     = static_cast<i64>(trap->rip);
    uc.uc_mcontext.gregs[UREG_EFL]     = static_cast<i64>(trap->rflags);
    uc.uc_mcontext.gregs[UREG_CSGSFS]  = static_cast<i64>(trap->cs & 0xFFFFULL);
    uc.uc_mcontext.gregs[UREG_ERR]     = static_cast<i64>(trap->error_code);
    uc.uc_mcontext.gregs[UREG_TRAPNO]  = static_cast<i64>(trap->vector);
    uc.uc_mcontext.gregs[UREG_OLDMASK] = static_cast<i64>(saved_sigmask);
    uc.uc_mcontext.gregs[UREG_CR2]     = static_cast<i64>(reinterpret_cast<uptr>(fault_addr));
    uc.uc_mcontext.fpregs              = reinterpret_cast<void*>(fpu_addr);
    uc.uc_sigmask                      = saved_sigmask;

    if (!kernel::vm::copy_to_unit_vm(u, ucontext_addr, &uc, sizeof(UserUcontext))) {
        return false;
    }

    // 3. Push siginfo_t onto the user stack.
    uptr siginfo_addr = 0;
    if (use_siginfo) {
        if (usp < USER_ADDR_MIN + sizeof(siginfo_t) + 16) {
            return false;
        }
        usp -= sizeof(siginfo_t);
        usp &= ~15ULL;
        siginfo_addr = usp;

        siginfo_t info{};
        info.si_signo = static_cast<int>(sig);
        info.si_code = si_code;
        info.si_errno = 0;
        info.si_addr = fault_addr;

        if (!kernel::vm::copy_to_unit_vm(u, siginfo_addr, &info, sizeof(siginfo_t))) {
            return false;
        }
    }

    // 4. Push SignalFrame metadata linking to any outer nested signal frame.
    if (usp < USER_ADDR_MIN + sizeof(SignalFrame) + 16) {
        return false;
    }
    usp -= sizeof(SignalFrame);
    usp &= ~15ULL;
    const uptr frame_addr = usp;

    SignalFrame frame{};
    frame.ucontext_addr   = ucontext_addr;
    frame.fpu_addr        = fpu_addr;
    frame.fpu_size        = fpu_size;
    frame.signum          = static_cast<i32>(sig);
    frame.saved_sigmask   = saved_sigmask;
    frame.prev_frame_addr = u->pending_signal_frame_addr;

    if (!kernel::vm::copy_to_unit_vm(u, frame_addr, &frame, sizeof(SignalFrame))) {
        return false;
    }

    // 5. Push signal return trampoline address. usp is 16-byte aligned before push,
    //    so handler entry sees RSP % 16 == 8 per System V AMD64 ABI.
    if (usp < USER_ADDR_MIN + sizeof(uptr)) {
        return false;
    }
    usp -= sizeof(uptr);
    const uptr trampoline = kernel::realm::SIGNAL_TRAMPOLINE_VADDR;
    if (!kernel::vm::copy_to_unit_vm(u, usp, &trampoline, sizeof(uptr))) {
        return false;
    }

    trap->rsp = usp;
    trap->rip = handler_rip;
    trap->rdi = static_cast<u64>(static_cast<i32>(sig));
    if (use_siginfo) {
        trap->rsi = siginfo_addr;
        trap->rdx = ucontext_addr;
    }
    // Clear TF (single-step), DF (SysV ABI requires DF=0 on function entry), and AC (SMAP).
    trap->rflags &= ~((1ULL << 8) | (1ULL << 10) | (1ULL << 18));

    if (trap->fpu_state != nullptr && simd::fpu_mode() != simd::FpuMode::Disabled) {
        simd::init_state(*static_cast<simd::FpuState*>(trap->fpu_state));
    }

    u->pending_signal_frame_addr = frame_addr;
    if (trap == &u->context.current_trap_frame) {
        u->context.use_iret_return = 1;
    }
    return true;
}

bool signal_deliver_sync(Unit* u, Signal sig, TrapFrame* trap, void* fault_addr, i32 si_code) {
    if (!u || !u->parent || !trap) {
        return false;
    }
    const u32 signum = static_cast<u32>(sig);
    if (signum >= 32) {
        return false;
    }

    const SignalAction* action_ptr = kernel::realm::signals::action(u->parent, signum);
    if (!action_ptr) return false;
    const SignalAction& action = *action_ptr;
    if (action.disposition != SignalAction::Disposition::Handler) {
        return false;
    }
    if ((u->signals_masked & (1ULL << signum)) != 0) {
        return false;
    }

    const u64 old_mask = u->signals_masked;
    u64 new_mask = old_mask | (action.saved_mask & ~UNMASKABLE_SIGNALS);
    if (!(action.flags & SA_NODEFER)) {
        new_mask |= (1ULL << signum);
    }
    u->signals_masked = new_mask;

    if (!signal_setup_userframe(u, sig, action, trap, fault_addr, si_code, old_mask)) {
        u->signals_masked = old_mask;
        return false;
    }
    return true;
}

void signal_dispatch(Unit* u, TrapFrame* trap) {
    if (!u || !u->parent) {
        return;
    }
    Realm* r = u->parent;

    const u64 unit_deliverable = u->signals_pending & ~u->signals_masked;
    const u64 realm_deliverable = kernel::realm::signals::pending(r) & ~u->signals_masked;
    const u64 deliverable = unit_deliverable | realm_deliverable;
    if (!deliverable) {
        return;
    }

    const u32 signum = __builtin_ctzll(deliverable);
    const auto sig = static_cast<Signal>(signum);
    const SignalAction* action_ptr = kernel::realm::signals::action(r, signum);
    if (!action_ptr) return;
    const SignalAction& action = *action_ptr;

    const bool from_realm = (realm_deliverable & (1ULL << signum)) &&
        !(unit_deliverable & (1ULL << signum));

    if (action.disposition == SignalAction::Disposition::Default ||
        action.disposition == SignalAction::Disposition::Ignore) {
        if (from_realm) {
            kernel::realm::signals::clear_pending(r, signum);
        } else {
            __sync_and_and_fetch(&u->signals_pending, ~(1ULL << signum));
        }

        if (action.disposition == SignalAction::Disposition::Default) {
            signal_default(u, sig);
        }
        return;
    }

    if (!trap) {
        return;
    }

    if (from_realm) {
        kernel::realm::signals::clear_pending(r, signum);
    } else {
        __sync_and_and_fetch(&u->signals_pending, ~(1ULL << signum));
    }

    const u64 old_mask = u->signals_masked;
    u64 new_mask = old_mask | (action.saved_mask & ~UNMASKABLE_SIGNALS);
    if (!(action.flags & SA_NODEFER)) {
        new_mask |= (1ULL << signum);
    }
    u->signals_masked = new_mask;

    if (!signal_setup_userframe(u, sig, action, trap, nullptr, 0, old_mask)) {
        u->signals_masked = old_mask;
        signal_default(u, sig);
    }
}

void signal_default(Unit* unit, Signal sig) {
    switch (default_action_for(sig)) {
        case DefaultAction::Ignore:
            return;

        case DefaultAction::Terminate:
        case DefaultAction::TerminateCore:
            kernel::scheduling::kill_current_realm(sig, signal_name(sig));
            break;

        case DefaultAction::Stop:
            // TODO: Unit pause
            break;
    }
}

i64 signal_set_action(Unit* u, const i32 signum, const sigaction* act, sigaction* oldact) {
    if (!is_valid_signal(signum)) {
        return -EINVAL;
    }
    if (!u || !u->parent) {
        return -EINVAL;
    }
    if (act && (static_cast<Signal>(signum) == Signal::SIGKILL || static_cast<Signal>(signum) == Signal::SIGSTOP)) {
        return -EINVAL;
    }

    if (act) {
        const uptr handler_addr = reinterpret_cast<uptr>(act->sa_handler);
        if (handler_addr != 0 && handler_addr != 1 && !is_valid_user_addr(handler_addr)) {
            return -EFAULT;
        }
    }

    SignalAction* action_ptr = kernel::realm::signals::action(u->parent, static_cast<u32>(signum));
    if (!action_ptr) return -EINVAL;
    SignalAction& action = *action_ptr;

    if (oldact) {
        sigaction prev{};
        if (action.disposition == SignalAction::Disposition::Default) {
            prev.sa_handler = SIG_DFL;
        } else if (action.disposition == SignalAction::Disposition::Ignore) {
            prev.sa_handler = SIG_IGN;
        } else {
            prev.sa_sigaction = action.sigaction;
        }
        prev.sa_mask = action.saved_mask;
        prev.sa_flags = static_cast<int>(action.flags);
        *oldact = prev;
    }

    if (!act) {
        return 0;
    }

    const uptr handler_addr = reinterpret_cast<uptr>(act->sa_handler);

    if (handler_addr == 0) {
        action.disposition = SignalAction::Disposition::Default;
        action.handler = nullptr;
    } else if (handler_addr == 1) {
        action.disposition = SignalAction::Disposition::Ignore;
        action.handler = nullptr;
    } else {
        action.disposition = SignalAction::Disposition::Handler;
        action.sigaction = act->sa_sigaction;
    }

    action.flags = static_cast<u32>(act->sa_flags);
    action.saved_mask = act->sa_mask;
    return 0;
}

i64 signal_restore_frame(Unit* u) {
    if (!u) {
        return -EINVAL;
    }

    TrapFrame* trap = &u->context.current_trap_frame;
    const uptr frame_addr = u->pending_signal_frame_addr;

    if (!is_valid_user_buf(frame_addr, sizeof(SignalFrame))) {
        return -EFAULT;
    }

    SignalFrame frame{};
    if (!kernel::vm::copy_from_unit_vm(u, &frame, frame_addr, sizeof(SignalFrame))) {
        return -EFAULT;
    }

    if (!is_valid_user_buf(frame.ucontext_addr, sizeof(UserUcontext))) {
        return -EFAULT;
    }

    UserUcontext uc{};
    if (!kernel::vm::copy_from_unit_vm(u, &uc, frame.ucontext_addr, sizeof(UserUcontext))) {
        return -EFAULT;
    }

    const u64 new_rip = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RIP]);
    const u64 new_rsp = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RSP]);
    if (!is_valid_user_addr(new_rip) || !is_valid_user_addr(new_rsp)) {
        signal_default(u, Signal::SIGSEGV);
        return -EFAULT;
    }

    trap->r8     = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R8]);
    trap->r9     = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R9]);
    trap->r10    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R10]);
    trap->r11    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R11]);
    trap->r12    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R12]);
    trap->r13    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R13]);
    trap->r14    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R14]);
    trap->r15    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_R15]);
    trap->rdi    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RDI]);
    trap->rsi    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RSI]);
    trap->rbp    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RBP]);
    trap->rbx    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RBX]);
    trap->rdx    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RDX]);
    trap->rax    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RAX]);
    trap->rcx    = static_cast<u64>(uc.uc_mcontext.gregs[UREG_RCX]);
    trap->rsp    = new_rsp;
    trap->rip    = new_rip;

    const u64 user_efl = static_cast<u64>(uc.uc_mcontext.gregs[UREG_EFL]);
    trap->rflags = (trap->rflags & ~USER_RFLAGS_MASK) | (user_efl & USER_RFLAGS_MASK) | 0x200ULL;

    if (frame.fpu_addr != 0 && frame.fpu_size > 0 && frame.fpu_size <= simd::MAX_FPU_AREA_SIZE &&
        is_valid_user_buf(frame.fpu_addr, frame.fpu_size)) {
        simd::init_state(u->context.fpu_ctx);
        if (kernel::vm::copy_from_unit_vm(u, u->context.fpu_ctx.area, frame.fpu_addr, frame.fpu_size)) {
            simd::sanitize_user_state(u->context.fpu_ctx);
            u->context.restore_fpu_on_exit = 1;
        }
    }

    u->signals_masked = frame.saved_sigmask & ~UNMASKABLE_SIGNALS;
    u->pending_signal_frame_addr = frame.prev_frame_addr;
    u->context.use_iret_return = 1;

    return 0;
}

i64 signal_update_mask(Unit* u, int how, const u64* new_set, u64* old_set) {
    if (!u) return -EINVAL;

    if (old_set) {
        *old_set = u->signals_masked;
    }

    if (new_set) {
        u64 mask = *new_set & ~UNMASKABLE_SIGNALS;

        switch (how) {
            case SIG_BLOCK:
                u->signals_masked |= mask;
                break;
            case SIG_UNBLOCK:
                u->signals_masked &= ~mask;
                break;
            case SIG_SETMASK:
                u->signals_masked = mask;
                break;
            default:
                return -EINVAL;
        }
    }

    return 0;
}
