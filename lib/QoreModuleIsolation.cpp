/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreModuleIsolation.cpp

    the isolation of the library dependencies of binary modules (qore#8402)

    Qore Programming Language


    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

// compiled apart from the single compilation unit: <link.h> includes <elf.h>, whose macros clash with the
// declarations of the LLVM headers
#include <qore/Qore.h>
#include "qore/intern/QoreModuleIsolation.h"

#include <dlfcn.h>

#if defined(__linux__) && defined(__GLIBC__) && defined(RTLD_DEEPBIND)
#define QORE_MODULE_ISOLATION 1
#include <link.h>
#include <gnu/lib-names.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <vector>
#endif

#ifdef QORE_MODULE_ISOLATION
namespace {
//! an isolated module: its dlopen() handle and the address that its objects are loaded at
struct qore_isolated_module {
    void* handle;
    uintptr_t base;
};

//! the binary modules loaded with their dependencies isolated, in the order loaded
std::mutex qore_isolated_modules_lock;
std::vector<qore_isolated_module> qore_isolated_modules;

//! Returns true if the global scope resolves each of the named functions to the definition in the library
/** @param lib_handle the handle of the library (opened with RTLD_NOLOAD)
    @param names the names of the functions, ended with nullptr
*/
bool qore_global_definitions_in(void* lib_handle, const char* const* names) {
    for (const char* const* p = names; *p; ++p) {
        void* global_def = dlsym(RTLD_DEFAULT, *p);
        void* lib_def = dlsym(lib_handle, *p);
        // a function that the library does not have is not interposed in it
        if (lib_def && global_def != lib_def) {
            return false;
        }
    }
    return true;
}

//! Returns true if the memory allocation functions of the process are those of the C and C++ libraries
/** An isolated module and the libraries loaded for it bind to the definitions of their own dependencies first, which
    are the C library's and the C++ library's: if the process interposes them (a sanitizer runtime, an allocator
    preloaded or linked into the program), the module would allocate from the C library and other code would free
    with the interposed allocator, or the reverse.  Checked once; the global scope that interposes is the one that
    the process started with.
*/
bool qore_allocation_functions_not_interposed() {
    static const bool rv = []() -> bool {
        static const char* const c_names[] = {"malloc", "free", "calloc", "realloc", "posix_memalign",
            "aligned_alloc", "memalign", "valloc", "malloc_usable_size", nullptr};
        void* libc = dlopen(LIBC_SO, RTLD_LAZY | RTLD_NOLOAD);
        if (!libc) {
            return false;
        }
        bool ok = qore_global_definitions_in(libc, c_names);
        dlclose(libc);
        if (!ok) {
            return false;
        }
        // the operators new and delete with the mangling of the size_t of the platform
        static_assert(std::is_same<size_t, unsigned long>::value || std::is_same<size_t, unsigned int>::value,
            "size_t is unsigned long or unsigned int");
#define QORE_SZ_MANGLE(a, b) (std::is_same<size_t, unsigned long>::value ? a : b)
        static const char* const cxx_names[] = {
            QORE_SZ_MANGLE("_Znwm", "_Znwj"), QORE_SZ_MANGLE("_Znam", "_Znaj"), "_ZdlPv", "_ZdaPv",
            QORE_SZ_MANGLE("_ZdlPvm", "_ZdlPvj"), QORE_SZ_MANGLE("_ZdaPvm", "_ZdaPvj"),
            QORE_SZ_MANGLE("_ZnwmRKSt9nothrow_t", "_ZnwjRKSt9nothrow_t"),
            QORE_SZ_MANGLE("_ZnamRKSt9nothrow_t", "_ZnajRKSt9nothrow_t"),
            QORE_SZ_MANGLE("_ZnwmSt11align_val_t", "_ZnwjSt11align_val_t"),
            QORE_SZ_MANGLE("_ZnamSt11align_val_t", "_ZnajSt11align_val_t"),
            "_ZdlPvSt11align_val_t", "_ZdaPvSt11align_val_t",
            nullptr};
#undef QORE_SZ_MANGLE
        // the C++ library that the process has loaded
        void* cxx = dlopen("libstdc++.so.6", RTLD_LAZY | RTLD_NOLOAD);
        if (!cxx) {
            cxx = dlopen("libc++.so.1", RTLD_LAZY | RTLD_NOLOAD);
        }
        if (!cxx) {
            return false;
        }
        ok = qore_global_definitions_in(cxx, cxx_names);
        dlclose(cxx);
        return ok;
    }();
    return rv;
}

//! Returns the address that the object of a dlopen() handle is loaded at, or 0 if it cannot be told
uintptr_t qore_handle_base(void* handle) {
    struct link_map* lm = nullptr;
    if (dlinfo(handle, RTLD_DI_LINKMAP, &lm) || !lm) {
        return 0;
    }
    return (uintptr_t)lm->l_addr;
}

//! the search for the loaded object that contains an address
struct qore_object_search {
    uintptr_t addr;
    uintptr_t base = 0;
    bool found = false;
};

int qore_find_object(struct dl_phdr_info* info, size_t, void* data) {
    qore_object_search* s = static_cast<qore_object_search*>(data);
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) {
            continue;
        }
        uintptr_t start = (uintptr_t)info->dlpi_addr + (uintptr_t)ph.p_vaddr;
        if (s->addr >= start && s->addr - start < (uintptr_t)ph.p_memsz) {
            s->base = (uintptr_t)info->dlpi_addr;
            s->found = true;
            return 1;
        }
    }
    return 0;
}
}

bool qore_module_isolation_set_flags(int& flags) {
    if (!qore_allocation_functions_not_interposed()) {
        return false;
    }
    flags = (flags & ~RTLD_GLOBAL) | RTLD_LOCAL | RTLD_DEEPBIND;
    return true;
}

void qore_module_isolation_register(void* handle) {
    uintptr_t base = qore_handle_base(handle);
    std::lock_guard<std::mutex> lck(qore_isolated_modules_lock);
    qore_isolated_modules.push_back({handle, base});
}

void qore_module_isolation_forget(void* handle) {
    std::lock_guard<std::mutex> lck(qore_isolated_modules_lock);
    for (auto i = qore_isolated_modules.begin(), e = qore_isolated_modules.end(); i != e; ++i) {
        if (i->handle == handle) {
            qore_isolated_modules.erase(i);
            return;
        }
    }
}

bool qore_module_dependencies_isolated(const void* addr) {
    if (!addr) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lck(qore_isolated_modules_lock);
        if (qore_isolated_modules.empty()) {
            return false;
        }
    }
    qore_object_search s;
    s.addr = (uintptr_t)addr;
    dl_iterate_phdr(qore_find_object, &s);
    if (!s.found || !s.base) {
        return false;
    }
    std::lock_guard<std::mutex> lck(qore_isolated_modules_lock);
    for (const qore_isolated_module& m : qore_isolated_modules) {
        if (m.base == s.base) {
            return true;
        }
    }
    return false;
}
#else
bool qore_module_isolation_set_flags(int& flags) {
    return false;
}

void qore_module_isolation_register(void* handle) {
}

void qore_module_isolation_forget(void* handle) {
}

bool qore_module_dependencies_isolated(const void* addr) {
    return false;
}
#endif
