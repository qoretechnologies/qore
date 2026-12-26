/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file pendingprobe-module.cpp test binary module for the pending class types of QorePendingClass.h (qore#7703)

    Test scaffolding for pending class types: the module \c pendingprobe is built into the build tree but never
    installed.  Like the jni module, which uses a pending class type in the signatures of a class while the class it
    names is created by another thread, it creates the pending class of \c ::PendingProbe::Target when it is
    initialized and uses its types in the signatures, members and static variables of \c PendingProbe::Holder (and the
    real types of \c Target in the same declarations of \c PendingProbe::RefHolder, for the comparisons), and in the
    compound types \c softlist<*Target> and <tt>*union<int, string, *Target></tt>.  \c Target itself is published at
    once, so that the tests can pass an object of it while the pending class is not bound yet; the pending class is
    bound only when the test calls <tt>PendingProbe::bind()</tt>, which is the module's commit.

    Namespace \c PendingProbe:
    - class \c Target, \c Other (another class), \c ConcTarget (for the concurrent test)
    - class \c Holder: methods <tt>take(Target t): string</tt>, <tt>takeOpt(*Target t): bool</tt>,
      <tt>echo(*Target t): *Target</tt>, <tt>takeList(softlist<*Target> l): int</tt>,
      <tt>takeUnion(*union<int, string, *Target> v): string</tt>, <tt>pick(*Target t): string</tt> and
      <tt>pick(int i): string</tt>, the static method <tt>stake(Target t): string</tt>, the member <tt>*Target tgt</tt>
      and the static variable <tt>*Target stgt</tt>
    - class \c RefHolder: the same, with the types of \c Target
    - class \c ConcHolder: <tt>static take(ConcTarget t): bool</tt>, <tt>static takeList(softlist<*ConcTarget> l):
      int</tt>, <tt>static takeUnion(*union<int, *ConcTarget> v): bool</tt>, with the pending class of \c ConcTarget
    - functions: <tt>takeTarget(Target t): string</tt>, <tt>bind(): int</tt>, <tt>checkBind(): int</tt>,
      <tt>isBound(): bool</tt>, <tt>boundPath(): *string</tt>, <tt>info(): hash</tt>, <tt>typeChecks(): hash</tt>,
      <tt>signatures(): hash</tt>, <tt>bindOther(bool check): int</tt> (\c Other: path mismatch),
      <tt>bindObjectClass(object o, bool check): int</tt>, <tt>bindSamePath(bool check): int</tt> (another class
      with the path of \c Target), <tt>bindNull(): int</tt>, <tt>createPending(*string path): string</tt>,
      <tt>unboundLifetime(): hash</tt>, <tt>bindConc(): int</tt>, <tt>concBound(): bool</tt>
    - functions for the uniqueness of a path in its scope: <tt>holdPending(string path, bool scoped): int</tt> (a
      pending class kept by handle), <tt>refPending(int id): int</tt> (another reference, by its own handle),
      <tt>releasePending(int id)</tt>, <tt>heldInfo(int id): hash</tt>,
      <tt>retryBind(int id): hash</tt> (binding after a class built for it was discarded)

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

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
//! the namespace of the module
QoreNamespace* module_ns = nullptr;
//! the pending class of ::PendingProbe::Target and of ::PendingProbe::ConcTarget
QorePendingClass* pending = nullptr;
QorePendingClass* conc_pending = nullptr;
//! the classes (the originals, in module_ns)
QoreClass* target_cls = nullptr;
QoreClass* other_cls = nullptr;
QoreClass* conc_target_cls = nullptr;
QoreClass* holder_cls = nullptr;
QoreClass* ref_holder_cls = nullptr;
//! the compound types of the pending class and of the class
const QoreTypeInfo* pending_softlist = nullptr;
const QoreTypeInfo* pending_union = nullptr;
const QoreTypeInfo* target_softlist = nullptr;
const QoreTypeInfo* target_union = nullptr;

//! the types of the pending class when it was created, for info()
const QoreTypeInfo* init_type = nullptr;
const QoreTypeInfo* init_or_nothing_type = nullptr;
//! a namespace of the module, with no Program, deleted when it is deleted: the classes of bindSamePath() and of
//! spelling()
QoreNamespace* extra_ns = nullptr;
QoreClass* same_path_cls = nullptr;
QoreClass* unrooted_cls = nullptr;

constexpr const char* TargetPath = "::PendingProbe::Target";
constexpr const char* ConcTargetPath = "::PendingProbe::ConcTarget";

//! the private data of Holder and RefHolder objects
class HolderData : public AbstractPrivateData {
};

void holder_constructor(QoreObject* self, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    self->setPrivate(holder_cls->getID(), new HolderData);
}

void ref_holder_constructor(QoreObject* self, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    self->setPrivate(ref_holder_cls->getID(), new HolderData);
}

//! the private data of the objects of the target classes
class TargetData : public AbstractPrivateData {
};

void target_constructor(const QoreMethod& method, const void*, QoreObject* self, const QoreListNode*,
        RuntimeConfig&, ExceptionSink*) {
    self->setPrivate(method.getClass()->getID(), new TargetData);
}

QoreValue m_target_name(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return new QoreStringNode("target");
}

//! adds the constructor and the method name() to a target class
void add_target_declarations(QoreClass* qc) {
    qc->addConstructor(nullptr, target_constructor);
    qc->addMethod("name", m_target_name, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo);
}

QoreValue describe(const QoreValue& v) {
    if (v.isNothing()) {
        return new QoreStringNode("nothing");
    }
    if (v.getType() == NT_OBJECT) {
        return new QoreStringNodeMaker("object %s", v.get<const QoreObject>()->getClassName());
    }
    return new QoreStringNode(v.getTypeName());
}

QoreValue m_take(QoreObject*, AbstractPrivateData*, const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return describe(get_param_value(args, 0));
}

QoreValue m_take_opt(QoreObject*, AbstractPrivateData*, const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return !get_param_value(args, 0).isNothing();
}

QoreValue m_echo(QoreObject*, AbstractPrivateData*, const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return get_param_value(args, 0).refSelf();
}

QoreValue m_take_list(QoreObject*, AbstractPrivateData*, const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    const QoreListNode* l = get_param_value(args, 0).get<const QoreListNode>();
    return static_cast<int64>(l->size());
}

QoreValue m_pick_target(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return new QoreStringNode("target");
}

QoreValue m_pick_int(QoreObject*, AbstractPrivateData*, const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return new QoreStringNode("int");
}

QoreValue s_take(const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return describe(get_param_value(args, 0));
}

QoreValue s_take_bool(const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return get_param_value(args, 0).getType() == NT_OBJECT;
}

QoreValue s_take_list(const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    const QoreListNode* l = get_param_value(args, 0).get<const QoreListNode>();
    return static_cast<int64>(l->size());
}

//! adds the declarations of Holder and RefHolder, with the types given
void add_holder_declarations(QoreClass* qc, const QoreTypeInfo* ti, const QoreTypeInfo* oti, const QoreTypeInfo* sl,
        const QoreTypeInfo* un) {
    qc->addMethod("take", m_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, ti, QORE_PARAM_NO_ARG,
        "t");
    qc->addMethod("takeOpt", m_take_opt, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, oti,
        QORE_PARAM_NO_ARG, "t");
    qc->addMethod("echo", m_echo, Public, QCF_NO_FLAGS, QDOM_DEFAULT, oti, 1, oti, QORE_PARAM_NO_ARG, "t");
    qc->addMethod("takeList", m_take_list, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, sl,
        QORE_PARAM_NO_ARG, "l");
    qc->addMethod("takeUnion", m_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, un,
        QORE_PARAM_NO_ARG, "v");
    qc->addMethod("pick", m_pick_target, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, oti,
        QORE_PARAM_NO_ARG, "t");
    qc->addMethod("pick", m_pick_int, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "i");
    qc->addStaticMethod("stake", s_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, ti,
        QORE_PARAM_NO_ARG, "t");
    qc->addMethod("pass", m_echo, Public, QCF_NO_FLAGS, QDOM_DEFAULT, ti, 1, ti, QORE_PARAM_NO_ARG, "t");
    qc->addMember("tgt", Public, oti);
    qc->addBuiltinStaticVar("stgt", QoreValue(), Public, oti);
}

QoreValue f_take_target(const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return describe(get_param_value(args, 0));
}

QoreValue f_bind(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    return static_cast<int64>(pending->bind(target_cls, xsink));
}

QoreValue f_check_bind(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    return static_cast<int64>(pending->checkBind(target_cls, xsink));
}

QoreValue f_is_bound(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return pending->isBound();
}

QoreValue f_bound_path(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    const QoreClass* qc = pending->getClass();
    if (!qc) {
        return QoreValue();
    }
    // the class bound is the class that the type of Target names
    assert(qc == typeInfoGetUniqueReturnClass(target_cls->getTypeInfo()));
    return new QoreStringNode(qc->getPath());
}

QoreValue f_info(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("path", new QoreStringNode(pending->getPath()), xsink);
    h->setKeyValue("name", new QoreStringNode(pending->getName()), xsink);
    // the types are the same objects for the whole life of the pending class, before and after it is bound
    h->setKeyValue("stable_types", pending->getTypeInfo() == init_type
        && pending->getTypeInfo(true) == init_or_nothing_type && init_type != init_or_nothing_type, xsink);
    h->setKeyValue("global", pending->getProgram() == nullptr, xsink);
    return h.release();
}

//! adds the comparisons of two types under \a prefix
void add_type_comparison(QoreHashNode* h, const char* prefix, const QoreTypeInfo* p, const QoreTypeInfo* t,
        ExceptionSink* xsink) {
    std::string k(prefix);
    h->setKeyValue((k + "_name").c_str(), new QoreStringNode(type_get_name(p)), xsink);
    h->setKeyValue((k + "_target_name").c_str(), new QoreStringNode(type_get_name(t)), xsink);
    h->setKeyValue((k + "_path").c_str(), new QoreStringNode(qore_type_get_path(p)), xsink);
    h->setKeyValue((k + "_target_path").c_str(), new QoreStringNode(qore_type_get_path(t)), xsink);
    h->setKeyValue((k + "_equal").c_str(), qore_type_equal(p, t) && qore_type_equal(t, p), xsink);
    h->setKeyValue((k + "_accepts").c_str(), static_cast<int64>(typeInfoAcceptsType(p, t)), xsink);
    h->setKeyValue((k + "_target_accepts").c_str(), static_cast<int64>(typeInfoAcceptsType(t, p)), xsink);
    h->setKeyValue((k + "_assignable").c_str(), qore_type_is_assignable_from(t, p), xsink);
    h->setKeyValue((k + "_output_compatible").c_str(), qore_type_is_output_compatible(t, p), xsink);
}

QoreValue f_type_checks(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    add_type_comparison(*h, "type", pending->getTypeInfo(), target_cls->getTypeInfo(), xsink);
    add_type_comparison(*h, "or_nothing", pending->getTypeInfo(true), target_cls->getOrNothingTypeInfo(), xsink);
    add_type_comparison(*h, "softlist", pending_softlist, target_softlist, xsink);
    add_type_comparison(*h, "union", pending_union, target_union, xsink);
    // the or-nothing type of the type of the pending class is its or-nothing type, or, once it is bound, the class's
    const QoreTypeInfo* on = qore_get_or_nothing_type(pending->getTypeInfo());
    h->setKeyValue("or_nothing_of_type", new QoreStringNode(on == pending->getTypeInfo(true) ? "pending"
        : (on == target_cls->getOrNothingTypeInfo() ? "target" : "other")), xsink);
    // the class that the type returns: a placeholder with the name and the path of the class until it is bound
    const QoreClass* qc = typeInfoGetUniqueReturnClass(pending->getTypeInfo());
    h->setKeyValue("return_class_is_target", qc == typeInfoGetUniqueReturnClass(target_cls->getTypeInfo()), xsink);
    h->setKeyValue("return_class_path", qc ? new QoreStringNode(qc->getPath()) : QoreValue(), xsink);
    return h.release();
}

//! returns the signatures of the variants of the methods of a class, by method
QoreHashNode* method_signatures(const QoreClass* qc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    for (const char* name : {"take", "takeOpt", "echo", "takeList", "takeUnion", "pick", "stake"}) {
        const QoreMethod* m = qc->findLocalMethod(name);
        if (!m) {
            m = qc->findLocalStaticMethod(name);
        }
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
        if (m) {
            QoreExternalFunctionIterator i(*m->getFunction());
            while (i.next()) {
                l->push(new QoreStringNode(i.getVariant()->getSignatureText()), xsink);
            }
        }
        h->setKeyValue(name, l.release(), xsink);
    }
    return h.release();
}

QoreValue f_signatures(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("holder", method_signatures(holder_cls, xsink), xsink);
    h->setKeyValue("ref_holder", method_signatures(ref_holder_cls, xsink), xsink);
    return h.release();
}

QoreValue f_bind_other(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool check = get_param_value(args, 0).getAsBool();
    return static_cast<int64>(check ? pending->checkBind(other_cls, xsink) : pending->bind(other_cls, xsink));
}

QoreValue f_bind_object_class(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    const QoreObject* o = get_param_value(args, 0).get<const QoreObject>();
    bool check = get_param_value(args, 1).getAsBool();
    QoreClass* qc = const_cast<QoreClass*>(o->getClass());
    return static_cast<int64>(check ? pending->checkBind(qc, xsink) : pending->bind(qc, xsink));
}

QoreValue f_bind_same_path(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool check = get_param_value(args, 0).getAsBool();
    // another builtin class with the name and the path of Target, which lives as long as the module
    return static_cast<int64>(check ? pending->checkBind(same_path_cls, xsink)
        : pending->bind(same_path_cls, xsink));
}

QoreValue f_bind_null(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    return static_cast<int64>(pending->bind(nullptr, xsink));
}

QoreValue f_create_pending(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    QoreValue v = get_param_value(args, 0);
    const QoreStringNode* path = v.getType() == NT_STRING ? v.get<const QoreStringNode>() : nullptr;
    QorePendingClass* p = qore_create_pending_class(path ? path->c_str() : nullptr, xsink);
    if (!p) {
        return QoreValue();
    }
    QoreStringNode* rv = new QoreStringNode(p->getName());
    p->deref();
    return rv;
}

QoreValue f_unbound_lifetime(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    // a pending class that is never bound, used in the declarations of a class that is freed before its handle is
    // released, and in compound types, which are kept until library cleanup as the types of the pending class are
    QorePendingClass* p = qore_create_pending_class("::PendingProbeScenario::Never", xsink);
    if (!p) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    {
        std::unique_ptr<QoreNamespace> ns(new QoreNamespace("PendingProbeScenario"));
        QoreClass* qc = new QoreBuiltinClass("User", "::PendingProbeScenario::User");
        const QoreTypeInfo* sl = qore_get_complex_softlist_type(qore_get_or_nothing_type(p->getTypeInfo()));
        type_vec_t members = {bigIntTypeInfo, stringTypeInfo, p->getTypeInfo(true)};
        const QoreTypeInfo* un = qore_get_union_or_nothing_type(members);
        qc->addStaticMethod("take", s_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, p->getTypeInfo(true), 1,
            p->getTypeInfo(), QORE_PARAM_NO_ARG, "t");
        qc->addStaticMethod("takeList", s_take_list, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, sl,
            QORE_PARAM_NO_ARG, "l");
        qc->addStaticMethod("takeUnion", s_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1, un,
            QORE_PARAM_NO_ARG, "v");
        qc->addMember("x", Public, p->getTypeInfo(true));
        qc->addBuiltinStaticVar("s", QoreValue(), Public, p->getTypeInfo(true));
        ns->addSystemClass(qc);
        h->setKeyValue("softlist", new QoreStringNode(type_get_name(sl)), xsink);
        h->setKeyValue("union", new QoreStringNode(type_get_name(un)), xsink);
        h->setKeyValue("bound", p->isBound(), xsink);
        // the class and its namespace are freed here, while the pending class is not bound
    }
    p->deref();
    return h.release();
}

QoreValue f_bind_conc(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    return static_cast<int64>(conc_pending->bind(conc_target_cls, xsink));
}

QoreValue f_conc_bound(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    return conc_pending->isBound();
}
}

//! compares the compound types made from the types of the pending class now with those made from the class's
QoreValue f_type_checks_now(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    const QoreTypeInfo* p = pending->getTypeInfo();
    const QoreTypeInfo* po = pending->getTypeInfo(true);
    const QoreTypeInfo* t = target_cls->getTypeInfo();
    const QoreTypeInfo* to = target_cls->getOrNothingTypeInfo();
    add_type_comparison(*h, "softlist", qore_get_complex_softlist_type(qore_get_or_nothing_type(p)),
        qore_get_complex_softlist_type(qore_get_or_nothing_type(t)), xsink);
    add_type_comparison(*h, "list", qore_get_complex_list_type(p), qore_get_complex_list_type(t), xsink);
    add_type_comparison(*h, "hash", qore_get_complex_hash_type(po), qore_get_complex_hash_type(to), xsink);
    {
        type_vec_t pm = {floatTypeInfo, po};
        type_vec_t tm = {floatTypeInfo, to};
        add_type_comparison(*h, "union", qore_get_union_or_nothing_type(pm), qore_get_union_or_nothing_type(tm),
            xsink);
    }
    return h.release();
}

//! the paths spelled with and without the root namespace
QoreValue f_spelling(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    // the class's path has no "::": a pending class spelled the same way can be bound, one spelled with it cannot
    for (const char* path : {"PendingProbeExtra::Unrooted", "::PendingProbeExtra::Unrooted"}) {
        ExceptionSink sink;
        QorePendingClass* p = qore_create_pending_class(path, &sink);
        if (!p) {
            return QoreValue();
        }
        int rc = p->checkBind(unrooted_cls, &sink);
        std::string key = path[0] == ':' ? "rooted" : "unrooted";
        if (!rc) {
            rc = p->bind(unrooted_cls, &sink);
        }
        h->setKeyValue((key + "_rc").c_str(), static_cast<int64>(rc), xsink);
        if (rc) {
            QoreValue desc = sink.getExceptionDesc();
            h->setKeyValue((key + "_err").c_str(), desc.refSelf(), xsink);
            sink.clear();
        } else {
            h->setKeyValue((key + "_name").c_str(), new QoreStringNode(type_get_name(p->getTypeInfo())), xsink);
            h->setKeyValue((key + "_path").c_str(), new QoreStringNode(qore_type_get_path(p->getTypeInfo())),
                xsink);
            h->setKeyValue((key + "_equal").c_str(), qore_type_equal(p->getTypeInfo(), unrooted_cls->getTypeInfo()),
                xsink);
        }
        p->deref();
    }
    return h.release();
}

//! jniGlobal(): binds a global pending class to a class created for the calling Program and published in a namespace
//! of no Program, as the jni module publishes its global classes: checkBind() with will_be_global before the
//! publication, bind() after it
QoreValue f_jni_global(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    static std::atomic<int64> seq{0};
    std::string name = "JniGlobal" + std::to_string(++seq);
    std::string path = "PendingProbeExtra::" + name;
    QorePendingClass* p = qore_create_pending_class(path.c_str(), xsink);
    if (!p) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    QoreClass* qc = new QoreBuiltinClass(getProgram(), name.c_str(), path.c_str());
    {
        // the default form judges the class as it is now: a class of the Program
        ExceptionSink sink;
        h->setKeyValue("check_now", static_cast<int64>(p->checkBind(qc, &sink)), xsink);
        if (sink) {
            h->setKeyValue("check_now_err", sink.getExceptionDesc().refSelf(), xsink);
            sink.clear();
        }
    }
    h->setKeyValue("check_global", static_cast<int64>(p->checkBind(qc, xsink, true)), xsink);
    // publication in a namespace of no Program, which clears the class's Program, then the binding
    extra_ns->addSystemClass(qc);
    h->setKeyValue("bind", static_cast<int64>(p->bind(qc, xsink)), xsink);
    h->setKeyValue("bound", p->getClass() == typeInfoGetUniqueReturnClass(qc->getTypeInfo()), xsink);
    h->setKeyValue("equal", qore_type_equal(p->getTypeInfo(), qc->getTypeInfo()), xsink);
    p->deref();
    return h.release();
}

//! jniGlobalErrors(object o): checkBind() with will_be_global for a class that is not a builtin class (the class of
//! \a o), for a class whose path is another, and for a pending class of a Program; returns the descriptions
QoreValue f_jni_global_errors(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    const QoreObject* o = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    auto record = [&](const char* key, QorePendingClass* p, const QoreClass* qc) {
        ExceptionSink sink;
        int rc = p->checkBind(qc, &sink, true);
        h->setKeyValue(key, rc ? sink.getExceptionDesc().refSelf() : QoreValue(), xsink);
        sink.clear();
    };
    {
        QorePendingClass* p = qore_create_pending_class(o->getClass()->getPath(), xsink);
        if (!p) {
            return QoreValue();
        }
        record("user_class", p, o->getClass());
        p->deref();
    }
    {
        QorePendingClass* p = qore_create_pending_class("PendingProbeExtra::Mismatch", xsink);
        if (!p) {
            return QoreValue();
        }
        QoreClass* qc = new QoreBuiltinClass(getProgram(), "Other", "PendingProbeExtra::Other2");
        record("path", p, qc);
        // freed with the namespace
        std::unique_ptr<QoreNamespace> ns(new QoreNamespace("PendingProbeMismatch"));
        ns->addSystemClass(qc);
        p->deref();
    }
    {
        QorePendingClass* p = qore_create_program_pending_class(getProgram(), "PendingProbeExtra::Scoped", xsink);
        if (!p) {
            return QoreValue();
        }
        QoreClass* qc = new QoreBuiltinClass(getProgram(), "Scoped", "PendingProbeExtra::Scoped");
        record("scoped", p, qc);
        // the scoped form passes before the publication of a class created for the Program
        ExceptionSink sink;
        h->setKeyValue("scoped_check", static_cast<int64>(p->checkBind(qc, &sink)), xsink);
        sink.clear();
        std::unique_ptr<QoreNamespace> ns(new QoreNamespace("PendingProbeScoped"));
        ns->addSystemClass(qc);
        p->deref();
    }
    return h.release();
}

// --- Program-scoped pending classes -------------------------------------------------------------------------------

//! the classes and the pending class of a Program-scoped scenario, by Program
/** The calling Program's namespace PendingLocal gets the class Holder, whose static methods use the types of the
    pending class of ::PendingLocal::Target, which the module creates for the Program; Target is created for the
    Program and added to the namespace when it is published (by localBind(), or by localSetup() at once)
*/
struct LocalScope {
    int64 id;
    QorePendingClass* pending = nullptr;
    QoreClass* target = nullptr;
    QoreNamespace* ns = nullptr;
    bool published = false;
    //! the unions made by localMakeUnions()
    std::vector<const QoreTypeInfo*> unions;
};

std::mutex local_lock;
std::map<QoreProgram*, LocalScope> local_scopes;
int64 local_seq = 0;

constexpr const char* LocalTargetPath = "::PendingLocal::Target";

QoreValue s_local_take(const QoreListNode* args, RuntimeConfig&, ExceptionSink*) {
    return get_param_value(args, 0).getType() == NT_OBJECT;
}

//! called when a Program is deleted: the module's reference to the pending class is released, and a target class
//! that was not published is deleted
void local_program_cleanup(QoreProgram* pgm) {
    QorePendingClass* p = nullptr;
    QoreClass* target = nullptr;
    {
        std::lock_guard<std::mutex> al(local_lock);
        auto i = local_scopes.find(pgm);
        if (i == local_scopes.end()) {
            return;
        }
        p = i->second.pending;
        if (!i->second.published) {
            target = i->second.target;
        }
        local_scopes.erase(i);
    }
    if (target) {
        // a class is deleted with the namespace that it is in
        std::unique_ptr<QoreNamespace> ns(new QoreNamespace("PendingLocalUnpublished"));
        ns->addSystemClass(target);
    }
    if (p) {
        p->deref();
    }
}

LocalScope* find_local(ExceptionSink* xsink) {
    auto i = local_scopes.find(getProgram());
    if (i == local_scopes.end()) {
        xsink->raiseException("PENDING-PROBE-ERROR", "localSetup() was not called in this Program");
        return nullptr;
    }
    return &i->second;
}

//! localSetup(bool publish): creates the scenario in the calling Program; with \a publish, Target is published at
//! once, before the pending class is bound
QoreValue f_local_setup(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool publish = get_param_value(args, 0).getAsBool();
    QoreProgram* pgm = getProgram();
    std::lock_guard<std::mutex> al(local_lock);
    if (local_scopes.find(pgm) != local_scopes.end()) {
        xsink->raiseException("PENDING-PROBE-ERROR", "localSetup() was called already in this Program");
        return QoreValue();
    }
    QorePendingClass* p = qore_create_program_pending_class(pgm, LocalTargetPath, xsink);
    if (!p) {
        return QoreValue();
    }
    LocalScope& sc = local_scopes[pgm];
    sc.id = ++local_seq;
    sc.pending = p;
    sc.ns = pgm->getRootNS()->findCreateNamespacePathAll("PendingLocal");

    const QoreTypeInfo* ti = p->getTypeInfo();
    const QoreTypeInfo* oti = p->getTypeInfo(true);
    const QoreTypeInfo* sl = qore_get_complex_softlist_type(qore_get_or_nothing_type(ti));
    type_vec_t members = {bigIntTypeInfo, oti};
    const QoreTypeInfo* un = qore_get_union_or_nothing_type(members);
    QoreClass* holder = new QoreBuiltinClass(pgm, "Holder", "::PendingLocal::Holder");
    holder->addStaticMethod("take", s_local_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, ti,
        QORE_PARAM_NO_ARG, "t");
    holder->addStaticMethod("takeOpt", s_local_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, oti,
        QORE_PARAM_NO_ARG, "t");
    holder->addStaticMethod("takeList", s_take_list, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1, sl,
        QORE_PARAM_NO_ARG, "l");
    holder->addStaticMethod("takeUnion", s_local_take, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, un,
        QORE_PARAM_NO_ARG, "v");
    holder->addMember("tgt", Public, oti);
    sc.ns->addSystemClass(holder);

    sc.target = new QoreBuiltinClass(pgm, "Target", LocalTargetPath);
    add_target_declarations(sc.target);
    if (publish) {
        sc.ns->addSystemClass(sc.target);
        sc.published = true;
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("id", sc.id, xsink);
    h->setKeyValue("softlist", new QoreStringNode(type_get_name(sl)), xsink);
    h->setKeyValue("union", new QoreStringNode(type_get_name(un)), xsink);
    h->setKeyValue("scoped", p->getProgram() == pgm, xsink);
    return h.release();
}

//! localBind(): binds the pending class of the calling Program to its Target and publishes Target
QoreValue f_local_bind(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    // as the jni module publishes a class: the staged phase (checkBind(), before the class is published), then the
    // commit (publication, then bind(), which cannot fail then)
    if (sc->pending->checkBind(sc->target, xsink)) {
        return static_cast<int64>(-1);
    }
    if (!sc->published) {
        sc->ns->addSystemClass(sc->target);
        sc->published = true;
    }
    int rc = sc->pending->bind(sc->target, xsink);
    assert(!rc);
    return static_cast<int64>(rc);
}

//! the pending classes of Programs kept by localKeep()
std::vector<QorePendingClass*> kept;

//! localKeep(): keeps a reference to the pending class of the calling Program, beyond its deletion (as a module whose
//! staged publication outlives the Program does)
QoreValue f_local_keep(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    sc->pending->ref();
    kept.push_back(sc->pending);
    return QoreValue();
}

//! keptChecks(): calls checkBind(), bind() and getProgram() on the pending classes kept by localKeep() (whose Programs
//! are deleted), releases them, and returns a list of hashes with the results
QoreValue f_kept_checks(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::vector<QorePendingClass*> l;
    {
        std::lock_guard<std::mutex> al(local_lock);
        l.swap(kept);
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (QorePendingClass* p : l) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        ExceptionSink sink;
        h->setKeyValue("check", static_cast<int64>(p->checkBind(target_cls, &sink)), xsink);
        if (sink) {
            h->setKeyValue("check_err", sink.getExceptionDesc().refSelf(), xsink);
            sink.clear();
        }
        h->setKeyValue("bind", static_cast<int64>(p->bind(target_cls, &sink)), xsink);
        h->setKeyValue("bind_raised", static_cast<bool>(sink), xsink);
        sink.clear();
        h->setKeyValue("bound", p->isBound(), xsink);
        h->setKeyValue("program", p->getProgram() != nullptr, xsink);
        p->deref();
        rv->push(h.release(), xsink);
    }
    return rv.release();
}

//! localBindUnpublished(): checkBind() and bind() of the pending class of the calling Program to its Target before
//! Target is published (bind() requires a published class)
QoreValue f_local_bind_unpublished(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    ExceptionSink sink;
    h->setKeyValue("check", static_cast<int64>(sc->pending->checkBind(sc->target, &sink)), xsink);
    sink.clear();
    h->setKeyValue("bind", static_cast<int64>(sc->pending->bind(sc->target, &sink)), xsink);
    if (sink) {
        h->setKeyValue("bind_err", sink.getExceptionDesc().refSelf(), xsink);
        sink.clear();
    }
    h->setKeyValue("bound", sc->pending->isBound(), xsink);
    return h.release();
}

//! localBound(): true if the pending class of the calling Program is bound
QoreValue f_local_bound(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    return sc ? QoreValue(sc->pending->isBound()) : QoreValue();
}

//! localBindForeign(int id, bool check): binds the pending class of the calling Program to the Target of the
//! scenario \a id of another Program
QoreValue f_local_bind_foreign(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 id = get_param_value(args, 0).getAsBigInt();
    bool check = get_param_value(args, 1).getAsBool();
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    for (auto& i : local_scopes) {
        if (i.second.id == id) {
            return static_cast<int64>(check ? sc->pending->checkBind(i.second.target, xsink)
                : sc->pending->bind(i.second.target, xsink));
        }
    }
    xsink->raiseException("PENDING-PROBE-ERROR", "no scenario %lld", (long long)id);
    return QoreValue();
}

//! localBindGlobal(bool check): binds the pending class of the calling Program to a global class with its path (the
//! class of spelling(), as a class of no Program)
QoreValue f_local_bind_global(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool check = get_param_value(args, 0).getAsBool();
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    // a builtin class of no Program with the path of the local Target
    static QoreNamespace* gns = nullptr;
    static QoreClass* gcls = nullptr;
    if (!gcls) {
        gns = extra_ns->findCreateNamespacePathAll("PendingLocalGlobal");
        gcls = new QoreBuiltinClass("Target", LocalTargetPath);
        gns->addSystemClass(gcls);
    }
    return static_cast<int64>(check ? sc->pending->checkBind(gcls, xsink) : sc->pending->bind(gcls, xsink));
}

//! globalBindLocal(bool check): binds a global pending class with the path of the local Target to the Target of
//! the calling Program
QoreValue f_global_bind_local(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    bool check = get_param_value(args, 0).getAsBool();
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    QorePendingClass* p = qore_create_pending_class(LocalTargetPath, xsink);
    if (!p) {
        return QoreValue();
    }
    int rc = check ? p->checkBind(sc->target, xsink) : p->bind(sc->target, xsink);
    p->deref();
    return static_cast<int64>(rc);
}

//! localMakeUnions(int n): makes \a n unions of the or-nothing type of the pending class of the calling Program with
//! another type each (list<int>, list<list<int>>, ...), which are bound with it if it is bound later; returns their
//! number
QoreValue f_local_make_unions(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 n = get_param_value(args, 0).getAsBigInt();
    const QoreTypeInfo* oti;
    {
        std::lock_guard<std::mutex> al(local_lock);
        LocalScope* sc = find_local(xsink);
        if (!sc) {
            return QoreValue();
        }
        oti = sc->pending->getTypeInfo(true);
    }
    std::vector<const QoreTypeInfo*> made;
    const QoreTypeInfo* t = bigIntTypeInfo;
    for (int64 i = 0; i < n; ++i) {
        t = qore_get_complex_list_type(t);
        type_vec_t members = {oti, t};
        made.push_back(qore_get_union_type(members));
    }
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    sc->unions.insert(sc->unions.end(), made.begin(), made.end());
    return static_cast<int64>(made.size());
}

//! localMakeForeignUnion(object o): makes the union of the or-nothing type of the pending class of the calling Program
//! with the type of the class of \a o, which can belong to another Program, so that the union can be freed with that
//! class while the pending class is not bound (issue #6419); the union is not kept (localChecks() does not read it);
//! returns 1
QoreValue f_local_make_foreign_union(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    const QoreObject* o = get_param_value(args, 0).get<const QoreObject>();
    const QoreTypeInfo* oti;
    {
        std::lock_guard<std::mutex> al(local_lock);
        LocalScope* sc = find_local(xsink);
        if (!sc) {
            return QoreValue();
        }
        oti = sc->pending->getTypeInfo(true);
    }
    type_vec_t members = {oti, o->getClass()->getTypeInfo()};
    qore_get_union_type(members);
    return static_cast<int64>(1);
}

//! the holders of localHoldType(), until releaseHeldTypes() or the module's cleanup
std::vector<std::unique_ptr<QoreExternalTypeDeclRefs>> held_types;

//! localHoldType(): keeps the declarations of a union with a code type that returns the pending class of the calling
//! Program (<tt>union<int, code<Target()>></tt>), as a reflection object of that type does, but not the Program
QoreValue f_local_hold_type(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    type_vec_t members = {bigIntTypeInfo, qore_get_complex_code_type(sc->pending->getTypeInfo(), type_vec_t())};
    held_types.push_back(std::make_unique<QoreExternalTypeDeclRefs>(qore_get_union_type(members)));
    return QoreValue();
}

//! releaseHeldTypes(): releases the holders of localHoldType()
QoreValue f_release_held_types(const QoreListNode*, RuntimeConfig&, ExceptionSink*) {
    std::vector<std::unique_ptr<QoreExternalTypeDeclRefs>> l;
    {
        std::lock_guard<std::mutex> al(local_lock);
        l.swap(held_types);
    }
    return QoreValue();
}

//! localChecks(): the comparisons of the types of the pending class of the calling Program and of the compound types
//! made from them before (softlist, union-or-nothing) and now with those of its Target; the number of the unions of
//! localMakeUnions() that take Target
QoreValue f_local_checks(const QoreListNode*, RuntimeConfig&, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> al(local_lock);
    LocalScope* sc = find_local(xsink);
    if (!sc) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    const QoreTypeInfo* p = sc->pending->getTypeInfo();
    const QoreTypeInfo* po = sc->pending->getTypeInfo(true);
    const QoreTypeInfo* t = sc->target->getTypeInfo();
    const QoreTypeInfo* to = sc->target->getOrNothingTypeInfo();
    add_type_comparison(*h, "type", p, t, xsink);
    add_type_comparison(*h, "or_nothing", po, to, xsink);
    add_type_comparison(*h, "softlist", qore_get_complex_softlist_type(qore_get_or_nothing_type(p)),
        qore_get_complex_softlist_type(qore_get_or_nothing_type(t)), xsink);
    {
        type_vec_t pm = {bigIntTypeInfo, po};
        type_vec_t tm = {bigIntTypeInfo, to};
        add_type_comparison(*h, "union", qore_get_union_or_nothing_type(pm), qore_get_union_or_nothing_type(tm),
            xsink);
    }
    int64 taking = 0;
    for (const QoreTypeInfo* u : sc->unions) {
        if (qore_type_is_assignable_from(u, t)) {
            ++taking;
        }
    }
    h->setKeyValue("unions", static_cast<int64>(sc->unions.size()), xsink);
    h->setKeyValue("unions_taking_target", taking, xsink);
    return h.release();
}

// --- pending classes held by handle (the uniqueness of a path in its scope) ---------------------------------------

//! the pending classes created by holdPending(), by handle, until releasePending() or the module's cleanup
std::mutex held_lock;
std::map<int64, QorePendingClass*> held;
int64 held_seq = 0;

//! returns the pending class of handle \a id, or nullptr with an exception raised; the caller holds held_lock
QorePendingClass* find_held(int64 id, ExceptionSink* xsink) {
    auto i = held.find(id);
    if (i == held.end()) {
        xsink->raiseException("PENDING-PROBE-ERROR", "no pending class with handle %lld", (long long)id);
        return nullptr;
    }
    return i->second;
}

//! holdPending(string path, bool scoped): creates a pending class (scoped: of the calling Program) and keeps the
//! module's reference to it; returns its handle (the PENDING-CLASS-ERROR of the creation is raised as is)
QoreValue f_hold_pending(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    const QoreStringNode* path = get_param_value(args, 0).get<const QoreStringNode>();
    bool scoped = get_param_value(args, 1).getAsBool();
    QorePendingClass* p = scoped ? qore_create_program_pending_class(getProgram(), path->c_str(), xsink)
        : qore_create_pending_class(path->c_str(), xsink);
    if (!p) {
        return QoreValue();
    }
    std::lock_guard<std::mutex> al(held_lock);
    try {
        held[++held_seq] = p;
    } catch (...) {
        p->deref();
        throw;
    }
    return held_seq;
}

//! refPending(int id): takes another reference of the module to the pending class of handle \a id; returns the handle
//! of the new reference (released with releasePending())
QoreValue f_ref_pending(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 id = get_param_value(args, 0).getAsBigInt();
    std::lock_guard<std::mutex> al(held_lock);
    QorePendingClass* p = find_held(id, xsink);
    if (!p) {
        return QoreValue();
    }
    p->ref();
    try {
        held[++held_seq] = p;
    } catch (...) {
        p->deref();
        throw;
    }
    return held_seq;
}

//! releasePending(int id): releases the module's reference to the pending class of handle \a id
QoreValue f_release_pending(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 id = get_param_value(args, 0).getAsBigInt();
    QorePendingClass* p;
    {
        std::lock_guard<std::mutex> al(held_lock);
        p = find_held(id, xsink);
        if (!p) {
            return QoreValue();
        }
        held.erase(id);
    }
    p->deref();
    return QoreValue();
}

//! heldInfo(int id): the state of the pending class of handle \a id: bound, program (its Program is the calling
//! Program), scoped (it is scoped to a Program that has not released it), path
QoreValue f_held_info(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 id = get_param_value(args, 0).getAsBigInt();
    std::lock_guard<std::mutex> al(held_lock);
    QorePendingClass* p = find_held(id, xsink);
    if (!p) {
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("bound", p->isBound(), xsink);
    h->setKeyValue("scoped", p->getProgram() != nullptr, xsink);
    h->setKeyValue("program", p->getProgram() && p->getProgram() == getProgram(), xsink);
    h->setKeyValue("path", new QoreStringNode(p->getPath()), xsink);
    return h.release();
}

//! the namespace path of a class path (without the leading "::" and the name of the class)
std::string ns_path_of(const std::string& path) {
    std::string ns = path.compare(0, 2, "::") ? path : path.substr(2);
    size_t i = ns.rfind("::");
    return i == std::string::npos ? std::string() : ns.substr(0, i);
}

//! retryBind(int id): binds the pending class of handle \a id after a failed attempt to build its class: a first
//! class with its path (of its Program, or of no Program for a global one) passes checkBind() and is then discarded
//! without being published (as when the module fails to build the class), then a second class with the same path is
//! built, validated, published (in the extra namespace of the module, or in a namespace of the Program) and bound;
//! returns the results
QoreValue f_retry_bind(const QoreListNode* args, RuntimeConfig&, ExceptionSink* xsink) {
    int64 id = get_param_value(args, 0).getAsBigInt();
    std::lock_guard<std::mutex> al(held_lock);
    QorePendingClass* p = find_held(id, xsink);
    if (!p) {
        return QoreValue();
    }
    QoreProgram* pgm = p->getProgram();
    std::string path = p->getPath();
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    {
        QoreClass* first = pgm ? new QoreBuiltinClass(pgm, p->getName(), path.c_str())
            : new QoreBuiltinClass(p->getName(), path.c_str());
        // a global class built at run time is created for the calling Program until it is published in a namespace of
        // no Program: validated as it will be then (will_be_global), as the jni module does
        h->setKeyValue("first_check", static_cast<int64>(p->checkBind(first, xsink, !pgm)), xsink);
        // discarded: a class is deleted with the namespace that it is in
        std::unique_ptr<QoreNamespace> ns(new QoreNamespace("PendingRetryDiscarded"));
        ns->addSystemClass(first);
    }
    if (*xsink) {
        return QoreValue();
    }
    h->setKeyValue("first_bound", p->isBound(), xsink);
    QoreClass* second = pgm ? new QoreBuiltinClass(pgm, p->getName(), path.c_str())
        : new QoreBuiltinClass(p->getName(), path.c_str());
    int rc = p->checkBind(second, xsink, !pgm);
    h->setKeyValue("check", static_cast<int64>(rc), xsink);
    QoreNamespace* ns;
    if (pgm) {
        ns = pgm->getRootNS()->findCreateNamespacePathAll(ns_path_of(path).c_str());
    } else {
        // the global classes of the retries are published in the extra namespace (PendingProbeExtra::<name>)
        assert(ns_path_of(path) == "PendingProbeExtra");
        ns = extra_ns;
    }
    ns->addSystemClass(second);
    if (!rc) {
        rc = p->bind(second, xsink);
    }
    h->setKeyValue("bind", static_cast<int64>(rc), xsink);
    h->setKeyValue("bound", p->getClass() == typeInfoGetUniqueReturnClass(second->getTypeInfo()), xsink);
    h->setKeyValue("equal", qore_type_equal(p->getTypeInfo(), second->getTypeInfo()), xsink);
    return h.release();
}

static void pendingprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    module_ns = new QoreNamespace("PendingProbe");

    pending = qore_create_pending_class(TargetPath, &xsink);
    conc_pending = qore_create_pending_class(ConcTargetPath, &xsink);
    if (xsink) {
        return;
    }

    init_type = pending->getTypeInfo();
    init_or_nothing_type = pending->getTypeInfo(true);

    target_cls = new QoreBuiltinClass("Target", TargetPath);
    add_target_declarations(target_cls);
    extra_ns = new QoreNamespace("PendingProbeExtra");
    same_path_cls = new QoreBuiltinClass("Target", TargetPath);
    extra_ns->addSystemClass(same_path_cls);
    unrooted_cls = new QoreBuiltinClass("Unrooted", "PendingProbeExtra::Unrooted");
    extra_ns->addSystemClass(unrooted_cls);
    other_cls = new QoreBuiltinClass("Other", "::PendingProbe::Other");
    conc_target_cls = new QoreBuiltinClass("ConcTarget", ConcTargetPath);

    pending_softlist = qore_get_complex_softlist_type(qore_get_or_nothing_type(pending->getTypeInfo()));
    target_softlist = qore_get_complex_softlist_type(qore_get_or_nothing_type(target_cls->getTypeInfo()));
    {
        type_vec_t members = {bigIntTypeInfo, stringTypeInfo, pending->getTypeInfo(true)};
        pending_union = qore_get_union_or_nothing_type(members);
    }
    {
        type_vec_t members = {bigIntTypeInfo, stringTypeInfo, target_cls->getOrNothingTypeInfo()};
        target_union = qore_get_union_or_nothing_type(members);
    }

    holder_cls = new QoreBuiltinClass("Holder", "::PendingProbe::Holder");
    holder_cls->addConstructor(holder_constructor);
    add_holder_declarations(holder_cls, pending->getTypeInfo(), pending->getTypeInfo(true), pending_softlist,
        pending_union);

    ref_holder_cls = new QoreBuiltinClass("RefHolder", "::PendingProbe::RefHolder");
    ref_holder_cls->addConstructor(ref_holder_constructor);
    add_holder_declarations(ref_holder_cls, target_cls->getTypeInfo(), target_cls->getOrNothingTypeInfo(),
        target_softlist, target_union);

    QoreClass* conc_holder = new QoreBuiltinClass("ConcHolder", "::PendingProbe::ConcHolder");
    conc_holder->addStaticMethod("take", s_take_bool, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1,
        conc_pending->getTypeInfo(), QORE_PARAM_NO_ARG, "t");
    conc_holder->addStaticMethod("takeList", s_take_list, Public, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        qore_get_complex_softlist_type(qore_get_or_nothing_type(conc_pending->getTypeInfo())), QORE_PARAM_NO_ARG,
        "l");
    {
        type_vec_t members = {bigIntTypeInfo, conc_pending->getTypeInfo(true)};
        conc_holder->addStaticMethod("takeUnion", s_take_bool, Public, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1,
            qore_get_union_or_nothing_type(members), QORE_PARAM_NO_ARG, "v");
    }

    module_ns->addSystemClass(target_cls);
    module_ns->addSystemClass(other_cls);
    module_ns->addSystemClass(conc_target_cls);
    module_ns->addSystemClass(holder_cls);
    module_ns->addSystemClass(ref_holder_cls);
    module_ns->addSystemClass(conc_holder);

    module_ns->addBuiltinVariant("takeTarget", f_take_target, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 1,
        pending->getTypeInfo(), QORE_PARAM_NO_ARG, "t");
    module_ns->addBuiltinVariant("bind", f_bind, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    module_ns->addBuiltinVariant("checkBind", f_check_bind, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    module_ns->addBuiltinVariant("isBound", f_is_bound, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("boundPath", f_bound_path, QCF_NO_FLAGS, QDOM_DEFAULT, stringOrNothingTypeInfo);
    module_ns->addBuiltinVariant("info", f_info, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("typeChecks", f_type_checks, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("signatures", f_signatures, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("bindOther", f_bind_other, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        boolTypeInfo, QORE_PARAM_NO_ARG, "check");
    module_ns->addBuiltinVariant("bindObjectClass", f_bind_object_class, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo,
        2, objectTypeInfo, QORE_PARAM_NO_ARG, "o", boolTypeInfo, QORE_PARAM_NO_ARG, "check");
    module_ns->addBuiltinVariant("bindSamePath", f_bind_same_path, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        boolTypeInfo, QORE_PARAM_NO_ARG, "check");
    module_ns->addBuiltinVariant("bindNull", f_bind_null, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    module_ns->addBuiltinVariant("createPending", f_create_pending, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringOrNothingTypeInfo, 1, stringOrNothingTypeInfo, QORE_PARAM_NO_ARG, "path");
    module_ns->addBuiltinVariant("unboundLifetime", f_unbound_lifetime, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("bindConc", f_bind_conc, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    module_ns->addBuiltinVariant("concBound", f_conc_bound, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("typeChecksNow", f_type_checks_now, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashTypeInfo);
    module_ns->addBuiltinVariant("jniGlobal", f_jni_global, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("jniGlobalErrors", f_jni_global_errors, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "o");
    module_ns->addBuiltinVariant("spelling", f_spelling, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("localSetup", f_local_setup, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo,
        1, boolTypeInfo, QORE_PARAM_NO_ARG, "publish");
    module_ns->addBuiltinVariant("localBind", f_local_bind, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntOrNothingTypeInfo);
    module_ns->addBuiltinVariant("localKeep", f_local_keep, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    module_ns->addBuiltinVariant("keptChecks", f_kept_checks, QCF_NO_FLAGS, QDOM_DEFAULT, listOrNothingTypeInfo);
    module_ns->addBuiltinVariant("localBindUnpublished", f_local_bind_unpublished, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);
    module_ns->addBuiltinVariant("localBound", f_local_bound, QCF_NO_FLAGS, QDOM_DEFAULT, boolOrNothingTypeInfo);
    module_ns->addBuiltinVariant("localBindForeign", f_local_bind_foreign, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntOrNothingTypeInfo, 2, bigIntTypeInfo, QORE_PARAM_NO_ARG, "id", boolTypeInfo, QORE_PARAM_NO_ARG,
        "check");
    module_ns->addBuiltinVariant("localBindGlobal", f_local_bind_global, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntOrNothingTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "check");
    module_ns->addBuiltinVariant("globalBindLocal", f_global_bind_local, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntOrNothingTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "check");
    module_ns->addBuiltinVariant("localMakeUnions", f_local_make_unions, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntOrNothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    module_ns->addBuiltinVariant("localMakeForeignUnion", f_local_make_foreign_union, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntOrNothingTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "o");
    module_ns->addBuiltinVariant("localHoldType", f_local_hold_type, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    module_ns->addBuiltinVariant("releaseHeldTypes", f_release_held_types, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    module_ns->addBuiltinVariant("localChecks", f_local_checks, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoHashOrNothingTypeInfo);

    module_ns->addBuiltinVariant("holdPending", f_hold_pending, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntOrNothingTypeInfo,
        2, stringTypeInfo, QORE_PARAM_NO_ARG, "path", boolTypeInfo, QORE_PARAM_NO_ARG, "scoped");
    module_ns->addBuiltinVariant("refPending", f_ref_pending, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntOrNothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "id");
    module_ns->addBuiltinVariant("releasePending", f_release_pending, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "id");
    module_ns->addBuiltinVariant("heldInfo", f_held_info, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "id");
    module_ns->addBuiltinVariant("retryBind", f_retry_bind, QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "id");

    qore_register_program_cleanup_callback(local_program_cleanup);
}

static void pendingprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    rns->addNamespace(module_ns->copy());
}

static void pendingprobe_module_delete() {
    qore_deregister_program_cleanup_callback(local_program_cleanup);
    for (QorePendingClass* p : kept) {
        p->deref();
    }
    kept.clear();
    held_types.clear();
    for (auto& i : held) {
        i.second->deref();
    }
    held.clear();
    delete module_ns;
    module_ns = nullptr;
    delete extra_ns;
    extra_ns = nullptr;
    // the pending classes are released after the classes whose declarations use their types
    if (pending) {
        pending->deref();
        pending = nullptr;
    }
    if (conc_pending) {
        conc_pending->deref();
        conc_pending = nullptr;
    }
}

extern "C" DLLEXPORT void pendingprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "pendingprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for pending class types";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = pendingprobe_module_init;
    mod_info.ns_init = pendingprobe_module_ns_init;
    mod_info.del = pendingprobe_module_delete;
    mod_info.license = QL_MIT;
}
