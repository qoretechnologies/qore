/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: MIT
 */

/*  Driver for module-domains-process-info.qtest: an application that embeds the Qore library without giving it a
    command line (qore_setup_argv() is never called, so the process has no ARGV and no QORE_ARGV).  A Program restricted
    from external information loads a library module that declares EXTERNAL_INFO first, then an unrestricted Program
    uses it; the module's process-information variables are filled for it without an exception (qore#6954).

    usage: embedded-host
    prints one line per Program with what the module's code reads; an exception that nothing handles goes to stderr
*/

#include <qore/Qore.h>

#include <cstdio>

static const char* code = "%requires Q6954ProcInfo\n"
    "string sub t() { return Q6954ProcInfo::get_info(); }\n";

static void run(const char* label, int64 po) {
    ExceptionSink xsink;
    QoreProgram* pgm = new QoreProgram(po | PO_NEW_STYLE);
    pgm->parse(code, label, &xsink);
    if (!xsink) {
        ValueHolder rv(pgm->callFunction("t", nullptr, &xsink), &xsink);
        if (!xsink && rv->getType() == NT_STRING) {
            printf("%s: %s\n", label, rv->get<const QoreStringNode>()->c_str());
        }
    }
    if (xsink) {
        printf("%s: exception\n", label);
        xsink.handleExceptions();
    }
    pgm->waitForTerminationAndDeref(&xsink);
    if (xsink) {
        xsink.handleExceptions();
    }
}

int main() {
    qore_init(QL_MIT, "UTF-8", true, QLO_DISABLE_SIGNAL_HANDLING);
    run("restricted", PO_NO_EXTERNAL_INFO);
    run("unrestricted", 0);
    qore_cleanup();
    return 0;
}
