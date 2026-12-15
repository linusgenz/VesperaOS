// profiler.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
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

#include <vespera/debug/profiler.h>

#include <cpu/cpu_manager.h>
#include <drivers/serial/serial.h>
#include <klib/string.h>
#include <units/unit.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/sys/syscall_numbers.h>
#include <vespera/time.h>
#include <vespera/unit/unit_manager.h>

#include "vespera/log.h"

#if ENABLE_DEBUG_FAULT
#include "debug/symbols.h"
#endif

namespace kernel::debug::profiler {

    volatile bool g_enabled = false;

    namespace {

        constexpr usize PROF_MAX_CPUS      = 32;
        constexpr usize PROF_MAX_SYSCALLS  = 512;
        constexpr usize PROF_RIP_RING_SIZE = 256;
        constexpr usize PROF_LOCK_SLOTS    = 32;
        constexpr usize PROF_MERGED_LOCKS  = 64;
        constexpr usize PROF_MERGED_SYMS   = 128;
        constexpr usize PROF_MMAP_BUCKETS  = 6;

        struct MmapHistData {
            u64 count[PROF_MMAP_BUCKETS];
            u64 bytes[PROF_MMAP_BUCKETS];
            u64 anon_calls;
            u64 backed_calls;
        };

        struct alignas(64) CpuProfData {
            u64 ticks_total;
            u64 ticks_idle;
            u64 ticks_user;
            u64 ticks_kernel;
            u64 ctx_switches;
            u64 rq_depth_sum;
            u64 rq_depth_max;
            u64 rq_wait_count;
            u64 rq_wait_total_ns;
            u64 rq_wait_max_ns;
            u64 page_faults;
            u64 page_fault_total_ns;
            u64 page_fault_max_ns;
            u64 rip_count;
            u64 rip_samples[PROF_RIP_RING_SIZE];
        };

        struct SyscallProfData {
            u64 calls;
            u64 total_ns;
            u64 max_ns;
        };

        struct LockSlot {
            char name[24];
            u64 contentions;
            u64 total_ns;
            u64 max_ns;
            u64 total_spins;
        };

        struct alignas(64) CpuLockTable {
            LockSlot slots[PROF_LOCK_SLOTS];
            u32 used;
            u64 overflow_contentions;
            u64 overflow_ns;
        };

        CpuProfData g_cpu[PROF_MAX_CPUS]{};
        SyscallProfData g_syscalls[PROF_MAX_SYSCALLS]{};
        CpuLockTable g_locks[PROF_MAX_CPUS]{};
        MmapHistData g_mmap_hist{};

        u64 g_start_ns = 0;
        u64 g_end_ns   = 0;

        volatile u32 g_toggle_busy = 0;

        void atomic_max_u64(u64* dst, const u64 val) {
            u64 cur = __atomic_load_n(dst, __ATOMIC_RELAXED);
            while (val > cur) {
                if (__atomic_compare_exchange_n(dst, &cur, val, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                    break;
                }
            }
        }

        void sputs(const char* s) {
            if (s) {
                serial::write(s, strlen(s));
                Log::log_dbc("%s", s);
            }
        }

        void copy_lock_name(char (&dst)[24], const char* src) {
            if (!src || !src[0]) {
                strcpy(dst, "unnamed");
                return;
            }
            usize i = 0;
            for (; i < sizeof(dst) - 1 && src[i] != '\0'; ++i) {
                dst[i] = src[i];
            }
            dst[i] = '\0';
        }

        void reset_all() {
            memset(g_cpu, 0, sizeof(g_cpu));
            memset(g_syscalls, 0, sizeof(g_syscalls));
            memset(g_locks, 0, sizeof(g_locks));
            memset(&g_mmap_hist, 0, sizeof(g_mmap_hist));
            UnitManager::profiler_snapshot_units();
        }

        void dump_report() {
            const u64 window_ns = (g_end_ns > g_start_ns) ? (g_end_ns - g_start_ns) : 1;
            const u64 window_ms = window_ns / 1'000'000ULL;
            char buf[320];

            int n = snprintf(
                buf, sizeof(buf),
                "\n================ [F10] KERNEL PROFILER REPORT (window=%llu ms) ================\n",
                static_cast<unsigned long long>(window_ms)
            );
            if (n > 0) serial::write(buf, static_cast<usize>(n));

            // 1. Per-CPU Summary
            sputs("--- Per-CPU Utilization & Scheduling Latency ---\n");
            const u32 total_cpus = cpu_manager::total_cpus;
            u64 sum_pf = 0, sum_pf_ns = 0, max_pf_ns = 0;

            for (u32 c = 0; c < total_cpus && c < PROF_MAX_CPUS; ++c) {
                const auto* ci = cpu_manager::get_cpu_info_by_index(c);
                if (!ci || ci->state != cpu_manager::CpuState::Online) continue;
                const CpuProfData& d = g_cpu[c];
                const u64 ticks = d.ticks_total ? d.ticks_total : 1;
                const u64 pct_user = (d.ticks_user * 100ULL) / ticks;
                const u64 pct_kern = (d.ticks_kernel * 100ULL) / ticks;
                const u64 pct_idle = (d.ticks_idle * 100ULL) / ticks;
                const u64 avg_rq_x10 = (d.rq_depth_sum * 10ULL) / ticks;
                const u64 avg_wait_us = d.rq_wait_count ? (d.rq_wait_total_ns / d.rq_wait_count) / 1000ULL : 0;
                const u64 max_wait_us = d.rq_wait_max_ns / 1000ULL;

                sum_pf += d.page_faults;
                sum_pf_ns += d.page_fault_total_ns;
                if (d.page_fault_max_ns > max_pf_ns) max_pf_ns = d.page_fault_max_ns;

                n = snprintf(
                    buf, sizeof(buf),
                    "  CPU %u: ticks=%-4llu user=%3llu%% kern=%3llu%% idle=%3llu%% | ctx=%-6llu | rq_avg=%llu.%llu max=%llu | rq_wait avg=%llu.%03llums max=%llu.%03llums | pf=%llu\n",
                    c,
                    static_cast<unsigned long long>(d.ticks_total),
                    static_cast<unsigned long long>(pct_user),
                    static_cast<unsigned long long>(pct_kern),
                    static_cast<unsigned long long>(pct_idle),
                    static_cast<unsigned long long>(d.ctx_switches),
                    static_cast<unsigned long long>(avg_rq_x10 / 10ULL),
                    static_cast<unsigned long long>(avg_rq_x10 % 10ULL),
                    static_cast<unsigned long long>(d.rq_depth_max),
                    static_cast<unsigned long long>(avg_wait_us / 1000ULL),
                    static_cast<unsigned long long>(avg_wait_us % 1000ULL),
                    static_cast<unsigned long long>(max_wait_us / 1000ULL),
                    static_cast<unsigned long long>(max_wait_us % 1000ULL),
                    static_cast<unsigned long long>(d.page_faults)
                );
                if (n > 0) serial::write(buf, static_cast<usize>(n));
            }

            if (sum_pf > 0) {
                const u64 avg_pf_us = (sum_pf_ns / sum_pf) / 1000ULL;
                n = snprintf(
                    buf, sizeof(buf),
                    "  PageFaults total=%llu total_time=%llu ms avg=%llu us max=%llu us\n",
                    static_cast<unsigned long long>(sum_pf),
                    static_cast<unsigned long long>(sum_pf_ns / 1'000'000ULL),
                    static_cast<unsigned long long>(avg_pf_us),
                    static_cast<unsigned long long>(max_pf_ns / 1000ULL)
                );
                if (n > 0) serial::write(buf, static_cast<usize>(n));
            }

            const u64 mmap_anon = __atomic_load_n(&g_mmap_hist.anon_calls, __ATOMIC_RELAXED);
            const u64 mmap_backed = __atomic_load_n(&g_mmap_hist.backed_calls, __ATOMIC_RELAXED);
            if (mmap_anon + mmap_backed > 0) {
                static constexpr const char* kBucketNames[PROF_MMAP_BUCKETS] = {
                    "<=4K", "4K-32K", "32K-128K", "128K-512K", "512K-2M", ">=2M"
                };
                n = snprintf(
                    buf, sizeof(buf),
                    "  mmap Sizes (anon=%llu backed=%llu):",
                    static_cast<unsigned long long>(mmap_anon),
                    static_cast<unsigned long long>(mmap_backed)
                );
                if (n > 0) serial::write(buf, static_cast<usize>(n));
                for (usize b = 0; b < PROF_MMAP_BUCKETS; ++b) {
                    const u64 cnt = __atomic_load_n(&g_mmap_hist.count[b], __ATOMIC_RELAXED);
                    const u64 mb  = __atomic_load_n(&g_mmap_hist.bytes[b], __ATOMIC_RELAXED) / (1024ULL * 1024ULL);
                    n = snprintf(
                        buf, sizeof(buf),
                        " %s=%llu(%lluM)",
                        kBucketNames[b],
                        static_cast<unsigned long long>(cnt),
                        static_cast<unsigned long long>(mb)
                    );
                    if (n > 0) serial::write(buf, static_cast<usize>(n));
                }
                sputs("\n");
            }

            // 2. Top Units by CPU time delta
            UnitManager::profiler_dump_top_units(window_ns);

            // 3. Top Syscalls (by total wall time & max latency)
            sputs("--- Top Syscalls (by total wall time, incl. blocking wait) ---\n");
            struct SysSummary {
                u32 num;
                u64 calls;
                u64 total_ns;
                u64 max_ns;
            };
            static SysSummary sys_list[PROF_MAX_SYSCALLS];
            usize sys_count = 0;
            for (u32 i = 0; i < PROF_MAX_SYSCALLS; ++i) {
                const u64 calls = __atomic_load_n(&g_syscalls[i].calls, __ATOMIC_RELAXED);
                if (calls == 0) continue;
                sys_list[sys_count++] = {
                    i,
                    calls,
                    __atomic_load_n(&g_syscalls[i].total_ns, __ATOMIC_RELAXED),
                    __atomic_load_n(&g_syscalls[i].max_ns, __ATOMIC_RELAXED),
                };
            }
            // Partial selection sort: top 15 by total_ns
            const usize top_sys = (sys_count < 15) ? sys_count : 15;
            for (usize i = 0; i < top_sys; ++i) {
                usize best = i;
                for (usize j = i + 1; j < sys_count; ++j) {
                    if (sys_list[j].total_ns > sys_list[best].total_ns) best = j;
                }
                if (best != i) {
                    const SysSummary tmp = sys_list[i];
                    sys_list[i] = sys_list[best];
                    sys_list[best] = tmp;
                }
                const SysSummary& s = sys_list[i];
                const u64 avg_us = (s.total_ns / s.calls) / 1000ULL;
                const u64 max_us = s.max_ns / 1000ULL;
                n = snprintf(
                    buf, sizeof(buf),
                    "  #%-3u %-16s calls=%-8llu total=%6llu.%03llums avg=%7llu us max=%5llu.%03llums\n",
                    s.num,
                    syscall_name(s.num),
                    static_cast<unsigned long long>(s.calls),
                    static_cast<unsigned long long>(s.total_ns / 1'000'000ULL),
                    static_cast<unsigned long long>((s.total_ns / 1000ULL) % 1000ULL),
                    static_cast<unsigned long long>(avg_us),
                    static_cast<unsigned long long>(max_us / 1000ULL),
                    static_cast<unsigned long long>(max_us % 1000ULL)
                );
                if (n > 0) serial::write(buf, static_cast<usize>(n));
            }

            // 4. Top Contended Spinlocks (merged across CPUs)
            sputs("--- Top Contended Spinlocks ---\n");
            static LockSlot merged_locks[PROF_MERGED_LOCKS];
            usize merged_count = 0;
            u64 overflow_cnt = 0;
            u64 overflow_ns = 0;

            for (u32 c = 0; c < total_cpus && c < PROF_MAX_CPUS; ++c) {
                const CpuLockTable& tbl = g_locks[c];
                overflow_cnt += tbl.overflow_contentions;
                overflow_ns += tbl.overflow_ns;
                const u32 used = (tbl.used < PROF_LOCK_SLOTS) ? tbl.used : PROF_LOCK_SLOTS;
                for (u32 s = 0; s < used; ++s) {
                    const LockSlot& src = tbl.slots[s];
                    if (src.contentions == 0) continue;

                    usize idx = merged_count;
                    for (usize m = 0; m < merged_count; ++m) {
                        if (strcmp(merged_locks[m].name, src.name) == 0) {
                            idx = m;
                            break;
                        }
                    }
                    if (idx == merged_count) {
                        if (merged_count < PROF_MERGED_LOCKS) {
                            merged_locks[merged_count] = src;
                            ++merged_count;
                        } else {
                            overflow_cnt += src.contentions;
                            overflow_ns += src.total_ns;
                        }
                    } else {
                        merged_locks[idx].contentions += src.contentions;
                        merged_locks[idx].total_ns += src.total_ns;
                        merged_locks[idx].total_spins += src.total_spins;
                        if (src.max_ns > merged_locks[idx].max_ns) {
                            merged_locks[idx].max_ns = src.max_ns;
                        }
                    }
                }
            }

            if (merged_count == 0) {
                sputs("  (no contended spinlocks recorded)\n");
            } else {
                const usize top_locks = (merged_count < 15) ? merged_count : 15;
                for (usize i = 0; i < top_locks; ++i) {
                    usize best = i;
                    for (usize j = i + 1; j < merged_count; ++j) {
                        if (merged_locks[j].total_ns > merged_locks[best].total_ns) best = j;
                    }
                    if (best != i) {
                        const LockSlot tmp = merged_locks[i];
                        merged_locks[i] = merged_locks[best];
                        merged_locks[best] = tmp;
                    }
                    const LockSlot& l = merged_locks[i];
                    const u64 total_us = l.total_ns / 1000ULL;
                    const u64 max_us = l.max_ns / 1000ULL;
                    n = snprintf(
                        buf, sizeof(buf),
                        "  %-22s cont=%-7llu total=%5llu.%03llums max=%4llu.%03llums spins=%llu\n",
                        l.name,
                        static_cast<unsigned long long>(l.contentions),
                        static_cast<unsigned long long>(total_us / 1000ULL),
                        static_cast<unsigned long long>(total_us % 1000ULL),
                        static_cast<unsigned long long>(max_us / 1000ULL),
                        static_cast<unsigned long long>(max_us % 1000ULL),
                        static_cast<unsigned long long>(l.total_spins)
                    );
                    if (n > 0) serial::write(buf, static_cast<usize>(n));
                }
            }
            if (overflow_cnt > 0) {
                n = snprintf(
                    buf, sizeof(buf),
                    "  (overflow: cont=%llu total=%llu us)\n",
                    static_cast<unsigned long long>(overflow_cnt),
                    static_cast<unsigned long long>(overflow_ns / 1000ULL)
                );
                if (n > 0) serial::write(buf, static_cast<usize>(n));
            }

            // 5. Top Kernel RIP Hotspots (from APIC timer tick samples)
            sputs("--- Top Kernel RIP Hotspots (timer samples) ---\n");
            struct RipBucket {
                u64 key_addr;
                const char* sym_name;
                usize sym_len;
                u64 hits;
            };
            static RipBucket rip_buckets[PROF_MERGED_SYMS];
            usize rip_bucket_count = 0;
            u64 total_kernel_samples = 0;

            for (u32 c = 0; c < total_cpus && c < PROF_MAX_CPUS; ++c) {
                const CpuProfData& d = g_cpu[c];
                const u64 stored = (d.rip_count < PROF_RIP_RING_SIZE) ? d.rip_count : PROF_RIP_RING_SIZE;
                for (u64 k = 0; k < stored; ++k) {
                    const u64 rip = d.rip_samples[k];
                    if (rip == 0) continue;
                    ++total_kernel_samples;

                    u64 key = rip & ~0x3FULL;
                    const char* sname = nullptr;
                    usize slen = 0;
#if ENABLE_DEBUG_FAULT
                    const Symbol sym = lookup_symbol(rip);
                    if (sym.name && sym.len > 0) {
                        key = sym.addr;
                        sname = sym.name;
                        slen = sym.len;
                    }
#endif
                    usize idx = rip_bucket_count;
                    for (usize b = 0; b < rip_bucket_count; ++b) {
                        if (rip_buckets[b].key_addr == key) {
                            idx = b;
                            break;
                        }
                    }
                    if (idx == rip_bucket_count) {
                        if (rip_bucket_count < PROF_MERGED_SYMS) {
                            rip_buckets[rip_bucket_count++] = {key, sname, slen, 1};
                        }
                    } else {
                        ++rip_buckets[idx].hits;
                    }
                }
            }

            if (total_kernel_samples == 0) {
                sputs("  (no kernel-mode timer samples)\n");
            } else {
                const usize top_rips = (rip_bucket_count < 15) ? rip_bucket_count : 15;
                for (usize i = 0; i < top_rips; ++i) {
                    usize best = i;
                    for (usize j = i + 1; j < rip_bucket_count; ++j) {
                        if (rip_buckets[j].hits > rip_buckets[best].hits) best = j;
                    }
                    if (best != i) {
                        const RipBucket tmp = rip_buckets[i];
                        rip_buckets[i] = rip_buckets[best];
                        rip_buckets[best] = tmp;
                    }
                    const RipBucket& rb = rip_buckets[i];
                    const u64 pct = (rb.hits * 100ULL) / total_kernel_samples;
                    if (rb.sym_name && rb.sym_len > 0) {
                        char name_copy[96];
                        const usize clen = (rb.sym_len < sizeof(name_copy) - 1) ? rb.sym_len : (sizeof(name_copy) - 1);
                        memcpy(name_copy, rb.sym_name, clen);
                        name_copy[clen] = '\0';
                        n = snprintf(
                            buf, sizeof(buf),
                            "  %3llu%% (%4llu hits) 0x%llx %s\n",
                            static_cast<unsigned long long>(pct),
                            static_cast<unsigned long long>(rb.hits),
                            static_cast<unsigned long long>(rb.key_addr),
                            name_copy
                        );
                    } else {
                        n = snprintf(
                            buf, sizeof(buf),
                            "  %3llu%% (%4llu hits) 0x%llx\n",
                            static_cast<unsigned long long>(pct),
                            static_cast<unsigned long long>(rb.hits),
                            static_cast<unsigned long long>(rb.key_addr)
                        );
                    }
                    if (n > 0) serial::write(buf, static_cast<usize>(n));
                }
            }

            sputs("==============================================================================\n");
        }

    }  // namespace

    void toggle_from_irq() {
        if (__atomic_exchange_n(&g_toggle_busy, 1u, __ATOMIC_ACQ_REL) != 0) {
            return;
        }

        if (!__atomic_load_n(&g_enabled, __ATOMIC_ACQUIRE)) {
            reset_all();
            g_start_ns = kernel::time::get_uptime_ns();
            __atomic_store_n(&g_enabled, true, __ATOMIC_RELEASE);
            sputs("\n[PROFILER] STARTED (press F10 again to stop & dump)\n");
        } else {
            __atomic_store_n(&g_enabled, false, __ATOMIC_RELEASE);
            g_end_ns = kernel::time::get_uptime_ns();
            dump_report();
        }

        __atomic_store_n(&g_toggle_busy, 0u, __ATOMIC_RELEASE);
    }

    void record_tick(const u8 cpu_id, const bool is_idle, const bool is_user_mode, const u64 rip, const usize rq_depth) {
        if (!is_enabled() || cpu_id >= PROF_MAX_CPUS) return;

        CpuProfData& d = g_cpu[cpu_id];
        ++d.ticks_total;
        d.rq_depth_sum += rq_depth;
        if (rq_depth > d.rq_depth_max) d.rq_depth_max = rq_depth;

        if (is_idle) {
            ++d.ticks_idle;
        } else if (is_user_mode) {
            ++d.ticks_user;
        } else {
            ++d.ticks_kernel;
            const u64 idx = d.rip_count++;
            d.rip_samples[idx % PROF_RIP_RING_SIZE] = rip;
        }
    }

    void record_ctx_switch(const u8 cpu_id, Unit* next, const u64 now_ns) {
        if (!next) return;

        const u64 ready_since = next->ready_since_ns;
        next->ready_since_ns = 0;

        if (!is_enabled() || cpu_id >= PROF_MAX_CPUS) return;

        CpuProfData& d = g_cpu[cpu_id];
        ++d.ctx_switches;

        if (!next->is_idle) {
            ++next->prof_ctx_switches;
            if (ready_since != 0 && now_ns > ready_since) {
                const u64 wait_ns = now_ns - ready_since;
                ++d.rq_wait_count;
                d.rq_wait_total_ns += wait_ns;
                if (wait_ns > d.rq_wait_max_ns) d.rq_wait_max_ns = wait_ns;
                if (wait_ns > next->prof_rq_wait_max_ns) next->prof_rq_wait_max_ns = wait_ns;
            }
        }
    }

    void record_syscall(const u64 syscall_num, const u64 duration_ns) {
        if (!is_enabled() || syscall_num >= PROF_MAX_SYSCALLS) return;

        SyscallProfData& s = g_syscalls[syscall_num];
        __atomic_fetch_add(&s.calls, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&s.total_ns, duration_ns, __ATOMIC_RELAXED);
        atomic_max_u64(&s.max_ns, duration_ns);
    }

    void record_page_fault(const u8 cpu_id, const u64 duration_ns) {
        if (!is_enabled() || cpu_id >= PROF_MAX_CPUS) return;

        CpuProfData& d = g_cpu[cpu_id];
        ++d.page_faults;
        d.page_fault_total_ns += duration_ns;
        if (duration_ns > d.page_fault_max_ns) d.page_fault_max_ns = duration_ns;
    }

    void record_mmap(const usize length, const bool is_anon) {
        if (!is_enabled()) return;

        usize bucket = 0;
        if (length <= 4096ULL) {
            bucket = 0;
        } else if (length <= 32ULL * 1024ULL) {
            bucket = 1;
        } else if (length <= 128ULL * 1024ULL) {
            bucket = 2;
        } else if (length <= 512ULL * 1024ULL) {
            bucket = 3;
        } else if (length < 2ULL * 1024ULL * 1024ULL) {
            bucket = 4;
        } else {
            bucket = 5;
        }

        __atomic_fetch_add(&g_mmap_hist.count[bucket], 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_mmap_hist.bytes[bucket], static_cast<u64>(length), __ATOMIC_RELAXED);
        if (is_anon) {
            __atomic_fetch_add(&g_mmap_hist.anon_calls, 1ULL, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&g_mmap_hist.backed_calls, 1ULL, __ATOMIC_RELAXED);
        }
    }

    void record_spinlock_contention(const char* name, const u64 wait_ns, const u64 spins) {
        if (!is_enabled()) return;

        const u64 flags = kernel::cpu::save_and_disable_interrupts();
        const u8 cpu_id = cpu_manager::get_current_cpu_id();
        if (cpu_id < PROF_MAX_CPUS) {
            CpuLockTable& tbl = g_locks[cpu_id];
            const char* key = (name && name[0]) ? name : "unnamed";

            u32 idx = tbl.used;
            for (u32 i = 0; i < tbl.used; ++i) {
                if (strcmp(tbl.slots[i].name, key) == 0) {
                    idx = i;
                    break;
                }
            }

            if (idx < tbl.used) {
                LockSlot& s = tbl.slots[idx];
                ++s.contentions;
                s.total_ns += wait_ns;
                s.total_spins += spins;
                if (wait_ns > s.max_ns) s.max_ns = wait_ns;
            } else if (tbl.used < PROF_LOCK_SLOTS) {
                LockSlot& s = tbl.slots[tbl.used++];
                copy_lock_name(s.name, key);
                s.contentions = 1;
                s.total_ns = wait_ns;
                s.max_ns = wait_ns;
                s.total_spins = spins;
            } else {
                ++tbl.overflow_contentions;
                tbl.overflow_ns += wait_ns;
            }
        }
        kernel::cpu::restore_interrupts(flags);
    }

    const char* syscall_name(const u64 num) {
        switch (num) {
            case SYSCALL_READ:             return "read";
            case SYSCALL_WRITE:            return "write";
            case SYSCALL_OPEN:             return "open";
            case SYSCALL_CLOSE:            return "close";
            case SYSCALL_STAT:             return "stat";
            case SYSCALL_FSTAT:            return "fstat";
            case SYSCALL_POLL:             return "poll";
            case SYSCALL_SEEK:             return "seek";
            case SYSCALL_MMAP:             return "mmap";
            case SYSCALL_MPROTECT:         return "mprotect";
            case SYSCALL_MUNMAP:           return "munmap";
            case SYSCALL_BRK:              return "brk";
            case SYSCALL_SIGACTION:        return "sigaction";
            case SYSCALL_SIGPROCMASK:      return "sigprocmask";
            case SYSCALL_SIGRETURN:        return "sigreturn";
            case SYSCALL_IOCTL:            return "ioctl";
            case SYSCALL_PIPE:             return "pipe";
            case SYSCALL_YIELD:            return "yield";
            case SYSCALL_MSYNC:            return "msync";
            case SYSCALL_DUP:              return "dup";
            case SYSCALL_DUP2:             return "dup2";
            case SYSCALL_DUP3:             return "dup3";
            case SYSCALL_NANOSLEEP:        return "nanosleep";
            case SYSCALL_GETITIMER:        return "getitimer";
            case SYSCALL_SETITIMER:        return "setitimer";
            case SYSCALL_GETRID:           return "getrid";
            case SYSCALL_SOCKET:           return "socket";
            case SYSCALL_CONNECT:          return "connect";
            case SYSCALL_ACCEPT4:          return "accept4";
            case SYSCALL_SENDMSG:          return "sendmsg";
            case SYSCALL_RECVMSG:          return "recvmsg";
            case SYSCALL_BIND:             return "bind";
            case SYSCALL_LISTEN:           return "listen";
            case SYSCALL_SOCKETPAIR:       return "socketpair";
            case SYSCALL_UNIT_SPAWN:       return "unit_spawn";
            case SYSCALL_EXIT:             return "exit";
            case SYSCALL_WAIT:             return "wait";
            case SYSCALL_KILL:             return "kill";
            case SYSCALL_SPAWN:            return "spawn";
            case SYSCALL_GETCWD:           return "getcwd";
            case SYSCALL_CHDIR:            return "chdir";
            case SYSCALL_FCHDIR:           return "fchdir";
            case SYSCALL_RENAME:           return "rename";
            case SYSCALL_MKDIR:            return "mkdir";
            case SYSCALL_RMDIR:            return "rmdir";
            case SYSCALL_CREATE:           return "create";
            case SYSCALL_UNLINK:           return "unlink";
            case SYSCALL_GETTIMEOFDAY:     return "gettimeofday";
            case SYSCALL_SYSINFO:          return "sysinfo";
            case SYSCALL_ARCH_PRCTL:       return "arch_prctl";
            case SYSCALL_GETUNID:          return "getunid";
            case SYSCALL_TIME:             return "time";
            case SYSCALL_FUTEX:            return "futex";
            case SYSCALL_SCHED_SETAFFINITY:return "sched_setaff";
            case SYSCALL_SCHED_GETAFFINITY:return "sched_getaff";
            case SYSCALL_READDIR:          return "readdir";
            case SYSCALL_CLOCK_GETTIME:    return "clock_gettime";
            case SYSCALL_CLOCK_NANOSLEEP:  return "clock_nanosleep";
            case SYSCALL_EXIT_GROUP:       return "exit_group";
            case SYSCALL_OPENAT:           return "openat";
            case SYSCALL_TIMERFD_CREATE:   return "timerfd_create";
            case SYSCALL_TIMERFD_SETTIME:  return "timerfd_settime";
            case SYSCALL_TIMERFD_GETTIME:  return "timerfd_gettime";
            case SYSCALL_SIGNALFD4:        return "signalfd4";
            case SYSCALL_EVENTFD2:         return "eventfd2";
            case SYSCALL_CHANNEL_CREATE:   return "ch_create";
            case SYSCALL_CHANNEL_SEND:     return "ch_send";
            case SYSCALL_CHANNEL_RECEIVE:  return "ch_recv";
            case SYSCALL_SHM_OPEN:         return "shm_open";
            case SYSCALL_SHM_UNLINK:       return "shm_unlink";
            case SYSCALL_HANDLE_TRUNCATE:  return "truncate";
            case SYSCALL_MEMFD_CREATE:     return "memfd_create";
            case SYSCALL_CHRONOS_CHECKPOINT:return "chronos_cp";
            case SYSCALL_CHRONOS_SUMMARY:  return "chronos_sum";
            case SYSCALL_JOIN_UNIT:        return "join_unit";
            case SYSCALL_UNIT_INFO:        return "unit_info";
            default:                       return "other";
        }
    }

}  // namespace kernel::debug::profiler
