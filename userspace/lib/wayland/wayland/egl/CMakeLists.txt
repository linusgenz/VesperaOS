# wayland/egl/CMakeLists.txt

set(WAYLAND_EGL_DIR ${CMAKE_CURRENT_SOURCE_DIR})

add_library(wayland-egl SHARED
        wayland-egl.c
)

set_target_properties(wayland-egl PROPERTIES
        OUTPUT_NAME "wayland-egl"
        # VERSION ${WAYLAND_VERSION} TODO symlinks
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
)

target_compile_options(wayland-egl PRIVATE
        -nostdlib
        -nostdinc
        -O2
        -fPIC
        -isystem ${VESPERA_SYSROOT}/usr/include
)

target_link_options(wayland-egl PRIVATE
        -shared
        -nostdlib
        -nodefaultlibs
        -Wl,-z,defs
        -Wl,-z,noexecstack
        -Wl,-soname,libwayland-egl.so
        -Wl,-Bsymbolic
)

target_include_directories(wayland-egl PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${VESPERA_SYSROOT}/usr/include
)


if(TARGET wayland-client)
    target_link_libraries(wayland-egl PUBLIC wayland-client)
endif()
target_link_libraries(wayland-egl PRIVATE vesplib)

install(FILES       $<TARGET_FILE:wayland-egl>
        DESTINATION ${VESPERA_SYSROOT}/usr/lib
        COMPONENT   runtime
)

install(FILES
        wayland-egl.h
        wayland-egl-core.h
        wayland-egl-backend.h
        DESTINATION ${VESPERA_SYSROOT}/usr/include
        COMPONENT runtime
)

target_include_directories(wayland-egl INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
)