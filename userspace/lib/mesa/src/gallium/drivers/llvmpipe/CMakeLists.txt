# lib/mesa/src/gallium/drivers/llvmpipe/CMakeLists.txt

set(LLVMPIPE_SOURCES
        lp_bld_alpha.c
        lp_bld_alpha.h
        lp_bld_blend_aos.c
        lp_bld_blend.c
        lp_bld_blend.h
        lp_bld_blend_logicop.c
        lp_bld_depth.c
        lp_bld_depth.h
        lp_bld_interp.c
        lp_bld_interp.h
        lp_clear.c
        lp_clear.h
        lp_context.c
        lp_context.h
        lp_cs_tpool.h
        lp_cs_tpool.c
        lp_debug.h
        lp_draw_arrays.c
        lp_fence.c
        lp_fence.h
        lp_flush.c
        lp_flush.h
        lp_jit.c
        lp_jit.h
        lp_limits.h
        lp_linear.c
        lp_linear_fastpath.c
        lp_linear_interp.c
        lp_linear_sampler.c
        lp_linear_sampler_tmp.h
        lp_memory.c
        lp_memory.h
        lp_perf.c
        lp_perf.h
        lp_public.h
        lp_query.c
        lp_query.h
        lp_rast.c
        lp_rast_debug.c
        lp_rast.h
        lp_rast_linear.c
        lp_rast_linear_fallback.c
        lp_rast_priv.h
        lp_rast_rect.c
        lp_rast_tri.c
        lp_rast_tri_tmp.h
        lp_scene.c
        lp_scene.h
        lp_scene_queue.c
        lp_scene_queue.h
        lp_screen.c
        lp_screen.h
        lp_setup.c
        lp_setup_analysis.c
        lp_setup_context.h
        lp_setup.h
        lp_setup_line.c
        lp_setup_point.c
        lp_setup_rect.c
        lp_setup_tri.c
        lp_setup_vbuf.c
        lp_state_blend.c
        lp_state_clip.c
        lp_state_derived.c
        lp_state_cs.c
        lp_state_cs.h
        lp_state_fs.c
        lp_state_fs.h
        lp_state_fs_analysis.c
        lp_state_fs_fastpath.c
        lp_state_fs_linear.c
        lp_state_fs_linear_llvm.c
        lp_state_gs.c
        lp_state.h
        lp_state_rasterizer.c
        lp_state_sampler.c
        lp_state_setup.c
        lp_state_setup.h
        lp_state_so.c
        lp_state_surface.c
        lp_state_tess.c
        lp_state_vertex.c
        lp_state_vs.c
        lp_surface.c
        lp_surface.h
        lp_tex_sample.c
        lp_tex_sample.h
        lp_texture.c
        lp_texture.h
        lp_texture_handle.c
        lp_texture_handle.h
)

add_library(mesa_llvmpipe STATIC ${LLVMPIPE_SOURCES})

set_target_properties(mesa_llvmpipe PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
)

target_compile_options(mesa_llvmpipe PRIVATE
        $<$<COMPILE_LANGUAGE:C>:${MESA_COMMON_C_FLAGS}>
        $<$<COMPILE_LANGUAGE:CXX>:${MESA_COMMON_CXX_FLAGS}>
        -fvisibility=hidden
)

target_include_directories(mesa_llvmpipe PRIVATE
        ${MESA_ROOT}/src/gallium/auxiliary
        ${MESA_ROOT}/src/gallium/include
        ${MESA_ROOT}/include
        ${MESA_ROOT}/src
        ${MESA_BUILD_ROOT}/src/util/gen
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(mesa_llvmpipe PRIVATE
        mesa_llvm
        mesa_nir
        mesa_util
        mesa_gallium_aux
        drm::drm
)

add_dependencies(mesa_llvmpipe mesa_util mesa_nir mesa_gallium_aux)

# Analog zu Mesons driver_llvmpipe = declare_dependency(...)
add_library(mesa_llvmpipe_driver INTERFACE)
target_compile_definitions(mesa_llvmpipe_driver INTERFACE
        GALLIUM_LLVMPIPE
)
target_link_libraries(mesa_llvmpipe_driver INTERFACE
        mesa_llvmpipe
        mesa_llvm
)
