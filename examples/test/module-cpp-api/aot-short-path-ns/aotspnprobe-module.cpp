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
#include <qore/QoreReflection.h>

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

QoreValue spn_take_val(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return static_cast<int64>(1);
}

//! returns a new namespace \a X created with a short path, with the class \c Cls whose method t() returns \a tag
/** The class, hashdecl and enum are added before the namespace is added to its parent, so that the namespace has its
    short path then (qore#8665, qore#8847)
*/
QoreNamespace* new_short_path_class_ns(const char* cls_path, intptr_t tag, const QoreClass** cls_out = nullptr,
        bool with_constants = false, const char* hd_path = nullptr, const char* en_path = nullptr,
        const TypedHashDecl** hd_out = nullptr, const QoreEnumDecl** en_out = nullptr,
        const char* gen_path = nullptr, const TypedHashDecl** gen_out = nullptr) {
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
    if (hd_path) {
        TypedHashDecl* hd = new TypedHashDecl("Hd", hd_path);
        hd->addMember("v", bigIntTypeInfo, static_cast<int64>(0));
        x->addSystemHashDecl(hd);
        if (hd_out) {
            *hd_out = hd;
        }
    }
    if (en_path) {
        QoreEnumDecl* ed = new QoreEnumDecl("En", en_path, bigIntTypeInfo);
        ed->addMember("One", static_cast<int64>(1));
        ed->addMember("Two", static_cast<int64>(2));
        x->addSystemEnum(ed);
        if (en_out) {
            *en_out = ed;
        }
    }
    if (gen_path) {
        TypedHashDecl* gen = new TypedHashDecl("Gen", gen_path);
        gen->addTypeParameter("T");
        gen->addMember("v", autoTypeInfo, QoreValue());
        x->addSystemHashDecl(gen);
        if (gen_out) {
            *gen_out = gen;
        }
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

//! a namespace made by spn_stress_new() and its class, hashdecl and enum
struct StressNs {
    std::unique_ptr<QoreNamespace> ns;
    const QoreClass* cls = nullptr;
    const TypedHashDecl* hd = nullptr;
    const QoreEnumDecl* ed = nullptr;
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
    std::string hd_path = "::" + name + "::X::Hd";
    std::string en_path = "::" + name + "::X::En";
    StressNs entry;
    entry.ns.reset(new QoreNamespace(name.c_str()));
    entry.ns->addNamespace(new_short_path_class_ns(cls_path.c_str(), 500 + n, &entry.cls, false,
        hd_path.c_str(), en_path.c_str(), &entry.hd, &entry.ed));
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

QoreValue f_spn_stress_hd_type_path(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const TypedHashDecl* hd;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 0).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        hd = stress_ns[n].hd;
    }
    return new QoreStringNode(qore_type_get_path(hd->getTypeInfo()));
}

QoreValue f_spn_stress_en_type_path(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const QoreEnumDecl* ed;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 0).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        ed = stress_ns[n].ed;
    }
    return new QoreStringNode(qore_type_get_path(ed->getTypeInfo()));
}

QoreValue f_spn_stress_union_type_path(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const TypedHashDecl* hd;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 0).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        hd = stress_ns[n].hd;
    }
    const QoreTypeInfo* u = qore_get_union_type(type_vec_t{hd->getTypeInfo(true), stringTypeInfo}, true);
    return new QoreStringNode(qore_type_get_path(u));
}

QoreValue f_spn_stress_union_opt_type_path(const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    const TypedHashDecl* hd;
    {
        std::lock_guard<std::mutex> g(stress_lock);
        int64 n = get_param_value(args, 0).getAsBigInt();
        if (n < 0 || static_cast<size_t>(n) >= stress_ns.size()) {
            xsink->raiseException("SPN-STRESS-ERROR", "no namespace %lld", n);
            return QoreValue();
        }
        hd = stress_ns[n].hd;
    }
    const QoreTypeInfo* u = qore_get_union_type(type_vec_t{hd->getTypeInfo(false), stringTypeInfo}, true);
    return new QoreStringNode(qore_type_get_path(u));
}

const TypedHashDecl* q2_gen_late_en = nullptr;
const TypedHashDecl* q2_gen_late_hd = nullptr;
const TypedHashDecl* q2_gen_late_list_en = nullptr;
const TypedHashDecl* q2_gen_late_hash_en = nullptr;
const TypedHashDecl* q2_gen_late_opt_list_opt_en = nullptr;
const TypedHashDecl* q2_gen_late_opt_hash_opt_hd = nullptr;
const QoreTypeInfo* prebuilt_late_list_en = nullptr;
const QoreTypeInfo* prebuilt_late_hash_hd = nullptr;

void aotspnprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the namespaces are created once; each Program gets a copy of them
    const TypedHashDecl* outer_hd = nullptr;
    const QoreEnumDecl* outer_en = nullptr;
    const TypedHashDecl* other_hd = nullptr;
    const QoreEnumDecl* other_en = nullptr;
    SpnOuter.addNamespace(new_short_path_class_ns("::SpnOuter::X::Cls", 100, nullptr, false,
        "::X::Hd", "::X::En", &outer_hd, &outer_en));
    SpnOther.addNamespace(new_short_path_class_ns("::SpnOther::X::Cls", 200, nullptr, false,
        "::X::Hd", "::X::En", &other_hd, &other_en));
    SpnQOuter.addNamespace(new_short_path_class_ns("::Qore::SpnQOuter::X::Cls", 300));
    // a class, hashdecl, generic hashdecl and enum created at a path that is not where they end up (the namespace is
    // added below Qore) (qore#8665, qore#8847)
    const TypedHashDecl* q2_hd = nullptr;
    const QoreEnumDecl* q2_en = nullptr;
    const TypedHashDecl* q2_gen = nullptr;
    SpnQOuter2.addNamespace(new_short_path_class_ns("::SpnQOuter2::X::Cls", 700, nullptr, true,
        "::SpnQOuter2::X::Hd", "::SpnQOuter2::X::En", &q2_hd, &q2_en, "::SpnQOuter2::X::Gen", &q2_gen));
    const TypedHashDecl* q2_gen_int = q2_gen->getParameterizedHashDecl(type_vec_t{bigIntTypeInfo});
    assert(q2_gen_int);
    // Parameterized hashdecls whose type arguments belong to sibling namespaces attached in both orders:
    // SpnOuter is attached BEFORE SpnQOuter2 (early-arg order); SpnOther is attached AFTER SpnQOuter2 (late-arg order)
    const TypedHashDecl* q2_gen_early_en = q2_gen->getParameterizedHashDecl(type_vec_t{outer_en->getTypeInfo()});
    q2_gen_late_en = q2_gen->getParameterizedHashDecl(type_vec_t{other_en->getTypeInfo()});
    const TypedHashDecl* q2_gen_early_hd = q2_gen->getParameterizedHashDecl(type_vec_t{outer_hd->getTypeInfo()});
    q2_gen_late_hd = q2_gen->getParameterizedHashDecl(type_vec_t{other_hd->getTypeInfo()});
    assert(q2_gen_early_en && q2_gen_late_en && q2_gen_early_hd && q2_gen_late_hd);
    // Prebuilt container types (list, *list, hash<string, ...>, *hash<string, ...>) wrapping short-path module
    // enums/hashdecls, used both directly and as generic type arguments in both attachment orders (qore#8847)
    const QoreTypeInfo* prebuilt_early_list_en = qore_get_complex_list_type(outer_en->getTypeInfo());
    prebuilt_late_list_en = qore_get_complex_list_type(other_en->getTypeInfo());
    const QoreTypeInfo* prebuilt_early_hash_en = qore_get_complex_hash_type(outer_en->getTypeInfo());
    const QoreTypeInfo* prebuilt_late_hash_en = qore_get_complex_hash_type(other_en->getTypeInfo());
    const QoreTypeInfo* prebuilt_late_opt_list_opt_en =
        qore_get_complex_list_or_nothing_type(other_en->getTypeInfo(true));
    const QoreTypeInfo* prebuilt_late_opt_hash_opt_hd =
        qore_get_complex_hash_or_nothing_type(other_hd->getTypeInfo(true));
    prebuilt_late_hash_hd = qore_get_complex_hash_type(other_hd->getTypeInfo());
    const TypedHashDecl* q2_gen_early_list_en = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_early_list_en});
    q2_gen_late_list_en = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_late_list_en});
    const TypedHashDecl* q2_gen_early_hash_en = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_early_hash_en});
    q2_gen_late_hash_en = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_late_hash_en});
    q2_gen_late_opt_list_opt_en = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_late_opt_list_opt_en});
    q2_gen_late_opt_hash_opt_hd = q2_gen->getParameterizedHashDecl(type_vec_t{prebuilt_late_opt_hash_opt_hd});
    assert(q2_gen_early_list_en && q2_gen_late_list_en && q2_gen_early_hash_en && q2_gen_late_hash_en
        && q2_gen_late_opt_list_opt_en && q2_gen_late_opt_hash_opt_hd);
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_hd", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_hd->getTypeInfo(), QORE_PARAM_NO_ARG, "h");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_hd_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_hd->getTypeInfo(true), QORE_PARAM_NO_ARG, "h");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_en->getTypeInfo(), QORE_PARAM_NO_ARG, "e");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_en_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_en->getTypeInfo(true), QORE_PARAM_NO_ARG, "e");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_int", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_int->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_en_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_en->getTypeInfo(true), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_en_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_en->getTypeInfo(true), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_hd", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_hd->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_hd_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_hd->getTypeInfo(true), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_hd", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_hd->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_hd_opt", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_hd->getTypeInfo(true), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_list_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_list_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_list_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_list_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_early_hash_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_early_hash_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_hash_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, q2_gen_late_hash_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_opt_list_opt_en", spn_take_val, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo, 1, q2_gen_late_opt_list_opt_en->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_gen_late_opt_hash_opt_hd", spn_take_val, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo, 1, q2_gen_late_opt_hash_opt_hd->getTypeInfo(), QORE_PARAM_NO_ARG, "g");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_prebuilt_list_en", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, prebuilt_late_list_en, QORE_PARAM_NO_ARG, "l");
    SpnQOuter2.addBuiltinVariant(nullptr, "spn_take_prebuilt_hash_hd", spn_take_val, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, prebuilt_late_hash_hd, QORE_PARAM_NO_ARG, "h");
    SpnUser.addNamespace(new QoreNamespace("UX"));
    SpnQUser.addNamespace(new QoreNamespace("UX"));

    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_new", f_spn_stress_new, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_attach", f_spn_stress_attach, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "p", bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_path", f_spn_stress_path, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_hd_type_path", f_spn_stress_hd_type_path, QCF_NO_FLAGS,
        QDOM_DEFAULT, stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_en_type_path", f_spn_stress_en_type_path, QCF_NO_FLAGS,
        QDOM_DEFAULT, stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_union_type_path", f_spn_stress_union_type_path, QCF_NO_FLAGS,
        QDOM_DEFAULT, stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    SpnOuter.addBuiltinVariant(nullptr, "spn_stress_union_opt_type_path", f_spn_stress_union_opt_type_path,
        QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
}

void aotspnprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    // SpnOuter is attached BEFORE SpnQOuter2 (early-arg order); SpnOther is attached AFTER SpnQOuter2 (late-arg order)
    rns->addNamespace(SpnOuter.copy());
    rns->addNamespace(SpnUser.copy());
    qns->addNamespace(SpnQUser.copy());
    qns->addNamespace(SpnQOuter.copy());
    qns->addNamespace(SpnQOuter2.copy());
    // Probe paths while SpnQOuter2 is located but SpnOther is not yet attached: must not freeze intermediate paths
    (void)qore_type_get_path(q2_gen_late_en->getTypeInfo());
    (void)qore_type_get_path(q2_gen_late_hd->getTypeInfo());
    (void)qore_type_get_path(q2_gen_late_list_en->getTypeInfo());
    (void)qore_type_get_path(q2_gen_late_hash_en->getTypeInfo());
    (void)qore_type_get_path(q2_gen_late_opt_list_opt_en->getTypeInfo());
    (void)qore_type_get_path(q2_gen_late_opt_hash_opt_hd->getTypeInfo());
    (void)qore_type_get_path(prebuilt_late_list_en);
    (void)qore_type_get_path(prebuilt_late_hash_hd);
    rns->addNamespace(SpnOther.copy());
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
