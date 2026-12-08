// ubsan.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <mail@linusgenz.dev>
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

#include <drivers/serial/serial.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/sync/atomic.h>
#include <vespera/types.h>

#if ENABLE_DEBUG_FAULT
#include "symbols.h"
#include "trace.h"
#endif

namespace {

    // Clang 18 UBSan ABI data structures

    struct SourceLocation {
        const char* filename;
        u32 line;
        u32 column;
    };

    struct TypeDescriptor {
        u16 type_kind;
        u16 type_info;
        char type_name[1];

        enum Kind : u16 {
            TkInteger = 0x0000,
            TkFloat = 0x0001,
            TkUnknown = 0xffff,
        };

        [[nodiscard]] bool is_integer() const {
            return type_kind == TkInteger;
        }

        [[nodiscard]] bool is_signed_integer() const {
            return is_integer() && ((type_info & 1U) != 0U);
        }

        [[nodiscard]] bool is_unsigned_integer() const {
            return is_integer() && ((type_info & 1U) == 0U);
        }

        [[nodiscard]] u32 integer_bit_width() const {
            return 1U << (type_info >> 1U);
        }

        [[nodiscard]] bool is_float() const {
            return type_kind == TkFloat;
        }
    };

    using ValueHandle = uptr;

    struct TypeMismatchDataV1 {
        SourceLocation loc;
        const TypeDescriptor* type;
        u8 log_alignment;
        u8 type_check_kind;
    };

    struct AlignmentAssumptionData {
        SourceLocation loc;
        SourceLocation assumption_loc;
        const TypeDescriptor* type;
    };

    struct OverflowData {
        SourceLocation loc;
        const TypeDescriptor* type;
    };

    struct ShiftOutOfBoundsData {
        SourceLocation loc;
        const TypeDescriptor* lhs_type;
        const TypeDescriptor* rhs_type;
    };

    struct OutOfBoundsData {
        SourceLocation loc;
        const TypeDescriptor* array_type;
        const TypeDescriptor* index_type;
    };

    struct UnreachableData {
        SourceLocation loc;
    };

    struct VlaBoundData {
        SourceLocation loc;
        const TypeDescriptor* type;
    };

    struct FloatCastOverflowDataV2 {
        SourceLocation loc;
        const TypeDescriptor* from_type;
        const TypeDescriptor* to_type;
    };

    struct InvalidValueData {
        SourceLocation loc;
        const TypeDescriptor* type;
    };

    struct ImplicitConversionData {
        SourceLocation loc;
        const TypeDescriptor* from_type;
        const TypeDescriptor* to_type;
        u8 kind;
    };

    struct InvalidBuiltinData {
        SourceLocation loc;
        u8 kind;
    };

    struct NonNullReturnData {
        SourceLocation attr_loc;
    };

    struct NonNullArgData {
        SourceLocation loc;
        SourceLocation attr_loc;
        i32 arg_index;
    };

    struct PointerOverflowData {
        SourceLocation loc;
    };

    struct FunctionTypeMismatchData {
        SourceLocation loc;
        const TypeDescriptor* type;
    };

    struct CfiCheckFailData {
        u8 check_kind;
        SourceLocation loc;
        const TypeDescriptor* type;
    };

    // Lock-free serial output helpers (safe during early boot and ISRs)

    constexpr u32 REPORTED_BIT = 1U << 31U;
    constexpr u32 COLUMN_MASK = ~REPORTED_BIT;
    constexpr usize MAX_TYPE_CHECK_KIND = 11;

    constexpr const char* TYPE_CHECK_KINDS[MAX_TYPE_CHECK_KIND] = {
        "load of",
        "store to",
        "reference binding to",
        "member access within",
        "member call on",
        "constructor call on",
        "downcast of",
        "downcast of",
        "upcast of",
        "cast to virtual base of",
        "_Nonnull binding to",
    };

    AtomicFlag ubsan_lock{};

    class UbsanGuard {
       public:
        UbsanGuard()
            : saved_rflags_(kernel::cpu::save_and_disable_interrupts()) {
            while (ubsan_lock.test_and_set()) {
                kernel::cpu::pause();
            }
        }

        ~UbsanGuard() {
            ubsan_lock.clear();
            kernel::cpu::restore_interrupts(saved_rflags_);
        }

        UbsanGuard(const UbsanGuard&) = delete;
        UbsanGuard& operator=(const UbsanGuard&) = delete;

       private:
        u64 saved_rflags_;
    };

    usize str_len(const char* s) {
        if (s == nullptr) {
            return 0;
        }
        usize len = 0;
        while (s[len] != '\0') {
            ++len;
        }
        return len;
    }

    void write_str(const char* s) {
        if (s == nullptr) {
            s = "<null>";
        }
        serial::write(s, str_len(s));
    }

    void write_slice(const char* s, const usize len) {
        if (s == nullptr || len == 0) {
            return;
        }
        serial::write(s, len);
    }

    void write_char(const char c) {
        if (c == '\n') {
            serial::write_char('\r');
        }
        serial::write_char(c);
    }

    void write_u64_dec(u64 val) {
        char buf[24];
        usize pos = 0;

        if (val == 0) {
            write_char('0');
            return;
        }

        while (val > 0) {
            buf[pos++] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
        }

        while (pos > 0) {
            write_char(buf[--pos]);
        }
    }

    void write_i64_dec(const i64 val) {
        if (val < 0) {
            write_char('-');
            // Avoid UB on I64_MIN negation by converting in unsigned domain.
            const u64 mag = static_cast<u64>(-(val + 1)) + 1ULL;
            write_u64_dec(mag);
        } else {
            write_u64_dec(static_cast<u64>(val));
        }
    }

    void write_u64_hex(const u64 val) {
        static constexpr char HEX[] = "0123456789abcdef";
        char buf[18];
        buf[0] = '0';
        buf[1] = 'x';

        if (val == 0) {
            write_str("0x0");
            return;
        }

        usize digits = 0;
        u64 tmp = val;
        while (tmp > 0) {
            tmp >>= 4U;
            ++digits;
        }

        for (usize i = 0; i < digits; ++i) {
            const u64 shift = (digits - 1U - i) * 4U;
            buf[2U + i] = HEX[(val >> shift) & 0xFULL];
        }

        serial::write(buf, 2U + digits);
    }

    void write_value(const TypeDescriptor* type, const ValueHandle val) {
        if (type == nullptr) {
            write_u64_hex(val);
            return;
        }

        if (!type->is_integer()) {
            write_u64_hex(val);
            return;
        }

        const u32 bits = type->integer_bit_width();
        if (bits > sizeof(ValueHandle) * 8U) {
            // Out-of-line integer (e.g. 128-bit): ValueHandle points to the value.
            const auto* words = reinterpret_cast<const u64*>(val);
            if (words == nullptr) {
                write_str("<null-int128>");
                return;
            }
            // Print high and low 64-bit halves in hex.
            write_u64_hex(words[1]);
            write_char(':');
            write_u64_hex(words[0]);
            return;
        }

        if (type->is_signed_integer()) {
            i64 signed_val = 0;
            if (bits < 64U) {
                const u32 shift = 64U - bits;
                signed_val = static_cast<i64>(static_cast<u64>(val) << shift) >> shift;
            } else {
                signed_val = static_cast<i64>(val);
            }
            write_i64_dec(signed_val);
        } else {
            u64 unsigned_val = static_cast<u64>(val);
            if (bits < 64U) {
                unsigned_val &= (1ULL << bits) - 1ULL;
            }
            write_u64_dec(unsigned_val);
        }
    }

    // Atomically mark a SourceLocation as reported so loops do not flood serial.
    bool should_report(SourceLocation* loc) {
        if (loc == nullptr) {
            return true;
        }
        u32 col = loc->column;
        if ((col & REPORTED_BIT) != 0U) {
            return false;
        }
        const u32 marked = col | REPORTED_BIT;
        u32 old = col;
        asm volatile("lock cmpxchgl %2, %1"
                     : "=a"(old), "+m"(loc->column)
                     : "r"(marked), "0"(old)
                     : "memory");
        return (old & REPORTED_BIT) == 0U;
    }

    void write_location(const SourceLocation* loc) {
        if (loc == nullptr || loc->filename == nullptr) {
            write_str("<unknown>:0:0");
            return;
        }
        write_str(loc->filename);
        write_char(':');
        write_u64_dec(loc->line);
        write_char(':');
        write_u64_dec(loc->column & COLUMN_MASK);
    }

    void write_type_name(const TypeDescriptor* type) {
        if (type == nullptr) {
            write_str("<unknown>");
            return;
        }
        write_str(type->type_name);
    }

    void begin_report(const char* kind, const SourceLocation* loc) {
        write_str("\n[UBSAN] ");
        write_str(kind);
        write_str(" at ");
        write_location(loc);
        write_char('\n');
    }

    void write_backtrace(const uptr frame_ptr, const uptr return_addr) {
#if ENABLE_DEBUG_FAULT
        u64 frames[16];
        u8 count = 0;
        debug_capture_stack(frame_ptr, return_addr, frames, &count, 16);

        write_str("  backtrace:\n");
        for (u8 i = 0; i < count; ++i) {
            const Symbol sym = lookup_symbol(frames[i]);
            const u64 offset = frames[i] - sym.addr;
            write_str("    #");
            write_u64_dec(i);
            write_str("  ");
            write_u64_hex(frames[i]);
            write_str("  <");
            write_slice(sym.name, sym.len);
            write_char('+');
            write_u64_hex(offset);
            write_str(">\n");
        }
#else
        write_str("  caller: ");
        write_u64_hex(return_addr);
        write_char('\n');
        (void)frame_ptr;
#endif
    }

    [[noreturn]] void ubsan_abort() {
        write_str("[UBSAN] fatal undefined behavior, halting CPU.\n");
        kernel::cpu::halt_forever();
    }

    void handle_overflow_impl(
        const char* op_name,
        OverflowData* data,
        const ValueHandle lhs,
        const ValueHandle rhs,
        const uptr fp,
        const uptr ra,
        const bool fatal
    ) {
        if (!fatal && !should_report(data != nullptr ? &data->loc : nullptr)) {
            return;
        }
        {
            UbsanGuard guard;
            begin_report(op_name, data != nullptr ? &data->loc : nullptr);
            write_str("  type: ");
            write_type_name(data != nullptr ? data->type : nullptr);
            write_str(", lhs=");
            write_value(data != nullptr ? data->type : nullptr, lhs);
            write_str(", rhs=");
            write_value(data != nullptr ? data->type : nullptr, rhs);
            write_char('\n');
            write_backtrace(fp, ra);
        }
        if (fatal) {
            ubsan_abort();
        }
    }

    void handle_type_mismatch_impl(
        TypeMismatchDataV1* data,
        const ValueHandle ptr,
        const uptr fp,
        const uptr ra,
        const bool fatal
    ) {
        if (!fatal && !should_report(data != nullptr ? &data->loc : nullptr)) {
            return;
        }
        {
            UbsanGuard guard;
            const uptr alignment = (data != nullptr) ? (static_cast<uptr>(1U) << data->log_alignment) : 0;
            const char* check_kind = "access to";
            if (data != nullptr && data->type_check_kind < MAX_TYPE_CHECK_KIND) {
                check_kind = TYPE_CHECK_KINDS[data->type_check_kind];
            }

            if (ptr == 0) {
                begin_report("null-pointer-dereference", data != nullptr ? &data->loc : nullptr);
                write_str("  ");
                write_str(check_kind);
                write_str(" null pointer of type ");
                write_type_name(data != nullptr ? data->type : nullptr);
                write_char('\n');
            } else if (alignment != 0 && (ptr & (alignment - 1U)) != 0) {
                begin_report("misaligned-access", data != nullptr ? &data->loc : nullptr);
                write_str("  ");
                write_str(check_kind);
                write_str(" misaligned address ");
                write_u64_hex(ptr);
                write_str(" for type ");
                write_type_name(data != nullptr ? data->type : nullptr);
                write_str(" (requires ");
                write_u64_dec(alignment);
                write_str("-byte alignment)\n");
            } else {
                begin_report("object-size-mismatch", data != nullptr ? &data->loc : nullptr);
                write_str("  ");
                write_str(check_kind);
                write_str(" address ");
                write_u64_hex(ptr);
                write_str(" with insufficient space for type ");
                write_type_name(data != nullptr ? data->type : nullptr);
                write_char('\n');
            }
            write_backtrace(fp, ra);
        }
        if (fatal) {
            ubsan_abort();
        }
    }

}  // namespace

// Clang 18 UBSan Runtime Entry Points

#define UBSAN_FP() reinterpret_cast<uptr>(__builtin_frame_address(0))
#define UBSAN_RA() reinterpret_cast<uptr>(__builtin_return_address(0))

extern "C" {

void __ubsan_handle_type_mismatch_v1(TypeMismatchDataV1* data, const ValueHandle ptr) {
    handle_type_mismatch_impl(data, ptr, UBSAN_FP(), UBSAN_RA(), false);
}

[[noreturn]] void __ubsan_handle_type_mismatch_v1_abort(TypeMismatchDataV1* data, const ValueHandle ptr) {
    handle_type_mismatch_impl(data, ptr, UBSAN_FP(), UBSAN_RA(), true);
    ubsan_abort();
}

void __ubsan_handle_alignment_assumption(
    AlignmentAssumptionData* data,
    const ValueHandle ptr,
    const ValueHandle alignment,
    const ValueHandle offset
) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("alignment-assumption", data != nullptr ? &data->loc : nullptr);
    write_str("  pointer=");
    write_u64_hex(ptr);
    write_str(", required alignment=");
    write_u64_dec(alignment);
    write_str(", offset=");
    write_u64_dec(offset);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_alignment_assumption_abort(
    AlignmentAssumptionData* data,
    const ValueHandle ptr,
    const ValueHandle alignment,
    const ValueHandle offset
) {
    __ubsan_handle_alignment_assumption(data, ptr, alignment, offset);
    ubsan_abort();
}

void __ubsan_handle_add_overflow(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("add-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), false);
}

[[noreturn]] void __ubsan_handle_add_overflow_abort(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("add-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), true);
    ubsan_abort();
}

void __ubsan_handle_sub_overflow(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("sub-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), false);
}

[[noreturn]] void __ubsan_handle_sub_overflow_abort(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("sub-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), true);
    ubsan_abort();
}

void __ubsan_handle_mul_overflow(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("mul-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), false);
}

[[noreturn]] void __ubsan_handle_mul_overflow_abort(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("mul-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), true);
    ubsan_abort();
}

void __ubsan_handle_negate_overflow(OverflowData* data, const ValueHandle old_val) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("negate-overflow", data != nullptr ? &data->loc : nullptr);
    write_str("  type: ");
    write_type_name(data != nullptr ? data->type : nullptr);
    write_str(", value=");
    write_value(data != nullptr ? data->type : nullptr, old_val);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_negate_overflow_abort(OverflowData* data, const ValueHandle old_val) {
    __ubsan_handle_negate_overflow(data, old_val);
    ubsan_abort();
}

void __ubsan_handle_divrem_overflow(OverflowData* data, const ValueHandle lhs, const ValueHandle rhs) {
    handle_overflow_impl("divrem-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), false);
}

[[noreturn]] void __ubsan_handle_divrem_overflow_abort(
    OverflowData* data,
    const ValueHandle lhs,
    const ValueHandle rhs
) {
    handle_overflow_impl("divrem-overflow", data, lhs, rhs, UBSAN_FP(), UBSAN_RA(), true);
    ubsan_abort();
}

void __ubsan_handle_shift_out_of_bounds(ShiftOutOfBoundsData* data, const ValueHandle lhs, const ValueHandle rhs) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("shift-out-of-bounds", data != nullptr ? &data->loc : nullptr);
    write_str("  lhs=");
    write_value(data != nullptr ? data->lhs_type : nullptr, lhs);
    write_str(" (");
    write_type_name(data != nullptr ? data->lhs_type : nullptr);
    write_str("), shift=");
    write_value(data != nullptr ? data->rhs_type : nullptr, rhs);
    write_str(" (");
    write_type_name(data != nullptr ? data->rhs_type : nullptr);
    write_str(")\n");
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_shift_out_of_bounds_abort(
    ShiftOutOfBoundsData* data,
    const ValueHandle lhs,
    const ValueHandle rhs
) {
    __ubsan_handle_shift_out_of_bounds(data, lhs, rhs);
    ubsan_abort();
}

void __ubsan_handle_out_of_bounds(OutOfBoundsData* data, const ValueHandle index) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("array-index-out-of-bounds", data != nullptr ? &data->loc : nullptr);
    write_str("  index=");
    write_value(data != nullptr ? data->index_type : nullptr, index);
    write_str(" out of bounds for ");
    write_type_name(data != nullptr ? data->array_type : nullptr);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_out_of_bounds_abort(OutOfBoundsData* data, const ValueHandle index) {
    __ubsan_handle_out_of_bounds(data, index);
    ubsan_abort();
}

[[noreturn]] void __ubsan_handle_builtin_unreachable(UnreachableData* data) {
    {
        UbsanGuard guard;
        begin_report("builtin-unreachable", data != nullptr ? &data->loc : nullptr);
        write_backtrace(UBSAN_FP(), UBSAN_RA());
    }
    ubsan_abort();
}

[[noreturn]] void __ubsan_handle_missing_return(UnreachableData* data) {
    {
        UbsanGuard guard;
        begin_report("missing-return", data != nullptr ? &data->loc : nullptr);
        write_backtrace(UBSAN_FP(), UBSAN_RA());
    }
    ubsan_abort();
}

void __ubsan_handle_vla_bound_not_positive(VlaBoundData* data, const ValueHandle bound) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("vla-bound-not-positive", data != nullptr ? &data->loc : nullptr);
    write_str("  bound=");
    write_value(data != nullptr ? data->type : nullptr, bound);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_vla_bound_not_positive_abort(VlaBoundData* data, const ValueHandle bound) {
    __ubsan_handle_vla_bound_not_positive(data, bound);
    ubsan_abort();
}

void __ubsan_handle_float_cast_overflow(void* raw_data, const ValueHandle from) {
    auto* data = static_cast<FloatCastOverflowDataV2*>(raw_data);
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("float-cast-overflow", data != nullptr ? &data->loc : nullptr);
    write_str("  from ");
    write_type_name(data != nullptr ? data->from_type : nullptr);
    write_str(" to ");
    write_type_name(data != nullptr ? data->to_type : nullptr);
    write_str(" (raw=");
    write_u64_hex(from);
    write_str(")\n");
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_float_cast_overflow_abort(void* raw_data, const ValueHandle from) {
    __ubsan_handle_float_cast_overflow(raw_data, from);
    ubsan_abort();
}

void __ubsan_handle_load_invalid_value(InvalidValueData* data, const ValueHandle val) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("load-invalid-value", data != nullptr ? &data->loc : nullptr);
    write_str("  type: ");
    write_type_name(data != nullptr ? data->type : nullptr);
    write_str(", raw=");
    write_u64_hex(val);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_load_invalid_value_abort(InvalidValueData* data, const ValueHandle val) {
    __ubsan_handle_load_invalid_value(data, val);
    ubsan_abort();
}

void __ubsan_handle_implicit_conversion(
    ImplicitConversionData* data,
    const ValueHandle src,
    const ValueHandle dst
) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("implicit-conversion", data != nullptr ? &data->loc : nullptr);
    write_str("  from ");
    write_type_name(data != nullptr ? data->from_type : nullptr);
    write_str(" (");
    write_value(data != nullptr ? data->from_type : nullptr, src);
    write_str(") to ");
    write_type_name(data != nullptr ? data->to_type : nullptr);
    write_str(" (");
    write_value(data != nullptr ? data->to_type : nullptr, dst);
    write_str(")\n");
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_implicit_conversion_abort(
    ImplicitConversionData* data,
    const ValueHandle src,
    const ValueHandle dst
) {
    __ubsan_handle_implicit_conversion(data, src, dst);
    ubsan_abort();
}

void __ubsan_handle_invalid_builtin(InvalidBuiltinData* data) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("invalid-builtin", data != nullptr ? &data->loc : nullptr);
    write_str("  kind=");
    write_u64_dec(data != nullptr ? data->kind : 0U);
    write_str(" (0=ctz(0), 1=clz(0))\n");
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_invalid_builtin_abort(InvalidBuiltinData* data) {
    __ubsan_handle_invalid_builtin(data);
    ubsan_abort();
}

void __ubsan_handle_nonnull_return_v1(NonNullReturnData* data, SourceLocation* loc) {
    if (!should_report(loc)) {
        return;
    }
    UbsanGuard guard;
    begin_report("nonnull-return", loc);
    if (data != nullptr) {
        write_str("  attribute at ");
        write_location(&data->attr_loc);
        write_char('\n');
    }
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_nonnull_return_v1_abort(NonNullReturnData* data, SourceLocation* loc) {
    __ubsan_handle_nonnull_return_v1(data, loc);
    ubsan_abort();
}

void __ubsan_handle_nullability_return_v1(NonNullReturnData* data, SourceLocation* loc) {
    __ubsan_handle_nonnull_return_v1(data, loc);
}

[[noreturn]] void __ubsan_handle_nullability_return_v1_abort(NonNullReturnData* data, SourceLocation* loc) {
    __ubsan_handle_nonnull_return_v1(data, loc);
    ubsan_abort();
}

void __ubsan_handle_nonnull_arg(NonNullArgData* data) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("nonnull-arg", data != nullptr ? &data->loc : nullptr);
    write_str("  null passed to nonnull parameter #");
    write_i64_dec(data != nullptr ? data->arg_index : 0);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_nonnull_arg_abort(NonNullArgData* data) {
    __ubsan_handle_nonnull_arg(data);
    ubsan_abort();
}

void __ubsan_handle_nullability_arg(NonNullArgData* data) {
    __ubsan_handle_nonnull_arg(data);
}

[[noreturn]] void __ubsan_handle_nullability_arg_abort(NonNullArgData* data) {
    __ubsan_handle_nonnull_arg(data);
    ubsan_abort();
}

void __ubsan_handle_pointer_overflow(PointerOverflowData* data, const ValueHandle base, const ValueHandle result) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("pointer-overflow", data != nullptr ? &data->loc : nullptr);
    write_str("  base=");
    write_u64_hex(base);
    write_str(", result=");
    write_u64_hex(result);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_pointer_overflow_abort(
    PointerOverflowData* data,
    const ValueHandle base,
    const ValueHandle result
) {
    __ubsan_handle_pointer_overflow(data, base, result);
    ubsan_abort();
}

void __ubsan_handle_function_type_mismatch(FunctionTypeMismatchData* data, const ValueHandle val) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("function-type-mismatch", data != nullptr ? &data->loc : nullptr);
    write_str("  callee=");
    write_u64_hex(val);
    write_str(", expected type ");
    write_type_name(data != nullptr ? data->type : nullptr);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_function_type_mismatch_abort(
    FunctionTypeMismatchData* data,
    const ValueHandle val
) {
    __ubsan_handle_function_type_mismatch(data, val);
    ubsan_abort();
}

void __ubsan_handle_cfi_check_fail(
    CfiCheckFailData* data,
    const ValueHandle function,
    const uptr vtable_is_valid
) {
    if (!should_report(data != nullptr ? &data->loc : nullptr)) {
        return;
    }
    UbsanGuard guard;
    begin_report("cfi-check-fail", data != nullptr ? &data->loc : nullptr);
    write_str("  target=");
    write_u64_hex(function);
    write_str(", vtable_valid=");
    write_u64_dec(vtable_is_valid);
    write_char('\n');
    write_backtrace(UBSAN_FP(), UBSAN_RA());
}

[[noreturn]] void __ubsan_handle_cfi_check_fail_abort(
    CfiCheckFailData* data,
    const ValueHandle function,
    const uptr vtable_is_valid
) {
    __ubsan_handle_cfi_check_fail(data, function, vtable_is_valid);
    ubsan_abort();
}

}  // extern "C"
