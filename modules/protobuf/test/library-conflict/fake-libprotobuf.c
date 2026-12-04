/* Copyright (C) 2026 Qore Technologies, s.r.o. */

/* A library with the name of a protobuf library of another version (libprotobuf.so.0.0.0, libprotobuf.0.0.0.dylib)
   and none of its code, which library-conflict.qtest preloads beside the protobuf library of the protobuf module to
   check the guard of the module against two protobuf versions in one process (qore#8402).
*/

int qore_protobuf_conflict_test_library(void) {
    return 0;
}
