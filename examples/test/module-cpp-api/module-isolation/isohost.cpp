/* host programs of libqore for the checks of the executable that decide module isolation (qore#8402)

   Built in variants (see CMakeLists.txt):
   - isohost (ISOHOST_COPY): a position-independent executable without -fPIC that reads QCS_DEFAULT, so that the
     linker gives it a copy of that data of libqore: libqore then writes the copy, and a module isolated with
     RTLD_DEEPBIND that is linked with libqore would see libqore's own object, which libqore never writes.  Qore must
     therefore not isolate modules in this process.  Only where the compiler gives position-independent executables
     copies of data (x86_64): an aarch64 compiler reads the data through the GOT, so that there is no copy.
   - isohost-copy-nopie (ISOHOST_COPY): the same, position-dependent: it has the copy on every architecture.
   - isohost-std: the same without reading QCS_DEFAULT: its only copy relocation is the one of the C library's
     stdout, which isolation allows.
   - isohost-nopie (ISOHOST_ALLOC_PTRS): a position-dependent executable that takes the addresses of malloc(), free(),
     calloc() and realloc() and calls them: they are canonical PLT entries of the executable, which are the C
     library's functions unless an allocator is preloaded (the entries then jump to it).
   - isohost-libfn (ISOHOST_LIBQORE_PTR): a position-dependent executable that takes the address of a function of
     libqore: the PLT entry is the function's address for libqore as well, so Qore must not isolate modules.

   Usage: isohost <script> [args...]; prints "isohost copy <True|False>" (whether QCS_DEFAULT is in the executable,
   that is, whether the linker made a copy of it) and "isohost plt <True|False>" (whether the global scope resolves
   free() to the executable, that is, to a canonical PLT entry), then runs the script.

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

#include <qore/Qore.h>

#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <script> [args...]\n", argv[0]);
        return 2;
    }

    Dl_info main_info;
    if (!dladdr(reinterpret_cast<const void*>(&main), &main_info)) {
        fprintf(stderr, "dladdr() failed\n");
        return 2;
    }
#ifdef ISOHOST_COPY
    // the executable has a copy of QCS_DEFAULT if its address is in the executable's image
    Dl_info qcs_info;
    bool copy = dladdr(reinterpret_cast<const void*>(&QCS_DEFAULT), &qcs_info)
        && qcs_info.dli_fbase == main_info.dli_fbase;
#else
    bool copy = false;
#endif
#ifdef ISOHOST_ALLOC_PTRS
    // the addresses of the allocation functions, taken in code (an initializer of data would be a dynamic
    // relocation instead of a canonical PLT entry), called through them so that their PLT entries are bound
    void* (* volatile malloc_ptr)(size_t);
    void (* volatile free_ptr)(void*);
    void* (* volatile calloc_ptr)(size_t, size_t);
    void* (* volatile realloc_ptr)(void*, size_t);
    malloc_ptr = &malloc;
    free_ptr = &free;
    calloc_ptr = &calloc;
    realloc_ptr = &realloc;
    free_ptr(realloc_ptr(malloc_ptr(8), 16));
    free_ptr(calloc_ptr(1, 8));
#endif
#ifdef ISOHOST_LIBQORE_PTR
    // the address of a function of libqore, printed so that it is kept
    void (* volatile libqore_ptr)();
    libqore_ptr = &qore_cleanup;
    printf("isohost libqore function %s\n", libqore_ptr ? "taken" : "null");
#endif
    // whether the global scope resolves free() to the executable
    Dl_info free_info;
    void* free_def = dlsym(RTLD_DEFAULT, "free");
    bool plt = free_def && dladdr(free_def, &free_info) && free_info.dli_fbase == main_info.dli_fbase;
    printf("isohost copy %s\nisohost plt %s\n", copy ? "True" : "False", plt ? "True" : "False");
    fflush(stdout);

    // ARGV: the arguments after the script
    qore_setup_argv(2, argc, argv);
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int rc = 0;
    {
        ExceptionSink xsink;
        {
            QoreProgramHelper pgm(QoreParseOptions(), xsink);
            pgm->parseFileAndRun(argv[1]);
        }
        if (xsink) {
            rc = 1;
        }
    }
    qore_cleanup();
    return rc;
}
