cmake_minimum_required(VERSION 3.20)
project(vespera_tests CXX)

set(CMAKE_CXX_STANDARD 20)

set(CMAKE_BUILD_TYPE Debug)

set(VESPERA_OS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

# =============================================================================
# Shared stub library
# =============================================================================
# Both test binaries link against the same kernel stubs.

add_library(kernel_stubs STATIC
        stub_kernel/memory.cpp
        stub_kernel/log.cpp
        stub_kernel/time.cpp
        stub_kernel/systemmanager.cpp
)
target_include_directories(kernel_stubs PUBLIC
        ${VESPERA_OS_ROOT}/tests/include
        ${VESPERA_OS_ROOT}/include
)

# =============================================================================
# Test Modules
# =============================================================================

add_subdirectory(fat32)
add_subdirectory(ext4)
add_subdirectory(heap)
add_subdirectory(vector)
add_subdirectory(args)
add_subdirectory(path)

add_custom_target(all_tests
        DEPENDS fat32_tests ext4_tests heap_tests vector_tests args_tests path_tests
        COMMENT "Building all test binaries"
)