// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#8039: a binary module that cannot be loaded, as its library is not found: dyld (macOS) reports it on several
// lines ("Library not loaded:", "Referenced from:", "Reason:"), glibc on one; see dl-error-one-line.qtest
extern "C" int qore_dl_error_dep();

extern "C" int qore_dl_error_probe() {
    return qore_dl_error_dep();
}
