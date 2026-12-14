# ────────────────────────────────────────────────────────────────
# libffi für VesperaOS (x86_64-vespera-elf)
#
# Autoconf wird umgangen: fficonfig.h und include/ffi.h liegen als
# handgeschriebene/vorab-substituierte Dateien in gen/ (siehe unten),
# statt von ./configure erzeugt zu werden. Nur die für x86_64/SysV
# relevanten Quellen werden kompiliert (siehe libffi/Makefile.am:
# libffi_la_SOURCES + EXTRA_libffi_la_SOURCES, Zweig x86_64/unix64).
# ────────────────────────────────────────────────────────────────

set(LIBFFI_SRC_DIR   "${CMAKE_CURRENT_SOURCE_DIR}")
set(LIBFFI_GEN_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/gen")

set(LIBFFI_SOURCES
        ${LIBFFI_SRC_DIR}/src/prep_cif.c
        ${LIBFFI_SRC_DIR}/src/types.c
        ${LIBFFI_SRC_DIR}/src/raw_api.c
        ${LIBFFI_SRC_DIR}/src/java_raw_api.c
        ${LIBFFI_SRC_DIR}/src/closures.c
        ${LIBFFI_SRC_DIR}/src/tramp.c
        ${LIBFFI_SRC_DIR}/src/x86/ffi64.c
        ${LIBFFI_SRC_DIR}/src/x86/ffiw64.c
)

set(LIBFFI_ASM_SOURCES
        ${LIBFFI_SRC_DIR}/src/x86/unix64.S
        ${LIBFFI_SRC_DIR}/src/x86/win64.S
)

# unix64.S ist AT&T-Syntax GAS-Assembler mit C-Preprozessor (.S, Großbuchstabe),
# nicht NASM — geht über CMAKE_ASM_COMPILER (euer Cross-gcc/clang), nicht
# CMAKE_ASM_NASM_COMPILER. Sprache dafür explizit auf ASM setzen.
set_source_files_properties(${LIBFFI_ASM_SOURCES} PROPERTIES LANGUAGE ASM)

add_library(libffi SHARED
        ${LIBFFI_SOURCES}
        ${LIBFFI_ASM_SOURCES}
)

target_link_libraries(libffi PRIVATE vesplib)

target_include_directories(libffi
        PUBLIC
        ${LIBFFI_GEN_DIR}/include        # generierte ffi.h
        ${LIBFFI_SRC_DIR}/include        # ffi_common.h (unverändert aus dem Repo)
        PRIVATE
        ${VESPERA_SYSROOT}/usr/include
        ${LIBFFI_GEN_DIR}                # fficonfig.h
        ${LIBFFI_SRC_DIR}/src            # ffi_common.h-Interna
        ${LIBFFI_SRC_DIR}/src/x86        # ffitarget.h, internal64.h, asmnames.h
)

target_compile_definitions(libffi PRIVATE HAVE_CONFIG_H)

target_compile_options(libffi PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-fno-stack-protector>
        $<$<COMPILE_LANGUAGE:C>:-nostdinc>
        $<$<COMPILE_LANGUAGE:C>:-Wall>
        $<$<COMPILE_LANGUAGE:C>:-O2>
        $<$<COMPILE_LANGUAGE:C>:-fPIC>
        $<$<COMPILE_LANGUAGE:C>:-fexceptions>
        $<$<COMPILE_LANGUAGE:ASM>:-fPIC>
        $<$<COMPILE_LANGUAGE:ASM>:-Wa,--noexecstack>
)

target_link_options(libffi PRIVATE
        -shared
        -Wl,-z,noexecstack
)

set_target_properties(libffi PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        OUTPUT_NAME "ffi"
)

add_dependencies(libffi sysroot_headers)

install(FILES       $<TARGET_FILE:libffi>
        DESTINATION "${VESPERA_SYSROOT}/usr/lib"
        COMPONENT   runtime
)

install(FILES       ${LIBFFI_GEN_DIR}/include/ffi.h
        ${LIBFFI_SRC_DIR}/src/x86/ffitarget.h
        DESTINATION "${VESPERA_SYSROOT}/usr/include"
        COMPONENT   headers
)