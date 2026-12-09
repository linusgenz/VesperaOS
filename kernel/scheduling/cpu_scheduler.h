//
// Created by Linus on 17.07.25.
//
#ifndef CPU_SCHEDULER_H
#define CPU_SCHEDULER_H

#include "scheduler_types.h"
#include <units/unit.h>

#define READY_SCAN_LIMIT 16

#define SCHEDULER_QUANTUM_MS 10  // Time slice in milliseconds
#define SCHEDULER_TICK_MS 10     // Interrupt frequency
#define SCHEDULER_TICKS (SCHEDULER_QUANTUM_MS / SCHEDULER_TICK_MS)

class Unit;

namespace kernel::scheduling::cpu_scheduler {

    // Per-CPU operations
    void init_cpu(u8 cpu_id);

    void enable_cpu(u8 cpu_id);

    void disable_cpu(u8 cpu_id);

    // Lock the CpuScheduler currently owning `unit`, retrying if `unit` is
    // migrated concurrently. Returns the locked CpuScheduler with IRQs saved.
    CpuScheduler *lock_unit_cpu(Unit *unit, u8 &out_cpu_id, u64 &out_flags);

    // Thread queue management (migration-safe)
    void add_unit_to_cpu(Unit *unit, u8 cpu_id);
    void add_unit_auto(Unit *unit);

    void remove_unit_from_cpu(Unit *unit, u8 cpu_id);
    void remove_unit_auto(Unit *unit);

    // Context switching and execution
    void yield_cpu(u8 cpu_id, TrapFrame *frame = nullptr);

    volatile bool *take_deferred_on_cpu(u8 cpu_id);

    void tick_cpu(u8 cpu_id, TrapFrame *frame);

    CpuScheduler *get_cpu_data(u8 cpu_id);

    // Query functions
    Unit *get_current_unit_on_cpu(u8 cpu_id);

    bool is_cpu_enabled(u8 cpu_id);

    void add_blocked_unit(Unit *unit, u8 cpu_id);

    void remove_blocked_unit(Unit* unit);

    void wake_sleeping_units(u8 cpu_id);

}  // namespace kernel::scheduling::cpu_scheduler

#endif  // CPU_SCHEDULER_H