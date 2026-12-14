# src/mesa/es2api/CMakeLists.txt
#

set(ES2API_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(ES2API_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})

# --- 1. Codegen: es2_glapi_mapi_tmp.h ---------------------------------------
set(GEN_GLDISPATCH_MAPI_PY ${ES2API_ROOT}/../new/gen_gldispatch_mapi.py)
set(GL_REGISTRY_XML ${ES2API_ROOT}/../glapi/registry/gl.xml)
set(ES2_GLAPI_MAPI_TMP_H ${ES2API_OUT_DIR}/es2_glapi_mapi_tmp.h)

add_custom_command(
        OUTPUT ${ES2_GLAPI_MAPI_TMP_H}
        COMMAND ${MESA_PYTHON3_EXECUTABLE} ${GEN_GLDISPATCH_MAPI_PY}
        glesv2
        ${GL_REGISTRY_XML}
        > ${ES2_GLAPI_MAPI_TMP_H}
        DEPENDS
        ${GEN_GLDISPATCH_MAPI_PY}
        ${GL_REGISTRY_XML}
        ${GLAPI_XML_PY_DEPS}
        COMMENT "Generating es2_glapi_mapi_tmp.h"
        VERBATIM
)

# --- 3. Target: libGLESv2 ---------------------------------------------------
add_library(GLESv2 SHARED
        $<TARGET_OBJECTS:dso_handle_stub>
        ${ES2API_ROOT}/libgles2_public.c
        ${ES2_GLAPI_MAPI_TMP_H}
)

# Properties: SOVERSION, VERSION, Output-Name & Symbol-Visibility
set_target_properties(GLESv2 PROPERTIES
        OUTPUT_NAME "GLESv2${GLES_LIB_SUFFIX}"
        #VERSION "2.0.0"
        #SOVERSION "2"
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(GLESv2 PRIVATE
        ${ES2API_ROOT}
        ${ES2API_OUT_DIR}
        ${MESA_ROOT}/include
        ${MESA_ROOT}/src
        ${MESA_ROOT}/src/mesa
)

target_link_libraries(GLESv2 PRIVATE
        glapi                   # Das Target aus shared-glapi/CMakeLists.txt
        # ${DEP_LIBDRM}
        mesa
        mesa_util
        mesa_util_c11
        ${VESPERA_SYSROOT}/usr/lib/libc++.a
        ${VESPERA_SYSROOT}/usr/lib/libc++abi.a
        vesplib
)

target_compile_options(GLESv2 PRIVATE ${MESA_COMMON_C_FLAGS})

target_link_options(GLESv2 PRIVATE
        ${MESA_COMMON_CXX_FLAGS}
        -nostdlib
        -nodefaultlibs
        -Wl,-z,defs
        -Wl,-z,noexecstack
        -Wl,-dynamic-linker,/lib/ld-vespera.so
)

if(LD_ARGS_GC_SECTIONS)
    target_link_options(GLESv2 PRIVATE ${LD_ARGS_GC_SECTIONS})
endif()

install(FILES       $<TARGET_FILE:GLESv2>
        DESTINATION "${VESPERA_SYSROOT}/usr/lib"
        COMPONENT   runtime
)

# --- 4. Target: libGL (Desktop OpenGL) --------------------------------------
set(GLAPI_GEN_DIR ${MESA_BUILD_ROOT}/src/mesa/glapi/glapi/gen)

add_library(GL SHARED
        $<TARGET_OBJECTS:dso_handle_stub>
        ${ES2API_ROOT}/../glapi/libgl_public.c
)

set_target_properties(GL PROPERTIES
        OUTPUT_NAME "GL"
        #VERSION "1.2.0"
        #SOVERSION "1"
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
)

add_dependencies(GL glapi_gen)

target_include_directories(GL PRIVATE
        ${ES2API_ROOT}/../glapi
        ${GLAPI_GEN_DIR}
        ${MESA_ROOT}/include
        ${MESA_ROOT}/src
        ${MESA_ROOT}/src/mesa
)

target_link_libraries(GL PRIVATE
        glapi
        mesa
        mesa_util
        mesa_util_c11
        ${VESPERA_SYSROOT}/usr/lib/libc++.a
        ${VESPERA_SYSROOT}/usr/lib/libc++abi.a
        vesplib
)

target_compile_options(GL PRIVATE ${MESA_COMMON_C_FLAGS})

target_link_options(GL PRIVATE
        ${MESA_COMMON_C_FLAGS}
        -shared
        -nostdlib
        -nodefaultlibs
        -Wl,-z,noexecstack
        -Wl,-z,defs
        -Wl,--exclude-libs,ALL
        -Wl,-Bsymbolic
)

if(LD_ARGS_GC_SECTIONS)
    target_link_options(GL PRIVATE ${LD_ARGS_GC_SECTIONS})
endif()

install(TARGETS GLESv2 GL
        LIBRARY DESTINATION "${VESPERA_SYSROOT}/usr/lib"
        COMPONENT runtime
)