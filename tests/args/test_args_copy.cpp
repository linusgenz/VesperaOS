// test_args_copy.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// This file is part of VesperaOS.
//
// VesperaOS is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// VesperaOS is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.

// =============================================================================
// Args & Env Copy Tests (syscalls::copy_argv_from_user / copy_str_from_user)
// =============================================================================

TEST(Args_Copy, BasicArgv, "Copies a basic argv array and NULL-terminates it") {
    const char* argv[] = {"/bin/echo", "hello", "world", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(3), out.count);
    ASSERT_NOT_NULL(out.ptrs);
    ASSERT_STR_EQ("/bin/echo", out.ptrs[0]);
    ASSERT_STR_EQ("hello", out.ptrs[1]);
    ASSERT_STR_EQ("world", out.ptrs[2]);
    ASSERT_NULL(out.ptrs[3]);
    // Deep copy: pointers must not alias caller's strings
    ASSERT_NE(static_cast<const void*>(argv[0]), static_cast<const void*>(out.ptrs[0]));
}

TEST(Args_Copy, BasicEnvp, "Copies KEY=VALUE environment entries intact") {
    const char* envp[] = {
        "HOME=/home/vespera",
        "PATH=/bin:/usr/bin",
        "WAYLAND_DISPLAY=wayland-0",
        "EMPTY=",
        nullptr,
    };

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, envp, EXEC_MAX_ENVP, EXEC_MAX_ARG_STRLEN, ARG_MAX);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(4), out.count);
    ASSERT_STR_EQ("HOME=/home/vespera", out.ptrs[0]);
    ASSERT_STR_EQ("PATH=/bin:/usr/bin", out.ptrs[1]);
    ASSERT_STR_EQ("WAYLAND_DISPLAY=wayland-0", out.ptrs[2]);
    ASSERT_STR_EQ("EMPTY=", out.ptrs[3]);
    ASSERT_NULL(out.ptrs[4]);
}

TEST(Args_Copy, EmptyArray, "Copies an empty {nullptr} argv/envp cleanly") {
    const char* empty[] = {nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, empty);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(0), out.count);
    ASSERT_EQ(static_cast<usize>(0), out.total_bytes);
    ASSERT_NOT_NULL(out.ptrs);
    ASSERT_NULL(out.ptrs[0]);
}

TEST(Args_Copy, EmptyStringEntries, "Preserves empty string arguments in argv") {
    const char* argv[] = {"prog", "", "after", "", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(4), out.count);
    ASSERT_STR_EQ("prog", out.ptrs[0]);
    ASSERT_STR_EQ("", out.ptrs[1]);
    ASSERT_STR_EQ("after", out.ptrs[2]);
    ASSERT_STR_EQ("", out.ptrs[3]);
    ASSERT_NULL(out.ptrs[4]);
}

TEST(Args_Copy, MinecraftJvmArgsWithLongClasspath,
     "Handles 40+ JVM arguments including a 6 KiB -cp classpath string") {
    std::string huge_cp;
    for (int i = 0; i < 60; ++i) {
        if (i > 0) huge_cp += ':';
        huge_cp += "/home/vespera/.minecraft/libraries/org/example/library-artifact-";
        huge_cp += std::to_string(i);
        huge_cp += "/1.8.9/library-artifact-1.8.9.jar";
    }
    ASSERT_GE(huge_cp.size(), static_cast<usize>(5000));

    std::vector<const char*> argv;
    argv.push_back("/usr/bin/java");
    argv.push_back("-Xmx1G");
    argv.push_back("-Xms512M");
    argv.push_back("-Djava.library.path=/home/vespera/.minecraft/natives");
    argv.push_back("-cp");
    argv.push_back(huge_cp.c_str());
    argv.push_back("net.minecraft.client.main.Main");
    for (int i = 0; i < 36; ++i) {
        argv.push_back("--option-value");
    }
    argv.push_back(nullptr);

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv.data());

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(argv.size() - 1, out.count);
    ASSERT_STR_EQ("/usr/bin/java", out.ptrs[0]);
    ASSERT_EQ(huge_cp.size(), strlen(out.ptrs[5]));
    ASSERT_STR_EQ(huge_cp.c_str(), out.ptrs[5]);
    ASSERT_STR_EQ("net.minecraft.client.main.Main", out.ptrs[6]);
    ASSERT_NULL(out.ptrs[out.count]);
}

TEST(Args_Copy, LongEnvVarsExceeding256Bytes,
     "Handles envp variables longer than the old 256-byte cap") {
    std::string long_path = "PATH=";
    for (int i = 0; i < 40; ++i) {
        if (i > 0) long_path += ':';
        long_path += "/usr/local/toolchain/component_" + std::to_string(i) + "/bin";
    }
    ASSERT_GE(long_path.size(), static_cast<usize>(1024));

    std::string long_ld = "LD_LIBRARY_PATH=" + std::string(1500, 'z');
    const char* envp[] = {long_path.c_str(), long_ld.c_str(), "LANG=C", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, envp, EXEC_MAX_ENVP, EXEC_MAX_ARG_STRLEN, ARG_MAX);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(3), out.count);
    ASSERT_STR_EQ(long_path.c_str(), out.ptrs[0]);
    ASSERT_STR_EQ(long_ld.c_str(), out.ptrs[1]);
    ASSERT_STR_EQ("LANG=C", out.ptrs[2]);
}

TEST(Args_Copy, SharedArgMaxBudgetAcrossArgvAndEnvp,
     "Shared ARG_MAX budget between argv and envp rejects combined overflow with Error::TooBig") {
    std::string big_arg(60000, 'A');
    std::string big_env_fit = "E=" + std::string(60000, 'B');
    std::string big_env_over = "E=" + std::string(75000, 'C');

    const char* argv[] = {big_arg.c_str(), nullptr};
    syscalls::UserStringArray argv_copy;
    // Allow single string up to ARG_MAX for this budget test.
    ASSERT_TRUE(syscalls::copy_argv_from_user(argv_copy, argv, EXEC_MAX_ARGS, ARG_MAX, ARG_MAX).is_ok());

    const usize remaining = ARG_MAX - argv_copy.total_bytes;

    const char* env_ok[] = {big_env_fit.c_str(), nullptr};
    syscalls::UserStringArray env_copy;
    ASSERT_TRUE(syscalls::copy_argv_from_user(env_copy, env_ok, EXEC_MAX_ENVP, ARG_MAX, remaining).is_ok());

    const char* env_bad[] = {big_env_over.c_str(), nullptr};
    auto res_bad = syscalls::copy_argv_from_user(env_copy, env_bad, EXEC_MAX_ENVP, ARG_MAX, remaining);
    ASSERT_TRUE(res_bad.is_err());
    ASSERT_EQ(static_cast<int>(Error::TooBig), static_cast<int>(res_bad.error()));
}

TEST(Args_Copy, ExactMaxCountSucceeds, "Exactly EXEC_MAX_ARGS arguments succeed") {
    std::vector<const char*> argv(EXEC_MAX_ARGS + 1, "a");
    argv[EXEC_MAX_ARGS] = nullptr;

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv.data());

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(EXEC_MAX_ARGS), out.count);
    ASSERT_NULL(out.ptrs[EXEC_MAX_ARGS]);
}

TEST(Args_Copy, ExceedingMaxCountReturnsTooBig, "EXEC_MAX_ARGS + 1 arguments return Error::TooBig") {
    std::vector<const char*> argv(EXEC_MAX_ARGS + 2, "a");
    argv[EXEC_MAX_ARGS + 1] = nullptr;

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv.data());

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::TooBig), static_cast<int>(res.error()));
    ASSERT_NULL(out.ptrs);
    ASSERT_NULL(out.blob);
}

TEST(Args_Copy, ExactMaxStrLenSucceeds, "A string of length max_str_len - 1 (plus NUL) succeeds") {
    std::string s(31, 'k');  // 31 chars + NUL = 32 bytes
    const char* argv[] = {s.c_str(), nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv, 16, 32, 1024);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(1), out.count);
    ASSERT_STR_EQ(s.c_str(), out.ptrs[0]);
}

TEST(Args_Copy, ExceedingMaxStrLenReturnsTooBig, "A string of length >= max_str_len returns Error::TooBig") {
    std::string s(32, 'k');  // 32 chars + NUL = 33 bytes > 32
    const char* argv[] = {s.c_str(), nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv, 16, 32, 1024);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::TooBig), static_cast<int>(res.error()));
}

TEST(Args_Copy, ExactMaxTotalBytesSucceeds, "Strings summing to exactly max_total_bytes succeed") {
    // "abcd\0" (5) + "efgh\0" (5) = 10 bytes
    const char* argv[] = {"abcd", "efgh", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv, 16, 64, 10);

    ASSERT_TRUE(res.is_ok());
    ASSERT_EQ(static_cast<usize>(2), out.count);
    ASSERT_EQ(static_cast<usize>(10), out.total_bytes);
}

TEST(Args_Copy, ExceedingMaxTotalBytesReturnsTooBig, "Strings exceeding max_total_bytes return Error::TooBig") {
    // "abcd\0" (5) + "efgh\0" (5) = 10 bytes > 9
    const char* argv[] = {"abcd", "efgh", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv, 16, 64, 9);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::TooBig), static_cast<int>(res.error()));
}

TEST(Args_Copy, NullUserArgvReturnsFault, "Null user_argv pointer returns Error::Fault") {
    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, nullptr);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::Fault), static_cast<int>(res.error()));
}

TEST(Args_Copy, KernelAddressArgvReturnsFault, "Kernel-space user_argv pointer returns Error::Fault") {
    syscalls::UserStringArray out;
    auto* bad_ptr = reinterpret_cast<const char**>(0xFFFF'8000'0000'1000ULL);
    auto res = syscalls::copy_argv_from_user(out, bad_ptr);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::Fault), static_cast<int>(res.error()));
}

TEST(Args_Copy, KernelAddressEntryReturnsFault, "An argv entry pointing into kernel space returns Error::Fault") {
    const char* bad_str = reinterpret_cast<const char*>(0xFFFF'8000'0000'2000ULL);
    const char* argv[] = {"ok", bad_str, nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::Fault), static_cast<int>(res.error()));
    ASSERT_NULL(out.ptrs);
}

TEST(Args_Copy, ZeroMaxStrLenReturnsInval, "max_str_len == 0 returns Error::Inval") {
    const char* argv[] = {"a", nullptr};

    syscalls::UserStringArray out;
    auto res = syscalls::copy_argv_from_user(out, argv, 16, 0, 1024);

    ASSERT_TRUE(res.is_err());
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(res.error()));
}

TEST(Args_Copy, ReuseAndResetUserStringArray, "Reusing a UserStringArray replaces previous data cleanly") {
    const char* first[] = {"one", "two", nullptr};
    const char* second[] = {"alpha", nullptr};

    syscalls::UserStringArray out;
    ASSERT_TRUE(syscalls::copy_argv_from_user(out, first).is_ok());
    ASSERT_EQ(static_cast<usize>(2), out.count);

    ASSERT_TRUE(syscalls::copy_argv_from_user(out, second).is_ok());
    ASSERT_EQ(static_cast<usize>(1), out.count);
    ASSERT_STR_EQ("alpha", out.ptrs[0]);
    ASSERT_NULL(out.ptrs[1]);

    out.reset();
    ASSERT_EQ(static_cast<usize>(0), out.count);
    ASSERT_NULL(out.ptrs);
    ASSERT_NULL(out.blob);
}

// =============================================================================
// copy_str_from_user & is_user_range
// =============================================================================

TEST(Args_UserCopy, CopyStrBasicAndBoundary, "copy_str_from_user copies normal and exact-length strings") {
    char dst[6] = {};
    ASSERT_TRUE(syscalls::copy_str_from_user(dst, "hello", sizeof(dst)));
    ASSERT_STR_EQ("hello", dst);

    ASSERT_TRUE(syscalls::copy_str_from_user(dst, "", sizeof(dst)));
    ASSERT_STR_EQ("", dst);
}

TEST(Args_UserCopy, CopyStrOverflowFailsAndTerminates,
     "copy_str_from_user returns false and NUL-terminates dst when string does not fit") {
    char dst[5] = {'X', 'X', 'X', 'X', 'X'};
    ASSERT_FALSE(syscalls::copy_str_from_user(dst, "abcdef", sizeof(dst)));
    ASSERT_EQ('\0', dst[4]);
}

TEST(Args_UserCopy, CopyStrRejectsNullAndKernelPtr,
     "copy_str_from_user rejects null pointers, zero max_len, and kernel addresses") {
    char dst[16] = {};
    ASSERT_FALSE(syscalls::copy_str_from_user(nullptr, "abc", 16));
    ASSERT_FALSE(syscalls::copy_str_from_user(dst, nullptr, 16));
    ASSERT_FALSE(syscalls::copy_str_from_user(dst, "abc", 0));
    ASSERT_FALSE(syscalls::copy_str_from_user(dst, reinterpret_cast<const char*>(0xFFFF'8000'0000'0000ULL), 16));
}

TEST(Args_UserCopy, IsUserRangeChecksBounds, "is_user_range validates canonical user-space address bounds") {
    ASSERT_FALSE(syscalls::is_user_range(0, 1));
    ASSERT_TRUE(syscalls::is_user_range(0x1000, 0));
    ASSERT_TRUE(syscalls::is_user_range(0x1000, 4096));
    ASSERT_FALSE(syscalls::is_user_range(syscalls::USER_ADDR_MAX + 1, 1));
    ASSERT_FALSE(syscalls::is_user_range(syscalls::USER_ADDR_MAX - 4, 16));
}
