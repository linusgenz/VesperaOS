# kernel/CMakeLists.txt
#
# Builds:
#   libmath          – freestanding math OBJECT library
#   kernel_core_lib  – core kernel OBJECT library
#   kernel.elf       – final linked kernel image
#                      (consumes all module OBJECT libraries)
#
# Include rules for kernel_core_lib
# ──────────────────────────────────
#   PRIVATE  → kernel/       (internal headers – never exported)
#   PUBLIC   → include/      (cross-module public API only)
#
# arch/, drivers/, filesystem/ are NOT in the include path here.
# If kernel code needs something from those modules it must go
# through a header under include/vespera/.

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/acpi acpi_build)

# ── libmath (compiled with -O2, separate from kernel debug flags) ──
file(GLOB_RECURSE LIBMATH_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../lib/math/*.cpp")

add_library(libmath OBJECT ${LIBMATH_SOURCES})

target_link_libraries(libmath PRIVATE vespera_kernel_flags)
target_compile_options(libmath PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:-w>
)
target_include_directories(libmath PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
        ${VesperaOS_BINARY_DIR}
)

# ── Collect kernel core sources ───────────────────────────────────
collect_cpp(KERNEL_CPP_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../lib
        ${CMAKE_CURRENT_SOURCE_DIR}/../log
)
collect_asm(KERNEL_ASM_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Remove sources that belong to separate targets
list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/lib/math/.*")
list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/kernel/acpi/.*")
list(FILTER KERNEL_ASM_SOURCES EXCLUDE REGEX ".*/ap_trampoline\\.asm")

# Remove debug sources that are compiled-out via option
if (NOT ENABLE_DEBUG_SPINLOCK)
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/lock_debug\\.cpp")
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/deadlock_detector\\.cpp")
endif ()

if (NOT ENABLE_DEBUG_FAULT)
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/disasm\\.cpp")
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/trace\\.cpp")
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/symbols\\.cpp")
endif ()

if (NOT ENABLE_UBSAN)
    list(FILTER KERNEL_CPP_SOURCES EXCLUDE REGEX ".*/debug/ubsan\\.cpp")
else ()
    # Never instrument the UBSan runtime itself or the backtrace helpers it calls.
    set_source_files_properties(
            ${CMAKE_CURRENT_SOURCE_DIR}/debug/ubsan.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/debug/trace.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/debug/symbols.cpp
            PROPERTIES COMPILE_FLAGS "-fno-sanitize=undefined"
    )
endif ()

# Restrict access to kernel/realm/realm.h (internal Realm struct layout)
# exclusively to the realm subsystem implementation files.
set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/realm/realm_manager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/realm/realm_ops.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/realm/handles.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/realm/jobctl.cpp
        PROPERTIES COMPILE_DEFINITIONS "VESPERA_REALM_INTERNAL"
)

# ── Version header ────────────────────────────────────────────────
add_custom_command(
        OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/kversion.h
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_version_header.sh
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_version_header.sh
)
add_custom_target(version DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/kversion.h)

# ── Embedded PSF font ─────────────────────────────────────────────
set(FONT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../assets")
set(FONT_FILE "zap-light24.psf")
set(FONT_PSF "${FONT_DIR}/${FONT_FILE}")

add_custom_command(
        OUTPUT ${VesperaOS_BINARY_DIR}/font.o
        COMMAND objcopy
        -I binary
        -O elf64-x86-64
        -B i386:x86-64
        --redefine-sym _binary_zap_light24_psf_start=psf_font_start
        --redefine-sym _binary_zap_light24_psf_end=psf_font_end
        --redefine-sym _binary_zap_light24_psf_size=psf_font_size
        --rename-section .data=.data.font,alloc,load,readonly,data,contents
        ${FONT_FILE}
        ${VesperaOS_BINARY_DIR}/font.o
        DEPENDS ${FONT_PSF}
        WORKING_DIRECTORY ${FONT_DIR}
        COMMENT "Embedding PSF font (${FONT_FILE}) into kernel binary"
)
add_custom_target(embedded_font DEPENDS ${VesperaOS_BINARY_DIR}/font.o)

# ── AP trampoline (separate flat binary → embedded header) ────────
find_program(NASM_EXECUTABLE nasm REQUIRED)

# ─────────────────────────────────────────────────────────────────
# kernel_core_lib  –  kernel internals as OBJECT library
# ─────────────────────────────────────────────────────────────────
add_library(kernel_core_lib OBJECT
        ${KERNEL_CPP_SOURCES}
        ${KERNEL_ASM_SOURCES}
)

apply_kernel_compile_options(kernel_core_lib)
kernel_module_includes(kernel_core_lib ${VesperaOS_SOURCE_DIR})

# kernel/ needs access to its own root for intra-kernel includes
target_include_directories(kernel_core_lib PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}       # e.g. #include "kernel/cpu/cpu.h" within kernel
)

add_dependencies(kernel_core_lib ap_trampoline embedded_font version)

# ── Kernel symbol table (only when ENABLE_DEBUG_FAULT) ───────────
if (ENABLE_DEBUG_FAULT)

    # Empty stub linked into Stage 1 so kernel_core_lib only compiles once
    # and has no dependency on the generated symbol table.
    set(KERNEL_SYMBOLS_STUB_CPP "${CMAKE_CURRENT_BINARY_DIR}/kernel_symbols_stub.cpp")
    if (NOT EXISTS ${KERNEL_SYMBOLS_STUB_CPP})
        file(WRITE ${KERNEL_SYMBOLS_STUB_CPP}
                "extern const unsigned char kernel_map[] = {0};\n"
                "extern const unsigned int kernel_map_len = 0;\n")
    endif ()

    # ── Stage 1 kernel (used only to extract symbols) ─────────────
    add_executable(kernel_stage1
            ${KERNEL_SYMBOLS_STUB_CPP}
            ${VesperaOS_BINARY_DIR}/font.o
            $<TARGET_OBJECTS:kernel_core_lib>
            $<TARGET_OBJECTS:arch_lib>
            $<TARGET_OBJECTS:drivers_lib>
            $<TARGET_OBJECTS:filesystem_lib>
            $<TARGET_OBJECTS:acpica>
            $<TARGET_OBJECTS:acpi_kernel>
            $<TARGET_OBJECTS:libmath>
    )
    set_target_properties(kernel_stage1 PROPERTIES
            OUTPUT_NAME "kernel_stage1"
            LINK_FLAGS "-T ${CMAKE_CURRENT_SOURCE_DIR}/../linker.ld -nostdlib -static -mcmodel=kernel"
    )
    apply_kernel_compile_options(kernel_stage1)

    add_dependencies(kernel_stage1 embedded_font ap_trampoline version)

    # Generate kernel.map from stage-1 symbols
    add_custom_command(
            OUTPUT ${VesperaOS_BINARY_DIR}/kernel.map
            COMMAND ${CMAKE_NM} -n $<TARGET_FILE:kernel_stage1> > ${VesperaOS_BINARY_DIR}/kernel.map
            DEPENDS kernel_stage1
            COMMENT "Generating kernel.map"
    )
    add_custom_target(kernel_map DEPENDS ${VesperaOS_BINARY_DIR}/kernel.map)

    # Embed kernel.map into kernel_symbols.cpp
    set(KERNEL_SYMBOLS_CPP "${VesperaOS_BINARY_DIR}/kernel_symbols.cpp")
    add_custom_command(
            OUTPUT ${KERNEL_SYMBOLS_CPP}
            COMMAND xxd -i ${VesperaOS_BINARY_DIR}/kernel.map
            | sed 's/unsigned char .*\\[/extern const unsigned char kernel_map[/'
            | sed 's/unsigned int .*_len/extern const unsigned int kernel_map_len/'
            > ${KERNEL_SYMBOLS_CPP}
            DEPENDS ${VesperaOS_BINARY_DIR}/kernel.map
            COMMENT "Embedding kernel.map → kernel_symbols.cpp"
    )
    add_custom_target(kernel_symbols_source
            DEPENDS ${KERNEL_SYMBOLS_CPP}
    )

    set(KERNEL_EXTRA ${KERNEL_SYMBOLS_CPP})
else ()
    set(KERNEL_EXTRA "")
endif ()

# ─────────────────────────────────────────────────────────────────
# kernel.elf  –  final linked image
#
# Links ALL module OBJECT libraries.  No additional source dirs are
# added to the include path here; everything is inherited transitively
# via the PUBLIC include dirs of each OBJECT library.
# ─────────────────────────────────────────────────────────────────
add_executable(kernel.elf
        ${KERNEL_EXTRA}
        ${VesperaOS_BINARY_DIR}/font.o
        $<TARGET_OBJECTS:kernel_core_lib>
        $<TARGET_OBJECTS:arch_lib>
        $<TARGET_OBJECTS:drivers_lib>
        $<TARGET_OBJECTS:filesystem_lib>
        $<TARGET_OBJECTS:acpica>
        $<TARGET_OBJECTS:acpi_kernel>
        $<TARGET_OBJECTS:libmath>
)

set_target_properties(kernel.elf PROPERTIES
        OUTPUT_NAME "kernel.elf"
        LINK_FLAGS "-T ${CMAKE_CURRENT_SOURCE_DIR}/../linker.ld -nostdlib -static -mcmodel=kernel"
)
apply_kernel_compile_options(kernel.elf)

add_dependencies(kernel.elf embedded_font ap_trampoline version)