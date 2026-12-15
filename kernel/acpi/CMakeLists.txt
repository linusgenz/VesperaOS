# kernel/acpi/CMakeLists.txt
#
# Builds:
#   acpica       – third-party ACPICA C library (OBJECT)
#   acpi_kernel  – VesperaOS ACPI OSL & subsystem integration (OBJECT)

set(ACPICA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/acpica")
set(ACPICA_COMPONENTS "${ACPICA_ROOT}/components")

file(GLOB_RECURSE ACPICA_SOURCES
        "${ACPICA_COMPONENTS}/dispatcher/*.c"
        "${ACPICA_COMPONENTS}/events/*.c"
        "${ACPICA_COMPONENTS}/executer/*.c"
        "${ACPICA_COMPONENTS}/hardware/*.c"
        "${ACPICA_COMPONENTS}/namespace/*.c"
        "${ACPICA_COMPONENTS}/parser/*.c"
        "${ACPICA_COMPONENTS}/resources/*.c"
        "${ACPICA_COMPONENTS}/tables/*.c"
        "${ACPICA_COMPONENTS}/utilities/*.c"
)

list(FILTER ACPICA_SOURCES EXCLUDE REGEX ".*/debugger/.*")
list(FILTER ACPICA_SOURCES EXCLUDE REGEX ".*/disassembler/.*")
list(FILTER ACPICA_SOURCES EXCLUDE REGEX ".*/decompiler/.*")

message(STATUS "ACPICA: ${CMAKE_CURRENT_SOURCE_DIR}")

# ─── acpica: raw C library, no VesperaOS C++ headers ─────────────────────────
add_library(acpica OBJECT ${ACPICA_SOURCES})

set_target_properties(acpica PROPERTIES LINKER_LANGUAGE C)
set_source_files_properties(${ACPICA_SOURCES} PROPERTIES LANGUAGE C)

target_link_libraries(acpica PRIVATE vespera_kernel_flags)
target_compile_options(acpica PRIVATE -w)

target_compile_definitions(acpica PRIVATE
        __VESPERA_OS__
        ACPI_MACHINE_WIDTH=64
        ACPI_USE_LOCAL_CACHE=1
        ACPI_USE_BUILTIN_STDARG=1
)

target_include_directories(acpica
        SYSTEM PUBLIC
        "${ACPICA_ROOT}/include"
        PRIVATE
        "${VesperaOS_SOURCE_DIR}/include"
)

# ─── acpi_kernel: VesperaOS ACPI OSL & kernel integration ────────────────────
set(ACPI_KERNEL_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/acpi_osl.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/acpi.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/acpi_subsystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ec.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/madt.cpp"
)

add_library(acpi_kernel OBJECT ${ACPI_KERNEL_SOURCES})

apply_kernel_compile_options(acpi_kernel)

target_compile_definitions(acpi_kernel PRIVATE
        __VESPERA_OS__
        ACPI_MACHINE_WIDTH=64
)

target_include_directories(acpi_kernel PRIVATE
        "${VesperaOS_SOURCE_DIR}/include"
        "${VesperaOS_BINARY_DIR}"
)

target_link_libraries(acpi_kernel PUBLIC acpica)