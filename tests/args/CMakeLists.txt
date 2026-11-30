# Args & Env Tests Module

add_executable(args_tests
        ${CMAKE_CURRENT_LIST_DIR}/../../kernel/sys/user_copy.cpp
        args_tests_main.cpp
)
target_link_libraries(args_tests PRIVATE kernel_stubs)
target_include_directories(args_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/tests/include
        ${CMAKE_SOURCE_DIR}/tests/framework
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}
)
target_compile_options(args_tests PRIVATE
        -DUNIT_TEST
        -fno-rtti
        -g
        -Wall
        -Wextra
)

function(add_args_test SUITE NAME)
    add_test(
            NAME ${SUITE}.${NAME}
            COMMAND args_tests ${SUITE} ${NAME}
    )
endfunction()

add_args_test(Args_Copy BasicArgv)
add_args_test(Args_Copy BasicEnvp)
add_args_test(Args_Copy EmptyArray)
add_args_test(Args_Copy EmptyStringEntries)
add_args_test(Args_Copy MinecraftJvmArgsWithLongClasspath)
add_args_test(Args_Copy LongEnvVarsExceeding256Bytes)
add_args_test(Args_Copy SharedArgMaxBudgetAcrossArgvAndEnvp)
add_args_test(Args_Copy ExactMaxCountSucceeds)
add_args_test(Args_Copy ExceedingMaxCountReturnsTooBig)
add_args_test(Args_Copy ExactMaxStrLenSucceeds)
add_args_test(Args_Copy ExceedingMaxStrLenReturnsTooBig)
add_args_test(Args_Copy ExactMaxTotalBytesSucceeds)
add_args_test(Args_Copy ExceedingMaxTotalBytesReturnsTooBig)
add_args_test(Args_Copy NullUserArgvReturnsFault)
add_args_test(Args_Copy KernelAddressArgvReturnsFault)
add_args_test(Args_Copy KernelAddressEntryReturnsFault)
add_args_test(Args_Copy ZeroMaxStrLenReturnsInval)
add_args_test(Args_Copy ReuseAndResetUserStringArray)

add_args_test(Args_UserCopy CopyStrBasicAndBoundary)
add_args_test(Args_UserCopy CopyStrOverflowFailsAndTerminates)
add_args_test(Args_UserCopy CopyStrRejectsNullAndKernelPtr)
add_args_test(Args_UserCopy IsUserRangeChecksBounds)
