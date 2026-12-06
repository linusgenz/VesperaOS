# lib/mesa/src/gallium/drivers/softpipe/CMakeLists.txt
#
# CMake-Port von Mesas src/gallium/drivers/softpipe/meson.build.

set(SOFTPIPE_SOURCES
        sp_buffer.c
        sp_buffer.h
        sp_clear.c
        sp_clear.h
        sp_context.c
        sp_context.h
        sp_compute.c
        sp_draw_arrays.c
        sp_fence.c
        sp_fence.h
        sp_flush.c
        sp_flush.h
        sp_fs_exec.c
        sp_fs.h
        sp_image.c
        sp_image.h
        sp_limits.h
        sp_prim_vbuf.c
        sp_prim_vbuf.h
        sp_public.h
        sp_quad_blend.c
        sp_quad_depth_test.c
        sp_quad_depth_test_tmp.h
        sp_quad_fs.c
        sp_quad.h
        sp_quad_pipe.c
        sp_quad_pipe.h
        sp_query.c
        sp_query.h
        sp_screen.c
        sp_screen.h
        sp_setup.c
        sp_setup.h
        sp_state_blend.c
        sp_state_clip.c
        sp_state_derived.c
        sp_state_image.c
        sp_state.h
        sp_state_rasterizer.c
        sp_state_sampler.c
        sp_state_shader.c
        sp_state_so.c
        sp_state_surface.c
        sp_state_vertex.c
        sp_surface.c
        sp_surface.h
        sp_tex_sample.c
        sp_tex_sample.h
        sp_tex_tile_cache.c
        sp_tex_tile_cache.h
        sp_texture.c
        sp_texture.h
        sp_tile_cache.c
        sp_tile_cache.h
)

add_library(mesa_softpipe STATIC ${SOFTPIPE_SOURCES})

set_target_properties(mesa_softpipe PROPERTIES
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
)

target_compile_options(mesa_softpipe PRIVATE
        ${MESA_COMMON_C_FLAGS}
        -fvisibility=hidden
)

target_include_directories(mesa_softpipe PRIVATE
        ${MESA_ROOT}/src/gallium/auxiliary
        ${MESA_ROOT}/src/gallium/include
        ${MESA_ROOT}/include
        ${MESA_ROOT}/src
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(mesa_softpipe PRIVATE
        mesa_nir
        mesa_util
        mesa_gallium_aux
)

# Analog zu Mesons driver_softpipe = declare_dependency(...)
add_library(mesa_softpipe_driver INTERFACE)
target_compile_definitions(mesa_softpipe_driver INTERFACE
        GALLIUM_SOFTPIPE
)
target_link_libraries(mesa_softpipe_driver INTERFACE
        mesa_softpipe
)
