/* Copyright (C) 2026 Qore Technologies, s.r.o.
 *
 * Reproduces, with no Qore code, the reports that the qore#8693 entries of qore.supp cover: main loads the library
 * given as its first argument with dlopen(), as Qore loads a binary module, and with the second argument "iconv" it
 * converts a string to ISO-8859-1, which makes glibc load the gconv module ISO8859-1.so.  Under valgrind, glibc's
 * __libc_freeres() at exit then unloads the dependencies of the library, and their constructors' allocations are
 * reported as definitely lost; without the conversion, nothing is unloaded and nothing is reported.
 */
#include <dlfcn.h>
#include <iconv.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <library> [iconv]\n", argv[0]);
        return 1;
    }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        fprintf(stderr, "dlopen(): %s\n", dlerror());
        return 1;
    }
    int (*dep_use)(void) = (int (*)(void))dlsym(h, "dep_use");
    if (!dep_use || !dep_use()) {
        fprintf(stderr, "dep_use() failed\n");
        return 1;
    }
    if (argc > 2 && !strcmp(argv[2], "iconv")) {
        iconv_t cd = iconv_open("ISO-8859-1", "UTF-8");
        if (cd == (iconv_t)-1) {
            perror("iconv_open()");
            return 1;
        }
        char in[] = "abc";
        char out[8];
        char* ip = in;
        char* op = out;
        size_t il = strlen(in);
        size_t ol = sizeof out;
        size_t rc = iconv(cd, &ip, &il, &op, &ol);
        iconv_close(cd);
        if (rc == (size_t)-1) {
            perror("iconv()");
            return 1;
        }
    }
    // the library is not closed, as Qore never closes a binary module
    return 0;
}
