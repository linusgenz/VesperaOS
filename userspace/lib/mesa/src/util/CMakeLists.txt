# lib/mesa/src/util/CMakeLists.txt

set(FORMAT_SRGB_C ${CMAKE_CURRENT_BINARY_DIR}/format_srgb.c)
add_custom_command(
        OUTPUT ${FORMAT_SRGB_C}
        COMMAND ${MESA_PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/format_srgb.py > ${FORMAT_SRGB_C}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/format_srgb.py
        COMMENT "Generating format_srgb.c"
        VERBATIM
)

set(GIT_SHA1_H ${CMAKE_CURRENT_BINARY_DIR}/git_sha1.h)
if(NOT EXISTS ${GIT_SHA1_H})
    file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/../git_sha1.h DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
endif()

set(SHADER_STATS_H ${CMAKE_CURRENT_BINARY_DIR}/shader_stats.h)
set(PROCESS_SHADER_STATS_PY ${CMAKE_CURRENT_SOURCE_DIR}/process_shader_stats.py)
set(SHADER_STATS_RNC ${CMAKE_CURRENT_SOURCE_DIR}/shader_stats.rnc)
set(SHADER_STATS_XML ${CMAKE_CURRENT_SOURCE_DIR}/shader_stats.xml)

add_custom_command(
        OUTPUT ${SHADER_STATS_H}
        COMMAND ${MESA_PYTHON3_EXECUTABLE} ${PROCESS_SHADER_STATS_PY} ${SHADER_STATS_RNC} ${SHADER_STATS_XML} > ${SHADER_STATS_H}
        DEPENDS ${PROCESS_SHADER_STATS_PY} ${SHADER_STATS_RNC} ${SHADER_STATS_XML}
        COMMENT "Generating shader_stats.h"
        VERBATIM
)

set(DRICONF_STATIC_PY ${CMAKE_CURRENT_SOURCE_DIR}/driconf_static.py)
set(FILES_DRIRC
        ${CMAKE_CURRENT_SOURCE_DIR}/00-mesa-defaults.conf
        ${MESA_ROOT}/src/gallium/drivers/iris/00-iris-defaults.conf
)
set(DRICONF_STATIC_H ${CMAKE_CURRENT_BINARY_DIR}/driconf_static.h)

add_custom_command(
        OUTPUT ${DRICONF_STATIC_H}
        COMMAND ${MESA_PYTHON3_EXECUTABLE} ${DRICONF_STATIC_PY} ${FILES_DRIRC} ${DRICONF_STATIC_H}
        DEPENDS ${DRICONF_STATIC_PY} ${FILES_DRIRC}
        COMMENT "Generating driconf_static.h"
        VERBATIM
)

file(GLOB MESA_UTIL_FORMAT_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/format/*.c)

# ---------------------------------------------------------------------------
# u_format_gen.h / u_format_pack.h / u_format_table.c are generated in Mesa upstream
# via format/meson.build from u_format_table.py + u_format.yaml
# (three custom_targets, same Python script with different flags):
#
#   u_format_gen.h    <- u_format_table.py --enums   > u_format_gen.h
#   u_format_pack.h   <- u_format_table.py --header  > u_format_pack.h
#   u_format_table.c  <- u_format_table.py           > u_format_table.c
#
# ---------------------------------------------------------------------------
set(U_FORMAT_GEN_ROOT ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(U_FORMAT_GEN_DIR ${U_FORMAT_GEN_ROOT}/util/format)
file(MAKE_DIRECTORY ${U_FORMAT_GEN_DIR})

set(U_FORMAT_TABLE_PY ${CMAKE_CURRENT_SOURCE_DIR}/format/u_format_table.py)
set(U_FORMAT_YAML ${CMAKE_CURRENT_SOURCE_DIR}/format/u_format.yaml)
set(U_FORMAT_PACK_PY ${CMAKE_CURRENT_SOURCE_DIR}/format/u_format_pack.py)
set(U_FORMAT_PARSE_PY ${CMAKE_CURRENT_SOURCE_DIR}/format/u_format_parse.py)

set(U_FORMAT_GEN_H ${U_FORMAT_GEN_DIR}/u_format_gen.h)
add_custom_command(
        OUTPUT ${U_FORMAT_GEN_H}
        COMMAND ${CMAKE_COMMAND} -E env sh -c "${MESA_PYTHON3_EXECUTABLE} ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} --enums > ${U_FORMAT_GEN_H}"
        DEPENDS ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} ${U_FORMAT_PACK_PY} ${U_FORMAT_PARSE_PY}
        COMMENT "Generating util/format/u_format_gen.h"
        VERBATIM
)
set(U_FORMAT_GEN_H ${U_FORMAT_GEN_H} PARENT_SCOPE)

set(U_FORMAT_PACK_H ${U_FORMAT_GEN_DIR}/u_format_pack.h)
add_custom_command(
        OUTPUT ${U_FORMAT_PACK_H}
        COMMAND ${CMAKE_COMMAND} -E env sh -c "${MESA_PYTHON3_EXECUTABLE} ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} --header > ${U_FORMAT_PACK_H}"
        DEPENDS ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} ${U_FORMAT_PACK_PY} ${U_FORMAT_PARSE_PY}
        COMMENT "Generating util/format/u_format_pack.h"
        VERBATIM
)

set(U_FORMAT_TABLE_C ${CMAKE_CURRENT_BINARY_DIR}/u_format_table.c)
add_custom_command(
        OUTPUT ${U_FORMAT_TABLE_C}
        COMMAND ${CMAKE_COMMAND} -E env sh -c "${MESA_PYTHON3_EXECUTABLE} ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} > ${U_FORMAT_TABLE_C}"
        DEPENDS ${U_FORMAT_TABLE_PY} ${U_FORMAT_YAML} ${U_FORMAT_PACK_PY} ${U_FORMAT_PARSE_PY}
        COMMENT "Generating u_format_table.c"
        VERBATIM
)


# u_format.c/u_format_pack.h includieren "u_format_pack.h" unqualifiziert
# (ohne util/format/-Präfix), deshalb muss U_FORMAT_GEN_DIR selbst zusätzlich
# als -I-Pfad rein, nicht nur U_FORMAT_GEN_ROOT.
list(APPEND MESA_UTIL_FORMAT_SOURCES ${U_FORMAT_TABLE_C})

list(APPEND MESA_UTIL_FORMAT_SOURCES ${U_FORMAT_GEN_H} ${U_FORMAT_PACK_H})

# ---------------------------------------------------------------------------
# blake3 -- small, custom static library; depends on mesa_util
# (idep_blake3 in util/meson.build).
# ---------------------------------------------------------------------------
add_subdirectory(blake3)

# ---------------------------------------------------------------------------
# mesa_util core sources
# ---------------------------------------------------------------------------
set(MESA_UTIL_SOURCES
        anon_file.c
        bitscan.c
        blob.c
        build_id.c
        cnd_monotonic.c
        compress.c
        thread_sched.c
        crc32.c
        dag.c
        disk_cache.c
        disk_cache_os.c
        double.c
        fast_idiv_by_const.c
        float8.c
        fossilize_db.c
        futex.c
        half_float.c
        hash_table.c
        helpers.c
        u_idalloc.c
        log.c
        lut.c
        memstream.c
        mesa-blake3.c
        os_time.c
        os_file.c
        os_file_notify.c
        os_memory_fd.c
        os_misc.c
        os_socket.c
        pb_slab.c
        perf/u_trace.c
        u_process.c
        u_qsort.cpp
        rwlock.c
        ralloc.c
        rand_xor.c
        range_minimum_query.c
        rb_tree.c
        register_allocate.c
        rgtc.c
        set.c
        simple_mtx.c
        slab.c
        softfloat.c
        sparse_array.c
        string_buffer.c
        strndup.c
        strtod.c
        texcompress_astc_luts.cpp
        texcompress_astc_luts_wrap.cpp
        texcompress_astc.cpp
        u_atomic.c
        u_call_once.c
        u_dl.c
        u_dynarray.c
        u_hash_table.c
        u_queue.c
        u_range_remap.c
        u_shader_variant_cache.c
        u_string.c
        u_thread.c
        u_vector.c
        u_math.c
        u_mm.c
        u_debug.c
        u_debug_memory.c
        u_debug_stack.c
        u_debug_symbol.c
        u_cpu_detect.c
        u_printf.c
        u_worklist.c
        vl_zscan_data.c
        vma.c
        mesa_cache_db.c
        mesa_cache_db_multipart.c

        streaming-load-memcpy.c
        xmlconfig.c

        ${MESA_UTIL_FORMAT_SOURCES}
        ${FORMAT_SRGB_C}
        ${SHADER_STATS_H}
        ${DRICONF_STATIC_H}
)

# cache_ops -- Depends on the CPU architecture. We build for x86_64, similar to the
# host_machine.cpu_family() branch in util/meson.build. Falls ihr auch
if(VESPERA_ARCH STREQUAL "x86_64" OR NOT DEFINED VESPERA_ARCH)
    list(APPEND MESA_UTIL_SOURCES cache_ops_x86.c)
else()
    list(APPEND MESA_UTIL_SOURCES cache_ops_null.c)
endif()

add_library(mesa_util STATIC ${MESA_UTIL_SOURCES})

target_include_directories(mesa_util
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..          # inc_src Aequivalent: "util/x.h" von src/ aus inkludierbar
        ${CMAKE_CURRENT_SOURCE_DIR}/format
        ${U_FORMAT_GEN_ROOT}                    # fuer #include "util/format/u_format_gen.h"
        ${U_FORMAT_GEN_DIR}                     # fuer #include "u_format_pack.h" (unqualifiziert, aus u_format.c)
        ${MESA_ROOT}/include                    # inc_include Aequivalent (GL/, vulkan/, etc.)
        ${CMAKE_CURRENT_BINARY_DIR}              # fuer generierte git_sha1.h
        PRIVATE
        ${VESPERA_SYSROOT}/usr/include
)

target_compile_definitions(mesa_util
        PUBLIC
        __STDC_CONSTANT_MACROS
        __STDC_FORMAT_MACROS
        __STDC_LIMIT_MACROS
        HAVE_OPENGL=1
        HAVE_PTHREAD=1
        HAVE_ENDIAN_H=1
        HAVE_STRUCT_TIMESPEC
        HAVE_SYSCONF
        HAVE_MEMFD_CREATE
        HAS_SCHED_GETAFFINITY
        HAS_SCHED_H
        HAVE_FUNC_ATTRIBUTE_PACKED
        HAVE___BUILTIN_FFS
        HAVE___BUILTIN_FFSLL
        PRIVATE
        XXH_FORCE_ALIGN_CHECK=0
        XXH_FORCE_MEMORY_ACCESS=0
)

target_compile_options(mesa_util PRIVATE
        $<$<COMPILE_LANGUAGE:C>:${MESA_COMMON_C_FLAGS}>
        $<$<COMPILE_LANGUAGE:CXX>:${MESA_COMMON_CXX_FLAGS}>
)

target_link_options(mesa_util PRIVATE
        -target x86_64-vespera-elf
        --sysroot=${VESPERA_SYSROOT}
        -nostdlib++
        -nodefaultlibs
        -fPIC
)

target_link_libraries(mesa_util
        PUBLIC
        mesa_blake3
        ${VESPERA_SYSROOT}/usr/lib/libc++.a
        ${VESPERA_SYSROOT}/usr/lib/libc++abi.a
        vesplib
        PRIVATE
        mesa_util_c11
)

add_dependencies(mesa_util sysroot_headers drm::drm)

install(TARGETS mesa_util LIBRARY DESTINATION ${VESPERA_SYSROOT}/usr/lib COMPONENT runtime)