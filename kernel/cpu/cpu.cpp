// cpu.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 11.03.26.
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

#include <arch/x86_64/apic.h>
#include <arch/x86_64/cpu/msr.h>
#include <klib/string.h>
#include <vespera/cpu/cpu.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/log.h>
#include <vespera/mm/memory.h>
#include <vespera/time.h>

// Consumed by arch/x86_64 assembly (user_copy.asm, interrupts.asm) to gate
// STAC/CLAC instructions so CPUs without SMAP never execute them (#UD).
extern "C" volatile u8 g_cpu_smap_enabled = 0;

namespace kernel::cpu {
    namespace {
        constexpr uptr KERNEL_STACK_BASE = 0x20000;
        constexpr usize KERNEL_STACK_SIZE = 0x1000;
        constexpr u8 SIPI_VECTOR = 0x8;
        constexpr uptr CPU_STARTUP_REPORTS_ADDR = 0x7000;

        // Shared layout with ap_trampoline.asm (REPORT_BASE = 0x7000, stride = 24 bytes).
        struct __attribute__((packed)) CpuStartupReport {
            u32 apic_id;
            [[maybe_unused]] u32 rsv0;
            u64 stack_pointer;
            bool ready;
            bool go;
            [[maybe_unused]] u8 rsv1[6];
        };

        static_assert(sizeof(CpuStartupReport) == 24);
        static_assert(offsetof(CpuStartupReport, stack_pointer) == 8);
        static_assert(offsetof(CpuStartupReport, ready) == 16);
        static_assert(offsetof(CpuStartupReport, go) == 17);

        CpuInfo g_cpu_infos[kernel::cpu::MAX_CORES]{};
        u8 g_total_cpus = 0;
        u8 g_online_cpus = 0;
        u32 g_bsp_apic_id = 0;
        bool g_initialized = false;
        bool g_running_in_qemu = false;
        bool g_nx_supported = false;
        bool g_nx_enabled = false;
        bool g_smep_supported = false;
        bool g_smep_enabled = false;
        bool g_smap_supported = false;
        bool g_smap_enabled = false;
        bool g_umip_supported = false;
        bool g_umip_enabled = false;
        bool g_ne_enabled = false;

        constexpr u64 CR0_NE = 1ULL << 5;
        constexpr u64 CR4_SMEP = 1ULL << 20;
        constexpr u64 CR4_SMAP = 1ULL << 21;
        constexpr u64 CR4_UMIP = 1ULL << 11;

        [[nodiscard]] bool query_cpuid_nx_support() {
            const u32 max_ext = cpuid(0x80000000u).eax;
            if (max_ext < 0x80000001u) {
                return false;
            }
            const CpuidResult ext = cpuid(0x80000001u);
            return (ext.edx & (1u << 20)) != 0;
        }

        [[nodiscard]] u32 query_cpuid_leaf7_ebx() {
            if (cpuid(0u).eax < 7u) {
                return 0u;
            }
            return cpuid(7u, 0u).ebx;
        }

        [[nodiscard]] bool query_cpuid_smep_support() {
            return (query_cpuid_leaf7_ebx() & (1u << 7)) != 0;
        }

        [[nodiscard]] bool query_cpuid_smap_support() {
            return (query_cpuid_leaf7_ebx() & (1u << 20)) != 0;
        }

        [[nodiscard]] u32 query_cpuid_leaf7_ecx() {
            if (cpuid(0u).eax < 7u) {
                return 0u;
            }
            return cpuid(7u, 0u).ecx;
        }

        [[nodiscard]] bool query_cpuid_umip_support() {
            return (query_cpuid_leaf7_ecx() & (1u << 2)) != 0;
        }

        [[nodiscard]] volatile CpuStartupReport* startup_report_for(const u32 apic_id) {
            return reinterpret_cast<volatile CpuStartupReport*>(CPU_STARTUP_REPORTS_ADDR) + apic_id;
        }

        void send_startup_ipis(const CpuInfo& cpu) {
            arch::x86_64::interrupts::apic::send_init_ipi(cpu.apic_id);
            arch::x86_64::interrupts::apic::send_sipi(cpu.apic_id, SIPI_VECTOR);
        }

        [[nodiscard]] CpuInfo* find_cpu_by_apic_id_mut(const u32 apic_id) {
            for (u32 i = 0; i < g_total_cpus; ++i) {
                if (g_cpu_infos[i].apic_id == apic_id) {
                    return &g_cpu_infos[i];
                }
            }
            return nullptr;
        }

        [[nodiscard]] bool check_hypervisor_vendor() {
            const CpuidResult leaf1 = cpuid(0x1u);
            if (!(leaf1.ecx & (1u << 31))) {
                return false;
            }

            const CpuidResult hv = cpuid(0x40000000u);

            char vendor[13] = {};
            memcpy(vendor + 0, &hv.ebx, 4);
            memcpy(vendor + 4, &hv.ecx, 4);
            memcpy(vendor + 8, &hv.edx, 4);

            // QEMU without KVM: "TCGTCGTCGTCG"
            // QEMU with KVM:    "KVMKVMKVM\0\0\0"
            return (memcmp(vendor, "TCGTCGTCGTCG", 12) == 0 || memcmp(vendor, "KVMKVMKVM", 9) == 0);
        }
    } // namespace

    void register_cpu(const u32 apic_id, const bool is_bsp) {
        if (g_total_cpus >= MAX_CORES) {
            Log::warning("CPU limit reached (%u), ignoring APIC %u", MAX_CORES, apic_id);
            return;
        }

        CpuInfo& info = g_cpu_infos[g_total_cpus];
        info.apic_id = apic_id;
        info.cpu_id = g_total_cpus;
        info.state = CpuState::Offline;
        info.kernel_stack = 0;
        info.kernel_stack_top = 0;
        info.accounting.last_tick_tsc = rdtsc();
        info.accounting.total_cycles = 0;
        info.accounting.idle_cycles = 0;
        info.is_bsp = is_bsp;

        if (is_bsp) {
            info.state = CpuState::Online;
            info.kernel_stack = KERNEL_STACK_BASE;
            info.kernel_stack_top = KERNEL_STACK_BASE + KERNEL_STACK_SIZE;
            g_bsp_apic_id = apic_id;
            __atomic_fetch_add(&g_online_cpus, 1, __ATOMIC_RELEASE);
        }

        g_total_cpus++;
    }

    void initialize() {
        if (g_initialized) {
            return;
        }

        if (g_total_cpus == 0) {
            Log::error("No CPUs registered during topology discovery");
            return;
        }

        g_initialized = true;
        Log::ok(
            "CPU subsystem initialized - %u CPUs detected, %u online (NX: %s, SMEP: %s, SMAP: %s, UMIP: %s)",
            g_total_cpus,
            g_online_cpus,
            is_nx_enabled() ? "enabled" : "unavailable",
            is_smep_enabled() ? "enabled" : "unavailable",
            is_smap_enabled() ? "enabled" : "unavailable",
            is_umip_enabled() ? "enabled" : "unavailable"
        );
    }

    void smp_init() {
        for (u32 i = 0; i < g_total_cpus; ++i) {
            if (g_cpu_infos[i].is_bsp) {
                continue;
            }

            const u32 apic_id = g_cpu_infos[i].apic_id;

            const virt_addr_t stack_virt = kernel::memory::request_pages(KERNEL_STACK_SIZE / kernel::memory::PAGE_SIZE);
            const uptr stack_top = virt_raw(stack_virt) + KERNEL_STACK_SIZE;

            memset(stack_virt.ptr, 0, KERNEL_STACK_SIZE);

            volatile CpuStartupReport* report = startup_report_for(apic_id);
            report->apic_id = apic_id;
            report->stack_pointer = stack_top;
            report->ready = false;
            report->go = false;

            g_cpu_infos[i].kernel_stack = virt_raw(stack_virt);
            g_cpu_infos[i].kernel_stack_top = stack_top;

            memory_fence();
        }

        for (u32 i = 0; i < g_total_cpus; ++i) {
            if (g_cpu_infos[i].is_bsp) {
                continue;
            }
            send_startup_ipis(g_cpu_infos[i]);
        }

        for (u32 i = 0; i < g_total_cpus; ++i) {
            if (g_cpu_infos[i].is_bsp) {
                continue;
            }

            const u32 apic_id = g_cpu_infos[i].apic_id;
            volatile CpuStartupReport* report = startup_report_for(apic_id);

            int timeout = 0;
            while (!report->ready && timeout++ < 100) {
                kernel::time::sleep_ms(10);
            }

            if (timeout >= 100) {
                Log::warning("CPU %u (APIC %u) timed out", i, apic_id);
                continue;
            }

            CpuState starting = CpuState::Starting;
            __atomic_store(&g_cpu_infos[i].state, &starting, __ATOMIC_RELEASE);
            report->go = true;

            memory_fence();
        }

        // Wait until all started APs have enabled their LAPIC and marked themselves Online
        // so that subsequent SMP operations (e.g. TLB shootdowns) never target an unready AP.
        for (u32 i = 0; i < g_total_cpus; ++i) {
            if (g_cpu_infos[i].is_bsp) {
                continue;
            }

            CpuState st{};
            __atomic_load(&g_cpu_infos[i].state, &st, __ATOMIC_ACQUIRE);
            if (st != CpuState::Starting) {
                continue;
            }

            int timeout = 0;
            while (st != CpuState::Online && timeout++ < 100) {
                kernel::time::sleep_ms(10);
                __atomic_load(&g_cpu_infos[i].state, &st, __ATOMIC_ACQUIRE);
            }

            if (st != CpuState::Online) {
                Log::warning("CPU %u (APIC %u) did not finish ap_main initialization", i, g_cpu_infos[i].apic_id);
            }
        }
    }

    void mark_cpu_online(const u32 cpu_id) {
        if (cpu_id >= g_total_cpus) {
            return;
        }
        CpuState online = CpuState::Online;
        __atomic_store(&g_cpu_infos[cpu_id].state, &online, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_online_cpus, 1, __ATOMIC_RELEASE);
    }

    void halt_cpu(const u32 apic_id) {
        if (CpuInfo* cpu_info = find_cpu_by_apic_id_mut(apic_id)) {
            CpuState halted = CpuState::Halted;
            __atomic_store(&cpu_info->state, &halted, __ATOMIC_RELEASE);
        }
    }

    bool is_initialized() {
        return g_initialized;
    }

    u8 get_current_cpu_id() {
        if (!g_initialized) {
            return 0;
        }

        const u32 current_apic_id = arch::x86_64::interrupts::apic::get_id();

        for (u8 i = 0; i < g_total_cpus; ++i) {
            if (g_cpu_infos[i].apic_id == current_apic_id) {
                return static_cast<u8>(g_cpu_infos[i].cpu_id);
            }
        }

        return 0; // Default BSP
    }

    u8 get_apic_id(const u8 cpu_id) {
        if (cpu_id >= g_total_cpus) {
            return 0;
        }
        return static_cast<u8>(g_cpu_infos[cpu_id].apic_id);
    }

    u32 get_bsp_apic_id() {
        return g_bsp_apic_id;
    }

    u8 get_online_cpu_count() {
        return __atomic_load_n(&g_online_cpus, __ATOMIC_ACQUIRE);
    }

    u8 get_total_cpu_count() {
        return g_total_cpus;
    }

    bool is_online(const u32 cpu_id) {
        if (cpu_id >= g_total_cpus) {
            return false;
        }
        CpuState st{};
        __atomic_load(&g_cpu_infos[cpu_id].state, &st, __ATOMIC_ACQUIRE);
        return st == CpuState::Online;
    }

    const CpuInfo* get_cpu_info(const u32 cpu_id) {
        if (cpu_id >= g_total_cpus) {
            return nullptr;
        }
        return &g_cpu_infos[cpu_id];
    }

    const CpuInfo* get_cpu_info_by_apic_id(const u32 apic_id) {
        return find_cpu_by_apic_id_mut(apic_id);
    }

    void accounting_tick(const u32 cpu_id, const bool is_idle) {
        if (cpu_id >= g_total_cpus) {
            return;
        }
        auto& [last_tick_tsc, total_cycles, idle_cycles] = g_cpu_infos[cpu_id].accounting;

        const u64 now = rdtsc();
        const u64 delta = now - last_tick_tsc;
        last_tick_tsc = now;

        total_cycles += delta;
        if (is_idle) {
            idle_cycles += delta;
        }
    }

    int get_cpu_usage_percent(const u32 cpu_id) {
        if (cpu_id >= g_total_cpus) {
            return 0;
        }
        const CpuAccounting& acc = g_cpu_infos[cpu_id].accounting;
        if (acc.total_cycles == 0) {
            return 0;
        }

        const u64 active = acc.total_cycles - acc.idle_cycles;
        return static_cast<int>((active * 100) / acc.total_cycles);
    }

    void enable_nx_on_current_core() {
        const bool supported = query_cpuid_nx_support();
        if (!supported) {
            __atomic_store_n(&g_nx_supported, false, __ATOMIC_RELEASE);
            __atomic_store_n(&g_nx_enabled, false, __ATOMIC_RELEASE);
            return;
        }

        u64 efer = rdmsr(MSR_EFER);
        if ((efer & arch::x86_64::efer::NXE) == 0) {
            efer |= arch::x86_64::efer::NXE;
            wrmsr(MSR_EFER, efer);
            efer = rdmsr(MSR_EFER);
        }

        const bool active = (efer & arch::x86_64::efer::NXE) != 0;
        if (!active) {
            __atomic_store_n(&g_nx_enabled, false, __ATOMIC_RELEASE);
            return;
        }

        if (!__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_nx_supported, true, __ATOMIC_RELEASE);
            __atomic_store_n(&g_nx_enabled, true, __ATOMIC_RELEASE);
        }
    }

    bool is_nx_supported() {
        return __atomic_load_n(&g_nx_supported, __ATOMIC_ACQUIRE);
    }

    bool is_nx_enabled() {
        return __atomic_load_n(&g_nx_enabled, __ATOMIC_ACQUIRE);
    }

    void enable_smep_smap_on_current_core() {
        const bool smep_sup = query_cpuid_smep_support();
        const bool smap_sup = query_cpuid_smap_support();

        const u64 old_cr4 = read_cr4();
        u64 cr4 = old_cr4;
        if (smep_sup) {
            cr4 |= CR4_SMEP;
        }
        if (smap_sup) {
            cr4 |= CR4_SMAP;
        }
        if (cr4 != old_cr4) {
            write_cr4(cr4);
        }

        const u64 active_cr4 = read_cr4();
        const bool smep_active = smep_sup && ((active_cr4 & CR4_SMEP) != 0);
        const bool smap_active = smap_sup && ((active_cr4 & CR4_SMAP) != 0);

        if (smap_active) {
            asm volatile("clac" ::: "cc", "memory");
        }

        if (!__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_smep_supported, smep_sup, __ATOMIC_RELEASE);
            __atomic_store_n(&g_smap_supported, smap_sup, __ATOMIC_RELEASE);
            __atomic_store_n(&g_smep_enabled, smep_active, __ATOMIC_RELEASE);
            __atomic_store_n(&g_smap_enabled, smap_active, __ATOMIC_RELEASE);
            __atomic_store_n(&g_cpu_smap_enabled, smap_active ? 1u : 0u, __ATOMIC_RELEASE);
        } else {
            if (!smep_sup) {
                __atomic_store_n(&g_smep_supported, false, __ATOMIC_RELEASE);
            }
            if (!smap_sup) {
                __atomic_store_n(&g_smap_supported, false, __ATOMIC_RELEASE);
            }
            if (!smep_active) {
                __atomic_store_n(&g_smep_enabled, false, __ATOMIC_RELEASE);
            }
            if (!smap_active) {
                __atomic_store_n(&g_smap_enabled, false, __ATOMIC_RELEASE);
                __atomic_store_n(&g_cpu_smap_enabled, 0u, __ATOMIC_RELEASE);
            }
        }
    }

    bool is_smep_supported() {
        return __atomic_load_n(&g_smep_supported, __ATOMIC_ACQUIRE);
    }

    bool is_smep_enabled() {
        return __atomic_load_n(&g_smep_enabled, __ATOMIC_ACQUIRE);
    }

    bool is_smap_supported() {
        return __atomic_load_n(&g_smap_supported, __ATOMIC_ACQUIRE);
    }

    bool is_smap_enabled() {
        return __atomic_load_n(&g_smap_enabled, __ATOMIC_ACQUIRE);
    }

    void enable_umip_on_current_core() {
        const bool supported = query_cpuid_umip_support();
        if (!supported) {
            __atomic_store_n(&g_umip_supported, false, __ATOMIC_RELEASE);
            __atomic_store_n(&g_umip_enabled, false, __ATOMIC_RELEASE);
            return;
        }

        u64 cr4 = read_cr4();
        if ((cr4 & CR4_UMIP) == 0) {
            cr4 |= CR4_UMIP;
            write_cr4(cr4);
            cr4 = read_cr4();
        }

        const bool active = (cr4 & CR4_UMIP) != 0;
        if (!active) {
            __atomic_store_n(&g_umip_enabled, false, __ATOMIC_RELEASE);
            return;
        }

        if (!__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_umip_supported, true, __ATOMIC_RELEASE);
            __atomic_store_n(&g_umip_enabled, true, __ATOMIC_RELEASE);
        }
    }

    bool is_umip_supported() {
        return __atomic_load_n(&g_umip_supported, __ATOMIC_ACQUIRE);
    }

    bool is_umip_enabled() {
        return __atomic_load_n(&g_umip_enabled, __ATOMIC_ACQUIRE);
    }

    void enable_ne_on_current_core() {
        u64 cr0 = read_cr0();
        if ((cr0 & CR0_NE) == 0) {
            cr0 |= CR0_NE;
            write_cr0(cr0);
            cr0 = read_cr0();
        }

        const bool active = (cr0 & CR0_NE) != 0;
        if (!active) {
            __atomic_store_n(&g_ne_enabled, false, __ATOMIC_RELEASE);
            return;
        }

        if (!__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_ne_enabled, true, __ATOMIC_RELEASE);
        }
    }

    bool is_ne_enabled() {
        return __atomic_load_n(&g_ne_enabled, __ATOMIC_ACQUIRE);
    }

    void detect_qemu() {
        g_running_in_qemu = check_hypervisor_vendor();
    }

    bool in_qemu() {
        return g_running_in_qemu;
    }

    void get_vendor(char buf[13]) {
        if (!buf) {
            return;
        }
        const CpuidResult res = cpuid(0);
        memcpy(buf + 0, &res.ebx, 4);
        memcpy(buf + 4, &res.edx, 4);
        memcpy(buf + 8, &res.ecx, 4);
        buf[12] = '\0';
    }

    void get_brand(char buf[49]) {
        if (!buf) {
            return;
        }
        const u32 max_ext = cpuid(0x80000000u).eax;
        if (max_ext < 0x80000004u) {
            memset(buf, 0, 49);
            return;
        }
        for (u32 i = 0; i < 3; ++i) {
            const CpuidResult res = cpuid(0x80000002u + i);
            const usize offset = static_cast<usize>(i) * 16;
            memcpy(buf + offset + 0, &res.eax, 4);
            memcpy(buf + offset + 4, &res.ebx, 4);
            memcpy(buf + offset + 8, &res.ecx, 4);
            memcpy(buf + offset + 12, &res.edx, 4);
        }
        buf[48] = '\0';
    }

    u64 get_features() {
        const CpuidResult res = cpuid(1);
        u64 flags = 0;
        if (res.edx & (1u << 25)) flags |= feature_bits::SSE;
        if (res.edx & (1u << 26)) flags |= feature_bits::SSE2;
        if (res.ecx & (1u << 28)) flags |= feature_bits::AVX;
        if (res.ecx & (1u << 0)) flags |= feature_bits::SSE3;
        if (res.ecx & (1u << 9)) flags |= feature_bits::SSSE3;
        if (res.ecx & (1u << 19)) flags |= feature_bits::SSE4_1;
        if (res.ecx & (1u << 20)) flags |= feature_bits::SSE4_2;
        if (res.edx & (1u << 28)) flags |= feature_bits::HTT;
        if (query_cpuid_nx_support()) flags |= feature_bits::NX;
        if (query_cpuid_smep_support()) flags |= feature_bits::SMEP;
        if (query_cpuid_smap_support()) flags |= feature_bits::SMAP;
        if (query_cpuid_umip_support()) flags |= feature_bits::UMIP;
        return flags;
    }
} // namespace kernel::cpu
