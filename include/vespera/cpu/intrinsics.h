// intrinsics.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 04.12.26.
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
#ifndef VESPERAOS_CPU_INTRINSICS_H
#define VESPERAOS_CPU_INTRINSICS_H

#include <vespera/types.h>

namespace kernel::cpu {

    inline void memory_fence() {
        asm volatile("mfence" ::: "memory");
    }

    inline void store_fence() {
        asm volatile("sfence" ::: "memory");
    }

    inline void load_fence() {
        asm volatile("lfence" ::: "memory");
    }

    inline void compiler_barrier() {
        asm volatile("" ::: "memory");
    }

    inline void clflush(const void* addr) {
        asm volatile("clflush (%0)" :: "r"(addr) : "memory");
    }

    inline void wbinvd() {
        asm volatile("wbinvd" ::: "memory");
    }

    inline void pause() {
        asm volatile("pause" ::: "memory");
    }

    inline void halt() {
        asm volatile("hlt");
    }

    inline void enable_interrupts() {
        asm volatile("sti" ::: "memory");
    }

    inline void disable_interrupts() {
        asm volatile("cli" ::: "memory");
    }

    inline void enable_interrupts_and_halt() {
        asm volatile("sti; hlt" ::: "memory");
    }

    [[noreturn]] inline void halt_forever() {
        while (true) {
            asm volatile("cli; hlt");
        }
    }

    [[nodiscard]] inline u64 read_rflags() {
        u64 flags = 0;
        asm volatile(
            "pushfq\n\t"
            "popq %0"
            : "=r"(flags)
            :
            : "memory"
        );
        return flags;
    }

    [[nodiscard]] inline u64 save_and_disable_interrupts() {
        u64 flags = 0;
        asm volatile(
            "pushfq\n\t"
            "popq %0\n\t"
            "cli"
            : "=r"(flags)
            :
            : "memory"
        );
        return flags;
    }

    inline void restore_interrupts(const u64 flags) {
        asm volatile(
            "pushq %0\n\t"
            "popfq"
            :
            : "r"(flags)
            : "memory", "cc"
        );
    }

    [[nodiscard]] inline u64 read_cr0() {
        u64 val = 0;
        asm volatile("mov %%cr0, %0" : "=r"(val));
        return val;
    }

    inline void write_cr0(const u64 val) {
        asm volatile("mov %0, %%cr0" :: "r"(val) : "memory");
    }

    [[nodiscard]] inline u64 read_cr2() {
        u64 val = 0;
        asm volatile("mov %%cr2, %0" : "=r"(val));
        return val;
    }

    [[nodiscard]] inline u64 read_cr3() {
        u64 val = 0;
        asm volatile("mov %%cr3, %0" : "=r"(val) : : "memory");
        return val;
    }

    inline void write_cr3(const u64 val) {
        asm volatile("mov %0, %%cr3" :: "r"(val) : "memory");
    }

    [[nodiscard]] inline u64 read_cr4() {
        u64 val = 0;
        asm volatile("mov %%cr4, %0" : "=r"(val) : : "memory");
        return val;
    }

    inline void write_cr4(const u64 val) {
        asm volatile("mov %0, %%cr4" :: "r"(val) : "memory");
    }

    inline void invlpg(const uptr va) {
        asm volatile("invlpg (%0)" :: "r"(va) : "memory");
    }

    struct CpuidResult {
        u32 eax;
        u32 ebx;
        u32 ecx;
        u32 edx;
    };

    [[nodiscard]] __attribute__((no_stack_protector)) inline CpuidResult cpuid(const u32 leaf, const u32 subleaf = 0) noexcept {
        CpuidResult r{};
        asm volatile("cpuid"
            : "=a"(r.eax), "=b"(r.ebx), "=c"(r.ecx), "=d"(r.edx)
            : "a"(leaf), "c"(subleaf));
        return r;
    }

    [[nodiscard]] __attribute__((no_stack_protector)) inline u64 rdtsc() noexcept {
        u32 lo = 0;
        u32 hi = 0;
        asm volatile(
            "lfence\n\t"
            "rdtsc"
            : "=a"(lo), "=d"(hi)
            :
            : "memory"
        );
        return (static_cast<u64>(hi) << 32) | static_cast<u64>(lo);
    }

}  // namespace kernel::cpu

#endif  // VESPERAOS_CPU_INTRINSICS_H
