# /lib/libdrm/CMakeLists.txt


set(LIBDRM_VERSION 2.4.134)

add_compile_definitions(HAVE_ALLOCA_H=1 _GNU_SOURCE=1 HAVE_OPEN_MEMSTREAM=1 MAJOR_IN_SYSMACROS=1 HAVE_VISIBILITY=1)

find_package(Python3 REQUIRED)
add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated_static_table_fourcc.h
        COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/gen_table_fourcc.py
        ${CMAKE_CURRENT_SOURCE_DIR}/include/drm/drm_fourcc.h
        ${CMAKE_CURRENT_BINARY_DIR}/generated_static_table_fourcc.h
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/include/drm/drm_fourcc.h
        ${CMAKE_CURRENT_SOURCE_DIR}/gen_table_fourcc.py
)
add_custom_target(drm_fourcc_table DEPENDS
        ${CMAKE_CURRENT_BINARY_DIR}/generated_static_table_fourcc.h)

# --- Kernbibliothek ---
add_library(drm STATIC
        # xf86drm.c
        # xf86drmHash.c
        # xf86drmRandom.c
        # xf86drmSL.c
        # xf86drmMode.c
        lucifer_drm.c
)
add_dependencies(drm drm_fourcc_table)

target_include_directories(drm PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include/drm
        ${CMAKE_CURRENT_BINARY_DIR}
)

set(LIBDRM_COMMON_C_FLAGS
        -nostdinc
        -nostdlib
        -ftls-model=initial-exec
        -fno-stack-protector
        -Wno-initializer-overrides
        -fno-omit-frame-pointer
        -fPIC
        -O2
        -g
        --sysroot=${VESPERA_SYSROOT}
        -isystem${VESPERA_SYSROOT}/usr/include
        -idirafter ${COMPILER_BUILTIN_INCLUDE}
)

add_library(drm::drm ALIAS drm)

target_compile_options(drm PRIVATE ${LIBDRM_COMMON_C_FLAGS})

install(TARGETS drm
        LIBRARY DESTINATION ${VESPERA_SYSROOT}/usr/lib
        ARCHIVE DESTINATION ${VESPERA_SYSROOT}/usr/lib
        RUNTIME DESTINATION ${VESPERA_SYSROOT}/usr/bin
)

install(FILES
        xf86drm.h
        DESTINATION ${VESPERA_SYSROOT}/usr/include
        COMPONENT   headers
)

install(FILES
        include/drm/drm_mode.h
        include/drm/drm_fourcc.h
        DESTINATION ${VESPERA_SYSROOT}/usr/include/libdrm
        COMPONENT   headers
)