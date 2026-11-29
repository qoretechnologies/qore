// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#8039: the library that the probe module of dl-error-one-line.qtest needs; it is built where the dynamic loader
// does not look, so that the module fails to load with the loader's message about the library
extern "C" int qore_dl_error_dep() {
    return 42;
}
