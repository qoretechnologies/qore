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

enum class PrefixMatch {
    Matched,
    BuildTree,
    NoMatch,
};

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

inline bool is_build_tree_dir(const std::string& dir) {
    std::string cache;
    cache.reserve(dir.size() + 15);
    cache = dir;
    if (cache.empty() || cache.back() != '/') {
        cache.push_back('/');
    }
    cache.append("CMakeCache.txt");
    return access(cache.c_str(), F_OK) == 0;
}

inline PrefixMatch strip_rel_libdir(const std::string& lib_file, const std::string& rel_libdir,
        std::string& out_prefix) {
    size_t sep = lib_file.rfind('/');
    if (sep == std::string::npos || sep == 0) {
        return PrefixMatch::NoMatch;
    }
    std::string lib_dir = lib_file.substr(0, sep);
    while (lib_dir.size() > 1 && lib_dir.back() == '/') {
        lib_dir.pop_back();
    }
    // Check lib_dir itself for a single-config build tree; this decision is final.
    if (is_build_tree_dir(lib_dir)) {
        return PrefixMatch::BuildTree;
    }
    std::string suffix;
    suffix.reserve(1 + rel_libdir.size());
    suffix.push_back('/');
    suffix.append(rel_libdir);
    if (lib_dir.size() < suffix.size()
            || lib_dir.compare(lib_dir.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return PrefixMatch::NoMatch;
    }
    std::string cand_prefix = lib_dir.substr(0, lib_dir.size() - suffix.size());
    // Reject if any intermediate directory between lib_dir and cand_prefix (inclusive) holds CMakeCache.txt.
    std::string cur = lib_dir;
    while (cur.size() > cand_prefix.size()) {
        size_t psep = cur.rfind('/');
        if (psep == std::string::npos) {
            break;
        }
        std::string parent = psep == 0 ? std::string("/") : cur.substr(0, psep);
        if (is_build_tree_dir(parent)) {
            return PrefixMatch::BuildTree;
        }
        if (psep == 0 || parent.size() <= cand_prefix.size()) {
            break;
        }
        cur = std::move(parent);
    }
    out_prefix = std::move(cand_prefix);
    return PrefixMatch::Matched;
}

//! Recovers the relocated install prefix when the loader reports the canonical library directory
//! behind a directory symlink alias (e.g. <prefix>/lib64 -> lib on Darwin or Linux): walks up
//! bounded ancestor directories of canon_dir and verifies that realpath(<cand>/<rel_libdir>) == canon_dir.
//! Any visited directory holding CMakeCache.txt (single- or multi-config build tree) returns BuildTree.
inline PrefixMatch match_aliased_libdir(const std::string& canon_file, const std::string& rel_libdir,
        std::string& out_prefix) {
    size_t sep = canon_file.rfind('/');
    if (sep == std::string::npos || sep == 0) {
        return PrefixMatch::NoMatch;
    }
    std::string canon_dir = canon_file.substr(0, sep);
    while (canon_dir.size() > 1 && canon_dir.back() == '/') {
        canon_dir.pop_back();
    }
    if (is_build_tree_dir(canon_dir)) {
        return PrefixMatch::BuildTree;
    }
    std::string cur = canon_dir;
    for (int depth = 0; depth < 4; ++depth) {
        size_t parent_sep = cur.rfind('/');
        if (parent_sep == std::string::npos) {
            break;
        }
        std::string cand_prefix = parent_sep == 0 ? std::string() : cur.substr(0, parent_sep);
        // Reject if this ancestor directory is a CMake build root (e.g. Ninja Multi-Config build/CMakeCache.txt).
        if (is_build_tree_dir(cand_prefix.empty() ? std::string("/") : cand_prefix)) {
            return PrefixMatch::BuildTree;
        }
        std::string cand_libdir;
        cand_libdir.reserve(cand_prefix.size() + 1 + rel_libdir.size());
        cand_libdir = cand_prefix;
        cand_libdir.push_back('/');
        cand_libdir.append(rel_libdir);

        char resolved[PATH_MAX];
        if (realpath(cand_libdir.c_str(), resolved)) {
            std::string res_dir(resolved);
            while (res_dir.size() > 1 && res_dir.back() == '/') {
                res_dir.pop_back();
            }
            if (res_dir == canon_dir) {
                out_prefix = std::move(cand_prefix);
                return PrefixMatch::Matched;
            }
        }
        if (parent_sep == 0) {
            break;
        }
        cur = std::move(cand_prefix);
    }
    return PrefixMatch::NoMatch;
}

//! Resolves prefix-relative module directories from a loaded libqore shared library image.
//! Exception-safe and atomic: prepares all strings before publishing any pointer; on any failure
//! (including std::bad_alloc), leaves all target pointers unchanged at their configured defaults.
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
            if (!cfg_rel_libdir || !cfg_rel_libdir[0]) {
                return;
            }
            std::string rel_libdir(cfg_rel_libdir);
            while (!rel_libdir.empty() && rel_libdir.back() == '/') {
                rel_libdir.pop_back();
            }
            // If libdir was configured outside CMAKE_INSTALL_PREFIX (absolute), keep configured paths.
            if (rel_libdir.empty() || rel_libdir[0] == '/') {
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

            std::string runtime_prefix;
            PrefixMatch match = PrefixMatch::NoMatch;
            char canon[PATH_MAX];
            if (realpath(raw_cstr, canon)) {
                std::string canon_str(canon);
                match = strip_rel_libdir(canon_str, rel_libdir, runtime_prefix);
                // A recognized build tree is a final rejection: never retry via an alias/symlink spelling.
                if (match == PrefixMatch::BuildTree) {
                    return;
                }
                // Verify whether an ancestor prefix has a <rel_libdir> directory symlink whose realpath
                // equals canon_dir (handles Darwin dladdr canonicalization and Linux directory aliases).
                // A BuildTree result from any ancestor is final and prevents falling back to raw_cstr.
                if (match == PrefixMatch::NoMatch) {
                    match = match_aliased_libdir(canon_str, rel_libdir, runtime_prefix);
                    if (match == PrefixMatch::BuildTree) {
                        return;
                    }
                }
            }
            // Fall back to the pre-realpath path only for installed directory aliases not resolved above.
            if (match == PrefixMatch::NoMatch && raw_cstr[0] == '/') {
                match = strip_rel_libdir(std::string(raw_cstr), rel_libdir, runtime_prefix);
            }
            if (match != PrefixMatch::Matched) {
                return;
            }

            // Prepare all candidate strings before mutating any state or publishing any pointers.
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
