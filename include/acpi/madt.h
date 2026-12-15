//
// Created by linus on 30.06.25.
//

#ifndef VESPERAOS_KERNEL_ACPI_MADT_H
#define VESPERAOS_KERNEL_ACPI_MADT_H

#include <vespera/types.h>

#include "../../kernel/acpi/acpi_tables.h"

namespace kernel::acpi::madt {

    constexpr u32 MAX_IOAPICS = 4;
    constexpr u32 MAX_OVERRIDES = 32;

    struct IoApic {
        u8 id;
        uptr address;
        u32 gsi_base;
    };

    struct InterruptOverride {
        u8 bus;
        u8 source_irq;
        u32 gsi;
        u16 flags;
    };

    void parse(MADT_HEADER* madt);

    [[nodiscard]] IoApic* ioapics();
    [[nodiscard]] u32 ioapic_count();
    [[nodiscard]] InterruptOverride* overrides();
    [[nodiscard]] u32 override_count();

}  // namespace kernel::acpi::madt

#endif  // VESPERAOS_KERNEL_ACPI_MADT_H
