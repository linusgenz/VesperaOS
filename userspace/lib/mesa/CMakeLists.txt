# lib/mesa/CMakeLists.txt
#
# Root-Wrapper fuer den vendorten Mesa-Baum. Baut NICHT mit Mesa's eigenem
# Meson-Buildsystem (siehe Begruendung in der Projekt-Historie: Mesons
# Feature-Detection ist zu eng an POSIX/Linux gekoppelt fuer ein OS mit
# eigener, im Aufbau befindlicher libc). Stattdessen orchestrieren wir
# Mesa's unveraendertete Quellstruktur mit eigenem CMake, Layer fuer Layer,
# in Abhaengigkeitsreihenfolge:
#
#   util -> compiler/nir,glsl,spirv -> intel/dev -> intel/compiler
#        -> intel/isl -> intel/common,blorp -> gallium/auxiliary
#        -> iris (driver) -> iris (winsys) -> gallium/frontends/mesa
#        -> mesa/main -> mapi -> finales libGL
#
# Aktueller Stand: nur der erste Layer (util) ist eingehaengt. Weitere
# add_subdirectory()-Aufrufe werden Schritt fuer Schritt ergaenzt, sobald
# der jeweils vorherige Layer sauber durchkompiliert.

set(MESA_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(MESA_BUILD_ROOT ${CMAKE_CURRENT_BINARY_DIR})

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" MESA_VERSION)
add_compile_definitions(PACKAGE_VERSION="${MESA_VERSION}"
        NDEBUG
        HAVE_ENDIAN_H=1
        HAVE_PTHREAD
        MAJOR_IN_SYSMACROS
        HAVE_DIRENT_D_TYPE
        HAVE_STRUCT_TIMESPEC
        WITH_XMLCONFIG=0
        HAVE_OPENGL=1
        HAVE_OPENGL_ES_1=0
        HAVE_OPENGL_ES_2=1
        DRAW_LLVM_AVAILABLE=1
        GALLIVM_USE_ORCJIT=0
        MESA_LLVM_VERSION_STRING="18.1.8"
)

set(MESA_COMMON_C_FLAGS
        -fno-omit-frame-pointer
        -nostdinc
        -ftls-model=initial-exec
        -fno-stack-protector
        -Wno-initializer-overrides
        -fPIC
        -O3
        -mavx2
        -g
        # -fvisibility=hidden
        --sysroot=${VESPERA_SYSROOT}
        -isystem${VESPERA_SYSROOT}/usr/include
        -idirafter ${COMPILER_BUILTIN_INCLUDE}
)

set(MESA_COMMON_CXX_FLAGS
        -nostdinc++
        -nostdlib++
        -fno-exceptions
        -fno-use-cxa-atexit
        -nodefaultlibs
        ${MESA_COMMON_C_FLAGS}
)

# Static LLVM 18.1.8 libraries (X86 MCJIT + passes + disassembler) in link order
set(MESA_LLVM_LIBS
        ${VESPERA_SYSROOT}/usr/lib/libLLVMX86Disassembler.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMX86AsmParser.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMX86CodeGen.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMX86Desc.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMX86Info.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMGlobalISel.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMSelectionDAG.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMAsmPrinter.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMMCDisassembler.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMPasses.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMIRPrinter.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMHipStdPar.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMCodeGen.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMObjCARCOpts.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMCodeGenTypes.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMCFGuard.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMCoroutines.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMipo.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMInstrumentation.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMVectorize.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMLinker.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMFrontendOpenMP.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMFrontendOffloading.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMScalarOpts.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMInstCombine.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMAggressiveInstCombine.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMTransformUtils.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMBitWriter.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMMCJIT.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMExecutionEngine.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMTarget.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMAnalysis.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMProfileData.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMSymbolize.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDebugInfoBTF.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDebugInfoPDB.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDebugInfoMSF.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDebugInfoDWARF.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMRuntimeDyld.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMOrcTargetProcess.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMOrcShared.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMObject.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMTextAPI.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMMCParser.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMIRReader.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMAsmParser.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMBitReader.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMMC.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDebugInfoCodeView.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMCore.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMRemarks.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMBitstreamReader.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMBinaryFormat.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMTargetParser.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMSupport.a
        ${VESPERA_SYSROOT}/usr/lib/libLLVMDemangle.a
)

add_library(mesa_llvm INTERFACE)
target_compile_definitions(mesa_llvm INTERFACE
        __STDC_CONSTANT_MACROS
        __STDC_FORMAT_MACROS
        __STDC_LIMIT_MACROS
)
target_link_libraries(mesa_llvm INTERFACE
        ${MESA_LLVM_LIBS}
        ${VESPERA_SYSROOT}/usr/lib/libc++.a
        ${VESPERA_SYSROOT}/usr/lib/libc++abi.a
)

# Ensure libc++ headers precede any target's -I .../usr/include or vesplib/include
# so libc++'s C-header wrappers (#include_next <stdlib.h>, <math.h>, ...) resolve cleanly.
include_directories(BEFORE $<$<COMPILE_LANGUAGE:CXX>:${VESPERA_SYSROOT}/usr/include/c++/v1>)

include(${CMAKE_CURRENT_SOURCE_DIR}/FindMesaPython.cmake)
include(ExternalProject)
ExternalProject_Add(host-tools
        SOURCE_DIR          "${CMAKE_CURRENT_SOURCE_DIR}/host-tools"

        CMAKE_ARGS          -DMESA_SOURCE_ROOT=${MESA_ROOT}
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
        -DCMAKE_BUILD_TYPE=Release

        DOWNLOAD_COMMAND    ""
        UPDATE_COMMAND      ""

        BUILD_BYPRODUCTS    <INSTALL_DIR>/bin/mesa_clc
        <INSTALL_DIR>/bin/vtn_bindgen2
)

ExternalProject_Get_Property(host-tools install_dir)

set(MESA_CLC_EXECUTABLE ${install_dir}/bin/mesa_clc)
set(VTN_BINDGEN2_EXECUTABLE ${install_dir}/bin/vtn_bindgen2)

add_subdirectory(src/c11/impl)
add_subdirectory(src/util)
add_subdirectory(src/compiler)
add_subdirectory(src/intel/genxml)
add_subdirectory(src/intel/dev)
add_subdirectory(src/intel/decoder)
add_subdirectory(src/intel/isl)
add_subdirectory(src/intel/common)
add_subdirectory(src/intel/compiler)
add_subdirectory(src/intel/shaders)
add_subdirectory(src/intel/perf)
add_subdirectory(src/intel/tools)
add_subdirectory(src/intel/blorp)
add_subdirectory(src/intel/ds)
add_subdirectory(src/gallium/auxiliary)
add_subdirectory(src/gallium/drivers/iris)
add_subdirectory(src/gallium/drivers/softpipe)
add_subdirectory(src/gallium/drivers/llvmpipe)
add_subdirectory(src/gallium/frontends/dri)
add_subdirectory(src/gallium/targets/dri)
add_subdirectory(src/gallium/winsys/sw/dri)
add_subdirectory(src/gallium/winsys/sw/wrapper)
add_subdirectory(src/gallium/winsys/sw/null)
add_subdirectory(src/mesa)
add_subdirectory(src/loader)
add_subdirectory(src/mesa/glapi/es2api)
add_subdirectory(src/egl)
# add_subdirectory(src/gallium/frontends/mesa)
# add_subdirectory(src/mesa/main)


add_custom_target(mesa_root
        DEPENDS
        mesa_util
        mesa_genxml
        mesa_compiler
        mesa_nir
        mesa_vtn
        mesa_glsl_util
        mesa_glsl
        mesa_intel_dev
        mesa_intel_compiler
        mesa_intel_blorp
        mesa_intel_decoder
        mesa_intel_ds
        mesa_intel_perf
        mesa_intel_shaders
        mesa_gallium_aux
        mesa_dri_frontend
        mesa_iris_driver
        mesa_softpipe_driver
        mesa_llvmpipe_driver
        mesa_loader
        glapi
        GLESv2
        GL
        mesa
        egl
        COMMENT "Building all wired Mesa layers"
)

add_dependencies(mesa_root host-tools)
