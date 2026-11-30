// test_path.cpp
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

TEST(Path_Split, BasicPath, "Splits '/foo/bar/baz' into three slices") {
    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r = split_path("/foo/bar/baz", comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r.is_ok());
    ASSERT_EQ(static_cast<usize>(3), r.unwrap());
    ASSERT_EQ(static_cast<usize>(3), comps[0].len);
    ASSERT_MEM_EQ("foo", comps[0].data, 3);
    ASSERT_EQ(static_cast<usize>(3), comps[1].len);
    ASSERT_MEM_EQ("bar", comps[1].data, 3);
    ASSERT_EQ(static_cast<usize>(3), comps[2].len);
    ASSERT_MEM_EQ("baz", comps[2].data, 3);
}

TEST(Path_Split, RootAndEmpty, "Root '/' and empty string produce 0 components") {
    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r1 = split_path("/", comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r1.is_ok());
    ASSERT_EQ(static_cast<usize>(0), r1.unwrap());

    auto r2 = split_path("", comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r2.is_ok());
    ASSERT_EQ(static_cast<usize>(0), r2.unwrap());
}

TEST(Path_Split, DotsAndSlashes, "Collapses duplicate slashes, '.', and '..'") {
    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r = split_path("///a/./b/../c//d/.", comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r.is_ok());
    ASSERT_EQ(static_cast<usize>(3), r.unwrap());
    ASSERT_EQ(static_cast<usize>(1), comps[0].len);
    ASSERT_EQ('a', comps[0].data[0]);
    ASSERT_EQ(static_cast<usize>(1), comps[1].len);
    ASSERT_EQ('c', comps[1].data[0]);
    ASSERT_EQ(static_cast<usize>(1), comps[2].len);
    ASSERT_EQ('d', comps[2].data[0]);
}

TEST(Path_Split, MinecraftLongFilenames, "Handles 40-char SHA1 assets and long library JAR names") {
    const char* asset = "/home/vespera/.minecraft/assets/objects/ab/0123456789abcdef0123456789abcdef01234567";
    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r = split_path(asset, comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r.is_ok());
    ASSERT_EQ(static_cast<usize>(7), r.unwrap());
    ASSERT_EQ(static_cast<usize>(40), comps[6].len);
    ASSERT_MEM_EQ("0123456789abcdef0123456789abcdef01234567", comps[6].data, 40);

    const char* jar =
        "/home/vespera/.minecraft/libraries/tv/twitch/twitch-external-platform/4.5/"
        "twitch-external-platform-4.5-natives-linux-64.jar";
    char norm[PATH_MAX];
    ASSERT_TRUE(normalize_path(jar, norm, sizeof(norm)).is_ok());
    ASSERT_STR_EQ(jar, norm);
}

TEST(Path_Split, NameMaxBoundary, "Accepts NAME_MAX (255) chars and rejects NAME_MAX + 1 with Error::NameTooLong") {
    std::string ok_path = "/" + std::string(NAME_MAX, 'x');
    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r_ok = split_path(ok_path.c_str(), comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r_ok.is_ok());
    ASSERT_EQ(static_cast<usize>(1), r_ok.unwrap());
    ASSERT_EQ(static_cast<usize>(NAME_MAX), comps[0].len);

    std::string bad_path = "/" + std::string(NAME_MAX + 1, 'y');
    auto r_bad = split_path(bad_path.c_str(), comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r_bad.is_err());
    ASSERT_EQ(static_cast<int>(Error::NameTooLong), static_cast<int>(r_bad.error()));
}

TEST(Path_Split, DepthBoundary, "Accepts VFS_MAX_PATH_COMPONENTS components and rejects +1 with Error::NameTooLong") {
    std::string ok_deep;
    for (usize i = 0; i < VFS_MAX_PATH_COMPONENTS; ++i) ok_deep += "/a";

    PathComponent comps[VFS_MAX_PATH_COMPONENTS];
    auto r_ok = split_path(ok_deep.c_str(), comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r_ok.is_ok());
    ASSERT_EQ(static_cast<usize>(VFS_MAX_PATH_COMPONENTS), r_ok.unwrap());

    std::string too_deep = ok_deep + "/b";
    auto r_bad = split_path(too_deep.c_str(), comps, VFS_MAX_PATH_COMPONENTS);
    ASSERT_TRUE(r_bad.is_err());
    ASSERT_EQ(static_cast<int>(Error::NameTooLong), static_cast<int>(r_bad.error()));
}

TEST(Path_Split, InvalidArguments, "Rejects null path or null output buffer") {
    PathComponent comps[4];
    auto r1 = split_path(nullptr, comps, 4);
    ASSERT_TRUE(r1.is_err());
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(r1.error()));

    auto r2 = split_path("/a", nullptr, 4);
    ASSERT_TRUE(r2.is_err());
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(r2.error()));
}

TEST(Path_Normalize, BasicAndDotDot, "Normalizes redundant slashes and clamps '..' at root") {
    char buf[PATH_MAX];
    ASSERT_TRUE(normalize_path("///./..//", buf, sizeof(buf)).is_ok());
    ASSERT_STR_EQ("/", buf);

    ASSERT_TRUE(normalize_path("/usr/local/../bin/./java", buf, sizeof(buf)).is_ok());
    ASSERT_STR_EQ("/usr/bin/java", buf);
}

TEST(Path_Normalize, DeepPathBeyond16Levels, "Normalizes paths deeper than the old 16-component cap") {
    std::string deep;
    for (int i = 0; i < 32; ++i) deep += "/dir_" + std::to_string(i);

    char buf[PATH_MAX];
    ASSERT_TRUE(normalize_path(deep.c_str(), buf, sizeof(buf)).is_ok());
    ASSERT_STR_EQ(deep.c_str(), buf);
}

TEST(Path_Normalize, OutputTooSmallReturnsNameTooLong, "Returns Error::NameTooLong when out buffer is too small") {
    char tiny[8];
    auto r = normalize_path("/abcdefgh", tiny, sizeof(tiny));
    ASSERT_TRUE(r.is_err());
    ASSERT_EQ(static_cast<int>(Error::NameTooLong), static_cast<int>(r.error()));
}

TEST(Path_Normalize, InvalidArguments, "Rejects null buffers and out_size < 2 with Error::Inval") {
    char buf[4];
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(normalize_path(nullptr, buf, sizeof(buf)).error()));
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(normalize_path("/", nullptr, 4).error()));
    ASSERT_EQ(static_cast<int>(Error::Inval), static_cast<int>(normalize_path("/", buf, 1).error()));
}

TEST(Path_Strip, StripTrailingSlashes, "Strips trailing slashes while preserving root '/'") {
    char p1[] = "/usr/bin///";
    strip_trailing_slash(p1);
    ASSERT_STR_EQ("/usr/bin", p1);

    char p2[] = "///";
    strip_trailing_slash(p2);
    ASSERT_STR_EQ("/", p2);

    strip_trailing_slash(nullptr);
    ASSERT_TRUE(true);
}
