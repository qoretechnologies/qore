/* a host program of libqore with a copy relocation of QCS_DEFAULT (qore#8402)

   Compiled as a position-independent executable without -fPIC, so that the linker gives it a copy of the data of
   libqore that it reads (QCS_DEFAULT): libqore then writes the copy, and a module isolated with RTLD_DEEPBIND that is
   linked with libqore would see libqore's own object, which libqore never writes.  Qore must therefore not isolate
   modules in this process.

   Usage: isohost <script> [args...]; prints "isohost copy <True|False>" (whether QCS_DEFAULT is in the executable,
   that is, whether the linker made a copy of it) and runs the script.

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

#include <qore/Qore.h>

#include <dlfcn.h>
#include <cstdio>
#include <cstring>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <script> [args...]\n", argv[0]);
        return 2;
    }

    // the executable has a copy of QCS_DEFAULT if its address is in the executable's image
    Dl_info qcs_info, main_info;
    bool copy = dladdr(reinterpret_cast<const void*>(&QCS_DEFAULT), &qcs_info)
        && dladdr(reinterpret_cast<const void*>(&main), &main_info)
        && qcs_info.dli_fbase == main_info.dli_fbase;
    printf("isohost copy %s\n", copy ? "True" : "False");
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
