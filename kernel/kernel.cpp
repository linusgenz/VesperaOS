// kernel.cpp
//
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
//
// Created by Linus Genz on 02.08.25.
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

#include <klib/string.h>
#include <vespera/boot/boot.h>
#include <vespera/cpu/cpu.h>
#include <vespera/cpu/intrinsics.h>
#include <vespera/cpu/io.h>
#include <vespera/devices/block.h>
#include <vespera/devices/device_manager.h>
#include <vespera/kernel_utils.h>
#include <vespera/log.h>
#include <vespera/realm/handles.h>
#include <vespera/realm/realm_manager.h>
#include <vespera/realm/realm_ops.h>
#include <vespera/system/system_manager.h>
#include <vespera/tty/tty_device.h>
#include <vespera/types.h>
#include <vespera/unit_config.h>

#include "../include/vespera/unit/unit_manager.h"
#include "exec/elf.h"
#include "kversion.h"
#include "realm/address_space.h"
#include "scheduling/per_cpu.h"
#include "vespera/scheduling.h"

static const char* dev_type_to_str(DeviceType t) {
    switch (t) {
        case DeviceType::Block:
            return "Block";
        case DeviceType::Char:
            return "Char";
        case DeviceType::Controller:
            return "Controller";
        case DeviceType::Bus:
            return "Bus";
        case DeviceType::Logical:
            return "Logical";
        default:
            return "Other";
    }
}

static const char* class_to_str(DeviceClass c) {
    switch (c) {
        case DeviceClass::Storage:
            return "Storage";
        case DeviceClass::Usb:
            return "USB";
        case DeviceClass::Input:
            return "Input";
        case DeviceClass::Net:
            return "Net";
        case DeviceClass::Misc:
            return "Misc";
        case DeviceClass::Pseudo:
            return "Pseudo";
        default:
            return "Unknown";
    }
}

static const char* bus_to_str(BusType b) {
    switch (b) {
        case BusType::None:
            return "None";
        case BusType::Pci:
            return "PCI";
        case BusType::Usb:
            return "USB";
        case BusType::Ps2:
            return "PS2";
        case BusType::VIRTUAL:
            return "Virtual";
        default:
            return "Other";
    }
}

// Pretty-print indentation tree
static void print_indent(int depth) {
    for (int i = 0; i < depth; i++) {
        Log::print("  "); // 2 spaces per level
    }
}

static void print_device_tree(KernelDevice* dev, int depth = 0) {
    if (!dev) return;

    print_indent(depth);

    Log::print_ln(
        "[id=%u] %s (%s, class=%s, bus=%s)",
        dev->id,
        dev->name ? dev->name : "<noname>",
        dev_type_to_str(dev->type),
        class_to_str(dev->dev_class),
        bus_to_str(dev->bus_type)
    );

    // extra info
    if (dev->block && dev->type == DeviceType::Block) {
        print_indent(depth + 1);
        Log::print_ln("BlockDevice: sector=%lu", dev->block->get_sector_size());
    }

    // recursively print children
    for (auto* child : dev->children) {
        print_device_tree(child, depth + 1);
    }
}

void debug_print_all_devices() {
    using namespace kernel;

    auto list = DeviceManager::get_all_devices();

    Log::print_ln("=== Registered Devices (%u) ===", DeviceManager::get_kernel_device_count());

    // Only print root-level devices (those without parent)
    for (auto* dev : list) {
        if (dev && dev->parent == nullptr) {
            print_device_tree(dev, 0);
        }
    }

    Log::print_ln("==============================");
}

namespace {
    constexpr usize INIT_CMDLINE_MAX = 512;
    constexpr usize INIT_MAX_ARGS = 32;

    struct InitBootConfig {
        const char* path{nullptr};
        const char* name{nullptr};
        bool poweroff_on_exit{false};
        const char* extra_args[INIT_MAX_ARGS]{};
        usize extra_argc{0};
    };

    char g_init_cmdline_buf[INIT_CMDLINE_MAX];

    bool starts_with(const char* s, const char* prefix) {
        if (!s || !prefix) {
            return false;
        }
        while (*prefix) {
            if (*s != *prefix) {
                return false;
            }
            ++s;
            ++prefix;
        }
        return true;
    }

    InitBootConfig parse_init_cmdline(const char* cmdline) {
        InitBootConfig cfg{};
        if (!cmdline || cmdline[0] == '\0') {
            return cfg;
        }

        usize len = 0;
        while (cmdline[len] != '\0' && len < INIT_CMDLINE_MAX - 1) {
            g_init_cmdline_buf[len] = cmdline[len];
            ++len;
        }
        g_init_cmdline_buf[len] = '\0';

        bool parsing_extra = false;
        char* p = g_init_cmdline_buf;
        while (*p != '\0') {
            while (*p == ' ' || *p == '\t') {
                ++p;
            }
            if (*p == '\0') {
                break;
            }

            char* tok = p;
            while (*p != '\0' && *p != ' ' && *p != '\t') {
                ++p;
            }
            if (*p != '\0') {
                *p = '\0';
                ++p;
            }

            if (parsing_extra) {
                if (cfg.extra_argc < INIT_MAX_ARGS - 2) {
                    cfg.extra_args[cfg.extra_argc++] = tok;
                }
                continue;
            }

            if (strcmp(tok, "--") == 0) {
                parsing_extra = true;
            } else if (starts_with(tok, "init=")) {
                const char* val = tok + 5;
                if (val[0] != '\0') {
                    cfg.path = val;
                }
            } else if (starts_with(tok, "init_name=")) {
                const char* val = tok + 10;
                if (val[0] != '\0') {
                    cfg.name = val;
                }
            } else if (strcmp(tok, "init_exit=poweroff") == 0) {
                cfg.poweroff_on_exit = true;
            }
        }

        return cfg;
    }
}  // namespace

extern "C" [[noreturn]] void kernel_main(BootInfo* boot_info) {
    Log::disable_debug();
    initialize_kernel(boot_info);
    char vendor[13];
    kernel::cpu::get_vendor(vendor);
    Log::info("CPU Vendor: %s", vendor);
    char brand[49];
    kernel::cpu::get_brand(brand);
    Log::info("CPU Brand: %s", brand);
    Log::ok("Kernel initialized successfully");
    Log::info("Kernel version: %s", get_kernel_version());

    const InitBootConfig init_cfg = parse_init_cmdline(boot_info ? boot_info->cmdline : nullptr);
    RealmManager::set_init_exit_poweroff(init_cfg.poweroff_on_exit);

    constexpr RealmConfig realm_config_shell = {
        .name         = "initium",
        .memory_limit = 0,
        .capabilities = CAP_DEVICE_ACCESS | CAP_RW,
        .max_units    = 16,
        .is_user      = true,
    };
    Realm* shell_realm = RealmManager::create(&realm_config_shell);
    TtyDevice* default_tty = kernel::tty::get_default_tty();
    kernel::realm::set_controlling_tty(shell_realm, default_tty);
    const char* init_stdio_path = (default_tty && default_tty->tty_dev_path())
                                      ? default_tty->tty_dev_path()
                                      : "/dev/tty0";
    kernel::realm::handles::setup_stdio(shell_realm, init_stdio_path);
    kernel::realm::handles::setup_vbus(shell_realm);

    const char* argv_init[INIT_MAX_ARGS + 2]{};
    ElfLoader::LoadResult result{};

    if (boot_info && boot_info->init_module_data && boot_info->init_module_size > 0) {
        const char* mod_name = init_cfg.name ? init_cfg.name : "poc";
        Log::info("[INIT] Loading starting realm from Limine module '%s' (%lu bytes)", mod_name, boot_info->init_module_size);
        result = ElfLoader::load_from_memory(
            boot_info->init_module_data, boot_info->init_module_size, mod_name, 0x400000, shell_realm
        );
        argv_init[0] = mod_name;
        for (usize i = 0; i < init_cfg.extra_argc; ++i) {
            argv_init[i + 1] = init_cfg.extra_args[i];
        }
        argv_init[init_cfg.extra_argc + 1] = nullptr;
    } else if (init_cfg.path) {
        Log::info("[INIT] Loading starting realm from cmdline path '%s'", init_cfg.path);
        result = ElfLoader::load(init_cfg.path, 0x400000, shell_realm);
        argv_init[0] = init_cfg.name ? init_cfg.name : init_cfg.path;
        for (usize i = 0; i < init_cfg.extra_argc; ++i) {
            argv_init[i + 1] = init_cfg.extra_args[i];
        }
        argv_init[init_cfg.extra_argc + 1] = nullptr;
    } else {
        result = ElfLoader::load("/bin/lua", 0x400000, shell_realm);
        argv_init[0] = "lua";
        argv_init[1] = "/etc/init.lua";
        argv_init[2] = nullptr;
    }

    if (!result.success) {
        Log::error("Failed to load elf binary: %s", result.error_message);
        if (init_cfg.poweroff_on_exit) {
            Log::info("[VESPERA_INIT_EXIT] code=127");
            if (kernel::cpu::in_qemu()) {
                constexpr u16 QEMU_DEBUG_EXIT_PORT = 0xf4;
                outl(QEMU_DEBUG_EXIT_PORT, 127);
            }
            kernel::cpu::halt_forever();
        }
    }

    const char* envp_init[] = {"PATH=/bin", "LUA_PATH=/etc/lib/?.lua", nullptr};

    const AuxVectorInfo aux_info = {
        .phdr_vaddr  = result.phdr_vaddr,
        .phent       = result.phent,
        .phnum       = result.phnum,
        .entry_point = reinterpret_cast<uptr>(result.entry_point),
        .has_interp  = result.has_interp,
        .interp_base = result.interp_base,
    };

    const UnitConfig uc = {
        .name                 = "init",
        .cpu_id               = CPU_ANY,
        .priority             = 10,
        .stack_size           = DEFAULT_UNIT_KERNEL_STACK_SIZE,
        .is_idle              = false,
        .is_user              = true,
        .is_main_unit         = true,
        .user_stack_size      = 0,
        .auto_schedule        = false,
        .argv                 = argv_init,
        .envp                 = envp_init,
        .has_aux_info         = true,
        .aux_info             = aux_info,
    };

    void* start_entry = result.has_interp ? result.interp_entry : result.entry_point;

    kernel::realm::init_tls_region(shell_realm, result.load_end);

    Unit* shell_unit =
        UnitManager::create(kernel::realm::get_id(shell_realm), reinterpret_cast<unit_entry_t>(start_entry), nullptr, &uc);
    if (shell_unit) {
        kernel::realm::init_heap_after_tls(shell_realm);
    }

    kernel::SystemManager::set_system_initialized();
    kernel::SystemManager::get_system_terminal()->set_cursor_visible(true);
    //  Debug_PrintAllDevices();
    per_cpu_init(0);
    if (shell_unit) {
        kernel::cpu::memory_fence();
        kernel::scheduling::add_unit(shell_unit);
    }
    kernel::scheduling::enable_on_cpu(0);

    while (true);
}
