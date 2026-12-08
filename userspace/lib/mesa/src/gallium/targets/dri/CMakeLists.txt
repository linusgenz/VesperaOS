add_library(mesa_dri_target OBJECT ${MESA_ROOT}/src/gallium/targets/dri/dri_target.c)

target_include_directories(mesa_dri_target PRIVATE
        ${MESA_ROOT}/include
        ${MESA_ROOT}/src
        ${MESA_ROOT}/src/mesa
        ${MESA_ROOT}/src/gallium/include
        ${MESA_ROOT}/src/gallium/auxiliary
        ${MESA_ROOT}/src/gallium/drivers
        ${MESA_ROOT}/src/gallium/winsys
        ${MESA_BUILD_ROOT}/src/util/gen
)

target_compile_options(mesa_dri_target PRIVATE
        ${MESA_COMMON_C_FLAGS}
)

target_compile_definitions(mesa_dri_target PRIVATE
        GALLIUM_IRIS
        GALLIUM_LLVMPIPE
        GALLIUM_SOFTPIPE
)

add_dependencies(mesa_dri_target mesa_util)

add_library(mesa_gallium_dri INTERFACE)
target_link_libraries(mesa_gallium_dri INTERFACE
        $<TARGET_OBJECTS:mesa_dri_target>
        mesa_iris_driver
        mesa_llvmpipe_driver
        mesa_softpipe_driver
        mesa_dri_frontend
        mesa_gallium_aux
        mesa
        glapi
        swdri wsw ws_null)
add_dependencies(mesa_gallium_dri mesa_dri_target)