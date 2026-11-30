# Path Tests Module

add_executable(path_tests
        ${CMAKE_CURRENT_LIST_DIR}/../../lib/path.cpp
        path_tests_main.cpp
)
target_link_libraries(path_tests PRIVATE kernel_stubs)
target_include_directories(path_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/tests/include
        ${CMAKE_SOURCE_DIR}/tests/framework
        ${CMAKE_SOURCE_DIR}/include
)
target_compile_options(path_tests PRIVATE
        -DUNIT_TEST
        -fno-rtti
        -g
        -Wall
        -Wextra
)

function(add_path_test SUITE NAME)
    add_test(
            NAME ${SUITE}.${NAME}
            COMMAND path_tests ${SUITE} ${NAME}
    )
endfunction()

add_path_test(Path_Split BasicPath)
add_path_test(Path_Split RootAndEmpty)
add_path_test(Path_Split DotsAndSlashes)
add_path_test(Path_Split MinecraftLongFilenames)
add_path_test(Path_Split NameMaxBoundary)
add_path_test(Path_Split DepthBoundary)
add_path_test(Path_Split InvalidArguments)

add_path_test(Path_Normalize BasicAndDotDot)
add_path_test(Path_Normalize DeepPathBeyond16Levels)
add_path_test(Path_Normalize OutputTooSmallReturnsNameTooLong)
add_path_test(Path_Normalize InvalidArguments)
add_path_test(Path_Strip StripTrailingSlashes)
