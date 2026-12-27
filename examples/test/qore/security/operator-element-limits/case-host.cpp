/* Copyright (C) 2026 Qore Technologies, s.r.o.  SPDX-License-Identifier: MIT */
// usage: case-host <cases>: as case-host.q, with the code of the sandbox compiled by qcc: a host gives the Program that
// it registers the compiled code in a restricting sandbox
#include <qore/Qore.h>
#include <qore/QoreAOT.h>
#include <qore/QoreSandboxManager.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

extern "C" void qore_own_own_script_register(QoreProgram*);

int main(int argc, char** argv) {
    qore_init(QL_GPL, "UTF-8", true);
    int rc = 1;
    if (QoreProgram* pgm = qore_create_program(PO_NEW_STYLE | PO_MODERN)) {
        qore_own_own_script_register(pgm);
        ExceptionSink xsink;
        ReferenceHolder<QoreSandboxManager> sm(new QoreSandboxManager, &xsink);
        rc = pgm->setSandboxManager(*sm, &xsink);
        std::ifstream in(argv[1]);
        std::string line;
        while (!rc && !xsink && std::getline(in, line)) {
            std::istringstream s(line);
            std::string f, kind;
            int n = 0;
            if (!(s >> f >> kind >> n)) {
                continue;
            }
            ReferenceHolder<QoreListNode> a(new QoreListNode(autoTypeInfo), &xsink);
            a->push(new QoreStringNode(kind), &xsink);
            a->push(n, &xsink);
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
            args->push(pgm->callFunction("make_arg", *a, &xsink), &xsink);
            sm->requestInterrupt();
            {
                ValueHolder rv(pgm->callFunction(f.c_str(), *args, &xsink), &xsink);
                QoreStringValueHelper str(*rv);
                if (!xsink) {
                    printf("%s %d: %s\n", f.c_str(), n, str->c_str());
                }
            }
            sm->clearInterrupt();
            if (xsink) {
                QoreStringValueHelper err(xsink.getExceptionErr());
                QoreStringValueHelper desc(xsink.getExceptionDesc());
                printf("%s %d: %s: %s\n", f.c_str(), n, err->c_str(), desc->c_str());
                xsink.clear();
            }
        }
        xsink.handleExceptions();
        qore_destroy_program(pgm);
    }
    qore_cleanup();
    return rc;
}
