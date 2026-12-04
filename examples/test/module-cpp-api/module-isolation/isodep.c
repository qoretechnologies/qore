/* test library with two versions for the isolation of the library dependencies of binary modules (qore#8402)

   Built twice, as libqoreisodep.so.1 (ISODEP_VERSION 1) and libqoreisodep.so.2 (ISODEP_VERSION 2): neither has
   versioned symbols, as libprotobuf has none.  isodep_version() returns ISODEP_VERSION * 10 plus the result of
   isodep_impl(), which is defined in another file (isodep_impl.c), so that the call goes through the PLT and is
   bound by the dynamic linker as the calls inside such a library are: 22 from version 2 means that the caller and
   the library itself are bound to version 2, 21 that version 2 runs the code of version 1 for its own calls, and 11
   that the caller is bound to version 1.

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

int isodep_impl(void);

int isodep_version(void) {
    return ISODEP_VERSION * 10 + isodep_impl();
}
