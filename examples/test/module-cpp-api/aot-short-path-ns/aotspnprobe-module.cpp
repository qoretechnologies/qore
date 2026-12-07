/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file aotspnprobe-module.cpp test binary module whose namespaces are created with short paths

    Test scaffolding for the paths of the namespaces, classes, hashdecls and functions in a namespace that a binary
    module creates with a short path and adds to another namespace (qore#8665): the modules \c aotspnprobe and
    \c aotspnconflict (this file built with \c AOTSPN_CONFLICT) are built into the build tree but never installed.  A
    namespace created with <tt>new QoreNamespace("X")</tt> is created with the path \c "::X"; once it is added to
    another namespace, it is at the path of that namespace followed by its name.  The namespaces that the module
    creates in its initialization are copied into each Program; the builtin classes of a copy refer to the namespace
    that the module created, which takes the location of its first copy that is added to a Program.

    \c aotspnprobe creates the namespaces below once (one copy of each is added to each Program):
    - \c SpnOuter and \c SpnOther, added to the root namespace, each with a namespace \c X created with a short path,
      holding a class \c Cls created with its full path (\c "::SpnOuter::X::Cls", \c "::SpnOther::X::Cls"); the
      method \c t() of the class returns 100 in \c SpnOuter and 200 in \c SpnOther; the classes are added to \c X
      before \c X is added to its parent
    - \c SpnQOuter, added to the \c Qore namespace, with a namespace \c X created with a short path holding a class
      \c Cls (\c "::Qore::SpnQOuter::X::Cls") whose method \c t() returns 300: the module's namespace that the class
      refers to is created at \c "::SpnQOuter::X", where a Program can declare a class of the same name
    - \c SpnQOuter2, added to the \c Qore namespace, with a namespace \c X created with a short path holding a class
      \c Cls created at \c "::SpnQOuter2::X::Cls", which is not where it ends up (\c "::Qore::SpnQOuter2::X::Cls"),
      whose method \c t() returns 700 and whose class constants \c S (a string) and \c H (a hash) have values that
      are nodes
    - \c SpnUser, added to the root namespace, and \c SpnQUser, added to the \c Qore namespace, each with an empty
      namespace \c UX created with a short path, which user modules extend with classes, hashdecls, functions and
      constants

    and the functions below, for a test of threads that add copies of new namespaces to Programs while others read
    the paths of their classes:
    - <tt>int spn_stress_new()</tt>: creates a namespace \c SpnStress<n> (not added to anything) with a namespace
      \c X created with a short path holding a class \c Cls, and returns \c n
    - <tt>nothing spn_stress_attach(Program p, int n)</tt>: adds a copy of \c SpnStress<n> to the \c Qore namespace
      of \a p
    - <tt>string spn_stress_path(int n)</tt>: returns the path of the class \c Cls of \c SpnStress<n> as
      QoreClass::getNamespacePath(true) gives it

    \c aotspnconflict adds two copies of its namespace \c SpnConflict, one to the root namespace and one to the
    \c Qore namespace: the namespace that it created cannot take both locations, and the module cannot be loaded.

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

#include <cassert>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
class SpnData : public AbstractPrivateData {
protected:
    virtual ~SpnData() = default;
};

void spn_constructor(const QoreMethod& method, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(method.getClass()->getID(), new SpnData);
}

void spn_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self,
        AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) {
    private_data->deref(xsink);
}

QoreValue spn_t(const QoreMethod& method, const void* ptr, QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return static_cast<int64>(reinterpret_cast<intptr_t>(ptr));
}

//! returns a new namespace \a X created with a short path, with the class \c Cls whose method t() returns \a tag
/** The class is added before the namespace is added to its parent, so that the namespace has its short path then
*/
QoreNamespace* new_short_path_class_ns(const char* cls_path, intptr_t tag, const QoreClass** cls_out = nullptr,
        bool with_constants = false) {
    std::unique_ptr<QoreNamespace> x(new QoreNamespace("X"));
    QoreClass* cls = new QoreClass("Cls", cls_path);
    cls->addConstructor(nullptr, spn_constructor);
    cls->setDestructor(nullptr, spn_destructor);
    cls->addMethod(reinterpret_cast<const void*>(tag), "t", spn_t, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    if (with_constants) {
        // class constants whose values are nodes, which the AOT constant reverse maps record by the path of the class
        cls->addBuiltinConstant("S", new QoreStringNode("builtin-s"), Public, stringTypeInfo);
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        h->setKeyValue("a", static_cast<int64>(21), nullptr);
        cls->addBuiltinConstant("H", h.release(), Public);
    }
    x->addSystemClass(cls);
    if (cls_out) {
        *cls_out = cls;
    }
    return x.release();
}

#ifdef AOTSPN_CONFLICT
QoreNamespace SpnConflict("SpnConflict");

void aotspnconflict_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    SpnConflict.addNamespace(new_short_path_class_ns("::SpnConflict::X::Cls", 400));
}

void aotspnconflict_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    // the namespace created in the module's initialization cannot be at two locations
    rns->addNamespace(SpnConflict.copy());
    qns->addNamespace(SpnConflict.copy());
}

void aotspnconflict_module_delete() {
}
#else
QoreNamespace SpnOuter("SpnOuter");
QoreNamespace SpnOther("SpnOther");
QoreNamespace SpnUser("SpnUser");
QoreNamespace SpnQUser("SpnQUser");
QoreNamespace SpnQOuter("SpnQOuter");
QoreNamespace SpnQOuter2("SpnQOuter2");

//! a namespace made by spn_stress_new() and its class
struct StressNs {
    std::unique_ptr<QoreNamespace> ns;
    const QoreClass* cls = nullptr;
};

//! the namespaces made by spn_stress_new(), by number; released when the module is deleted
std::mutex stress_lock;
std::vector<StressNs> stress_ns;

QoreValue f_spn_stress_new(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> g(stress_lock);
    int64 n = static_cast<int64>(stress_ns.size());
    std::string name = "SpnStress" + std::to_string(n);
    std::string cls_path = "::" + name + "::X::Cls";
    StressNs entry;
    entry.ns.reset(new QoreNamespace(name.c_str()));
    entry.ns->addNamespace(new_short_path_class_ns(cls_path.c_str(), 500 + n, &entry.cls));
    stress_ns.push_back(std::move(entry));
    return n;
}

QoreValue f_spn_stress_attach(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    ReferenceHolder<QoreProgram> tpgm(reinterpret_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!tpgm) {
        return QoreValue();
    }
    QoreNamespace* tmpl;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 1).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        tmpl = stress_ns[n].ns.get();
    }
    tpgm->getQoreNS()->addNamespace(tmpl->copy());
    return QoreValue();
}

QoreValue f_spn_stress_path(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const QoreClass* cls;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 0).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        cls = stress_ns[n].cls;
    }
    return new QoreStringNode(cls->getNamespacePath(true));
}

void aotspnprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the namespaces are created once; each Program gets a copy of them
    SpnOuter.addNamespace(new_short_path_class_ns("::SpnOuter::X::Cls", 100));
    SpnOther.addNamespace(new_short_path_class_ns("::SpnOther::X::Cls", 200));
    SpnQOuter.addNamespace(new_short_path_class_ns("::Qore::SpnQOuter::X::Cls", 300));
    // a class created at a path that is not where it ends up (the namespace is added below Qore), with class constants
    SpnQOuter2.addNamespace(new_short_path_class_ns("::SpnQOuter2::X::Cls", 700, nullptr, true));
    SpnUser.addNamespace(new QoreNamespace("UX"));
    SpnQUser.addNamespace(new QoreNamespace("UX"));

    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_new", f_spn_stress_new, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_attach", f_spn_stress_attach, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "p", bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_path", f_spn_stress_path, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
}

void aotspnprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    rns->addNamespace(SpnOuter.copy());
    rns->addNamespace(SpnOther.copy());
    rns->addNamespace(SpnUser.copy());
    qns->addNamespace(SpnQUser.copy());
    qns->addNamespace(SpnQOuter.copy());
    qns->addNamespace(SpnQOuter2.copy());
}

void aotspnprobe_module_delete() {
    std::vector<StressNs> v;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        v.swap(stress_ns);
    }
    // the namespaces and their classes are released with the vector
}
#endif
}

#ifdef AOTSPN_CONFLICT
extern "C" DLLEXPORT void aotspnconflict_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "aotspnconflict";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that adds copies of one of its namespaces to two locations";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = aotspnconflict_module_init;
    mod_info.ns_init = aotspnconflict_module_ns_init;
    mod_info.del = aotspnconflict_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
#else
extern "C" DLLEXPORT void aotspnprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "aotspnprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module with namespaces created with short paths and added to other namespaces";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = aotspnprobe_module_init;
    mod_info.ns_init = aotspnprobe_module_ns_init;
    mod_info.del = aotspnprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
#endif
