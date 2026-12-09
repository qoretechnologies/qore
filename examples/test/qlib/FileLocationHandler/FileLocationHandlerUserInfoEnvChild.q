#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by FileLocationHandlerUnknownScheme.qtest with environment variables that hold user information: reads the
# file of the location given and prints the code, description and argument of the error as "name=value" lines

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires FileLocationHandler

try {
    FileLocationHandler::getTextFileFromLocation(ARGV[0]);
    printf("err=nothing\n");
} catch (hash<ExceptionInfo> ex) {
    printf("err=%y\ndesc=%y\narg=%y\n", ex.err, ex.desc, ex.arg);
}
