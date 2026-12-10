/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file uncontrolledaddmethod-module.cpp a test binary module that adds a method to another module's class (qore#7832)

    Test scaffolding for uncontrolled-api-restriction-classes.qtest: the module declares no restriction class; its init
    function adds the method \c added() of the uncontrolled-API domain to the class \c UncontrolledEnforce::EnfProbe of
    the \c uncontrolledenforce module, which enforces \c FILESYSTEM and \c NETWORK.  The method is this module's code:
    it enforces what this module enforces (nothing), at most what the class enforces.  It is built into the build tree
    and never installed.

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/
#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

namespace {
QoreValue EnfProbe_added(const QoreMethod& method, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 46;
}

void uncontrolledaddmethod_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    QoreProgram* pgm = getProgram();
    const QoreClass* cls = pgm ? pgm->findClass("UncontrolledEnforce::EnfProbe", &xsink) : nullptr;
    if (!cls) {
        if (!xsink) {
            xsink.raiseException("UNCONTROLLEDADDMETHOD-ERROR", "class UncontrolledEnforce::EnfProbe not found");
        }
        return;
    }
    // the class's private data is shared by its copies, so the method is added to the class of every Program
    const_cast<QoreClass*>(cls)->addMethod(nullptr, "added", EnfProbe_added, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, bigIntTypeInfo);
}

void uncontrolledaddmethod_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
}

void uncontrolledaddmethod_module_delete() {
}
}

extern "C" DLLEXPORT void uncontrolledaddmethod_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "uncontrolledaddmethod";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that adds a method to another module's class";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = uncontrolledaddmethod_module_init;
    mod_info.ns_init = uncontrolledaddmethod_module_ns_init;
    mod_info.del = uncontrolledaddmethod_module_delete;
    mod_info.dependencies.push_back("uncontrolledenforce");
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
