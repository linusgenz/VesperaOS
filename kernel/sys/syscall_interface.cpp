// syscall_interface.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 01.08.25.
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

#include "syscall_interface.h"

#include <vespera_errno.h>
#include <arch/x86_64/cpu/msr.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/debug/profiler.h>
#include <vespera/log.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>
#include <vespera/sched/sched_hooks.h>
#include <vespera/sys/syscall_numbers.h>
#include <vespera/time.h>
#include <units/unit.h>

constexpr int MAX_SYSCALLS = 512;
static syscalls::internal::syscall_fn_t syscall_table[MAX_SYSCALLS];

void install_syscalls() {
    for (auto& i : syscall_table) {
        i = nullptr;
    }

    syscall_table[SYSCALL_READ] = syscalls::internal::sys_read;
    syscall_table[SYSCALL_WRITE] = syscalls::internal::sys_write;
    syscall_table[SYSCALL_EXIT] = syscalls::internal::sys_exit;
    syscall_table[SYSCALL_CLOSE] = syscalls::internal::sys_close;
    syscall_table[SYSCALL_OPEN] = syscalls::internal::sys_open;
    syscall_table[SYSCALL_CREATE] = syscalls::internal::sys_create;
    syscall_table[SYSCALL_RENAME] = syscalls::internal::sys_rename;
    syscall_table[SYSCALL_MKDIR] = syscalls::internal::sys_mkdir;
    syscall_table[SYSCALL_RMDIR] = syscalls::internal::sys_rmdir;
    syscall_table[SYSCALL_UNLINK] = syscalls::internal::sys_unlink;
    syscall_table[SYSCALL_REBOOT] = syscalls::internal::sys_reboot;
    syscall_table[SYSCALL_NANOSLEEP] = syscalls::internal::sys_nanosleep;
    syscall_table[SYSCALL_GETITIMER] = syscalls::internal::sys_getitimer;
    syscall_table[SYSCALL_SETITIMER] = syscalls::internal::sys_setitimer;
    syscall_table[SYSCALL_IOCTL] = syscalls::internal::sys_ioctl;
    syscall_table[SYSCALL_SPAWN] = syscalls::internal::sys_spawn;
    syscall_table[SYSCALL_READDIR] = syscalls::internal::sys_readdir;
    syscall_table[SYSCALL_WAIT] = syscalls::internal::sys_wait;
    syscall_table[SYSCALL_MMAP] = syscalls::internal::sys_mmap;
    syscall_table[SYSCALL_MUNMAP] = syscalls::internal::sys_munmap;
    syscall_table[SYSCALL_BRK] = syscalls::internal::sys_brk;
    syscall_table[SYSCALL_CHANNEL_CREATE] = syscalls::internal::sys_channel_create;
    syscall_table[SYSCALL_CHANNEL_SEND] = syscalls::internal::sys_channel_send;
    syscall_table[SYSCALL_CHANNEL_RECEIVE] = syscalls::internal::sys_channel_recv;
    syscall_table[SYSCALL_SEEK] = syscalls::internal::sys_seek;
    syscall_table[SYSCALL_CHDIR] = syscalls::internal::sys_chdir;
    syscall_table[SYSCALL_GETCWD] = syscalls::internal::sys_getcwd;
    syscall_table[SYSCALL_STAT] = syscalls::internal::sys_stat;
    syscall_table[SYSCALL_POLL] = syscalls::internal::sys_poll;
    syscall_table[SYSCALL_PIPE] = syscalls::internal::sys_pipe;
    syscall_table[SYSCALL_GETRID] = syscalls::internal::sys_getrid;
    syscall_table[SYSCALL_GETUNID] = syscalls::internal::sys_getunid;
    syscall_table[SYSCALL_MOUNT] = syscalls::internal::sys_mount;
    syscall_table[SYSCALL_UMOUNT] = syscalls::internal::sys_umount;
    syscall_table[SYSCALL_SIGACTION] = syscalls::internal::sys_sigaction;
    syscall_table[SYSCALL_SIGRETURN] = syscalls::internal::sys_sigreturn;
    syscall_table[SYSCALL_KILL] = syscalls::internal::sys_kill;
    syscall_table[SYSCALL_CLOCK_GETTIME] = syscalls::internal::sys_clock_gettime;
    syscall_table[SYSCALL_VBUS_SUBSCRIBE] = syscalls::internal::sys_vbus_subscribe;
    syscall_table[SYSCALL_VBUS_UNSUBSCRIBE] = syscalls::internal::sys_vbus_unsubscribe;
    syscall_table[SYSCALL_UNIT_SPAWN] = syscalls::internal::sys_unit_spawn;
    syscall_table[SYSCALL_GETTIMEOFDAY] = syscalls::internal::sys_gettimeofday;
    syscall_table[SYSCALL_TIME] = syscalls::internal::sys_time;
    syscall_table[SYSCALL_CLOCK_NANOSLEEP] = syscalls::internal::sys_clock_nanosleep;
    syscall_table[SYSCALL_HANDLE_TRANSFER] = syscalls::internal::sys_handle_transfer;
    syscall_table[SYSCALL_SETSID] = syscalls::internal::sys_setsid;
    syscall_table[SYSCALL_SETPGID] = syscalls::internal::sys_setpgid;
    syscall_table[SYSCALL_GETPGID] = syscalls::internal::sys_getpgid;
    syscall_table[SYSCALL_TCSETPGRP] = syscalls::internal::sys_tcsetpgrp;
    syscall_table[SYSCALL_TCGETPGRP] = syscalls::internal::sys_tcgetpgrp;
    syscall_table[SYSCALL_GETSID] = syscalls::internal::sys_getsid;
    syscall_table[SYSCALL_GETUID] = syscalls::internal::sys_getuid;
    syscall_table[SYSCALL_GETEUID] = syscalls::internal::sys_geteuid;
    syscall_table[SYSCALL_SETUID] = syscalls::internal::sys_setuid;
    syscall_table[SYSCALL_SETREUID] = syscalls::internal::sys_setreuid;
    syscall_table[SYSCALL_SETRESUID] = syscalls::internal::sys_setresuid;
    syscall_table[SYSCALL_GETRESUID] = syscalls::internal::sys_getresuid;
    syscall_table[SYSCALL_GETGID] = syscalls::internal::sys_getgid;
    syscall_table[SYSCALL_GETEGID] = syscalls::internal::sys_getegid;
    syscall_table[SYSCALL_SETGID] = syscalls::internal::sys_setgid;
    syscall_table[SYSCALL_SETREGID] = syscalls::internal::sys_setregid;
    syscall_table[SYSCALL_SETRESGID] = syscalls::internal::sys_setresgid;
    syscall_table[SYSCALL_GETRESGID] = syscalls::internal::sys_getresgid;
    syscall_table[SYSCALL_CHOWN] = syscalls::internal::sys_chown;
    syscall_table[SYSCALL_FCHOWN] = syscalls::internal::sys_fchown;
    syscall_table[SYSCALL_CHMOD] = syscalls::internal::sys_chmod;
    syscall_table[SYSCALL_FCHMOD] = syscalls::internal::sys_fchmod;
    syscall_table[SYSCALL_ARCH_PRCTL] = syscalls::internal::sys_arch_prctl;
    syscall_table[SYSCALL_SHM_OPEN] = syscalls::internal::sys_shm_open;
    syscall_table[SYSCALL_SHM_UNLINK] = syscalls::internal::sys_shm_unlink;
    syscall_table[SYSCALL_HANDLE_TRUNCATE] = syscalls::internal::sys_handle_truncate;
    syscall_table[SYSCALL_VBUS_EMIT] = syscalls::internal::sys_vbus_emit;
    syscall_table[SYSCALL_CHRONOS_CHECKPOINT] = syscalls::internal::sys_chronos_checkpoint;
    syscall_table[SYSCALL_CHRONOS_SUMMARY] = syscalls::internal::sys_chronos_summary;
    syscall_table[SYSCALL_JOIN_UNIT] = syscalls::internal::sys_join_unit;
    syscall_table[SYSCALL_YIELD] = syscalls::internal::sys_yield;
    syscall_table[SYSCALL_FUTEX] = syscalls::internal::sys_futex;
    syscall_table[SYSCALL_CHROOT] = syscalls::internal::sys_chroot;
    syscall_table[SYSCALL_DUP] = syscalls::internal::sys_dup;
    syscall_table[SYSCALL_DUP2] = syscalls::internal::sys_dup2;
    syscall_table[SYSCALL_DUP3] = syscalls::internal::sys_dup3;
    syscall_table[SYSCALL_MPROTECT] = syscalls::internal::sys_mprotect;
    syscall_table[SYSCALL_FSTAT] = syscalls::internal::sys_fstat;
    syscall_table[SYSCALL_EXIT_GROUP] = syscalls::internal::sys_exit_group;
    syscall_table[SYSCALL_SCHED_GETAFFINITY] = syscalls::internal::sys_sched_getaffinity;
    syscall_table[SYSCALL_SIGPROCMASK] = syscalls::internal::sys_sigprocmask;
    syscall_table[SYSCALL_OPENAT] = syscalls::internal::sys_openat;
    syscall_table[SYSCALL_MKNOD] = syscalls::internal::sys_mknod;
    syscall_table[SYSCALL_MKNODAT] = syscalls::internal::sys_mknodat;
    syscall_table[SYSCALL_SOCKET] = syscalls::internal::sys_socket;
    syscall_table[SYSCALL_BIND] = syscalls::internal::sys_bind;
    syscall_table[SYSCALL_LISTEN] = syscalls::internal::sys_listen;
    syscall_table[SYSCALL_CONNECT] = syscalls::internal::sys_connect;
    syscall_table[SYSCALL_ACCEPT4] = syscalls::internal::sys_accept4;
    syscall_table[SYSCALL_SENDMSG] = syscalls::internal::sys_sendmsg;
    syscall_table[SYSCALL_RECVMSG] = syscalls::internal::sys_recvmsg;
    syscall_table[SYSCALL_SOCKETPAIR] = syscalls::internal::sys_socketpair;
    syscall_table[SYSCALL_MSYNC] = syscalls::internal::sys_msync;
    syscall_table[SYSCALL_EVENTFD2] = syscalls::internal::sys_eventfd2;
    syscall_table[SYSCALL_TIMERFD_CREATE] = syscalls::internal::sys_timerfd_create;
    syscall_table[SYSCALL_TIMERFD_SETTIME] = syscalls::internal::sys_timerfd_settime;
    syscall_table[SYSCALL_SIGNALFD4] = syscalls::internal::sys_signalfd4;
    syscall_table[SYSCALL_UNIT_INFO] = syscalls::internal::sys_unit_info;
    syscall_table[SYSCALL_FCHDIR] = syscalls::internal::sys_fchdir;
    syscall_table[SYSCALL_SYSINFO] = syscalls::internal::sys_sysinfo;
    syscall_table[SYSCALL_MEMFD_CREATE] = syscalls::internal::sys_memfd_create;
}

extern "C" i64 syscall_handler(u64 num, u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64 arg4, u64 arg5) {
    u64 ret = 0;
    Unit* cur = kernel::scheduling::get_current_unit();

    if (num < MAX_SYSCALLS && syscall_table[num]) [[likely]] {
        if (cur) {
            __atomic_store_n(&cur->last_syscall, num, __ATOMIC_RELAXED);
            __atomic_store_n(&cur->in_syscall, true, __ATOMIC_RELEASE);
        }
        const bool prof = kernel::debug::profiler::is_enabled();
        const u64 prof_t0 = prof ? kernel::time::get_uptime_ns() : 0;
        kernel::cpu::enable_interrupts();
        ret = syscall_table[num](arg0, arg1, arg2, arg3, arg4, arg5);
        if (prof) {
            kernel::debug::profiler::record_syscall(num, kernel::time::get_uptime_ns() - prof_t0);
        }
        if (cur) {
            __atomic_store_n(&cur->in_syscall, false, __ATOMIC_RELEASE);
        }
    } else {
        Log::print_ln("[SYSCALL] Invalid syscall number: %llu", num);

        if (cur) {
            signal_send_unit(cur, Signal::SIGSYS);
        }

        ret = -ENOSYS;
    }

    kernel::cpu::disable_interrupts();  // disable interrupts again, as the syscall epilog has to be interrupt free
    kernel::scheduling::on_syscall_exit(ret);

    return ret;
}
