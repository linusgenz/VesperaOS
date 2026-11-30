// user_copy.cpp
// VesperaOS - operating system for the x86_64 architecture
//
// Copyright (c) 2026 Linus Genz <linuslinuxgenz@gmail.com>
//
// Created by Linus Genz on 01.06.26.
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

#include "user_copy.h"

#include <klib/string.h>
#include <vespera/mm/memory.h>
#include <vespera/types.h>

namespace syscalls {
    UserStringArray::~UserStringArray() {
        reset();
    }

    void UserStringArray::reset() {
        if (ptrs) {
            kernel::memory::free(ptrs);
            ptrs = nullptr;
        }
        if (blob) {
            kernel::memory::free(blob);
            blob = nullptr;
        }
        count = 0;
        total_bytes = 0;
    }

    bool is_user_range(const uptr addr, const usize len) {
        if (addr == 0) {
            return false;
        }
        if (len == 0) {
            return true;
        }
        if (addr > USER_ADDR_MAX) {
            return false;
        }
        if (len > USER_ADDR_MAX - addr) {
            return false;
        }
        return true;
    }

    bool copy_to_user(void* dst, const void* src, const usize len) {
        if (!dst || !src) {
            return false;
        }
        if (!is_user_range(reinterpret_cast<uptr>(dst), len)) {
            return false;
        }

        memcpy(dst, src, len);
        return true;
    }

    bool copy_from_user(void* dst, const void* src, const usize len) {
        if (!dst || !src) {
            return false;
        }
        if (!is_user_range(reinterpret_cast<uptr>(src), len)) {
            return false;
        }

        memcpy(dst, src, len);
        return true;
    }

    bool copy_ptr_from_user(uptr* dst, const void* src) {
        return copy_from_user(dst, src, sizeof(uptr));
    }

    bool copy_str_from_user(char* dst, const char* src, const usize max_len) {
        if (!dst || !src || max_len == 0) {
            return false;
        }
        if (!is_user_range(reinterpret_cast<uptr>(src), 1)) {
            return false;
        }

        for (usize i = 0; i < max_len; ++i) {
            // Each byte must still be within user range.
            if (!is_user_range(reinterpret_cast<uptr>(src + i), 1)) {
                return false;
            }

            dst[i] = src[i];

            if (dst[i] == '\0') {
                return true;
            }
        }

        // String did not terminate within max_len bytes, force-terminate and fail.
        dst[max_len - 1] = '\0';
        return false;
    }

    VoidResult copy_argv_from_user(
        UserStringArray& out,
        const char** user_argv,
        const usize max_count,
        const usize max_str_len,
        const usize max_total_bytes
    ) {
        out.reset();

        if (!user_argv || !is_user_range(reinterpret_cast<uptr>(user_argv), sizeof(uptr))) {
            return VoidResult::err(Error::Fault);
        }
        if (max_str_len == 0) {
            return VoidResult::err(Error::Inval);
        }

        usize* offsets = nullptr;
        usize offsets_cap = 0;
        usize count = 0;

        char* blob = nullptr;
        usize blob_cap = 0;
        usize blob_len = 0;

        auto cleanup = [&]() {
            if (offsets) {
                kernel::memory::free(offsets);
                offsets = nullptr;
            }
            if (blob) {
                kernel::memory::free(blob);
                blob = nullptr;
            }
        };

        while (true) {
            const char* user_str = nullptr;
            if (!copy_ptr_from_user(reinterpret_cast<uptr*>(&user_str), &user_argv[count])) {
                cleanup();
                return VoidResult::err(Error::Fault);
            }

            if (!user_str) {
                break;
            }

            if (count >= max_count) {
                cleanup();
                return VoidResult::err(Error::TooBig);
            }

            if (count == offsets_cap) {
                usize new_cap = (offsets_cap == 0) ? 16 : offsets_cap * 2;
                if (new_cap > max_count) {
                    new_cap = max_count;
                }
                void* grown = offsets
                    ? kernel::memory::realloc(offsets, offsets_cap * sizeof(usize), new_cap * sizeof(usize))
                    : kernel::memory::malloc(new_cap * sizeof(usize));
                if (!grown) {
                    cleanup();
                    return VoidResult::err(Error::NoMem);
                }
                offsets = static_cast<usize*>(grown);
                offsets_cap = new_cap;
            }

            offsets[count] = blob_len;

            for (usize i = 0;; ++i) {
                if (!is_user_range(reinterpret_cast<uptr>(user_str + i), 1)) {
                    cleanup();
                    return VoidResult::err(Error::Fault);
                }
                if (i >= max_str_len || blob_len >= max_total_bytes) {
                    cleanup();
                    return VoidResult::err(Error::TooBig);
                }

                if (blob_len == blob_cap) {
                    usize new_cap = (blob_cap == 0) ? 512 : blob_cap * 2;
                    if (new_cap > max_total_bytes) {
                        new_cap = max_total_bytes;
                    }
                    void* grown = blob
                        ? kernel::memory::realloc(blob, blob_cap, new_cap)
                        : kernel::memory::malloc(new_cap);
                    if (!grown) {
                        cleanup();
                        return VoidResult::err(Error::NoMem);
                    }
                    blob = static_cast<char*>(grown);
                    blob_cap = new_cap;
                }

                const char c = user_str[i];
                blob[blob_len++] = c;
                if (c == '\0') {
                    break;
                }
            }

            ++count;
        }

        auto** ptrs = static_cast<const char**>(kernel::memory::malloc((count + 1) * sizeof(const char*)));
        if (!ptrs) {
            cleanup();
            return VoidResult::err(Error::NoMem);
        }

        for (usize i = 0; i < count; ++i) {
            ptrs[i] = blob + offsets[i];
        }
        ptrs[count] = nullptr;

        if (offsets) {
            kernel::memory::free(offsets);
        }

        out.ptrs = ptrs;
        out.blob = blob;
        out.count = count;
        out.total_bytes = blob_len;
        return VoidResult::ok();
    }
}  // namespace syscalls
