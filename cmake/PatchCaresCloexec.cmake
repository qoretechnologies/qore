# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Idempotently patches the bundled c-ares sources so that every file opened by
# c-ares (config files in ares_buf_load_file() and the fallback random device
# in ares_init_rand_engine()) is opened with O_CLOEXEC on POSIX platforms
# (qore#9120).
#
# Without O_CLOEXEC, a concurrent fork()/exec() from another thread can inherit
# c-ares's temporary descriptors (/etc/resolv.conf, /etc/nsswitch.conf,
# /etc/hosts, or CARES_RANDOM_FILE).
#
# The script fails when neither the original nor the patched code is found in
# either file, so that a c-ares upgrade that changes them is noticed.
#
# Invoked from FetchContent_Declare's PATCH_COMMAND, where the working directory
# is the populated c-ares source directory.

set(_qore_cares_headers_block
"#ifdef HAVE_FCNTL_H
#  include <fcntl.h>
#endif
#ifdef HAVE_UNISTD_H
#  include <unistd.h>
#endif")

function(_qore_patch_cares_file rel_path orig_text patched_text label)
    if (NOT EXISTS "${rel_path}")
        message(FATAL_ERROR "${rel_path} not found in c-ares sources")
    endif ()
    file(READ "${rel_path}" _content)
    string(FIND "${_content}" "${patched_text}" _patched_pos)
    if (NOT _patched_pos EQUAL -1)
        return()
    endif ()
    string(FIND "${_content}" "${orig_text}" _orig_pos)
    if (_orig_pos EQUAL -1)
        message(FATAL_ERROR "c-ares ${rel_path} has no expected ${label}; "
            "update cmake/PatchCaresCloexec.cmake for this c-ares version")
    endif ()
    string(REPLACE "${orig_text}" "${patched_text}" _updated "${_content}")
    if (NOT "${_updated}" STREQUAL "${_content}")
        file(WRITE "${rel_path}" "${_updated}")
    endif ()
endfunction()

# 1. src/lib/str/ares_buf.c: ares_buf_load_file() (reads /etc/resolv.conf, /etc/nsswitch.conf, /etc/hosts, ...)
_qore_patch_cares_file(
    "src/lib/str/ares_buf.c"
    "#include \"ares_buf.h\"\n#include <limits.h>"
    "#include \"ares_buf.h\"\n#include <limits.h>\n${_qore_cares_headers_block}"
    "include block"
)
_qore_patch_cares_file(
    "src/lib/str/ares_buf.c"
    "  fp = fopen(filename, \"rb\");"
    "#if defined(O_CLOEXEC) && !defined(_WIN32)\n  {\n    int fd = open(filename, O_RDONLY | O_CLOEXEC);\n    if (fd >= 0) {\n      fp = fdopen(fd, \"rb\");\n      if (fp == NULL) {\n        int saved_errno = errno;\n        close(fd);\n        errno = saved_errno;\n      }\n    }\n  }\n#else\n  fp = fopen(filename, \"rb\");\n#endif"
    "fopen() call in ares_buf_load_file()"
)

# 2. src/lib/util/ares_rand.c: ares_init_rand_engine() (fallback random file open)
_qore_patch_cares_file(
    "src/lib/util/ares_rand.c"
    "#include \"ares_private.h\"\n#include <stdlib.h>"
    "#include \"ares_private.h\"\n#include <stdlib.h>\n${_qore_cares_headers_block}"
    "include block"
)
_qore_patch_cares_file(
    "src/lib/util/ares_rand.c"
    "    state->state.rand_file = fopen(CARES_RANDOM_FILE, \"rb\");"
    "#if defined(O_CLOEXEC) && !defined(_WIN32)\n    {\n      int fd = open(CARES_RANDOM_FILE, O_RDONLY | O_CLOEXEC);\n      if (fd >= 0) {\n        state->state.rand_file = fdopen(fd, \"rb\");\n        if (state->state.rand_file == NULL) {\n          int saved_errno = errno;\n          close(fd);\n          errno = saved_errno;\n        }\n      }\n    }\n#else\n    state->state.rand_file = fopen(CARES_RANDOM_FILE, \"rb\");\n#endif"
    "fopen() call in ares_init_rand_engine()"
)
