// fault_logger.cpp
//
// Implementierung des fault-orientierten Debug-Loggers für VesperaOS.
// Nutzt das bestehende Log-System, kapselt aber ein konsistentes,
// auf Faults zugeschnittenes Ausgabeformat.
//
#include <vespera/cpu/cpu.h>
#include <vespera/realm/realm_ops.h>
#include "../realm/address_space.h"
#include "../utils/panic.h"
#if DEBUG_FAULT
#include "trace.h"
#endif
#include <scheduling/scheduler_types.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/debug/fault_logger.h>
#include <vespera/log.h>
#include <vespera/scheduling.h>

#include "trace.h"

namespace kernel::debug {
    static const char* fault_type_to_string(const FaultType type) {
        switch (type) {
            case FaultType::PageFault:
                return "PAGE FAULT";
            case FaultType::DoubleFault:
                return "DOUBLE FAULT";
            case FaultType::GeneralProtection:
                return "GENERAL PROTECTION FAULT";
            case FaultType::StackFault:
                return "STACK FAULT";
            case FaultType::SegmentNotPresent:
                return "SEGMENT NOT PRESENT";
            case FaultType::DivideByZero:
                return "DIVIDE BY ZERO";
            case FaultType::MachineCheck:
                return "MACHINE CHECK EXCEPTION";
            case FaultType::UnhandledInterrupt:
                return "UNHANDLED INTERRUPT";
            case FaultType::InvalidOpcode:
                return "INVALID OPCODE";
            case FaultType::Debug:
                return "DEBUG EXCEPTION";
            case FaultType::Breakpoint:
                return "BREAKPOINT";
            case FaultType::BoundRangeExceeded:
                return "BOUND RANGE EXCEEDED";
            case FaultType::DeviceNotAvailable:
                return "DEVICE NOT AVAILABLE";
            case FaultType::X87FloatingPoint:
                return "X87 FLOATING POINT EXCEPTION";
            case FaultType::AlignmentCheck:
                return "ALIGNMENT CHECK";
            case FaultType::SimdFloatingPoint:
                return "SIMD FLOATING POINT EXCEPTION";
            case FaultType::Unknown:
            default:
                return "UNKNOWN FAULT";
        }
    }

    void log_fault(FaultType type, const TrapFrame* ctx, const char* extra_msg) {
        const char* type_str = fault_type_to_string(type);
        if (!type_str) {
            type_str = "UNKNOWN_FAULT";
        }

        const uint64_t rip = ctx ? ctx->rip : 0;
        const uint32_t cpu_id = kernel::cpu::get_current_cpu_id();
        const bool has_extra = (extra_msg && *extra_msg);

        auto u = scheduling::get_current_unit();
        if (!u) {
            if (has_extra) {
                Log::error(
                    "%s: %s on CPU#%u [No Active Unit] (RIP=0x%llx)",
                    type_str,
                    extra_msg,
                    cpu_id,
                    rip
                );
            } else {
                Log::error(
                    "%s on CPU#%u [No Active Unit] (RIP=0x%llx)",
                    type_str,
                    cpu_id,
                    rip
                );
            }
        } else {
            const char* unit_name = u->name ? u->name : "<unnamed>";
            const char* parent_name = !u->parent ? "<no-parent>" : kernel::realm::get_name(u->parent);

            if (has_extra) {
                Log::error(
                    "%s: %s on CPU#%u on Unit#%llu in Realm#%llu (%s) (%s) (RIP=0x%llx)",
                    type_str,
                    extra_msg,
                    cpu_id,
                    u->id,
                    u->rid,
                    unit_name,
                    parent_name,
                    rip
                );
            } else {
                Log::error(
                    "%s on CPU#%u on Unit#%llu in Realm#%llu (%s) (%s) (RIP=0x%llx)",
                    type_str,
                    cpu_id,
                    u->id,
                    u->rid,
                    unit_name,
                    parent_name,
                    rip
                );
            }
        }

        Log::error("  RIP=0x%llx CS=0x%llx RSP=0x%llx RFLAGS=0x%llx", ctx->rip, ctx->cs, ctx->rsp, ctx->rflags);
        const u64 fault_addr = kernel::cpu::read_cr2();
        Log::error("pml4 kernel: %lx", memory::get_pagetable_address());
        Log::error("  CR2=0x%llx ERROR=0x%llx", fault_addr, ctx->error_code);
        Log::error(
            "rax: 0x%llx rbx: 0x%llx rcx: 0x%llx, rdx: 0x%llx rsi: 0x%llx, rdi: 0x%llx rbp: 0x%llx r8: 0x%llx",
            ctx->rax,
            ctx->rbx,
            ctx->rcx,
            ctx->rdx,
            ctx->rsi,
            ctx->rdi,
            ctx->rbp,
            ctx->r8
        );
        backtrace(ctx->rbp, ctx->rip);

        panic("FAULT");

        if (ctx->error_code != 0) {
            Log::error("  ERROR_CODE=0x%llx", ctx->error_code);
        }

#if DEBUG_FAULT
        backtrace(ctx->rbp, ctx->rip);
#endif
    }

    void log_page_fault_detail(const u64 fault_addr, const u64 error_code, const TrapFrame* ctx) {
        log_fault(FaultType::PageFault, ctx, "Page fault detected");

        const Unit* u = scheduling::get_current_unit();
        const auto* as = u ? kernel::realm::address_space(u->parent) : nullptr;

        Log::error(
            "pml4 kernel: 0x%lx current unit pml4: 0x%llx", memory::get_pagetable_address(),
            as ? phys_raw(as->pml4_phys()) : 0ULL
        );
        Log::error("  CR2=0x%llx ERROR=0x%llx", fault_addr, error_code);
        Log::error(
            "  Present: %s, Write: %s, User: %s, Reserved: %s",
            (error_code & 1) ? "Yes" : "No",
            (error_code & 2) ? "Yes" : "No",
            (error_code & 4) ? "Yes" : "No",
            (error_code & 8) ? "Yes" : "No"
        );
    }

    void log_invalid_opcode_bytes(const u64 rip, const TrapFrame* ctx) {
        log_fault(FaultType::InvalidOpcode, ctx, "Invalid opcode detected");

        // Vorsicht: wir greifen direkt auf den Code-Speicher zu – im Fehlerfall ist das
        // ohnehin eine best-effort Debug-Ausgabe.
        const auto opcode_ptr = reinterpret_cast<const u8*>(rip);
        Log::error("  Opcode bytes: %02x %02x %02x %02x", opcode_ptr[0], opcode_ptr[1], opcode_ptr[2], opcode_ptr[3]);
    }
} // namespace kernel::debug
