#ifndef VESPERAOS_KERNEL_SCHEDULING_TYPES_H
#define VESPERAOS_KERNEL_SCHEDULING_TYPES_H

#include <vespera/cpu/cpu.h>
#include <vespera/sync/spinlock.h>
#include <vespera/types.h>

#include "reaper.h"
#include <units/unit.h>

namespace kernel::scheduling::cpu_scheduler {
    struct CpuScheduler {
        IntrusiveQueue<Unit> ready_queue;
        IntrusiveQueue<Unit> blocked_queue;
        Reaper reaper;
        Unit* current_unit;
        Unit* idle_unit;
        u32 quantum_ticks;
        u32 ticks_remaining;
        u32 assigned_units;
        bool scheduler_enabled;
        bool need_resched;
        Spinlock lock;
    };
}

namespace kernel::scheduling {
    struct GlobalScheduler {
        cpu_scheduler::CpuScheduler cpus[kernel::cpu::MAX_CORES]{};
        u32 num_cpus;
        u32 rr_cursor;
        bool initialized;
    };

    extern GlobalScheduler global_scheduler;
}

#endif  // VESPERAOS_KERNEL_SCHEDULING_TYPES_H
