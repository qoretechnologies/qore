/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ProtobufLibraryGuard.cpp the check for another protobuf library in the process (qore#8402) */
/*
    Qore protobuf module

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

#include "ProtobufLibraryGuard.h"

#include <qore/ModuleManager.h>

#include <climits>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#if defined(__APPLE__) && defined(__MACH__)
#include <mach-o/dyld.h>
#define QORE_PROTOBUF_DYLD_IMAGES 1
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#include <link.h>
#define QORE_PROTOBUF_PHDR_IMAGES 1
#endif

#if defined(QORE_PROTOBUF_DYLD_IMAGES) || defined(QORE_PROTOBUF_PHDR_IMAGES)
namespace {
//! the protobuf libraries loaded in the process: version -> path
typedef std::map<std::string, std::string> protobuf_lib_map_t;

//! Returns true if the file name of the given path is that of a protobuf library (libprotobuf or libprotobuf-lite)
/** Looks at the name only: allocates nothing and does not throw, so it can be called in the callback of
    dl_iterate_phdr(), which runs with the loader's lock held
*/
bool protobuf_is_library_name(const char* path) {
    if (!path || !*path) {
        return false;
    }
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(base, "libprotobuf.", 12) || !strncmp(base, "libprotobuf-lite.", 17);
}

//! Records the image at the given path if it is a protobuf library
/** @param path the path of a loaded image whose name is that of a protobuf library (protobuf_is_library_name())
    @param libs the protobuf libraries found, by version
*/
void protobuf_add_image(const char* path, protobuf_lib_map_t& libs) {
    // the library that a symbolic link (ex: libprotobuf.so.30) leads to has the full version in its name
    std::string real;
    if (char* rp = realpath(path, nullptr)) {
        real = rp;
        free(rp);
    } else {
        real = path;
    }
    const char* base = strrchr(real.c_str(), '/');
    base = base ? base + 1 : real.c_str();
    const char* p;
    if (!strncmp(base, "libprotobuf-lite.", 17)) {
        p = base + 17;
    } else if (!strncmp(base, "libprotobuf.", 12)) {
        p = base + 12;
    } else {
        return;
    }
    std::string version;
#ifdef QORE_PROTOBUF_DYLD_IMAGES
    // libprotobuf.<version>.dylib, or libprotobuf.dylib
    const char* e = strstr(p, ".dylib");
    if (!e || e[6]) {
        return;
    }
    version.assign(p, e - p);
#else
    // libprotobuf.so.<version>, or libprotobuf.so
    if (strncmp(p, "so", 2) || (p[2] && p[2] != '.')) {
        return;
    }
    if (p[2]) {
        version = p + 3;
    }
#endif
    libs.insert(protobuf_lib_map_t::value_type(version, real));
}

#ifdef QORE_PROTOBUF_PHDR_IMAGES
//! the most protobuf libraries recorded by the callback of dl_iterate_phdr(); two of different versions are a conflict
constexpr unsigned PROTOBUF_MAX_IMAGES = 4;

//! the protobuf libraries that the callback of dl_iterate_phdr() found, copied into fixed buffers
struct protobuf_phdr_images {
    char path[PROTOBUF_MAX_IMAGES][PATH_MAX];
    unsigned count = 0;
};

//! Copies the name of each protobuf library to the buffers of \a data
/** Runs with the loader's lock held: allocates nothing and does not throw; the names are parsed after
    dl_iterate_phdr() returns
*/
int protobuf_phdr_callback(struct dl_phdr_info* info, size_t, void* data) {
    protobuf_phdr_images& images = *static_cast<protobuf_phdr_images*>(data);
    if (images.count < PROTOBUF_MAX_IMAGES && protobuf_is_library_name(info->dlpi_name)
            && strlen(info->dlpi_name) < PATH_MAX) {
        strcpy(images.path[images.count++], info->dlpi_name);
    }
    return 0;
}
#endif
}

int protobuf_check_library_conflict(ExceptionSink* xsink) {
#ifdef _QORE_HAS_MODULE_ISOLATED_DEPENDENCIES
    // the module's own protobuf library and its users are bound to each other only
    if (qore_module_dependencies_isolated(reinterpret_cast<const void*>(&protobuf_check_library_conflict))) {
        return 0;
    }
#endif
    protobuf_lib_map_t libs;
#ifdef QORE_PROTOBUF_DYLD_IMAGES
    for (uint32_t i = 0, e = _dyld_image_count(); i < e; ++i) {
        const char* name = _dyld_get_image_name(i);
        if (protobuf_is_library_name(name)) {
            protobuf_add_image(name, libs);
        }
    }
#else
    std::unique_ptr<protobuf_phdr_images> images(new protobuf_phdr_images);
    dl_iterate_phdr(protobuf_phdr_callback, images.get());
    for (unsigned i = 0; i < images->count; ++i) {
        protobuf_add_image(images->path[i], libs);
    }
#endif
    if (libs.size() < 2) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNode("more than one version of the protobuf library is loaded in this "
        "process, and the protobuf module could not isolate its own from the others (this needs Linux with glibc), "
        "so the code of one version would run on the data of another: ");
    bool first = true;
    for (auto& i : libs) {
        if (first) {
            first = false;
        } else {
            desc->concat(", ");
        }
        desc->sprintf("'%s'", i.second.c_str());
    }
    desc->concat("; build the modules and libraries that load them with the same protobuf version, or use them in "
        "separate processes");
    xsink->raiseException("PROTOBUF-LIBRARY-CONFLICT", desc);
    return -1;
}
#else
int protobuf_check_library_conflict(ExceptionSink* xsink) {
    return 0;
}
#endif
