#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of library-conflict.qtest: creates a schema and encodes and decodes a message with it, and prints the
# decoded value, or the error and its description

%new-style
%require-types
%strict-args
%enable-all-warnings

%requires protobuf

try {
    Qore::Protobuf::ProtobufSchema schema("syntax = \"proto3\";\npackage test;\nmessage M { int32 n = 1; }\n");
    printf("OK %d\n", schema.decode("test.M", schema.encode("test.M", {"n": 42})).n);
} catch (hash<ExceptionInfo> ex) {
    printf("%s %s\n", ex.err, ex.desc);
}
