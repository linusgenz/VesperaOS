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

#include <klib/string.h>
#include <scheduling/termination.h>
#include <uapi/vespera/signal.h>
#include <units/unit.h>
#include <vespera/interrupts.h>
#include <vespera/mm/vm.h>
#include <vespera/realm/realm_types.h>
#include <vespera/signals.h>
#include <vespera/types.h>
#include <vespera_errno.h>

#include "realm/realm.h"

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
        case Signal::SIGSEGV:
        case Signal::SIGBUS:
        case Signal::SIGSYS:
            return DefaultAction::TerminateCore;
        case Signal::SIGINT:
        case Signal::SIGKILL:
        case Signal::SIGTERM:
            return DefaultAction::Terminate;
        case Signal::SIGPIPE:
        case Signal::SIGCHLD:
            return DefaultAction::Ignore;
        default:
            return DefaultAction::Terminate;
    }
}

static const char* signal_name(Signal sig) {
    switch (sig) {
        case Signal::SIGFPE:
            return "floating point exception";
        case Signal::SIGILL:
            return "illegal instruction";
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
        case Signal::SIGALRM:
            return "alarm";
        case Signal::SIGUSR1:
            return "user 1";
        case Signal::SIGUSR2:
            return "user 2";
        case Signal::SIGSYS:
            return "bad system call";
        default:
            return "signal";
    }
}

bool is_valid_signal(i32 signum) {
    switch (static_cast<Signal>(signum)) {
        case Signal::SIGINT:
        case Signal::SIGFPE:
        case Signal::SIGKILL:
        case Signal::SIGSEGV:
        case Signal::SIGBUS:
        case Signal::SIGILL:
        case Signal::SIGTERM:
        case Signal::SIGCHLD:
        case Signal::SIGALRM:
        case Signal::SIGPIPE:
        case Signal::SIGUSR1:
        case Signal::SIGUSR2:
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

    __sync_or_and_fetch(&r->signals_pending, 1ULL << n);

    Unit* u = r->unit_list;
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

    r->signalfd_list.for_each([&](Signalfd* sfd) {
        sfd->notify(sig);
    });
}

void signal_setup_userframe(
    Unit* u, Signal sig, const SignalAction& action,
    TrapFrame* trap, void* fault_addr
) {
    const uptr stack_virt_base = virt_raw(u->context.user_stack_virt_base);
    const uptr stack_virt_top = stack_virt_base + u->context.user_stack_size;
    const bool use_siginfo = action.flags & SA_SIGINFO;

    uptr usp = trap->rsp;
    if (usp < stack_virt_base || usp > stack_virt_top) {
        return;
    }

    usp -= sizeof(SignalFrame);
    usp &= ~0xFULL;
    if (usp < stack_virt_base) return;
    const uptr frame_addr = usp;

    SignalFrame frame{};
    frame.rax = trap->rax;
    frame.rbx = trap->rbx;
    frame.rcx = trap->rcx;
    frame.rdx = trap->rdx;
    frame.rbp = trap->rbp;
    frame.rsi = trap->rsi;
    frame.rdi = trap->rdi;
    frame.r8 = trap->r8;
    frame.r9 = trap->r9;
    frame.r10 = trap->r10;
    frame.r11 = trap->r11;
    frame.r12 = trap->r12;
    frame.r13 = trap->r13;
    frame.r14 = trap->r14;
    frame.r15 = trap->r15;
    frame.rip = trap->rip;
    frame.rsp = trap->rsp;
    frame.rflags = trap->rflags;
    frame.signum = static_cast<i32>(sig);
    frame.was_deferred = !(action.flags & SA_NODEFER) ? 1u : 0u;

    if (!kernel::vm::copy_to_unit_vm(u, frame_addr, &frame, sizeof(SignalFrame))) {
        return;
    }

    uptr siginfo_addr = 0;
    if (use_siginfo) {
        usp -= sizeof(siginfo_t);
        usp &= ~0xFULL;
        if (usp < stack_virt_base) return;
        siginfo_addr = usp;

        siginfo_t info{};
        info.si_signo = static_cast<int>(sig);
        info.si_code = 0;
        info.si_errno = 0;
        info.si_addr = fault_addr;

        if (!kernel::vm::copy_to_unit_vm(u, siginfo_addr, &info, sizeof(siginfo_t))) {
            return;
        }
    }

    usp -= sizeof(uptr);
    if (usp < stack_virt_base) {
        return;
    }
    const uptr trampoline = kernel::realm::SIGNAL_TRAMPOLINE_VADDR;
    if (!kernel::vm::copy_to_unit_vm(u, usp, &trampoline, sizeof(uptr))) {
        return;
    }

    trap->rsp = usp;
    trap->rip = use_siginfo
                    ? reinterpret_cast<uptr>(action.sigaction)
                    : reinterpret_cast<uptr>(action.handler);
    trap->rdi = static_cast<u64>(static_cast<i32>(sig));
    if (use_siginfo) {
        trap->rsi = siginfo_addr;
        trap->rdx = 0;
    }
    trap->rflags &= ~(1ULL << 8);

    u->pending_signal_frame_addr = frame_addr;
}

void signal_dispatch(Unit* u, TrapFrame* trap) {
    Realm* r = u->parent;

    const u64 unit_deliverable = u->signals_pending & ~u->signals_masked;
    const u64 realm_deliverable = r->signals_pending & ~u->signals_masked;
    const u64 deliverable = unit_deliverable | realm_deliverable;
    if (!deliverable) return;

    const u32 signum = __builtin_ctzll(deliverable);
    const auto sig = static_cast<Signal>(signum);
    const SignalAction& action = u->signal_actions[signum];

    const bool from_realm = (realm_deliverable & (1ULL << signum)) &&
        !(unit_deliverable & (1ULL << signum));

    if (action.disposition == SignalAction::Disposition::Default ||
        action.disposition == SignalAction::Disposition::Ignore) {
        if (from_realm) __sync_and_and_fetch(&r->signals_pending, ~(1ULL << signum));
        else __sync_and_and_fetch(&u->signals_pending, ~(1ULL << signum));

        if (action.disposition == SignalAction::Disposition::Default) signal_default(u, sig);
        return;
    }

    if (!trap) return;

    if (from_realm) __sync_and_and_fetch(&r->signals_pending, ~(1ULL << signum));
    else __sync_and_and_fetch(&u->signals_pending, ~(1ULL << signum));

    if (!(action.flags & SA_NODEFER)) {
        u->signals_masked |= (1ULL << signum);
    }

    signal_setup_userframe(u, sig, action, trap, /* fault_addr */ nullptr);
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

i64 signal_set_action(Unit* u, const i32 signum, const sigaction* act) {
    if (!is_valid_signal(signum)) return -EINVAL;
    if (!act) return -EINVAL;
    if (static_cast<Signal>(signum) == Signal::SIGKILL) return -EINVAL;
    if (!u) return -EINVAL;

    SignalAction& action = u->signal_actions[signum];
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

    action.flags = act->sa_flags;
    u->signals_masked |= act->sa_mask;
    return 0;
}

i64 signal_restore_frame(Unit* u) {
    if (!u) return -EINVAL;

    TrapFrame* trap = &u->context.current_trap_frame;
    const uptr frame_addr = u->pending_signal_frame_addr;
    const uptr stack_virt_base = virt_raw(u->context.user_stack_virt_base);

    if (frame_addr < stack_virt_base ||
        frame_addr + sizeof(SignalFrame) > stack_virt_base + u->context.user_stack_size) {
        return -EFAULT;
    }

    SignalFrame frame{};
    if (!kernel::vm::copy_from_unit_vm(u, &frame, frame_addr, sizeof(SignalFrame))) {
        return -EFAULT;
    }

    trap->rax = frame.rax;
    trap->rbx = frame.rbx;
    trap->rcx = frame.rcx;
    trap->rdx = frame.rdx;
    trap->rbp = frame.rbp;
    trap->rsi = frame.rsi;
    trap->rdi = frame.rdi;
    trap->r8 = frame.r8;
    trap->r9 = frame.r9;
    trap->r10 = frame.r10;
    trap->r11 = frame.r11;
    trap->r12 = frame.r12;
    trap->r13 = frame.r13;
    trap->r14 = frame.r14;
    trap->r15 = frame.r15;
    trap->rip = frame.rip;
    trap->rsp = frame.rsp;
    trap->rflags = frame.rflags;

    if (frame.was_deferred) {
        u->signals_masked &= ~(1ULL << static_cast<u32>(frame.signum));
    }

    return -EINTR;
}

i64 signal_update_mask(Unit* u, int how, const u64* new_set, u64* old_set) {
    if (!u) return -EINVAL;

    if (old_set) {
        *old_set = u->signals_masked;
    }

    if (new_set) {
        u64 mask = *new_set & ~(1ULL << static_cast<u32>(Signal::SIGKILL));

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
