/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#8039: the text of an error of the dynamic loader is given on one line (qore_dl_error_one_line()): dyld (macOS)
// continues its message on indented lines, which made a module load error or warning a message of several lines.
// Prints "ok <n>" after n checks, or the checks that failed, and exits with 1 if one did.

#include "qore/intern/qore_dl_error.h"

#include <cstdio>
#include <string>

static int failures = 0;
static int checks = 0;

static void check(const char* label, const char* in, const std::string& expected) {
    ++checks;
    std::string got = qore_dl_error_one_line(in);
    if (got != expected) {
        ++failures;
        printf("FAILED %s: expected '%s', got '%s'\n", label, expected.c_str(), got.c_str());
    }
    // never more than one line
    if (got.find('\n') != std::string::npos || got.find('\r') != std::string::npos) {
        ++failures;
        printf("FAILED %s: the result has a line break: '%s'\n", label, got.c_str());
    }
}

int main() {
    // the message of dyld (macOS 26, arm64) for a module that references a symbol that its library no longer has, as
    // dlerror() gave it for a stale module
    check("dyld missing symbol",
        "dlopen(/tmp/m/stale.qmod, 0x000A): Symbol not found: _qore_dl_error_probe\n"
        "  Referenced from: <5A9FA369-2B2A-39B2-95FF-14D071878ACA> /private/tmp/m/stale.qmod\n"
        "  Expected in:     <782FDB64-7E64-32EC-8250-D1C9EB2EC734> /private/tmp/m/libdlerrdep.dylib",
        "dlopen(/tmp/m/stale.qmod, 0x000A): Symbol not found: _qore_dl_error_probe; "
        "Referenced from: <5A9FA369-2B2A-39B2-95FF-14D071878ACA> /private/tmp/m/stale.qmod; "
        "Expected in:     <782FDB64-7E64-32EC-8250-D1C9EB2EC734> /private/tmp/m/libdlerrdep.dylib");
    // a message of one line that ends with a newline
    check("dyld several reasons",
        "dlopen(/tmp/x.qmod, 0x0001): tried: '/tmp/x.qmod' (no such file), '/x/tmp/x.qmod' (no such file)\n",
        "dlopen(/tmp/x.qmod, 0x0001): tried: '/tmp/x.qmod' (no such file), '/x/tmp/x.qmod' (no such file)");
    // the one-line message of glibc is unchanged
    check("glibc one line", "/usr/lib/qore-modules/json.qmod: undefined symbol: qore_rt_foo",
        "/usr/lib/qore-modules/json.qmod: undefined symbol: qore_rt_foo");
    // CRLF line breaks, tabs, blank lines and whitespace at the ends of the lines
    check("crlf and blank lines", "  first part \r\n\r\n\tsecond part\t\r\n   \n third", "first part; second part; third");
    // corner cases: no text, an empty text, only whitespace and line breaks
    check("null", nullptr, QORE_DL_ERROR_NO_TEXT);
    check("empty", "", QORE_DL_ERROR_NO_TEXT);
    check("only whitespace", " \n\t\r\n \n", QORE_DL_ERROR_NO_TEXT);
    // a single line break at the start
    check("leading line break", "\nmessage", "message");
    // interior whitespace of a line is kept
    check("interior whitespace", "a  b\n  c   d", "a  b; c   d");
    if (failures) {
        printf("%d of %d checks failed\n", failures, checks);
        return 1;
    }
    printf("ok %d\n", checks);
    return 0;
}
