/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file parsesinkprobe-module.cpp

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

/*  A test module whose initialization creates a function with a default argument that constructs an object of a
    class (QoreClass::getNewObjectExpression(), which resolves the constructor variant in the Program that is current
    then and reports its errors to that Program's parse exception sink), and raises and clears an exception in a
    local sink (which builds the call stack of the exception); see module-init-parse-sink.qtest (issue #7928)
*/

#include <qore/Qore.h>

namespace {
QoreNamespace ProbeNs("ParseSinkProbe");

void Arg_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
}

QoreValue f_value(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return 1;
}

void parsesinkprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    QoreClass* arg = new QoreClass("Arg", "Qore::ParseSinkProbe");
    arg->addConstructor(nullptr, Arg_constructor);
    ProbeNs.addSystemClass(arg);

    // the default argument constructs an Arg object: the expression is created here, in the module's
    // initialization, which runs in the Program of the code that loads the module (the variadic parameters: the
    // type, the default value, which the variant takes over, and the name)
    QoreSimpleValue arg_default(QoreValue(arg->getNewObjectExpression()));
    ProbeNs.addBuiltinVariant(nullptr, "value", f_value, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, arg->getTypeInfo(),
        arg_default, "arg");

    // an exception raised and handled in the initialization
    ExceptionSink local;
    local.raiseException("PARSESINKPROBE-TEST", "an exception raised and cleared in the module's initialization");
    local.clear();
}

void parsesinkprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void parsesinkprobe_module_delete() {
}
}

extern "C" DLLEXPORT void parsesinkprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "parsesinkprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module whose initialization creates an object construction expression";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = parsesinkprobe_module_init;
    mod_info.ns_init = parsesinkprobe_module_ns_init;
    mod_info.del = parsesinkprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
