//
// Created by Linus on 12.07.25.
//

#include <klib/time.h>
#include <vespera/log.h>
#include <vespera/sync/spinlock.h>
#include <vespera/time.h>

namespace kernel::time {
    static Spinlock g_rtc_lock{};

    u8 cmos_read(u8 reg) {
        asm volatile("outb %0, %1" : : "a"(reg), "Nd"(CMOS_ADDRESS));
        u8 value;
        asm volatile("inb %1, %0" : "=a"(value) : "Nd"(CMOS_DATA));
        return value;
    }

    u8 bcd_to_binary(const u8 bcd) {
        return ((bcd / 16) * 10) + (bcd & 0x0F);
    }

    void read_rtc(u8& second, u8& minute, u8& hour, u8& day, u8& month, u8& year) {
        SpinlockGuardIrq guard(g_rtc_lock);

        u8 sec1 = 0, min1 = 0, hour1 = 0, day1 = 0, month1 = 0, year1 = 0;
        u8 sec2 = 0, min2 = 0, hour2 = 0, day2 = 0, month2 = 0, year2 = 0;

        constexpr u32 MAX_ATTEMPTS = 16;
        for (u32 attempt = 0; attempt < MAX_ATTEMPTS; ++attempt) {
            while (cmos_read(0x0A) & 0x80) {
            }

            sec1 = cmos_read(0x00);
            min1 = cmos_read(0x02);
            hour1 = cmos_read(0x04);
            day1 = cmos_read(0x07);
            month1 = cmos_read(0x08);
            year1 = cmos_read(0x09);

            while (cmos_read(0x0A) & 0x80) {
            }

            sec2 = cmos_read(0x00);
            min2 = cmos_read(0x02);
            hour2 = cmos_read(0x04);
            day2 = cmos_read(0x07);
            month2 = cmos_read(0x08);
            year2 = cmos_read(0x09);

            if (sec1 == sec2 && min1 == min2 && hour1 == hour2 && day1 == day2 && month1 == month2 && year1 == year2) {
                break;
            }
        }

        const u8 status_b = cmos_read(0x0B);

        second = sec1;
        minute = min1;
        hour = hour1;
        day = day1;
        month = month1;
        year = year1;

        if (!(status_b & 0x04)) {
            second = bcd_to_binary(second);
            minute = bcd_to_binary(minute);
            hour = static_cast<u8>(((hour & 0x0F) + (((hour & 0x70) / 16) * 10)) | (hour & 0x80));
            day = bcd_to_binary(day);
            month = bcd_to_binary(month);
            year = bcd_to_binary(year);
        }

        // 1 = 24h, 0 = 12h
        if (!(status_b & 0x02) && (hour & 0x80)) {
            hour = static_cast<u8>(((hour & 0x7F) + 12) % 24);
        }
    }

    void epoch_init() {
        u8 sec, min, hour, day, month, year;
        read_rtc(sec, min, hour, day, month, year);

        const u32 full_year = 2000u + year;
        const u64 unix_sec = klib::time::to_unix(full_year, month, day, hour, min, sec);
        const u64 epoch_ns = unix_sec * 1'000'000'000ULL;

        init_wall_clock(epoch_ns);

        Log::ok(
            "[RTC ] Epoch set: %u-%02u-%02u %02u:%02u:%02u UTC  (%llu s)",
            full_year,
            month,
            day,
            hour,
            min,
            sec,
            unix_sec
        );
    }

    void print_current_time() {
        u8 sec, min, hour, day, month, year;
        read_rtc(sec, min, hour, day, month, year);

        Log::info("Time: %u:%u:%u Date: %u.%u.%u", hour, min, sec, day, month, year);
    }

}  // namespace kernel::time