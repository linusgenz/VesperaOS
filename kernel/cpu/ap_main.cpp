//
// Created by Linus on 17.07.25.
//
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/apic.h>
#include <arch/x86_64/syscall.h>
#include <vespera/kerrno.h>
#include <vespera/scheduling.h>
#include <vespera/system/system_manager.h>

#include "../scheduling/per_cpu.h"
#include <vespera/cpu/cpu.h>
#include <vespera/cpu/simd.h>
#include <vespera/mm/memory.h>

extern "C" void ap_main() {
    kernel::cpu::enable_nx_on_current_core();
    kernel::cpu::enable_umip_on_current_core();
    kernel::cpu::enable_ne_on_current_core();
    kernel::cpu::enable_smep_smap_on_current_core();
    simd::enable_on_current_core();
    kernel::memory::initialize_pat();

    const u32 cpu_id = kernel::cpu::get_current_cpu_id();

    if (!cpu_id) {
        kernel::SystemManager::system_panic("Failed to find CPU ID", -KENOCPUID);
    }

    load_gdt();

    setup_cpu_tss(cpu_id);

    syscall_init();

    per_cpu_init(cpu_id);

    arch::x86_64::interrupts::apic::init(cpu_id);

    kernel::cpu::mark_cpu_online(cpu_id);

    kernel::scheduling::enable_on_cpu(cpu_id);

    kernel::SystemManager::system_panic("AP core returned from context switch", -KEAPRETURN);
}
