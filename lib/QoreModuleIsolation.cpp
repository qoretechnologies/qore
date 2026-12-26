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
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <dlfcn.h>

#if defined(__linux__) && defined(__GLIBC__) && defined(RTLD_DEEPBIND)
#define QORE_MODULE_ISOLATION 1
#include <link.h>
#include <gnu/lib-names.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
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
static QoreNeverDestroyed<std::mutex> qore_isolated_modules_lock_storage;
std::mutex& qore_isolated_modules_lock = qore_isolated_modules_lock_storage.value;
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkStdMutex> qore_isolated_modules_fork_handler(qore_isolated_modules_lock, QFLR_LEAF,
    "isolated_modules");
static QoreNeverDestroyed<std::vector<qore_isolated_module>> qore_isolated_modules_storage;
std::vector<qore_isolated_module>& qore_isolated_modules = qore_isolated_modules_storage.value;

//! Returns true if the address is the canonical PLT entry of the function with the given name
/** A position-dependent executable that takes the address of a function of a shared library (ex: passes \c free as
    a callback) gets a PLT entry for it that is the function's address in the whole process, so that the pointers
    compare equal: dlsym() then returns that entry, although the function is still the library's.  Its symbol in the
    executable is undefined (it has a value, but no section); a definition that interposes has a section.
*/
bool qore_is_canonical_plt_entry(void* addr, const char* name) {
    Dl_info info;
    void* extra = nullptr;
    if (!dladdr1(addr, &info, &extra, RTLD_DL_SYMENT) || !extra || !info.dli_sname) {
        return false;
    }
    const ElfW(Sym)* sym = static_cast<const ElfW(Sym)*>(extra);
    return sym->st_shndx == SHN_UNDEF && !strcmp(info.dli_sname, name);
}

void* qore_canonical_plt_target(const char* name);

//! A handle of dlopen() that is closed when it goes out of scope, also when an exception unwinds
class qore_dl_handle {
public:
    explicit qore_dl_handle(void* h) : h(h) {
    }
    ~qore_dl_handle() {
        if (h) {
            dlclose(h);
        }
    }
    qore_dl_handle(const qore_dl_handle&) = delete;
    qore_dl_handle& operator=(const qore_dl_handle&) = delete;

    void* get() const {
        return h;
    }

private:
    void* h;
};

//! Returns true if the global scope resolves each of the named functions to the definition in the library
/** @param lib_handle the handle of the library (opened with RTLD_NOLOAD)
    @param names the names of the functions, ended with nullptr
*/
bool qore_global_definitions_in(void* lib_handle, const char* const* names) {
    for (const char* const* p = names; *p; ++p) {
        void* global_def = dlsym(RTLD_DEFAULT, *p);
        void* lib_def = dlsym(lib_handle, *p);
        // a function that the library does not have is not interposed in it; a canonical PLT entry of the
        // executable is the library's function only if its PLT entry jumps to the library's definition, which the
        // dynamic linker resolved without the executable's symbol: a preloaded definition interposes there as well
        if (lib_def && global_def != lib_def && (!qore_is_canonical_plt_entry(global_def, *p)
                || qore_canonical_plt_target(*p) != lib_def)) {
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
        qore_dl_handle libc(dlopen(LIBC_SO, RTLD_LAZY | RTLD_NOLOAD));
        if (!libc.get() || !qore_global_definitions_in(libc.get(), c_names)) {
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
        void* cxx_h = dlopen("libstdc++.so.6", RTLD_LAZY | RTLD_NOLOAD);
        if (!cxx_h) {
            cxx_h = dlopen("libc++.so.1", RTLD_LAZY | RTLD_NOLOAD);
        }
        qore_dl_handle cxx(cxx_h);
        return cxx.get() && qore_global_definitions_in(cxx.get(), cxx_names);
    }();
    return rv;
}

//! the relocation type that copies data defined in a shared object into the executable (R_*_COPY)
/** not defined on an architecture that is not listed, where isolation is declined (see qore_find_executable());
    QORE_ISO_UNLISTED_ARCH_CHECK compiles that case on a listed architecture, to check that it builds
*/
#if defined(QORE_ISO_UNLISTED_ARCH_CHECK)
#elif defined(__x86_64__)
#define QORE_ISO_R_COPY R_X86_64_COPY
#elif defined(__i386__)
#define QORE_ISO_R_COPY R_386_COPY
#elif defined(__aarch64__)
#define QORE_ISO_R_COPY R_AARCH64_COPY
#elif defined(__arm__)
#define QORE_ISO_R_COPY R_ARM_COPY
#elif defined(__powerpc64__)
#define QORE_ISO_R_COPY R_PPC64_COPY
#elif defined(__s390x__)
#define QORE_ISO_R_COPY R_390_COPY
#elif defined(__riscv)
#define QORE_ISO_R_COPY R_RISCV_COPY
#endif

#if __ELF_NATIVE_CLASS == 64
#define QORE_ISO_R_SYM(i) ELF64_R_SYM(i)
#define QORE_ISO_R_TYPE(i) ELF64_R_TYPE(i)
#define QORE_ISO_ST_TYPE(i) ELF64_ST_TYPE(i)
#else
#define QORE_ISO_R_SYM(i) ELF32_R_SYM(i)
#define QORE_ISO_R_TYPE(i) ELF32_R_TYPE(i)
#define QORE_ISO_ST_TYPE(i) ELF32_ST_TYPE(i)
#endif

//! the result of the scan of the executable for copy relocations
struct qore_copy_reloc_scan {
    //! true once the executable was found and scanned
    bool done = false;
    //! true if isolation is safe with the executable's copy relocations
    bool safe = false;
    //! the reason if not safe; a static string or a name in the executable's string table
    const char* reason = "the executable could not be scanned";
    //! the name of the symbol copied, if that is the reason
    const char* symbol = nullptr;
    //! a canonical PLT entry of the executable: its symbol and the GOT slot that its PLT entry jumps through
    struct plt_entry {
        const char* name;
        uintptr_t slot;
    };
    //! the canonical PLT entries of the executable (see qore_is_canonical_plt_entry())
    std::vector<plt_entry> plt;
};

//! The executable's loaded segments, to check the addresses read from its dynamic section
struct qore_exe_image {
    const ElfW(Phdr)* phdr;
    unsigned phnum;
    uintptr_t base;

    //! Returns true if [addr, addr + len) is in a loaded segment of the executable
    bool contains(uintptr_t addr, uintptr_t len) const {
        for (unsigned i = 0; i < phnum; ++i) {
            if (phdr[i].p_type != PT_LOAD) {
                continue;
            }
            uintptr_t start = base + (uintptr_t)phdr[i].p_vaddr;
            uintptr_t size = (uintptr_t)phdr[i].p_memsz;
            if (addr >= start && addr - start <= size && len <= size - (addr - start)) {
                return true;
            }
        }
        return false;
    }

    //! Returns the address of a d_ptr value of the dynamic section
    /** glibc relocates the d_ptr values of the dynamic section of a loaded object in place where it is writable,
        and leaves them as offsets where it is not (ex: RISC-V, MIPS): a value below the load address is an offset
    */
    uintptr_t addr(uintptr_t value) const {
        return value < base ? base + value : value;
    }
};

#ifdef QORE_ISO_R_COPY
//! Scans the relocations of a table of the executable for copy relocations
/** @return false if a copy relocation that is not known to be safe was found (\a res is set), true if not
*/
template <typename Rel>
bool qore_scan_copy_relocs(const qore_exe_image& img, uintptr_t table, uintptr_t size, uintptr_t entsize,
        uintptr_t symtab, uintptr_t strtab, uintptr_t strsz, qore_copy_reloc_scan& res, bool jmprel = false) {
    if (!table || !size) {
        return true;
    }
    if (entsize != sizeof(Rel) || !img.contains(table, size)) {
        res.reason = "the relocations of the executable cannot be read";
        return false;
    }
    const Rel* rel = reinterpret_cast<const Rel*>(table);
    for (uintptr_t i = 0, e = size / sizeof(Rel); i < e; ++i) {
        const bool copy = QORE_ISO_R_TYPE(rel[i].r_info) == QORE_ISO_R_COPY;
        // the relocations of the PLT entries with a symbol: the GOT slots that they jump through
        if (!copy && (!jmprel || !QORE_ISO_R_SYM(rel[i].r_info))) {
            continue;
        }
        uintptr_t sym_addr = symtab + (uintptr_t)QORE_ISO_R_SYM(rel[i].r_info) * sizeof(ElfW(Sym));
        if (!symtab || !img.contains(sym_addr, sizeof(ElfW(Sym)))) {
            res.reason = copy ? "the executable has a copy relocation of a symbol that cannot be read"
                : "the executable has a PLT entry of a symbol that cannot be read";
            return false;
        }
        const ElfW(Sym)* sym = reinterpret_cast<const ElfW(Sym)*>(sym_addr);
        const char* name = nullptr;
        if (strtab && sym->st_name < strsz && img.contains(strtab, strsz)
                && memchr(reinterpret_cast<const char*>(strtab) + sym->st_name, '\0', strsz - sym->st_name)) {
            name = reinterpret_cast<const char*>(strtab) + sym->st_name;
        }
        if (!copy) {
            // a canonical PLT entry: an undefined function symbol with a value, the address of its PLT entry, which
            // is the function's address in the whole process (see qore_is_canonical_plt_entry())
            unsigned type = QORE_ISO_ST_TYPE(sym->st_info);
            if (sym->st_shndx == SHN_UNDEF && sym->st_value && (type == STT_FUNC || type == STT_GNU_IFUNC)) {
                uintptr_t slot = img.base + (uintptr_t)rel[i].r_offset;
                if (!name || !img.contains(slot, sizeof(void*))) {
                    res.reason = "the executable has a PLT entry of a symbol that cannot be read";
                    return false;
                }
                // the scan runs in a callback of dl_iterate_phdr(), which no exception may leave: an allocation that
                // fails leaves the result unsafe and stops the scan
                try {
                    res.plt.push_back({name, slot});
                } catch (std::bad_alloc&) {
                    res.reason = "the PLT entries of the executable could not be recorded (out of memory)";
                    return false;
                }
            }
            continue;
        }
        // the standard streams of the C library are pointers that the C library initializes statically and never
        // assigns (freopen() reuses the FILE that they point to), so its original and the executable's copy point to
        // the same FILE; only a program that assigns one itself would make them differ, which Qore does not do
        if (name && (!strcmp(name, "stdin") || !strcmp(name, "stdout") || !strcmp(name, "stderr"))) {
            continue;
        }
        // the guard of the stack protector where it is a global variable (glibc on aarch64, for example; x86_64 keeps
        // it in thread-local storage): the dynamic linker defines it in its RELRO segment and sets it before it
        // relocates the executable, so the executable's copy has its value, and neither is written again, as the
        // original is read-only once the relocations are done; an isolated module, which binds to the original, reads
        // the same value; more strongly, every function reads the guard through one binding (the same object, through
        // the same GOT slot of its own object file) in both its prologue and its epilogue, so even if the copy and the
        // original differed, no function could fail its check falsely: the copy only decides which value guards
        // which object (qore#8558)
        if (name && !strcmp(name, "__stack_chk_guard")) {
            continue;
        }
        // other data copied into the executable (ex: QCS_DEFAULT of libqore, environ of the C library) is written
        // through the copy by the library that defines it, while an isolated module would bind to the library's
        // original, which keeps its initial value
        res.reason = "the executable has a copy relocation of data defined in a shared library";
        res.symbol = name ? name : "?";
        return false;
    }
    return true;
}
#endif

int qore_find_executable(struct dl_phdr_info* info, size_t, void* data) noexcept {
    qore_copy_reloc_scan& res = *static_cast<qore_copy_reloc_scan*>(data);
    // the executable is the first object
    res.done = true;
#ifndef QORE_ISO_R_COPY
    res.reason = "copy relocations are not checked on this architecture";
    return 1;
#else
    qore_exe_image img = {info->dlpi_phdr, info->dlpi_phnum, (uintptr_t)info->dlpi_addr};
    const ElfW(Dyn)* dyn = nullptr;
    uintptr_t dyn_count = 0;
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            uintptr_t addr = img.base + (uintptr_t)info->dlpi_phdr[i].p_vaddr;
            uintptr_t size = (uintptr_t)info->dlpi_phdr[i].p_memsz;
            if (!img.contains(addr, size)) {
                res.reason = "the dynamic section of the executable cannot be read";
                return 1;
            }
            dyn = reinterpret_cast<const ElfW(Dyn)*>(addr);
            dyn_count = size / sizeof(ElfW(Dyn));
            break;
        }
    }
    if (!dyn) {
        // a static executable has no copy relocations, and no dlopen() of modules either
        res.safe = true;
        res.reason = nullptr;
        return 1;
    }
    uintptr_t rela = 0, relasz = 0, relaent = 0, rel = 0, relsz = 0, relent = 0, jmprel = 0, pltrelsz = 0,
        pltrel = 0, symtab = 0, strtab = 0, strsz = 0;
    for (uintptr_t i = 0; i < dyn_count && dyn[i].d_tag != DT_NULL; ++i) {
        uintptr_t v = (uintptr_t)dyn[i].d_un.d_val;
        switch (dyn[i].d_tag) {
            case DT_RELA: rela = img.addr(v); break;
            case DT_RELASZ: relasz = v; break;
            case DT_RELAENT: relaent = v; break;
            case DT_REL: rel = img.addr(v); break;
            case DT_RELSZ: relsz = v; break;
            case DT_RELENT: relent = v; break;
            case DT_JMPREL: jmprel = img.addr(v); break;
            case DT_PLTRELSZ: pltrelsz = v; break;
            case DT_PLTREL: pltrel = v; break;
            case DT_SYMTAB: symtab = img.addr(v); break;
            case DT_STRTAB: strtab = img.addr(v); break;
            case DT_STRSZ: strsz = v; break;
            default: break;
        }
    }
    if (!qore_scan_copy_relocs<ElfW(Rela)>(img, rela, relasz, relaent, symtab, strtab, strsz, res)
            || !qore_scan_copy_relocs<ElfW(Rel)>(img, rel, relsz, relent, symtab, strtab, strsz, res)
            || (pltrel == DT_RELA && !qore_scan_copy_relocs<ElfW(Rela)>(img, jmprel, pltrelsz, sizeof(ElfW(Rela)),
                symtab, strtab, strsz, res, true))
            || (pltrel == DT_REL && !qore_scan_copy_relocs<ElfW(Rel)>(img, jmprel, pltrelsz, sizeof(ElfW(Rel)),
                symtab, strtab, strsz, res, true))) {
        return 1;
    }
    res.safe = true;
    res.reason = nullptr;
    return 1;
#endif
}

//! Declines isolation if a canonical PLT entry of the executable is the address of a function of libqore
/** The executable's PLT entry is then the address of the function for every object that binds it through the global
    scope, libqore included, while an isolated module binds libqore's definition: the two would see different
    addresses for the same function, as they would see different copies of copied data.  Only an executable whose code
    is not position-independent (not built with -fPIC or -fPIE) has such entries, when it takes the address of a
    function of a shared library.  Those of the functions of other libraries are not checked: Qore compares the
    addresses of no function of another library with those that a module gives it, and the allocation functions are
    checked to be the C library's (see qore_allocation_functions_not_interposed())
*/
void qore_check_library_plt_entries(qore_copy_reloc_scan& res) {
    Dl_info self;
    if (!dladdr(reinterpret_cast<void*>(&qore_check_library_plt_entries), &self) || !self.dli_fname
            || !self.dli_fbase) {
        res.safe = false;
        res.reason = "libqore cannot be found";
        return;
    }
    qore_dl_handle lib(dlopen(self.dli_fname, RTLD_LAZY | RTLD_NOLOAD));
    if (!lib.get()) {
        res.safe = false;
        res.reason = "libqore cannot be found";
        return;
    }
    for (const qore_copy_reloc_scan::plt_entry& e : res.plt) {
        void* def = dlsym(lib.get(), e.name);
        Dl_info info;
        // dlsym() searches the dependencies of libqore too
        if (def && dladdr(def, &info) && info.dli_fbase == self.dli_fbase) {
            res.safe = false;
            res.reason = "the executable takes the address of a function of libqore through a PLT entry";
            res.symbol = e.name;
            break;
        }
    }
}

//! Returns the result of the scan of the executable for copy relocations, made once per process
/** A copy relocation puts a copy of data that a shared library defines (ex: QCS_DEFAULT of libqore) in the
    executable, and every other object, the library itself included, binds to the copy through the global scope.  An
    isolated module looks its symbols up in its own dependencies first, which include the library but not the
    executable, so it would bind to the library's original, which the library never writes: the module would see
    QCS_DEFAULT as NULL, for example.  Isolation is therefore done only in an executable without such copies.
*/
const qore_copy_reloc_scan& qore_executable_copy_relocs() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static const qore_copy_reloc_scan& rv = *new qore_copy_reloc_scan([]() -> qore_copy_reloc_scan {
        qore_copy_reloc_scan res;
        dl_iterate_phdr(qore_find_executable, &res);
        if (res.safe && !res.plt.empty()) {
            qore_check_library_plt_entries(res);
        }
        return res;
    }());
    return rv;
}

void* qore_canonical_plt_target(const char* name) {
    for (const qore_copy_reloc_scan::plt_entry& e : qore_executable_copy_relocs().plt) {
        if (!strcmp(e.name, name)) {
            // the dynamic linker writes the slot when it binds the entry: one that is not bound yet points into the
            // executable, and is no library's definition
            return *reinterpret_cast<void* const*>(e.slot);
        }
    }
    return nullptr;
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

int qore_find_object(struct dl_phdr_info* info, size_t, void* data) noexcept {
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
        printd(1, "qore_module_isolation_set_flags(): not isolated: the memory allocation functions are "
            "interposed\n");
        return false;
    }
    const qore_copy_reloc_scan& scan = qore_executable_copy_relocs();
    if (!scan.safe) {
        printd(1, "qore_module_isolation_set_flags(): not isolated: %s%s%s%s\n", scan.reason,
            scan.symbol ? " ('" : "", scan.symbol ? scan.symbol : "", scan.symbol ? "')" : "");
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
bool qore_module_isolation_set_flags(int& /* flags */) {
    return false;
}

void qore_module_isolation_register(void* /* handle */) {
}

void qore_module_isolation_forget(void* /* handle */) {
}

bool qore_module_dependencies_isolated(const void* /* addr */) {
    return false;
}
#endif
