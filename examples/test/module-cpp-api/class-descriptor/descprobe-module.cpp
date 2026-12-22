/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file descprobe-module.cpp test binary module for the registration of class descriptors (qore#7745, qore#6948)

    Test scaffolding for qore_register_sandbox_class_descriptor(), whose signature modules built for module API 2.4
    call, and qore_register_sandbox_held_class_descriptor(): the module \c descprobe is built into the build tree but
    never installed.  It has, in the namespace \c DescProbe:
    - \c Describer: a builtin class whose objects describe the class \c Describer itself (a builtin class that no
      sandboxed Program declared) and whose private data holds no values (qore_class_set_private_data_value_free())
    - \c Describer::registerLegacy(): registers \c Describer with qore_register_sandbox_class_descriptor(), as a module
      built with the earlier 2.4 headers does; the registration checks then refuse its objects, as such a function
      cannot hold the Program of the class that it returns (fails closed)
    - \c Describer::registerHeld(): registers \c Describer with qore_register_sandbox_held_class_descriptor(); its
      function holds no Program (the class has none) and returns the class, which the checks accept

    The registration replaces the one of any other module (the reflection module's): a test that uses this module
    does not load that one.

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
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("DescProbe");

//! the class whose objects describe classes
QoreClass* describer_cls = nullptr;

//! the private data of a Describer object, which holds no values
class DescriberData : public AbstractPrivateData {
protected:
    virtual ~DescriberData() = default;
};

void describer_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(describer_cls->getID(), new DescriberData);
}

//! the descriptor function with the signature of API 2.4 (q_sandbox_described_class_t)
const QoreClass* describer_legacy(const QoreObject* obj) {
    return describer_cls;
}

//! the descriptor function that holds the Program of the class (q_sandbox_held_described_class_t); the class has none
const QoreClass* describer_held(const QoreObject* obj, QoreDeclarationValuesForCheck& dv) {
    return dv.holdProgram(nullptr) ? nullptr : describer_cls;
}

QoreValue describer_register_legacy(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    qore_register_sandbox_class_descriptor(describer_cls->getID(), describer_legacy);
    return QoreValue();
}

QoreValue describer_register_held(const QoreMethod& method, const void* ptr, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    qore_register_sandbox_held_class_descriptor(describer_cls->getID(), describer_held);
    return QoreValue();
}

void descprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    QoreClassHolder holder(new QoreClass("Describer", "::Qore::DescProbe::Describer"));
    QoreClass* cls = holder;
    describer_cls = cls;
    cls->addConstructor(nullptr, describer_constructor);
    cls->addStaticMethod(nullptr, "registerLegacy", describer_register_legacy, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    cls->addStaticMethod(nullptr, "registerHeld", describer_register_held, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    qore_class_set_private_data_value_free(cls);
    ProbeNs.addSystemClass(holder.release());
}

void descprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void descprobe_module_delete() {
}
}

extern "C" DLLEXPORT void descprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "descprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for the registration of class descriptors";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = descprobe_module_init;
    mod_info.ns_init = descprobe_module_ns_init;
    mod_info.del = descprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
