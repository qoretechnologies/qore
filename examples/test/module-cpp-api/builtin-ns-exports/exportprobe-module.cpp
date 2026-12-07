/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file exportprobe-module.cpp test binary module with builtin namespaces that user modules declare into

    Test scaffolding for qore#8708 (see builtin-ns-exports/builtin-ns-exports.qtest): the module \c exportprobe is
    built into the build tree but never installed.  It adds two builtin namespaces to every Program that loads it:
    - \c ExpProbe in the root namespace, with the builtin class <tt>ExpProbe::Base</tt> (whose method \c v() returns
      \c 1), builtin hashdecl <tt>ExpProbe::BuiltinInfo</tt>, builtin enum <tt>ExpProbe::BuiltinEnum</tt>, builtin
      constant <tt>ExpProbe::BUILTIN_CONST</tt>, and nested builtin subnamespace <tt>ExpProbe::BuiltinSub</tt> (with
      <tt>ExpProbe::BuiltinSub::subf()</tt> returning \c 201)
    - <tt>Qore::ExpProbeQ</tt>, with the builtin function <tt>Qore::ExpProbeQ::f()</tt>, which returns \c 2

    User modules declare public code in these namespaces (and in \c Qore itself), which the Programs that import the
    user modules must see.

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

namespace {
//! the root namespace of the module (\c ExpProbe)
QoreNamespace* root_ns = nullptr;
//! the namespace of the module in \c Qore (<tt>Qore::ExpProbeQ</tt>)
QoreNamespace* qore_ns = nullptr;

//! private data for ExpProbe::Base objects
class BaseData : public AbstractPrivateData {
};

//! <tt>ExpProbe::Base::constructor()</tt>
void base_constructor(const QoreMethod& method, const void*, QoreObject* self, const QoreListNode*,
        RuntimeConfig&, ExceptionSink*) {
    self->setPrivate(method.getClass()->getID(), new BaseData);
}

//! <tt>ExpProbe::Base::v()</tt>: returns 1
QoreValue base_v(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return static_cast<int64>(1);
}

//! <tt>Qore::ExpProbeQ::f()</tt>: returns 2
QoreValue f_f(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return static_cast<int64>(2);
}

//! <tt>ExpProbe::BuiltinSub::subf()</tt>: returns 201
QoreValue sub_f(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return static_cast<int64>(201);
}
}

static void exportprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    root_ns = new QoreNamespace("ExpProbe");
    // QoreClass has a protected destructor; the namespace takes ownership
    QoreClass* base = new QoreClass("Base", "::ExpProbe::Base");
    base->addConstructor(nullptr, base_constructor);
    base->addMethod("v", base_v, Public, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    root_ns->addSystemClass(base);
    TypedHashDecl* builtin_hd = new TypedHashDecl("BuiltinInfo", "::ExpProbe::BuiltinInfo");
    builtin_hd->addMember("x", bigIntTypeInfo, static_cast<int64>(10));
    root_ns->addSystemHashDecl(builtin_hd);
    QoreEnumDecl* builtin_enum = new QoreEnumDecl("BuiltinEnum", "::ExpProbe::BuiltinEnum", bigIntTypeInfo);
    builtin_enum->addMember("BE_A", static_cast<int64>(200));
    root_ns->addSystemEnum(builtin_enum);
    root_ns->addConstant("BUILTIN_CONST", static_cast<int64>(100), bigIntTypeInfo);
    QoreNamespace* sub_ns = new QoreNamespace("BuiltinSub");
    sub_ns->addBuiltinVariant("subf", sub_f, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
    root_ns->addNamespace(sub_ns);
    qore_ns = new QoreNamespace("ExpProbeQ");
    qore_ns->addBuiltinVariant("f", f_f, QCF_CONSTANT, QDOM_DEFAULT, bigIntTypeInfo);
}

static void exportprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    rns->addNamespace(root_ns->copy());
    qns->addNamespace(qore_ns->copy());
}

static void exportprobe_module_delete() {
    delete root_ns;
    root_ns = nullptr;
    delete qore_ns;
    qore_ns = nullptr;
}

extern "C" DLLEXPORT void exportprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "exportprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module with builtin namespaces that user modules declare into";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = exportprobe_module_init;
    mod_info.ns_init = exportprobe_module_ns_init;
    mod_info.del = exportprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
