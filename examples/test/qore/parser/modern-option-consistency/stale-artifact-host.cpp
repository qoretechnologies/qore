/*
    stale-artifact-host.cpp

    Copyright (C) 2026 Qore Technologies, s.r.o.

    A host of the AOT C API: an executable or module compiled before issue #5682 can store parse options with
    %modern and a compatibility option that %modern does not allow; creating its Program is refused with an error,
    instead of creating a Program with both in effect (see modern-option-consistency.qtest)
*/

#include <qore/Qore.h>
#include <qore/QoreAOT.h>

#include <cstdint>
#include <cstdio>

int main(int argc, char** argv) {
    qore_init(QL_GPL, "UTF-8", true);
    int rc = 0;

    // the options of a stale artifact: %modern and %broken-range
    QoreParseOptions stale = QoreParseOptions(PO_MODERN) | QoreParseOptions(PO_BROKEN_RANGE);
    QoreProgram* pgm = qore_create_program_ext(static_cast<int64_t>(stale.getLo()),
        static_cast<int64_t>(stale.getHi()));
    if (pgm) {
        printf("STALE-CREATED\n");
        pgm->waitForTerminationAndDeref(nullptr);
        rc = 1;
    } else {
        const char* err = qore_last_error(nullptr);
        printf("STALE-REFUSED: %s\n", err ? err : "(no error)");
    }

    // QoreProgramHelper (also used by the entry points of AOT executables) raises OPTION-ERROR
    {
        ExceptionSink xsink;
        {
            QoreProgramHelper qpgm(stale, xsink);
            if (xsink.isException()) {
                QoreStringValueHelper err(xsink.getExceptionErr());
                QoreStringValueHelper desc(xsink.getExceptionDesc());
                printf("HELPER-REFUSED: %s: %s\n", err->c_str(), desc->c_str());
                xsink.clear();
            } else {
                printf("HELPER-CREATED\n");
                rc = 1;
            }
        }
        xsink.clear();
    }

    // consistent options are accepted
    QoreParseOptions modern(PO_MODERN);
    pgm = qore_create_program_ext(static_cast<int64_t>(modern.getLo()), static_cast<int64_t>(modern.getHi()));
    if (pgm) {
        printf("MODERN-CREATED\n");
        pgm->waitForTerminationAndDeref(nullptr);
    } else {
        const char* err = qore_last_error(nullptr);
        printf("MODERN-REFUSED: %s\n", err ? err : "(no error)");
        rc = 1;
    }

    // a .qr file parsed via parseFile() after explicit %no-negative-offsets is refused with PARSE-OPTION-ERROR
    if (argc > 1) {
        ExceptionSink xsink;
        QoreProgram* p2 = new QoreProgram(PO_NEW_STYLE | PO_ALLOW_REPARSE);
        p2->parse("%no-negative-offsets\n*int sub f() { return (1, 2)[-1]; }\n", "a", &xsink);
        if (!xsink.isException()) {
            p2->parseFile(argv[1], &xsink);
        }
        if (xsink.isException()) {
            QoreStringValueHelper err(xsink.getExceptionErr());
            QoreStringValueHelper desc(xsink.getExceptionDesc());
            printf("QR-AFTER-NO-NEG: %s: %s\n", err->c_str(), desc->c_str());
            xsink.clear();
        } else {
            printf("QR-AFTER-NO-NEG-ACCEPTED\n");
            rc = 1;
        }
        p2->waitForTerminationAndDeref(&xsink);
        xsink.clear();
    }

    qore_cleanup();
    return rc;
}
