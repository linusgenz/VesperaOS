// cpu.h
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 31.05.26.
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
#ifndef VESPERAOS_VESPERA_CPU_CPU_H
#define VESPERAOS_VESPERA_CPU_CPU_H

#include <vespera/types.h>

namespace kernel::cpu {

    inline constexpr u32 MAX_CORES = 64;

    namespace feature_bits {
        inline constexpr u64 SSE    = 1ULL << 0;
        inline constexpr u64 SSE2   = 1ULL << 1;
        inline constexpr u64 AVX    = 1ULL << 2;
        inline constexpr u64 SSE3   = 1ULL << 3;
        inline constexpr u64 SSSE3  = 1ULL << 4;
        inline constexpr u64 SSE4_1 = 1ULL << 5;
        inline constexpr u64 SSE4_2 = 1ULL << 6;
        inline constexpr u64 HTT    = 1ULL << 7;
        inline constexpr u64 NX     = 1ULL << 8;
        inline constexpr u64 SMEP   = 1ULL << 9;
        inline constexpr u64 SMAP   = 1ULL << 10;
        inline constexpr u64 UMIP   = 1ULL << 11;
    }  // namespace feature_bits

    enum class CpuState : u8 {
        Offline = 0,
        Starting = 1,
        Online = 2,
        Halted = 3,
    };

    struct CpuAccounting {
        u64 last_tick_tsc;
        u64 total_cycles;
        u64 idle_cycles;
    };

    /**
     * @brief Per-CPU runtime descriptor populated during SMP init.
     */
    struct CpuInfo {
        u32 apic_id;
        u32 cpu_id;
        CpuState state;
        uptr kernel_stack;
        uptr kernel_stack_top;
        CpuAccounting accounting;
        bool is_bsp;
    };

    // Lifecycle & SMP
    void register_cpu(u32 apic_id, bool is_bsp);
    void initialize();
    void smp_init();
    void mark_cpu_online(u32 cpu_id);
    void halt_cpu(u32 apic_id);

    // Topology & queries
    [[nodiscard]] bool is_initialized();
    [[nodiscard]] u8 get_current_cpu_id();
    [[nodiscard]] u8 get_apic_id(u8 cpu_id);
    [[nodiscard]] u32 get_bsp_apic_id();
    [[nodiscard]] u8 get_online_cpu_count();
    [[nodiscard]] u8 get_total_cpu_count();
    [[nodiscard]] bool is_online(u32 cpu_id);
    [[nodiscard]] const CpuInfo* get_cpu_info(u32 cpu_id);
    [[nodiscard]] const CpuInfo* get_cpu_info_by_apic_id(u32 apic_id);

    // Accounting
    void accounting_tick(u32 cpu_id, bool is_idle);
    [[nodiscard]] int get_cpu_usage_percent(u32 cpu_id);

    // Hardware execution & supervisor access protection (NX, SMEP, SMAP)
    void enable_nx_on_current_core();
    [[nodiscard]] bool is_nx_supported();
    [[nodiscard]] bool is_nx_enabled();

    void enable_smep_smap_on_current_core();
    [[nodiscard]] bool is_smep_supported();
    [[nodiscard]] bool is_smep_enabled();
    [[nodiscard]] bool is_smap_supported();
    [[nodiscard]] bool is_smap_enabled();

    void enable_umip_on_current_core();
    [[nodiscard]] bool is_umip_supported();
    [[nodiscard]] bool is_umip_enabled();

    void enable_ne_on_current_core();
    [[nodiscard]] bool is_ne_enabled();

    // Identification & hypervisor detection
    void detect_qemu();
    [[nodiscard]] bool in_qemu();
    void get_vendor(char buf[13]);
    void get_brand(char buf[49]);
    [[nodiscard]] u64 get_features();

    /**
     * @brief Calls @p fn for every CPU slot, regardless of state.
     *
     * @tparam F  Callable with signature `void(const CpuInfo&)`.
     * @note  Safe to call from interrupt context.
     */
    template <typename F>
    void for_each_cpu(F&& fn) {
        const u8 count = get_total_cpu_count();
        for (u32 i = 0; i < count; i++) {
            if (const CpuInfo* info = get_cpu_info(i)) {
                fn(*info);
            }
        }
    }

    /**
     * @brief Calls @p fn only for CPUs in CpuState::Online.
     */
    template <typename F>
    void for_each_online_cpu(F&& fn) {
        for_each_cpu([&](const CpuInfo& cpu) {
            CpuState st{};
            __atomic_load(&cpu.state, &st, __ATOMIC_ACQUIRE);
            if (st == CpuState::Online) {
                fn(cpu);
            }
        });
    }

}  // namespace kernel::cpu

#endif  // VESPERAOS_VESPERA_CPU_CPU_H
