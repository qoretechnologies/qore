/* an allocator to preload, which interposes the memory allocation functions of the C library (qore#8402)

   Forwards to the C library's own definitions (glibc's __libc_* functions), so it allocates as the C library does;
   Qore sees the interposition and does not isolate a module in such a process, as an isolated module would bind to
   the C library's functions and other code to the preloaded ones.  glibc only: Qore isolates modules only with glibc
   (RTLD_DEEPBIND), and other C libraries (musl) have no __libc_* functions, so it cannot be loaded there.

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

#include <stddef.h>

extern void* __libc_malloc(size_t size);
extern void __libc_free(void* ptr);
extern void* __libc_calloc(size_t nmemb, size_t size);
extern void* __libc_realloc(void* ptr, size_t size);

void* malloc(size_t size) {
    return __libc_malloc(size);
}

void free(void* ptr) {
    __libc_free(ptr);
}

void* calloc(size_t nmemb, size_t size) {
    return __libc_calloc(nmemb, size);
}

void* realloc(void* ptr, size_t size) {
    return __libc_realloc(ptr, size);
}
