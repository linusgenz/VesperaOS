// cxa.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 07.03.26.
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

#include <vespera/cpu/intrinsics.h>
#include <vespera/kerrno.h>
#include <vespera/log.h>
#include <vespera/runtime/stack_protector.h>
#include <vespera/system/system_manager.h>

#if ENABLE_DEBUG_FAULT
#include "debug/symbols.h"
#endif

namespace {

    constexpr uptr FALLBACK_STACK_CANARY = 0x595e9fbd94fda700ULL;

    __attribute__((no_stack_protector)) u64 splitmix64(u64 x) noexcept {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    }

    __attribute__((no_stack_protector)) bool try_rdseed(u64& out) noexcept {
        if (kernel::cpu::cpuid(0u).eax < 7u) return false;
        if ((kernel::cpu::cpuid(7u, 0u).ebx & (1u << 18)) == 0u) return false;

        for (int attempt = 0; attempt < 16; ++attempt) {
            u64 val{0u};
            u8 ok{0u};
            asm volatile("rdseed %0; setc %1" : "=r"(val), "=qm"(ok));
            if (ok != 0u) {
                out = val;
                return true;
            }
            asm volatile("pause");
        }
        return false;
    }

    __attribute__((no_stack_protector)) bool try_rdrand(u64& out) noexcept {
        if ((kernel::cpu::cpuid(1u).ecx & (1u << 30)) == 0u) return false;

        for (int attempt = 0; attempt < 16; ++attempt) {
            u64 val{0u};
            u8 ok{0u};
            asm volatile("rdrand %0; setc %1" : "=r"(val), "=qm"(ok));
            if (ok != 0u) {
                out = val;
                return true;
            }
            asm volatile("pause");
        }
        return false;
    }

}  // namespace

// ReSharper disable once CppInconsistentNaming
extern "C" uptr __stack_chk_guard = FALLBACK_STACK_CANARY;

// ReSharper disable once CppInconsistentNaming
extern "C" void __cxa_pure_virtual() {
    kernel::SystemManager::system_panic("__cxa_pure_virtual called", -KECXAPURE);
}

// ReSharper disable once CppInconsistentNaming
extern "C" [[noreturn]] __attribute__((no_stack_protector)) void __stack_chk_fail() {
    const uptr caller_rip = reinterpret_cast<uptr>(__builtin_return_address(0));
#if ENABLE_DEBUG_FAULT
    const Symbol sym = lookup_symbol(caller_rip);
    const u64 offset = caller_rip - sym.addr;
    Log::error(
        "Stack smashing detected in <%.*s+0x%llx> (rip=0x%llx)",
        static_cast<int>(sym.len),
        sym.name,
        static_cast<u64>(offset),
        static_cast<u64>(caller_rip)
    );
#else
    Log::error("Stack smashing detected (rip=0x%llx)", static_cast<u64>(caller_rip));
#endif
    kernel::SystemManager::system_panic("kernel stack is corrupted", -KESTACKCORRUPT);
}

namespace kernel::runtime {

    __attribute__((no_stack_protector)) void init_stack_canary() noexcept {
        u64 entropy{0u};
        if (!try_rdseed(entropy) && !try_rdrand(entropy)) {
            const u64 t1 = kernel::cpu::rdtsc();
            const u64 sp_entropy = reinterpret_cast<uptr>(&entropy);
            const u64 t2 = kernel::cpu::rdtsc();
            entropy = splitmix64(t1 ^ (sp_entropy * 0x9e3779b97f4a7c15ULL)) ^ splitmix64((t2 << 17) ^ FALLBACK_STACK_CANARY);
        } else {
            entropy ^= splitmix64(kernel::cpu::rdtsc());
        }

        // Keep lowest byte NUL as a terminator canary so a buffer overflow ends here and not after the canary
        uptr canary = static_cast<uptr>(entropy) & ~static_cast<uptr>(0xFFu);
        if (canary == 0u) {
            canary = FALLBACK_STACK_CANARY;
        }

        volatile uptr* guard_ptr = &__stack_chk_guard;
        *guard_ptr = canary;
        asm volatile("" ::: "memory");
    }

}  // namespace kernel::runtime
