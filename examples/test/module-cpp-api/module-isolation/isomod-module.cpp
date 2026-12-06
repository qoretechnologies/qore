/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file isomod-module.cpp test binary module for the isolation of the library dependencies of modules (qore#8402)

    One source built several times (see the CMakeLists.txt of the directory above, which defines \c ISOMOD_ISOLATED
    for the modules that declare QORE_MODULE_ISOLATED_DEPENDENCIES); none is installed:
    - \c isomoda: linked with version 1 of the test library libqoreisodep (isodep.c), not isolated
    - \c isomodb: linked with version 2, declares QORE_MODULE_ISOLATED_DEPENDENCIES
    - \c isomodc: linked with version 2, not isolated

    Each adds a namespace with the functions version() (what the test library that the module is bound to returns;
    see isodep.c), isolated() (qore_module_dependencies_isolated() for the module), isolation_expected() (true if
    Qore isolates a module that declares it in this process: with glibc, without interposed memory allocation
    functions), default_encoding() and string_encoding() (the default character encoding as the module sees it), and
    stack_guard() (how the module sees the guard of the stack protector compared to the executable; qore#8558).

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

#include <qore/Qore.h>

#include <dlfcn.h>

#if !defined(ISOMOD_ID) || !defined(ISOMOD_NAME) || !defined(ISOMOD_NS)
#error ISOMOD_ID, ISOMOD_NAME and ISOMOD_NS must be defined
#endif

#define ISOMOD_CAT2(a, b) a ## b
#define ISOMOD_CAT(a, b) ISOMOD_CAT2(a, b)
#define ISOMOD_DESC_FUNC ISOMOD_CAT(ISOMOD_ID, _qore_module_desc)

#ifdef ISOMOD_ISOLATED
QORE_MODULE_ISOLATED_DEPENDENCIES;
#endif

extern "C" int isodep_version(void);

#if defined(__linux__) && defined(__GLIBC__)
//! the guard of the stack protector where the C library has it as a global variable (aarch64, for example); null
//! where it is in thread-local storage (x86_64)
extern "C" uintptr_t __stack_chk_guard __attribute__((weak));
#endif

namespace {
//! the namespace of the module
QoreNamespace* module_ns = nullptr;

//! version(): what the version of the test library that the module is bound to returns (see isodep.c)
QoreValue f_version(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return (int64)isodep_version();
}

//! default_encoding(): the name of QCS_DEFAULT as the module sees it, or "NULL"
/** libqore writes QCS_DEFAULT when it is initialized: a module bound to a copy of it that libqore does not write sees
    NULL (qore#8402)
*/
QoreValue f_default_encoding(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return new QoreStringNode(QCS_DEFAULT ? QCS_DEFAULT->getCode() : "NULL");
}

//! string_encoding(): the name of the encoding of a string that the module creates with the default encoding
QoreValue f_string_encoding(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreString str("x");
    const QoreEncoding* enc = str.getEncoding();
    return new QoreStringNode(enc ? enc->getCode() : "NULL");
}

//! stack_guard(): how the module sees the guard of the stack protector, compared to the executable (qore#8558)
/** Returns \c "none" if the guard is not a global variable, \c "same-copy" if the module is bound to the
    executable's object (a copy that a copy relocation made, or the original if the executable has no copy),
    \c "same-value" if it is bound to another object with the same value (an isolated module bound to the original
    of the dynamic linker while the executable has a copy), and \c "differs" otherwise
*/
QoreValue f_stack_guard(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#if defined(__linux__) && defined(__GLIBC__)
    const uintptr_t* bound = &__stack_chk_guard;
    if (!bound) {
        return new QoreStringNode("none");
    }
    // the object that the executable uses: the main program's handle looks the symbol up in the executable first
    void* main_handle = dlopen(nullptr, RTLD_LAZY);
    const uintptr_t* exe = main_handle
        ? static_cast<const uintptr_t*>(dlsym(main_handle, "__stack_chk_guard"))
        : nullptr;
    if (main_handle) {
        dlclose(main_handle);
    }
    if (!exe) {
        return new QoreStringNode("differs");
    }
    if (exe == bound) {
        return new QoreStringNode("same-copy");
    }
    return new QoreStringNode(*exe == *bound ? "same-value" : "differs");
#else
    return new QoreStringNode("none");
#endif
}

//! isolated(): qore_module_dependencies_isolated() for an address in the module
QoreValue f_isolated(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_module_dependencies_isolated(reinterpret_cast<const void*>(&f_isolated));
}

//! isolation_expected(): true if Qore isolates a module that declares it in this process
/** That is with glibc, if the global scope has the C library's malloc() (no sanitizer or preloaded allocator).  To
    be called in a module that is not isolated: glibc looks a symbol up with RTLD_DEFAULT in the scope of the caller.
    The executable is not checked (its copy relocations and canonical PLT entries): the cases of the host programs
    (isohost.cpp) check the isolation itself
*/
QoreValue f_isolation_expected(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#if defined(__linux__) && defined(__GLIBC__)
    void* libc = dlopen("libc.so.6", RTLD_LAZY | RTLD_NOLOAD);
    if (!libc) {
        return false;
    }
    bool rv = dlsym(RTLD_DEFAULT, "malloc") == dlsym(libc, "malloc");
    dlclose(libc);
    return rv;
#else
    return false;
#endif
}
}

static void isomod_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    module_ns = new QoreNamespace(ISOMOD_NS);
    module_ns->addBuiltinVariant("version", f_version, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    module_ns->addBuiltinVariant("default_encoding", f_default_encoding, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo);
    module_ns->addBuiltinVariant("string_encoding", f_string_encoding, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    module_ns->addBuiltinVariant("isolated", f_isolated, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("stack_guard", f_stack_guard, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
    module_ns->addBuiltinVariant("isolation_expected", f_isolation_expected, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
}

static void isomod_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(module_ns->copy());
}

static void isomod_module_delete() {
    delete module_ns;
    module_ns = nullptr;
}

extern "C" DLLEXPORT void ISOMOD_DESC_FUNC(QoreModuleInfo& mod_info) {
    mod_info.name = ISOMOD_NAME;
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for the isolation of the library dependencies of binary modules";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = isomod_module_init;
    mod_info.ns_init = isomod_module_ns_init;
    mod_info.del = isomod_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
