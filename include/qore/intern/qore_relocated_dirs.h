/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_relocated_dirs.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#ifndef _QORE_RELOCATED_DIRS_H
#define _QORE_RELOCATED_DIRS_H

#ifndef _Q_WINDOWS

#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#if defined(DARWIN) || defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <link.h>
#endif

namespace qore_reloc_detail {

inline bool is_libqore_basename(const char* path) noexcept {
    if (!path || !*path) {
        return false;
    }
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(base, "libqore.", 8) || !strncmp(base, "libqore.so", 10);
}

//! Finds the loaded libqore shared-library path without allocating inside C loader callbacks.
//! Returns true and writes a NUL-terminated path into out_buf (size out_cap) only when positively
//! identified as a loaded libqore shared library (never the main executable of a static embed).
inline bool find_loaded_libqore_path(const void* sym_addr, char* out_buf, size_t out_cap) noexcept {
    if (!out_buf || out_cap == 0) {
        return false;
    }
    out_buf[0] = '\0';

#ifdef __linux__
    struct LibqoreSearch {
        uintptr_t addr;
        char* buf;
        size_t cap;
        bool matched_image;
        bool is_shared_lib;
    };
    LibqoreSearch search{reinterpret_cast<uintptr_t>(sym_addr), out_buf, out_cap, false, false};
    auto cb = [](struct dl_phdr_info* info, size_t, void* data) -> int {
        auto* s = static_cast<LibqoreSearch*>(data);
        if (!info) {
            return 0;
        }
        for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
            if (info->dlpi_phdr[i].p_type != PT_LOAD) {
                continue;
            }
            uintptr_t start = static_cast<uintptr_t>(info->dlpi_addr) + info->dlpi_phdr[i].p_vaddr;
            uintptr_t end = start + info->dlpi_phdr[i].p_memsz;
            if (s->addr >= start && s->addr < end) {
                s->matched_image = true;
                // On Linux, the main executable has an empty dlpi_name; reject static embeds.
                if (info->dlpi_name && info->dlpi_name[0] && is_libqore_basename(info->dlpi_name)) {
                    size_t n = strlen(info->dlpi_name);
                    if (n < s->cap) {
                        memcpy(s->buf, info->dlpi_name, n + 1);
                        s->is_shared_lib = true;
                    }
                }
                return 1;
            }
        }
        return 0;
    };
    dl_iterate_phdr(cb, &search);
    // If dl_iterate_phdr identified the image (whether shared library or main executable), do not
    // fall back to dladdr() (which would return the main executable path for static embeds).
    if (search.matched_image) {
        return search.is_shared_lib;
    }
#endif

    Dl_info info;
    if (!dladdr(sym_addr, &info) || !info.dli_fname || !info.dli_fname[0]) {
        return false;
    }
#if defined(DARWIN) || defined(__APPLE__)
    // Reject the main executable image on Darwin (image 0 is always the main binary).
    if (info.dli_fbase && info.dli_fbase == static_cast<const void*>(_dyld_get_image_header(0))) {
        return false;
    }
#endif
    if (!is_libqore_basename(info.dli_fname)) {
        return false;
    }
    size_t n = strlen(info.dli_fname);
    if (n >= out_cap) {
        return false;
    }
    memcpy(out_buf, info.dli_fname, n + 1);
    return true;
}

inline size_t strip_trailing_slashes(char* path, size_t len) noexcept {
    while (len > 1 && path[len - 1] == '/') {
        --len;
    }
    path[len] = '\0';
    return len;
}

inline bool join_path(char* out, size_t cap, const char* prefix, size_t prefix_len,
        const char* rel, size_t rel_len) noexcept {
    // prefix is "" for filesystem root "/", or "/a/b" (no trailing slash)
    if (prefix_len == 1 && prefix[0] == '/') {
        prefix_len = 0;
    }
    if (prefix_len + 1 + rel_len >= cap) {
        return false;
    }
    if (prefix_len) {
        memcpy(out, prefix, prefix_len);
    }
    out[prefix_len] = '/';
    memcpy(out + prefix_len + 1, rel, rel_len);
    out[prefix_len + 1 + rel_len] = '\0';
    return true;
}

inline bool dir_exists(const char* path) noexcept {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

//! Returns true if dir or ANY ancestor of dir up to the filesystem root "/" contains CMakeCache.txt.
//! No arbitrary depth cutoff; uses fixed-size stack buffers, zero heap allocations, noexcept.
inline bool has_cmake_cache_in_ancestors(const char* dir) noexcept {
    if (!dir || dir[0] != '/') {
        return false;
    }
    char cur[PATH_MAX];
    size_t len = strlen(dir);
    if (len >= sizeof(cur)) {
        return false;
    }
    memcpy(cur, dir, len + 1);
    len = strip_trailing_slashes(cur, len);

    static constexpr const char kCache[] = "CMakeCache.txt";
    static constexpr size_t kCacheLen = sizeof(kCache) - 1;
    char probe[PATH_MAX];
    while (true) {
        if (join_path(probe, sizeof(probe), cur, len, kCache, kCacheLen)) {
            struct stat st;
            if (stat(probe, &st) == 0) {
                return true;
            }
        }
        if (len <= 1) {
            break;
        }
        while (len > 1 && cur[len - 1] != '/') {
            --len;
        }
        if (len > 1) {
            --len;
        }
        cur[len] = '\0';
    }
    return false;
}

inline bool extract_dirname(const char* file_path, char* out_dir, size_t cap) noexcept {
    if (!file_path || file_path[0] != '/') {
        return false;
    }
    const char* sep = strrchr(file_path, '/');
    if (!sep) {
        return false;
    }
    size_t len = (sep == file_path) ? 1 : static_cast<size_t>(sep - file_path);
    if (len >= cap) {
        return false;
    }
    memcpy(out_dir, file_path, len);
    out_dir[len] = '\0';
    strip_trailing_slashes(out_dir, len);
    return true;
}

//! Verifies positive evidence that cand_prefix is a real relocated Qore installation for canon_dir:
//! 1. Neither cand_prefix nor any ancestor up to "/" contains CMakeCache.txt.
//! 2. realpath(<cand_prefix>/<rel_libdir>) == canon_dir.
//! 3. At least one configured prefix-relative module directory exists as a directory under cand_prefix.
inline bool verify_installed_prefix(
        const char* cand_prefix,
        size_t cand_prefix_len,
        const char* canon_dir,
        const char* rel_libdir,
        size_t rel_libdir_len,
        const char* const rel_mod_dirs[4]) noexcept {
    const char* check_dir = cand_prefix_len ? cand_prefix : "/";
    if (has_cmake_cache_in_ancestors(check_dir)) {
        return false;
    }

    char cand_libdir[PATH_MAX];
    if (!join_path(cand_libdir, sizeof(cand_libdir), cand_prefix, cand_prefix_len, rel_libdir, rel_libdir_len)) {
        return false;
    }
    char resolved[PATH_MAX];
    if (!realpath(cand_libdir, resolved)) {
        return false;
    }
    strip_trailing_slashes(resolved, strlen(resolved));
    if (strcmp(resolved, canon_dir) != 0) {
        return false;
    }

    bool any_rel_mod_dir = false;
    char mod_path[PATH_MAX];
    for (int i = 0; i < 4; ++i) {
        const char* rel = rel_mod_dirs[i];
        if (!rel || !rel[0] || rel[0] == '/') {
            continue;
        }
        any_rel_mod_dir = true;
        size_t rlen = strlen(rel);
        while (rlen > 1 && rel[rlen - 1] == '/') {
            --rlen;
        }
        if (join_path(mod_path, sizeof(mod_path), cand_prefix, cand_prefix_len, rel, rlen)
                && dir_exists(mod_path)) {
            return true;
        }
    }
    // If all 4 module dirs were configured absolute outside the prefix, libdir match alone suffices.
    return !any_rel_mod_dir;
}

inline bool strip_suffix_candidate(const char* dir, const char* rel_libdir, size_t rel_libdir_len,
        char* out_prefix, size_t cap, size_t& out_len) noexcept {
    size_t dlen = strlen(dir);
    if (dlen < 1 + rel_libdir_len) {
        return false;
    }
    size_t prefix_len = dlen - (1 + rel_libdir_len);
    if (dir[prefix_len] != '/' || memcmp(dir + prefix_len + 1, rel_libdir, rel_libdir_len) != 0) {
        return false;
    }
    if (prefix_len >= cap) {
        return false;
    }
    if (prefix_len) {
        memcpy(out_prefix, dir, prefix_len);
    }
    out_prefix[prefix_len] = '\0';
    out_len = prefix_len;
    return true;
}

/*
 * Relocated Unix install directory resolution rule (qore#8434):
 *
 * 1. Positively identify a loaded libqore.* shared library image (never a static-embed executable).
 * 2. Reject relocation if ANY ancestor of the library's canonical directory (or of a candidate
 *    prefix), walking all the way to the filesystem root "/", contains CMakeCache.txt.
 * 3. Accept a candidate prefix P only on positive install evidence:
 *    - realpath(P/<rel_libdir>) == canon_dir (supports both physical libdirs and directory symlinks
 *      such as <prefix>/lib64 -> lib on Linux and Darwin), AND
 *    - at least one configured prefix-relative module directory exists as a directory under P.
 * 4. Keep any directory configured outside CMAKE_INSTALL_PREFIX (absolute) unchanged.
 * 5. Prepare all std::string storage before atomic noexcept pointer publication; catch all
 *    exceptions and fail closed to the compiled-in defaults.
 */
struct RelocatedInstallDirs {
    std::string module_dir;
    std::string module_ver_dir;
    std::string user_module_dir;
    std::string user_module_ver_dir;
    std::string install_prefix;

    RelocatedInstallDirs(
            const char* cfg_rel_libdir,
            const char* cfg_rel_module_dir,
            const char* cfg_rel_module_ver_dir,
            const char* cfg_rel_user_module_dir,
            const char* cfg_rel_user_module_ver_dir,
            const char*& out_module_dir,
            const char*& out_module_ver_dir,
            const char*& out_user_module_dir,
            const char*& out_user_module_ver_dir,
            const char*& out_install_prefix,
            const void* sym_addr,
            const char* override_lib_path = nullptr) noexcept {
        try {
            if (!cfg_rel_libdir || !cfg_rel_libdir[0] || cfg_rel_libdir[0] == '/') {
                return;
            }
            char rel_libdir[PATH_MAX];
            size_t rel_libdir_len = strlen(cfg_rel_libdir);
            if (rel_libdir_len >= sizeof(rel_libdir)) {
                return;
            }
            memcpy(rel_libdir, cfg_rel_libdir, rel_libdir_len + 1);
            rel_libdir_len = strip_trailing_slashes(rel_libdir, rel_libdir_len);
            if (rel_libdir_len == 0) {
                return;
            }

            char raw_buf[PATH_MAX];
            const char* raw_cstr = nullptr;
            if (override_lib_path) {
                raw_cstr = override_lib_path;
            } else {
                if (!find_loaded_libqore_path(sym_addr, raw_buf, sizeof(raw_buf))) {
                    return;
                }
                raw_cstr = raw_buf;
            }
            if (!raw_cstr[0]) {
                return;
            }

            // Canonicalize the loaded library path and extract its directory.
            char canon_file[PATH_MAX];
            char canon_dir[PATH_MAX];
            if (!realpath(raw_cstr, canon_file) || !extract_dirname(canon_file, canon_dir, sizeof(canon_dir))) {
                return;
            }

            // Unbounded build-tree rejection: if ANY ancestor of canon_dir up to "/" has CMakeCache.txt,
            // reject immediately and permanently.
            if (has_cmake_cache_in_ancestors(canon_dir)) {
                return;
            }

            const char* rel_mod_dirs[4] = {
                cfg_rel_module_dir,
                cfg_rel_module_ver_dir,
                cfg_rel_user_module_dir,
                cfg_rel_user_module_ver_dir,
            };

            char resolved_prefix[PATH_MAX];
            size_t resolved_prefix_len = 0;
            bool matched = false;

            // Acceptance path 1: direct suffix match on canon_dir.
            if (strip_suffix_candidate(canon_dir, rel_libdir, rel_libdir_len,
                    resolved_prefix, sizeof(resolved_prefix), resolved_prefix_len)
                    && verify_installed_prefix(resolved_prefix, resolved_prefix_len, canon_dir,
                        rel_libdir, rel_libdir_len, rel_mod_dirs)) {
                matched = true;
            }

            // Acceptance path 2: unbounded ancestor walk from canon_dir up to "/" for directory-symlink
            // libdirs (e.g. <prefix>/lib64 -> lib) where the loader canonicalized the path.
            if (!matched) {
                char cur[PATH_MAX];
                size_t cur_len = strlen(canon_dir);
                memcpy(cur, canon_dir, cur_len + 1);
                while (cur_len > 1) {
                    while (cur_len > 1 && cur[cur_len - 1] != '/') {
                        --cur_len;
                    }
                    size_t cand_len = (cur_len > 1) ? (cur_len - 1) : 0;
                    cur[cand_len] = '\0';
                    if (verify_installed_prefix(cur, cand_len, canon_dir,
                            rel_libdir, rel_libdir_len, rel_mod_dirs)) {
                        if (cand_len) {
                            memcpy(resolved_prefix, cur, cand_len);
                        }
                        resolved_prefix[cand_len] = '\0';
                        resolved_prefix_len = cand_len;
                        matched = true;
                        break;
                    }
                    if (cand_len == 0) {
                        break;
                    }
                    cur_len = cand_len;
                }
            }

            // Acceptance path 3: suffix match on the loader's pre-realpath directory (for symlinked
            // prefixes or sibling directory aliases), verified against canon_dir and install layout.
            if (!matched && raw_cstr[0] == '/') {
                char raw_dir[PATH_MAX];
                if (extract_dirname(raw_cstr, raw_dir, sizeof(raw_dir))
                        && !has_cmake_cache_in_ancestors(raw_dir)
                        && strip_suffix_candidate(raw_dir, rel_libdir, rel_libdir_len,
                            resolved_prefix, sizeof(resolved_prefix), resolved_prefix_len)
                        && verify_installed_prefix(resolved_prefix, resolved_prefix_len, canon_dir,
                            rel_libdir, rel_libdir_len, rel_mod_dirs)) {
                    matched = true;
                }
            }

            if (!matched) {
                return;
            }

            // Prepare all candidate strings before mutating any state or publishing any pointers.
            std::string runtime_prefix(resolved_prefix, resolved_prefix_len);
            auto make_rel = [&](const char* rel, std::string& dst) -> bool {
                if (rel && rel[0] != '\0' && rel[0] != '/') {
                    dst.reserve(runtime_prefix.size() + 1 + strlen(rel));
                    dst = runtime_prefix;
                    dst.push_back('/');
                    dst.append(rel);
                    return true;
                }
                return false;
            };

            std::string next_module_dir;
            std::string next_module_ver_dir;
            std::string next_user_module_dir;
            std::string next_user_module_ver_dir;
            bool set_mod = make_rel(cfg_rel_module_dir, next_module_dir);
            bool set_mod_ver = make_rel(cfg_rel_module_ver_dir, next_module_ver_dir);
            bool set_user_mod = make_rel(cfg_rel_user_module_dir, next_user_module_dir);
            bool set_user_mod_ver = make_rel(cfg_rel_user_module_ver_dir, next_user_module_ver_dir);
            std::string next_install_prefix = runtime_prefix.empty() ? std::string("/") : runtime_prefix;

            // Commit atomically (all moves and pointer updates below are noexcept).
            if (set_mod) {
                module_dir = std::move(next_module_dir);
            }
            if (set_mod_ver) {
                module_ver_dir = std::move(next_module_ver_dir);
            }
            if (set_user_mod) {
                user_module_dir = std::move(next_user_module_dir);
            }
            if (set_user_mod_ver) {
                user_module_ver_dir = std::move(next_user_module_ver_dir);
            }
            install_prefix = std::move(next_install_prefix);

            if (set_mod) {
                out_module_dir = module_dir.c_str();
            }
            if (set_mod_ver) {
                out_module_ver_dir = module_ver_dir.c_str();
            }
            if (set_user_mod) {
                out_user_module_dir = user_module_dir.c_str();
            }
            if (set_user_mod_ver) {
                out_user_module_ver_dir = user_module_ver_dir.c_str();
            }
            out_install_prefix = install_prefix.c_str();
        } catch (...) {
            // Fail closed: keep compiled-in defaults; never abort before main().
        }
    }
};

} // namespace qore_reloc_detail

#endif // !_Q_WINDOWS
#endif // _QORE_RELOCATED_DIRS_H
