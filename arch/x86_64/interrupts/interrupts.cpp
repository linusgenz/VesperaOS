#include <arch/x86_64/ex_table.h>
#include <drivers/ps2/keyboard.h>
#include <drivers/ps2/mouse.h>
#include <vespera/cpu/cpu.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/cpu/io.h>
#include <vespera/debug/fault_logger.h>
#include <vespera/debug/profiler.h>
#include <vespera/interrupts.h>
#include <vespera/kerrno.h>
#include <vespera/log.h>
#include <vespera/sched/sched_hooks.h>
#include <vespera/scheduling.h>
#include <vespera/signals.h>
#include <vespera/system/system_manager.h>
#include <vespera/time.h>

#include "apic.h"
#include "idt.h"
#include "interrupts_internal.h"
#include "../kernel/units/unit.h"
#include "vespera/mm/vm.h"
#include "x86_64/tlb/tlb_shootdown.h"

using kernel::debug::FaultType;

void double_fault_handler(const TrapFrame* frame) {
    kernel::debug::log_fault(FaultType::DoubleFault, frame, "Double fault detected");
    kernel::SystemManager::system_panic("Double fault detected", -KEDOUBLEFAULT);
}

void page_fault_handler(TrapFrame* frame) {
    const u64 fault_addr = kernel::cpu::read_cr2();
    const bool prof = kernel::debug::profiler::is_enabled();
    const u64 prof_t0 = prof ? kernel::time::get_uptime_ns() : 0;

    Unit* u = kernel::scheduling::get_current_unit();
    if (u && u->is_user && kernel::vm::handle_page_fault(u, fault_addr, frame->error_code)) {
        if (prof) {
            kernel::debug::profiler::record_page_fault(
                kernel::cpu::get_current_cpu_id(),
                kernel::time::get_uptime_ns() - prof_t0
            );
        }
        return;
    }

    if (frame->cs & 0x3) {
        const i32 si_code = (frame->error_code & 0x1ULL) ? SEGV_ACCERR : SEGV_MAPERR;
        if (kernel::scheduling::on_user_fault(
                frame, Signal::SIGSEGV, "segmentation fault",
                reinterpret_cast<void*>(fault_addr), si_code)) {
            return;
        }
    } else if (const uptr fixup = arch::x86_64::ex_table::lookup(frame->rip); fixup != 0) {
        frame->rip = fixup;
        return;
    }

    // Kernel-seitiger Page Fault
    kernel::debug::log_page_fault_detail(fault_addr, frame->error_code, frame);
    kernel::SystemManager::system_panic("Page fault detected", -KEPAGEFAULT);
}

void gp_fault_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(frame, Signal::SIGSEGV, "segmentation fault", nullptr, SEGV_ACCERR)) {
        return;
    }

    if (!(frame->cs & 0x3)) {
        if (const uptr fixup = arch::x86_64::ex_table::lookup(frame->rip); fixup != 0) {
            frame->rip = fixup;
            return;
        }
    }

    kernel::debug::log_fault(FaultType::GeneralProtection, frame, "General protection fault detected");

    if (frame->error_code & 0x1) {
        Log::error("  External event caused fault");
    }
    if (frame->error_code & 0x2) {
        Log::error("  IDT referenced");
    } else if (frame->error_code & 0x4) {
        Log::error("  LDT referenced");
    } else {
        Log::error("  GDT referenced");
    }

    const u16 selector = (frame->error_code >> 3) & 0x1FFF;
    Log::error("  Selector: 0x%x", selector);

    kernel::SystemManager::system_panic("General protection fault detected", -KEGPF);
}

extern "C" void invalid_opcode_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGILL, "illegal instruction",
            reinterpret_cast<void*>(frame->rip), ILL_ILLOPC)) {
        return;
    }

    kernel::debug::log_invalid_opcode_bytes(frame->rip, frame);
    kernel::SystemManager::system_panic("Invalid opcode detected", -KEINVOP);
}

void stack_fault_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(frame, Signal::SIGSEGV, "stack fault", nullptr, SEGV_ACCERR)) {
        return;
    }

    kernel::debug::log_fault(FaultType::StackFault, frame, "Stack fault detected");
    const u16 selector = (frame->error_code >> 3) & 0x1FFF;
    Log::error("  Stack selector: 0x%x", selector);
    kernel::SystemManager::system_panic("Stack fault detected", -KESTACKFAULT);
}

void segment_not_present_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(frame, Signal::SIGBUS, "bus error", nullptr, BUS_ADRERR)) {
        return;
    }

    kernel::debug::log_fault(FaultType::SegmentNotPresent, frame, "Segment not present");
    const u16 selector = (frame->error_code >> 3) & 0x1FFF;
    Log::error("  Missing segment selector: 0x%x", selector);
    if (frame->error_code & 0x2) {
        Log::error("  IDT referenced");
    } else if (frame->error_code & 0x4) {
        Log::error("  LDT referenced");
    } else {
        Log::error("  GDT referenced");
    }
    kernel::SystemManager::system_panic("Segment not present", -KESEGNOTPRES);
}

void divide_error_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGFPE, "floating point exception",
            reinterpret_cast<void*>(frame->rip), FPE_INTDIV)) {
        return;
    }

    kernel::debug::log_fault(FaultType::DivideByZero, frame, "Divide by zero");
    kernel::SystemManager::system_panic("Divide by zero", -KEDIVZERO);
}

static i32 decode_fp_si_code(const u32 unmasked_flags) {
    if (unmasked_flags & (1u << 0)) return FPE_FLTINV;
    if (unmasked_flags & (1u << 2)) return FPE_FLTDIV;
    if (unmasked_flags & (1u << 3)) return FPE_FLTOVF;
    if (unmasked_flags & (1u << 4)) return FPE_FLTUND;
    if (unmasked_flags & (1u << 5)) return FPE_FLTRES;
    return FPE_FLTINV;
}

void debug_exception_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGTRAP, "trace/breakpoint trap",
            reinterpret_cast<void*>(frame->rip), TRAP_TRACE)) {
        return;
    }

    kernel::debug::log_fault(FaultType::Debug, frame, "Debug exception");
    kernel::SystemManager::system_panic("Debug exception", -KEDEBUG);
}

void breakpoint_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGTRAP, "breakpoint trap",
            reinterpret_cast<void*>(frame->rip), TRAP_BRKPT)) {
        return;
    }

    kernel::debug::log_fault(FaultType::Breakpoint, frame, "Breakpoint exception");
    kernel::SystemManager::system_panic("Breakpoint exception", -KEBREAKPOINT);
}

void bound_range_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGSEGV, "bound range exceeded",
            reinterpret_cast<void*>(frame->rip), SEGV_ACCERR)) {
        return;
    }

    kernel::debug::log_fault(FaultType::BoundRangeExceeded, frame, "Bound range exceeded");
    kernel::SystemManager::system_panic("Bound range exceeded", -KEBOUNDRANGE);
}

void device_not_available_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGFPE, "device not available",
            reinterpret_cast<void*>(frame->rip), FPE_FLTINV)) {
        return;
    }

    kernel::debug::log_fault(FaultType::DeviceNotAvailable, frame, "Device not available");
    kernel::SystemManager::system_panic("Device not available", -KEDEVNOTAVAIL);
}

void x87_fp_exception_handler(TrapFrame* frame) {
    i32 si_code = FPE_FLTINV;
    if (frame->fpu_state != nullptr) {
        const auto* area = static_cast<const u8*>(frame->fpu_state);
        u16 fcw = 0;
        u16 fsw = 0;
        __builtin_memcpy(&fcw, area + 0, sizeof(fcw));
        __builtin_memcpy(&fsw, area + 2, sizeof(fsw));
        const u32 unmasked = static_cast<u32>(fsw & static_cast<u16>(~fcw) & 0x3Fu);
        si_code = decode_fp_si_code(unmasked);
    }

    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGFPE, "x87 floating point exception",
            reinterpret_cast<void*>(frame->rip), si_code)) {
        return;
    }

    kernel::debug::log_fault(FaultType::X87FloatingPoint, frame, "x87 floating point exception");
    kernel::SystemManager::system_panic("x87 floating point exception", -KEX87FP);
}

void alignment_check_handler(TrapFrame* frame) {
    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGBUS, "alignment check",
            reinterpret_cast<void*>(frame->rip), BUS_ADRALN)) {
        return;
    }

    kernel::debug::log_fault(FaultType::AlignmentCheck, frame, "Alignment check");
    kernel::SystemManager::system_panic("Alignment check", -KEALIGNCHECK);
}

void simd_fp_exception_handler(TrapFrame* frame) {
    i32 si_code = FPE_FLTINV;
    if (frame->fpu_state != nullptr) {
        const auto* area = static_cast<const u8*>(frame->fpu_state);
        u32 mxcsr = 0;
        __builtin_memcpy(&mxcsr, area + 24, sizeof(mxcsr));
        const u32 unmasked = (mxcsr & 0x3Fu) & ~((mxcsr >> 7) & 0x3Fu);
        si_code = decode_fp_si_code(unmasked);
    }

    if (kernel::scheduling::on_user_fault(
            frame, Signal::SIGFPE, "simd floating point exception",
            reinterpret_cast<void*>(frame->rip), si_code)) {
        return;
    }

    kernel::debug::log_fault(FaultType::SimdFloatingPoint, frame, "SIMD floating point exception");
    kernel::SystemManager::system_panic("SIMD floating point exception", -KESIMDFP);
}

// Machine Check Exception (Vector 18)
void machine_check_handler(const TrapFrame* frame) {
    kernel::debug::log_fault(FaultType::MachineCheck, frame, "Machine check exception");

    kernel::SystemManager::system_panic("Machine check exception", -KEMACHCHECK);
}

// Generic unhandled interrupt handler
void unhandled_interrupt_handler(const TrapFrame* frame) {
    kernel::debug::log_fault(FaultType::UnhandledInterrupt, frame, "Unhandled interrupt");

    kernel::SystemManager::system_panic("Unhandled interrupt", -KEUNHANDLED);
}

void keyboard_int_handler(TrapFrame*) {
    const u8 scancode = inb(0x60);
    ps2::keyboard::handle_scancode(scancode);
    // arch::x86_64::interrupts::pic::end_master();
    arch::x86_64::interrupts::apic::send_eoi();
}

void mouse_int_handler(TrapFrame*) {
    const u8 data = inb(0x60);
    ps2::mouse::Ps2Mouse::handle_byte(data);
    // arch::x86_64::interrupts::pic::end_slave();
    arch::x86_64::interrupts::apic::send_eoi();
}

void apic_timer_int_handler(TrapFrame* frame) {
    arch::x86_64::interrupts::apic::timer_accounting();
    arch::x86_64::interrupts::apic::send_eoi();

    kernel::scheduling::on_timer_tick(frame);

    arch::x86_64::interrupts::apic::timer_tick(frame);

    static u64 cursor_tick = 0;
    if (++cursor_tick % 500 == 0) {
        kernel::SystemManager::get_system_terminal()->tick_cursor();
    }
}

void spurious_int_handler(TrapFrame*) {
    Log::ok("SPURIOUS INTERRUPT");
}

[[noreturn]] void panic_ipi_handler(TrapFrame*) {
    u32 apic_id = arch::x86_64::interrupts::apic::get_id();
    kernel::cpu::halt_cpu(apic_id);
    kernel::cpu::halt_forever();
}

static void handle_dynamic_irq(TrapFrame* tf) {
    const u8 vec = static_cast<u8>(tf->vector);
    const arch::x86_64::interrupts::idt::IrqDesc& desc = arch::x86_64::interrupts::idt::irq_handler_table[vec];
    if (desc.handler) desc.handler(desc.cookie);
    arch::x86_64::interrupts::apic::send_eoi();
}

extern "C" volatile bool* vespera_trap_handler(TrapFrame* tf) {
    const u8 vec = static_cast<u8>(tf->vector);

    switch (vec) {
        case DIVIDE_ERROR:
            divide_error_handler(tf);
            break;

        case DEBUG_EXCEPTION:
            debug_exception_handler(tf);
            break;

        case BREAKPOINT:
            breakpoint_handler(tf);
            break;

        case BOUND_RANGE_EXCEEDED:
            bound_range_handler(tf);
            break;

        case INVALID_OPCODE:
            invalid_opcode_handler(tf);
            break;

        case DEVICE_NOT_AVAILABLE:
            device_not_available_handler(tf);
            break;

        case DOUBLE_FAULT:
            double_fault_handler(tf);
            break;

        case SEGMENT_NOT_PRESENT:
            segment_not_present_handler(tf);
            break;

        case STACK_FAULT:
            stack_fault_handler(tf);
            break;

        case GENERAL_PROTECTION:
            gp_fault_handler(tf);
            break;

        case PAGE_FAULT:
            page_fault_handler(tf);
            break;

        case X87_FLOATING_POINT:
            x87_fp_exception_handler(tf);
            break;

        case ALIGNMENT_CHECK:
            alignment_check_handler(tf);
            break;

        case MACHINE_CHECK:
            machine_check_handler(tf);
            break;

        case SIMD_FLOATING_POINT:
            simd_fp_exception_handler(tf);
            break;

        case KEYBOARD:
            keyboard_int_handler(tf);
            break;

        case MOUSE:
            mouse_int_handler(tf);
            break;

        case IRQ_TIMER: {
            apic_timer_int_handler(tf);
            if (kernel::scheduling::is_initialized()) {
                return kernel::scheduling::take_deferred_on_cpu(
                    static_cast<u8>(kernel::cpu::get_current_cpu_id())
                );
            }
            return nullptr;
        }
        case IRQ_SPURIOUS:
            spurious_int_handler(tf);
            break;
        case IRQ_PANIC:
            panic_ipi_handler(tf);

        case IRQ_YIELD: {
            const u8 cpu_id = kernel::cpu::get_current_cpu_id();
            kernel::scheduling::yield_cpu(cpu_id, tf);
            arch::x86_64::interrupts::apic::send_eoi();
            return kernel::scheduling::take_deferred_on_cpu(cpu_id);
        }
        case IRQ_TLB_SHOOTDOWN:
            arch::x86_64::tlb::handle_shootdown_ipi();
            arch::x86_64::interrupts::apic::send_eoi();
            break;

        default:
            if (vec >= arch::x86_64::interrupts::idt::VECTOR_MIN && vec <= arch::x86_64::interrupts::idt::VECTOR_MAX &&
                !arch::x86_64::interrupts::idt::irq_handler_table[vec].free) {
                handle_dynamic_irq(tf);
            } else if (vec >= 0x20) {
                arch::x86_64::interrupts::apic::send_eoi();
            } else {
                Log::debug("UNHANDLED INTERRUPT: %u", vec);
                unhandled_interrupt_handler(tf);
            }
            break;
    }

    return nullptr;
}