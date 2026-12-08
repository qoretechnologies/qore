/* -*- mode: c; indent-tabs-mode: nil -*- */
/*
    strict_ctype.c

    LD_PRELOAD checker that aborts if any <ctype.h>/<cctype> function is called
    with a negative value other than EOF (-1) or a value > 255 (UB in C/C++
    when passing a plain signed char with byte value >= 0x80; qore#8767).

    Build:
        cc -shared -fPIC -O2 -o strict_ctype.so examples/test/runner/strict_ctype.c -ldl

    Copyright (C) 2026 Qore Technologies, s.r.o.
*/

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

typedef int (*ctype_fn_t)(int);

static void check_ctype_arg(const char* name, int c) {
    if (c != EOF && (c < 0 || c > 255)) {
        fprintf(stderr,
            "strict_ctype: UB detected: %s(%d) called with out-of-domain argument "
            "(must be EOF (-1) or 0..255; likely plain signed char >= 0x80)\n",
            name, c);
        fflush(stderr);
        abort();
    }
}

#define WRAP_CTYPE(fn)                                                      \
    int fn(int c) {                                                         \
        static ctype_fn_t real_##fn = NULL;                                 \
        if (!real_##fn) {                                                   \
            real_##fn = (ctype_fn_t)dlsym(RTLD_NEXT, #fn);                  \
            if (!real_##fn) {                                               \
                fprintf(stderr, "strict_ctype: dlsym(%s) failed\n", #fn);   \
                abort();                                                    \
            }                                                               \
        }                                                                   \
        check_ctype_arg(#fn, c);                                            \
        return real_##fn(c);                                                \
    }

WRAP_CTYPE(isalnum)
WRAP_CTYPE(isalpha)
WRAP_CTYPE(isblank)
WRAP_CTYPE(iscntrl)
WRAP_CTYPE(isdigit)
WRAP_CTYPE(isgraph)
WRAP_CTYPE(islower)
WRAP_CTYPE(isprint)
WRAP_CTYPE(ispunct)
WRAP_CTYPE(isspace)
WRAP_CTYPE(isupper)
WRAP_CTYPE(isxdigit)
WRAP_CTYPE(tolower)
WRAP_CTYPE(toupper)
