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

#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(DARWIN) || defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <link.h>
#include <sys/auxv.h>
#endif

/*
    The directories of a relocated Unix installation (qore#8434): one rule, applied once when libqore is loaded.

    1. The loaded image must be positively identified as a shared libqore (never the main executable of a static
       embed); otherwise the configured directories are kept.
    2. D is the real directory of that image (realpath(), which follows file and directory links: a link to a library
       of a build tree resolves into the build tree).
    3. D must hold the install marker, a file that only "cmake --install" writes beside the library (a build tree
       never has it), whose content is exactly "qore-install 1 <version> <relative libdir>" of this library (one
       trailing newline allowed); otherwise the configured directories are kept.
    4. If realpath(C/<relative libdir>) is D for the configured prefix C, or C/<relative libdir> holds a link to this
       very library (a symlink farm such as GNU Stow's), this is the configured installation (whatever path the loader
       names): the configured directories are kept as they are spelled.  (An installation moved away that left such a
       link behind looks the same, and keeps them too.)
       Else the prefix P is the first of: D without as many trailing components as the relative library directory
       has, or the directory that the loader names the image in with the relative library directory removed from its
       end, such that realpath(P/<relative libdir>) is D (the configured layout, also through a lib64 -> lib
       directory link), as realpath(P); with none, the configured directories are kept.  The first candidate, from the
       real directory, is the same with every loader (dyld names only the real path).
    5. The prefix-relative directories are published below the prefix; directories configured outside the prefix
       (absolute) are kept.  Nothing is allocated (the strings are buffers of the object, which has no destructor),
       all strings are prepared before any pointer is published, and any failure keeps all configured directories.

    No other evidence is used: no CMake cache, no ancestor directories, no module directories.
*/

namespace qore_reloc_detail {

inline bool is_libqore_basename(const char* path) noexcept {
    if (!path || !*path) {
        return false;
    }
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(base, "libqore.", 8);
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
        const void* main_phdr;
        size_t index;
        bool matched_image;
        bool is_shared_lib;
    };
    LibqoreSearch search{reinterpret_cast<uintptr_t>(sym_addr), out_buf, out_cap,
        reinterpret_cast<const void*>(getauxval(AT_PHDR)), 0, false, false};
    auto cb = [](struct dl_phdr_info* info, size_t, void* data) -> int {
        auto* s = static_cast<LibqoreSearch*>(data);
        size_t index = s->index++;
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
                // the main program (a static embed of libqore) never relocates, whatever its name: it is the first
                // image (glibc, also when started by ld.so, and musl), and the one whose program headers the kernel
                // gave (AT_PHDR); glibc gives it an empty name, but musl names it by the path it was started with
                bool main_program = !index || static_cast<const void*>(info->dlpi_phdr) == s->main_phdr;
                if (!main_program && info->dlpi_name && info->dlpi_name[0]
                        && is_libqore_basename(info->dlpi_name)) {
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

//! Joins prefix (of length prefix_len; "" or "/" for the root directory, else without a trailing slash) and rel
inline bool join_path(char* out, size_t cap, const char* prefix, size_t prefix_len,
        const char* rel, size_t rel_len) noexcept {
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

inline bool extract_dirname(const char* file_path, char* out_dir, size_t cap) noexcept {
    if (!file_path || file_path[0] != '/') {
        return false;
    }
    const char* sep = strrchr(file_path, '/');
    size_t len = (sep == file_path) ? 1 : static_cast<size_t>(sep - file_path);
    if (len >= cap) {
        return false;
    }
    memcpy(out_dir, file_path, len);
    out_dir[len] = '\0';
    strip_trailing_slashes(out_dir, len);
    return true;
}

//! Returns the number of components of a relative path without trailing slashes, or 0 if it is not a plain one
//! (empty, absolute, or with an empty, "." or ".." component)
inline size_t rel_path_components(const char* rel, size_t len) noexcept {
    if (!len || rel[0] == '/') {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i <= len; ) {
        size_t j = i;
        while (j < len && rel[j] != '/') {
            ++j;
        }
        size_t clen = j - i;
        if (!clen || (clen == 1 && rel[i] == '.') || (clen == 2 && rel[i] == '.' && rel[i + 1] == '.')) {
            return 0;
        }
        ++n;
        i = j + 1;
    }
    return n;
}

//! Writes the canonical directory dir without its last n components to out ("" for the root directory)
inline bool strip_components(const char* dir, size_t n, char* out, size_t cap, size_t& out_len) noexcept {
    size_t len = strlen(dir);
    if (dir[0] != '/' || len == 1) {
        return false;
    }
    for (size_t k = 0; k < n; ++k) {
        if (!len) {
            return false;
        }
        while (len && dir[len - 1] != '/') {
            --len;
        }
        if (!len) {
            return false;
        }
        --len;
    }
    if (len >= cap) {
        return false;
    }
    memcpy(out, dir, len);
    out[len] = '\0';
    out_len = len;
    return true;
}

//! Writes dir without a trailing "/" + rel (of length rel_len) to out, if dir ends with it
inline bool strip_suffix_candidate(const char* dir, const char* rel, size_t rel_len,
        char* out, size_t cap, size_t& out_len) noexcept {
    size_t dlen = strlen(dir);
    if (dlen < 1 + rel_len) {
        return false;
    }
    size_t prefix_len = dlen - (1 + rel_len);
    if (dir[prefix_len] != '/' || memcmp(dir + prefix_len + 1, rel, rel_len) != 0) {
        return false;
    }
    if (prefix_len >= cap) {
        return false;
    }
    if (prefix_len) {
        memcpy(out, dir, prefix_len);
    }
    out[prefix_len] = '\0';
    out_len = prefix_len;
    return true;
}

//! Returns true if realpath(prefix/rel) is canon_dir
inline bool libdir_resolves_to(const char* prefix, size_t prefix_len, const char* rel, size_t rel_len,
        const char* canon_dir) noexcept {
    char path[PATH_MAX];
    if (!join_path(path, sizeof(path), prefix, prefix_len, rel, rel_len)) {
        return false;
    }
    char resolved[PATH_MAX];
    return realpath(path, resolved) && !strcmp(resolved, canon_dir);
}

//! Returns true if dir holds a regular file named name whose content is expected (one trailing newline allowed)
inline bool has_install_marker(const char* dir, const char* name, const char* expected, size_t expected_len)
        noexcept {
    char path[PATH_MAX];
    if (!join_path(path, sizeof(path), dir, strlen(dir), name, strlen(name))) {
        return false;
    }
    // only a regular file (no link, device or FIFO) is opened; O_NOFOLLOW and O_NONBLOCK keep a file replaced in
    // between from being followed or from blocking the open, and fstat() below checks it again
    struct stat lst;
    if (lstat(path, &lst) || !S_ISREG(lst.st_mode)) {
        return false;
    }
    int fd;
    do {
        fd = open(path, O_RDONLY | O_NOCTTY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }
    bool ok = false;
    struct stat st;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) {
        char buf[PATH_MAX + 64];
        size_t total = 0;
        bool error = false;
        while (total < sizeof(buf)) {
            ssize_t r = read(fd, buf + total, sizeof(buf) - total);
            if (r < 0) {
                if (errno == EINTR) {
                    continue;
                }
                error = true;
                break;
            }
            if (!r) {
                break;
            }
            total += static_cast<size_t>(r);
        }
        if (!error && total < sizeof(buf)) {
            if (total && buf[total - 1] == '\n') {
                --total;
            }
            ok = total == expected_len && !memcmp(buf, expected, expected_len);
        }
    }
    close(fd);
    return ok;
}

//! Writes prefix (of length prefix_len) + "/" + rel to out when rel is a relative directory (set = true); an absolute
//! or empty rel is kept as configured (set = false); returns false if the result does not fit
inline bool make_rel_dir(char* out, size_t cap, const char* prefix, size_t prefix_len, const char* rel, bool& set)
        noexcept {
    set = false;
    if (!rel || !rel[0] || rel[0] == '/') {
        return true;
    }
    if (!join_path(out, cap, prefix, prefix_len, rel, strlen(rel))) {
        return false;
    }
    set = true;
    return true;
}

//! Publishes the directories of a relocated installation (see the rule above) into the given pointers
/** It allocates nothing and has no destructor: the published strings are its own buffers, which stay valid until the
    process ends; as a static object, it also keeps the large buffers of the rule off the stack of the thread that
    loads libqore
*/
struct RelocatedInstallDirs {
    // the published directories
    char module_dir[PATH_MAX];
    char module_ver_dir[PATH_MAX];
    char user_module_dir[PATH_MAX];
    char user_module_ver_dir[PATH_MAX];
    char install_prefix[PATH_MAX];
    // work buffers of the rule
    char rel_libdir[PATH_MAX];
    char raw[PATH_MAX];
    char canon_file[PATH_MAX];
    char canon_dir[PATH_MAX];
    char expected[PATH_MAX + 64];
    char cand[PATH_MAX];
    char found[PATH_MAX];
    char configured[PATH_MAX];

    //! Applies the rule; any failure, or a prefix that is the configured one, keeps the configured directories
    /** @param marker_name the file name of the install marker in the library directory
        @param version the version that the marker must name
        @param cfg_rel_libdir the configured library directory, relative to the install prefix
        @param cfg_rel_module_dir the configured binary module directory, relative to the prefix, or absolute when
        configured outside it (then kept); the same for the other three module directories
        @param out_install_prefix the configured install prefix on entry, the published one on exit
        @param sym_addr an address in the image of libqore
        @param override_lib_path for tests: the path of the image instead of the one found from sym_addr
    */
    RelocatedInstallDirs(
            const char* marker_name,
            const char* version,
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
        module_dir[0] = module_ver_dir[0] = user_module_dir[0] = user_module_ver_dir[0] = install_prefix[0] = '\0';
        if (!marker_name || !marker_name[0] || strchr(marker_name, '/') || !version || !version[0]
                || !cfg_rel_libdir) {
            return;
        }
        size_t rel_libdir_len = strlen(cfg_rel_libdir);
        if (rel_libdir_len >= sizeof(rel_libdir)) {
            return;
        }
        memcpy(rel_libdir, cfg_rel_libdir, rel_libdir_len + 1);
        rel_libdir_len = strip_trailing_slashes(rel_libdir, rel_libdir_len);
        size_t rel_libdir_components = rel_path_components(rel_libdir, rel_libdir_len);
        if (!rel_libdir_components) {
            return;
        }

        // 1. the image of libqore
        if (override_lib_path) {
            size_t len = strlen(override_lib_path);
            if (len >= sizeof(raw)) {
                return;
            }
            memcpy(raw, override_lib_path, len + 1);
        } else if (!find_loaded_libqore_path(sym_addr, raw, sizeof(raw))) {
            return;
        }
        if (!raw[0]) {
            return;
        }

        // 2. its real path and real directory
        if (!realpath(raw, canon_file) || !extract_dirname(canon_file, canon_dir, sizeof(canon_dir))) {
            return;
        }

        // 3. the install marker there
        int expected_len = snprintf(expected, sizeof(expected), "qore-install 1 %s %s", version, rel_libdir);
        if (expected_len < 0 || static_cast<size_t>(expected_len) >= sizeof(expected)
                || !has_install_marker(canon_dir, marker_name, expected, static_cast<size_t>(expected_len))) {
            return;
        }

        // 4. the configured installation itself, whatever path the loader names (dyld names only the real one): its
        // library directory is that directory, or it holds a link to this very library (a symlink farm such as GNU
        // Stow's, whose packages are installed elsewhere and linked into the configured prefix); the configured
        // directories stay as they are spelled
        bool have_configured = out_install_prefix
            && realpath(out_install_prefix[0] ? out_install_prefix : "/", configured);
        if (have_configured) {
            size_t configured_len = strlen(configured);
            if (configured_len == 1) {
                configured_len = 0;
            }
            if (libdir_resolves_to(configured, configured_len, rel_libdir, rel_libdir_len, canon_dir)) {
                return;
            }
            // <configured>/<libdir>/<the image's file name>, in cand; its real path in found
            const char* base = strrchr(raw, '/');
            base = base ? base + 1 : raw;
            if (join_path(cand, sizeof(cand), configured, configured_len, rel_libdir, rel_libdir_len)) {
                size_t len = strlen(cand);
                size_t blen = strlen(base);
                if (len + 1 + blen < sizeof(cand)) {
                    cand[len] = '/';
                    memcpy(cand + len + 1, base, blen + 1);
                    if (realpath(cand, found) && !strcmp(found, canon_file)) {
                        return;
                    }
                }
            }
        }

        // the first prefix whose configured library directory is that directory: from the real directory (the one
        // prefix that every loader gives), else from the directory that the loader names the image in
        size_t cand_len = 0;
        bool matched = strip_components(canon_dir, rel_libdir_components, cand, sizeof(cand), cand_len)
            && libdir_resolves_to(cand, cand_len, rel_libdir, rel_libdir_len, canon_dir);
        // the loader's directory, in the buffer of the marker's content (no longer needed)
        if (!matched && raw[0] == '/' && extract_dirname(raw, expected, sizeof(expected))
                && strip_suffix_candidate(expected, rel_libdir, rel_libdir_len, cand, sizeof(cand), cand_len)) {
            matched = libdir_resolves_to(cand, cand_len, rel_libdir, rel_libdir_len, canon_dir);
        }
        if (!matched || !realpath(cand_len ? cand : "/", found)) {
            return;
        }
        const char* prefix = found;
        if (have_configured && !strcmp(prefix, configured)) {
            // not relocated: the configured directories stay as they are spelled
            return;
        }
        size_t prefix_len = strlen(prefix);
        if (prefix_len == 1) {
            // the root directory: "" is joined as "/<dir>"
            prefix_len = 0;
        }

        // 5. prepare all strings before publishing any pointer
        bool set_mod, set_mod_ver, set_user_mod, set_user_mod_ver;
        if (!make_rel_dir(module_dir, sizeof(module_dir), prefix, prefix_len, cfg_rel_module_dir, set_mod)
                || !make_rel_dir(module_ver_dir, sizeof(module_ver_dir), prefix, prefix_len,
                    cfg_rel_module_ver_dir, set_mod_ver)
                || !make_rel_dir(user_module_dir, sizeof(user_module_dir), prefix, prefix_len,
                    cfg_rel_user_module_dir, set_user_mod)
                || !make_rel_dir(user_module_ver_dir, sizeof(user_module_ver_dir), prefix, prefix_len,
                    cfg_rel_user_module_ver_dir, set_user_mod_ver)) {
            return;
        }
        memcpy(install_prefix, prefix, strlen(prefix) + 1);

        if (set_mod) {
            out_module_dir = module_dir;
        }
        if (set_mod_ver) {
            out_module_ver_dir = module_ver_dir;
        }
        if (set_user_mod) {
            out_user_module_dir = user_module_dir;
        }
        if (set_user_mod_ver) {
            out_user_module_ver_dir = user_module_ver_dir;
        }
        out_install_prefix = install_prefix;
    }
};

} // namespace qore_reloc_detail

#endif // !_Q_WINDOWS
#endif // _QORE_RELOCATED_DIRS_H
