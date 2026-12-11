/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file restrictedbuiltinprobe-module.cpp a test binary module that creates builtin classes for the calling Program

    Test scaffolding for the object provenance predicates of SandboxManager for builtin classes (qore#7677): a module
    can create a builtin class for a Program with QoreBuiltinClass(QoreProgram*, ...), which keeps that Program as its
    source Program, as language bridge modules do.  This module is built into the build tree and never installed.

    <tt>RestrictedBuiltinProbe::make()</tt> creates such a class for the calling Program and returns an object of it
    that has no Program of its own (a system object), so that only the source Program of its class tells whose class
    it is.  Its methods \c touch() (in the \c UNCONTROLLED_API domain), \c fsTouch() (\c FILESYSTEM) and
    \c mixedTouch() (both) return @ref True: the uncontrolled API of an object of the class that a Program gives to
    code restricted from it is a capability of that Program, while its other domains are checked against that code
    (qore#7543).  The class <tt>RestrictedBuiltinProbe::StaticProbe</tt>, which no Program owns, has the same
    \c touch() method.  <tt>RestrictedBuiltinProbe::makeField(bool fs)</tt> creates a class of the uncontrolled API
    domain (and of the filesystem domain if \c fs is true) for the calling Program with the member \c field held in
    external storage, whose accessors are decided as its methods are (qore#8026).
    <tt>RestrictedBuiltinProbe::makeDomainField(int domain, bool source = True)</tt> creates a class of the functional
    domains \c domain for the calling Program with the member \c field held in external storage, a member write gate
    and the static variable \c sfield held in external storage, and returns an object of it: if \c source is true,
    the Program is the source Program of the class, which only its objects hold (as with \c makeField(), so its static
    variable is released once it is created), else the class is added to the namespace of the Program, which owns it
    as the Program of its namespace (qore#7540); <tt>RestrictedBuiltinProbe::domainFieldCalls()</tt> returns the number
    of calls of the builtin code of these classes (qore#8026).
    <tt>RestrictedBuiltinProbe::addStatic(string name)</tt> adds the class
    <tt>RestrictedBuiltinProbe::</tt><em>name</em> to the namespace of the calling Program, which owns it (qore#7540),
    with the static methods \c touch() (\c UNCONTROLLED_API) and \c fsTouch() (\c FILESYSTEM), which return
    @ref True: a call of a static method of the class, also through a call reference that another Program calls, is
    decided against the options of that Program (qore#8053).  <tt>RestrictedBuiltinProbe::addOwnedClass(string
    name)</tt> adds such a class with a constructor without arguments (\c UNCONTROLLED_API), one with an \c int
    argument (\c FILESYSTEM), a copy method, the methods \c touch() and \c fsTouch() and the static methods
    \c staticTouch() and \c staticFsTouch(), in the same domains: a call through the reflection API is decided
    against the options of that Program as well (qore#8073); and the methods \c plainTouch() and
    <tt>argTouch(int i)</tt> and the static method \c staticPlainTouch() in the default domain (qore#8098).
    <tt>RestrictedBuiltinProbe::makeOwned(string name)</tt> returns an object of such a class of the calling Program
    that has no Program of its own.
    <tt>RestrictedBuiltinProbe::apiStaticCall()</tt> and <tt>RestrictedBuiltinProbe::apiNormalCall()</tt> call a method
    of a class of a Program with QoreExternalMethodFunction::evalStaticMethod() and evalNormalMethod(), which take the
    Program, \c apiFunctionCall() a function of a Program with QoreExternalFunction::evalFunction(), and
    \c objStaticCall(), \c objNormalCall() and \c classConstruct() with the calls of QoreObject and
    QoreClass that take none, with a fixed variant or one selected for the arguments: such a call is decided against
    the options of the Program that owns the class, as a direct call is (qore#8086); they also call the calls of
    QoreObject and QoreClass that take a variant without one (nullptr), which select it for the arguments (qore#8227).
    <tt>RestrictedBuiltinProbe::addCopyClass(string name, int domain, bool with_copy, bool derived)</tt> adds a class
    in the functional domain \a domain, with a constructor, the method \c plainTouch() (default domain) and a copy
    method if \a with_copy is true, which inherits the class <tt>RestrictedBuiltinProbe::CopyBase</tt> (which no
    Program owns; a constructor, a copy method and \c plainTouch()) if \a derived is true, to the namespace of the
    calling Program, which owns it; and \c apiCopy() copies an object with QoreClass::execCopy(): a copy of an object
    is decided as a direct call of a method through the object is (qore#8108).

    The runtime of every class of the module is declared to enforce the restriction classes of uncontrolled APIs
    (QoreClass::setEnforcedDomains(); qore#7832), as its builtins run no foreign runtime: the uncontrolled API domain
    of its classes is then not refused to code restricted from the file system, the network or external processes.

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

#include <atomic>
#include <cassert>
#include <string>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("RestrictedBuiltinProbe");

//! the private data of the objects of the class, which its methods need
class ProbeData : public AbstractPrivateData {
};

//! the method of the class, in the UNCONTROLLED_API domain as the methods of the classes of language bridges are
QoreValue ProbeClass_touch(const QoreMethod& meth, const void* ptr, QoreObject* self, AbstractPrivateData* pd,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return true;
}

//! a method of the class in the FILESYSTEM domain, which it does not use
QoreValue ProbeClass_fsTouch(const QoreMethod& meth, const void* ptr, QoreObject* self, AbstractPrivateData* pd,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return true;
}

//! a method of the class in both the UNCONTROLLED_API and the FILESYSTEM domains
QoreValue ProbeClass_mixedTouch(const QoreMethod& meth, const void* ptr, QoreObject* self, AbstractPrivateData* pd,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return true;
}

//! declares that the runtime of a class of this module enforces every restriction class of uncontrolled APIs
//! (qore#7832): its builtins run no foreign runtime, so the tests of the owner and caller decisions of its classes are
//! not affected by the refusal of uncontrolled APIs to code restricted from the file system, the network or external
//! processes; set before the class is published
void probe_enforce_restriction_classes(QoreClass& c) {
    int rc = c.setEnforcedDomains(QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS);
    assert(!rc);
    (void)rc;
}

//! the class of the module that no Program owns (a builtin class of a binary module)
QoreClass* StaticProbeClass = nullptr;

//! the constructor of the class that no Program owns
void StaticProbe_constructor(const QoreMethod& meth, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(StaticProbeClass->getID(), new ProbeData);
}

//! returns an object of a builtin class created for the calling Program
QoreValue f_make(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    // the class keeps the calling Program as its source Program; the object holds the class
    QoreClassHolder cls(new QoreBuiltinClass(getProgram(), "ProbeClass", "RestrictedBuiltinProbe::ProbeClass"));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    c->addMethod(nullptr, "touch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, boolTypeInfo);
    c->addMethod(nullptr, "fsTouch", (q_external_method_t)ProbeClass_fsTouch, Public, QCF_NO_FLAGS, QDOM_FILESYSTEM,
        boolTypeInfo);
    c->addMethod(nullptr, "mixedTouch", (q_external_method_t)ProbeClass_mixedTouch, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API | QDOM_FILESYSTEM, boolTypeInfo);
    c->initializeBuiltin();
    return new QoreObject(cls, nullptr, new ProbeData);
}

//! the private data of the objects of the field classes: the external storage of the member \c field
class FieldProbeData : public AbstractPrivateData {
public:
    std::atomic<int64> field{1};
};

QoreValue FieldProbe_get(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        ExceptionSink* xsink) {
    return static_cast<FieldProbeData*>(data)->field.load();
}

void FieldProbe_set(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        QoreValue value, ExceptionSink* xsink) {
    static_cast<FieldProbeData*>(data)->field = value.getAsBigInt();
}

//! returns an object of a builtin class created for the calling Program in the uncontrolled API domain, and also in
//! the filesystem domain if the argument is true, with the member \c field held in external storage, as a Java class
//! of the jni module is (qore#8026)
QoreValue f_makeField(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 domain = QDOM_UNCONTROLLED_API;
    if (get_param_value(args, 0).getAsBool()) {
        domain |= QDOM_FILESYSTEM;
    }
    QoreClassHolder cls(new QoreBuiltinClass(getProgram(), "FieldProbeClass",
        "RestrictedBuiltinProbe::FieldProbeClass", domain));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    c->addBuiltinMemberWithAccessors("field", Public, bigIntTypeInfo, FieldProbe_get, FieldProbe_set);
    c->initializeBuiltin();
    return new QoreObject(cls, nullptr, new FieldProbeData);
}

//! the number of calls of the builtin member code of the classes that makeDomainField() creates
std::atomic<int64> domain_field_calls{0};

//! the number of classes that makeDomainField() created, for their names
std::atomic<int64> domain_field_classes{0};

//! the external storage of the static variable \c sfield of the classes that makeDomainField() creates; lives as
//! long as the process, as the classes can be destroyed after the module's static objects at exit
std::atomic<int64>* const domain_sfield = new std::atomic<int64>(2);

//! the private data of the objects of the classes that makeDomainField() creates
class DomainFieldProbeData : public FieldProbeData {
public:
    //! the last value that the write gate stored
    std::atomic<int64> gated{0};
};

QoreValue DomainField_get(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        ExceptionSink* xsink) {
    ++domain_field_calls;
    return static_cast<DomainFieldProbeData*>(data)->field.load();
}

void DomainField_set(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        QoreValue value, ExceptionSink* xsink) {
    ++domain_field_calls;
    static_cast<DomainFieldProbeData*>(data)->field = value.getAsBigInt();
}

QoreValue DomainField_gate(QoreObject* self, AbstractPrivateData* data, const char* member, QoreValue value,
        QoreMemberWriteOp operation, ExceptionSink* xsink) {
    ++domain_field_calls;
    auto* probe = static_cast<DomainFieldProbeData*>(data);
    if (operation == QoreMemberWriteOp::Assign) {
        probe->gated = value.getAsBigInt();
        return QoreValue();
    }
    return probe->gated.exchange(0);
}

QoreValue DomainField_sget(const QoreClass& cls, const void* ptr, ExceptionSink* xsink) {
    ++domain_field_calls;
    return domain_sfield->load();
}

void DomainField_sset(const QoreClass& cls, const void* ptr, QoreValue val, ExceptionSink* xsink) {
    ++domain_field_calls;
    // the accessor takes ownership of the value
    ValueHolder holder(val, xsink);
    *domain_sfield = holder->getAsBigInt();
}

//! returns an object of a builtin class of the given functional domains created for the calling Program, which owns
//! it, with the member \c field held in external storage, a member write gate and the static variable \c sfield held
//! in external storage (qore#8026)
/** The static variables of a class that only its objects hold are released with its last holder outside them, so the
    static variable of a class created with a source Program is reachable only for one added to a namespace
*/
QoreValue f_makeDomainField(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 domain = get_param_value(args, 0).getAsBigInt();
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "there is no calling Program");
        return QoreValue();
    }
    bool source = get_param_value(args, 1).getAsBool();
    std::string name = "DomainFieldProbe" + std::to_string(++domain_field_classes);
    std::string path = "RestrictedBuiltinProbe::" + name;
    QoreClassHolder cls(source
        ? new QoreBuiltinClass(pgm, name.c_str(), path.c_str(), domain)
        : new QoreBuiltinClass(name.c_str(), path.c_str(), domain));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    c->addBuiltinMemberWithAccessors("field", Public, bigIntTypeInfo, DomainField_get, DomainField_set);
    c->setMemberWriteGate(DomainField_gate);
    c->addBuiltinStaticVarWithAccessors("sfield", Public, bigIntTypeInfo, DomainField_sget, DomainField_sset);
    c->initializeBuiltin();
    if (source) {
        // the object holds the class
        return new QoreObject(c, nullptr, new DomainFieldProbeData);
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    // the namespace takes the class
    ns->addSystemClass(cls.release());
    return new QoreObject(c, nullptr, new DomainFieldProbeData);
}

QoreValue f_domainFieldCalls(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return domain_field_calls.load();
}

//! a static method of the class that addStatic() creates, in the UNCONTROLLED_API or the FILESYSTEM domain
QoreValue OwnedStatic_touch(const QoreMethod& meth, const void* ptr, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    return true;
}

//! adds a builtin class with static methods to the namespace of the calling Program, which owns it (qore#8053)
QoreValue f_addStatic(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreStringNode* name = get_param_value(args, 0).get<const QoreStringNode>();
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "there is no calling Program");
        return QoreValue();
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    if (ns->findLocalClass(name->c_str())) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s exists already", name->c_str());
        return QoreValue();
    }
    std::string path = "RestrictedBuiltinProbe::";
    path += name->c_str();
    // no source Program: the class is owned by the Program of the namespace that it is added to (qore#7540); the
    // holder deletes the class if it is not added to the namespace
    QoreClassHolder cls(new QoreBuiltinClass(name->c_str(), path.c_str()));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    c->addStaticMethod(nullptr, "touch", OwnedStatic_touch, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API,
        boolTypeInfo);
    c->addStaticMethod(nullptr, "fsTouch", OwnedStatic_touch, Public, QCF_NO_FLAGS, QDOM_FILESYSTEM, boolTypeInfo);
    c->initializeBuiltin();
    // the namespace takes the class, which the Program of the namespace owns
    ns->addSystemClass(cls.release());
    return QoreValue();
}

//! the constructor of the class that addOwnedClass() creates: gives the object its private data
void OwnedClass_constructor(const QoreMethod& meth, const void* ptr, QoreObject* self, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(meth.getClass()->getID(), new ProbeData);
}

//! the copy method of the class that addOwnedClass() creates: gives the copy its private data
void OwnedClass_copy(const QoreClass& thisclass, const void* ptr, QoreObject* self, QoreObject* old,
        AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) {
    self->setPrivate(thisclass.getID(), new ProbeData);
}

//! adds a builtin class with constructors, methods and static methods to the namespace of the calling Program,
//! which owns it (qore#8073)
QoreValue f_addOwnedClass(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreStringNode* name = get_param_value(args, 0).get<const QoreStringNode>();
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "there is no calling Program");
        return QoreValue();
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    if (ns->findLocalClass(name->c_str())) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s exists already", name->c_str());
        return QoreValue();
    }
    std::string path = "RestrictedBuiltinProbe::";
    path += name->c_str();
    // no source Program: the class is owned by the Program of the namespace that it is added to; the holder deletes
    // the class if it is not added to the namespace
    QoreClassHolder cls(new QoreBuiltinClass(name->c_str(), path.c_str()));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    // the constructor without arguments is in the UNCONTROLLED_API domain, the one with an int argument in the
    // FILESYSTEM domain
    c->addConstructor(nullptr, (q_external_constructor_t)OwnedClass_constructor, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API);
    c->addConstructor(nullptr, (q_external_constructor_t)OwnedClass_constructor, Public, QCF_NO_FLAGS,
        QDOM_FILESYSTEM, {bigIntTypeInfo}, {QoreValue()}, {"i"});
    c->setCopy(nullptr, OwnedClass_copy);
    c->addMethod(nullptr, "touch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, boolTypeInfo);
    c->addMethod(nullptr, "fsTouch", (q_external_method_t)ProbeClass_fsTouch, Public, QCF_NO_FLAGS, QDOM_FILESYSTEM,
        boolTypeInfo);
    c->addStaticMethod(nullptr, "staticTouch", OwnedStatic_touch, Public, QCF_NO_FLAGS, QDOM_UNCONTROLLED_API,
        boolTypeInfo);
    c->addStaticMethod(nullptr, "staticFsTouch", OwnedStatic_touch, Public, QCF_NO_FLAGS, QDOM_FILESYSTEM,
        boolTypeInfo);
    // methods and a static method in the default domain, one with a parameter for calls with named arguments
    // (qore#8098)
    c->addMethod(nullptr, "plainTouch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    c->addMethod(nullptr, "argTouch", (q_external_method_t)ProbeClass_touch, Public, QCF_NAMED_ARGS, QDOM_DEFAULT,
        boolTypeInfo, {bigIntTypeInfo}, {QoreValue()}, {"i"});
    c->addStaticMethod(nullptr, "staticPlainTouch", OwnedStatic_touch, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    c->initializeBuiltin();
    // the namespace takes the class, which the Program of the namespace owns
    ns->addSystemClass(cls.release());
    return QoreValue();
}

//! returns an object without a Program of its own of a class that addOwnedClass() added to the namespace of the
//! calling Program (qore#8073)
QoreValue f_makeOwned(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreStringNode* name = get_param_value(args, 0).get<const QoreStringNode>();
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "there is no calling Program");
        return QoreValue();
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    QoreClass* cls = ns->findLocalClass(name->c_str());
    if (!cls) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s does not exist", name->c_str());
        return QoreValue();
    }
    return new QoreObject(cls, nullptr, new ProbeData);
}

//! the class of the module that no Program owns and that the classes of addCopyClass() can inherit
QoreClass* CopyBaseClass = nullptr;

//! adds a builtin class with a functional domain, with or without a copy method, that inherits CopyBase or not, to the
//! namespace of the calling Program, which owns it (qore#8108)
QoreValue f_addCopyClass(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const QoreStringNode* name = get_param_value(args, 0).get<const QoreStringNode>();
    int64 domain = get_param_value(args, 1).getAsBigInt();
    bool with_copy = get_param_value(args, 2).getAsBool();
    bool derived = get_param_value(args, 3).getAsBool();
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "there is no calling Program");
        return QoreValue();
    }
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    if (ns->findLocalClass(name->c_str())) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s exists already", name->c_str());
        return QoreValue();
    }
    std::string path = "RestrictedBuiltinProbe::";
    path += name->c_str();
    // no source Program: the class is owned by the Program of the namespace that it is added to
    QoreClassHolder cls(new QoreBuiltinClass(name->c_str(), path.c_str(), domain));
    QoreClass* c = cls;
    probe_enforce_restriction_classes(*c);
    if (derived) {
        // the private data of the object is the base class's as well
        c->addBuiltinVirtualBaseClass(CopyBaseClass);
    }
    c->addConstructor(nullptr, (q_external_constructor_t)OwnedClass_constructor);
    if (with_copy) {
        c->setCopy(nullptr, OwnedClass_copy);
    }
    c->addMethod(nullptr, "plainTouch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    c->initializeBuiltin();
    ns->addSystemClass(cls.release());
    return QoreValue();
}

//! copies an object with the copy call of the public C++ API (qore#8108)
QoreValue f_apiCopy(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    return obj->getClass()->execCopy(obj, xsink);
}

//! returns the Program of a Program object argument, referenced, or nullptr with an exception raised
QoreProgram* probe_get_program(const QoreListNode* args, size_t i, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, i).get<QoreObject>();
    return static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM, xsink));
}

//! returns a method of a class, or nullptr with an exception raised
const QoreMethod* probe_find_method(const QoreClass* cls, const QoreStringNode* name, bool is_static,
        ExceptionSink* xsink) {
    const QoreMethod* m = is_static ? cls->findLocalStaticMethod(name->c_str()) : cls->findLocalMethod(name->c_str());
    if (!m) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s has no %smethod %s", cls->getName(),
            is_static ? "static " : "", name->c_str());
    }
    return m;
}

//! returns the first variant of a method, which the methods of the classes of this module have only one of
const QoreExternalMethodVariant* probe_first_variant(const QoreMethod* m) {
    return reinterpret_cast<const QoreExternalMethodVariant*>(m->getFunction()->getFirstVariant());
}

//! calls a static method of a class that a Program owns with QoreExternalMethodFunction::evalStaticMethod(), which
//! takes the Program (qore#8086); the variant is fixed (the first one) or selected for the arguments
QoreValue f_apiStaticCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> pgm(probe_get_program(args, 0, xsink), xsink);
    if (!pgm) {
        return QoreValue();
    }
    const QoreStringNode* cname = get_param_value(args, 1).get<const QoreStringNode>();
    QoreNamespace* ns = pgm->getRootNS()->findCreateNamespacePathAll("RestrictedBuiltinProbe");
    const QoreClass* cls = ns->findLocalClass(cname->c_str());
    if (!cls) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "class %s does not exist", cname->c_str());
        return QoreValue();
    }
    const QoreMethod* m = probe_find_method(cls, get_param_value(args, 2).get<const QoreStringNode>(), true, xsink);
    if (!m) {
        return QoreValue();
    }
    bool fixed = get_param_value(args, 3).getAsBool();
    return m->getFunction()->evalStaticMethod(fixed ? probe_first_variant(m) : nullptr, nullptr, *pgm, xsink);
}

//! calls a method of an object of a class that a Program owns with QoreExternalMethodFunction::evalNormalMethod(),
//! which takes the Program (qore#8086); the variant is fixed (the first one) or selected for the arguments
QoreValue f_apiNormalCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> pgm(probe_get_program(args, 0, xsink), xsink);
    if (!pgm) {
        return QoreValue();
    }
    QoreObject* obj = get_param_value(args, 1).get<QoreObject>();
    const QoreMethod* m = probe_find_method(obj->getClass(), get_param_value(args, 2).get<const QoreStringNode>(),
        false, xsink);
    if (!m) {
        return QoreValue();
    }
    bool fixed = get_param_value(args, 3).getAsBool();
    return m->getFunction()->evalNormalMethod(obj, fixed ? probe_first_variant(m) : nullptr, nullptr, *pgm, xsink);
}

//! calls a function of a Program with QoreExternalFunction::evalFunction() without a caller, which takes the Program
//! (qore#8086); the variant is fixed (the first one) or selected for the arguments
QoreValue f_apiFunctionCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> pgm(probe_get_program(args, 0, xsink), xsink);
    if (!pgm) {
        return QoreValue();
    }
    const QoreStringNode* fname = get_param_value(args, 1).get<const QoreStringNode>();
    const QoreExternalFunction* f = pgm->findFunction(fname->c_str());
    if (!f) {
        xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "function %s does not exist", fname->c_str());
        return QoreValue();
    }
    bool fixed = get_param_value(args, 2).getAsBool();
    return f->evalFunction(fixed ? f->getFirstVariant() : nullptr, nullptr, *pgm, xsink);
}

//! calls a static method of the class of an object with QoreObject::evalStaticMethod() or
//! QoreObject::evalStaticMethodVariant(), which take no Program; with the fifth argument True, the latter without a
//! variant (nullptr), which selects it for the arguments (qore#8227)
QoreValue f_objStaticCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    const QoreMethod* m = probe_find_method(obj->getClass(), get_param_value(args, 1).get<const QoreStringNode>(),
        true, xsink);
    if (!m) {
        return QoreValue();
    }
    // the overloads with a class context if the fourth argument is True
    bool ctx = get_param_value(args, 3).getAsBool();
    bool null_variant = get_param_value(args, 4).getAsBool();
    if (null_variant || get_param_value(args, 2).getAsBool()) {
        const QoreExternalMethodVariant* v = null_variant ? nullptr : probe_first_variant(m);
        return ctx
            ? QoreObject::evalStaticMethodVariant(*m, obj->getClass(), v, nullptr, xsink)
            : QoreObject::evalStaticMethodVariant(*m, v, nullptr, xsink);
    }
    return ctx
        ? QoreObject::evalStaticMethod(*m, obj->getClass(), nullptr, xsink)
        : QoreObject::evalStaticMethod(*m, nullptr, xsink);
}

//! calls a method of an object with QoreObject::evalMethod() or QoreObject::evalMethodVariant(), which take no
//! Program; with the fifth argument True, the latter without a variant (nullptr), which selects it for the arguments
//! (qore#8227)
QoreValue f_objNormalCall(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    const QoreMethod* m = probe_find_method(obj->getClass(), get_param_value(args, 1).get<const QoreStringNode>(),
        false, xsink);
    if (!m) {
        return QoreValue();
    }
    // the overloads with a class context if the fourth argument is True
    bool ctx = get_param_value(args, 3).getAsBool();
    bool null_variant = get_param_value(args, 4).getAsBool();
    if (null_variant || get_param_value(args, 2).getAsBool()) {
        const QoreExternalMethodVariant* v = null_variant ? nullptr : probe_first_variant(m);
        return ctx
            ? obj->evalMethodVariant(*m, obj->getClass(), v, nullptr, xsink)
            : obj->evalMethodVariant(*m, v, nullptr, xsink);
    }
    return ctx
        ? obj->evalMethod(*m, obj->getClass(), nullptr, xsink)
        : obj->evalMethod(*m, nullptr, xsink);
}

//! creates an object of the class of an object with QoreClass::execConstructor() or
//! QoreClass::execConstructorVariant() (the variant with as many parameters as arguments); returns True
QoreValue f_classConstruct(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = get_param_value(args, 0).get<QoreObject>();
    const QoreClass* cls = obj->getClass();
    bool fixed = get_param_value(args, 1).getAsBool();
    const QoreListNode* cargs = get_param_value(args, 2).get<const QoreListNode>();
    unsigned nargs = cargs ? cargs->size() : 0;
    ReferenceHolder<QoreObject> rv(xsink);
    if (fixed) {
        const QoreMethod* ctor = cls->getConstructor();
        const QoreExternalMethodVariant* v = nullptr;
        QoreExternalFunctionIterator i(*ctor->getFunction());
        while (i.next()) {
            if (i.getVariant()->numParams() == nargs) {
                v = reinterpret_cast<const QoreExternalMethodVariant*>(i.getVariant());
                break;
            }
        }
        if (!v) {
            xsink->raiseException("RESTRICTED-BUILTIN-PROBE-ERROR", "no constructor variant with %u parameters",
                nargs);
            return QoreValue();
        }
        rv = cls->execConstructorVariant(v, cargs, xsink);
    } else {
        // the overload: 0: (args), 1: (args, type info), 2: (class, args, allow_abstract), 3: execConstructorVariant()
        // without a variant (nullptr), which selects it for the arguments (qore#8227)
        switch (get_param_value(args, 3).getAsBigInt()) {
            case 3:
                rv = cls->execConstructorVariant(nullptr, cargs, xsink);
                break;
            case 1:
                rv = cls->execConstructor(cargs, nullptr, xsink);
                break;
            case 2:
                rv = cls->execConstructor(*cls, cargs, false, xsink);
                break;
            default:
                rv = cls->execConstructor(cargs, xsink);
                break;
        }
    }
    return *xsink ? QoreValue() : QoreValue(true);
}

void restrictedbuiltinprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    ProbeNs.addBuiltinVariant(nullptr, "make", f_make, QCF_NO_FLAGS, QDOM_DEFAULT, objectTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "makeField", f_makeField, QCF_NO_FLAGS, QDOM_DEFAULT, objectTypeInfo, 1,
        boolTypeInfo, QORE_PARAM_NO_ARG, "fs");
    ProbeNs.addBuiltinVariant(nullptr, "makeDomainField", f_makeDomainField, QCF_NO_FLAGS, QDOM_DEFAULT,
        objectTypeInfo, 2, bigIntTypeInfo, QORE_PARAM_NO_ARG, "domain", boolTypeInfo, QoreSimpleValue(true),
        "source");
    ProbeNs.addBuiltinVariant(nullptr, "domainFieldCalls", f_domainFieldCalls, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    // a builtin class of the module, which no Program owns, with a method in the UNCONTROLLED_API domain
    StaticProbeClass = new QoreClass("StaticProbe", "RestrictedBuiltinProbe::StaticProbe");
    probe_enforce_restriction_classes(*StaticProbeClass);
    StaticProbeClass->addConstructor(nullptr, (q_external_constructor_t)StaticProbe_constructor);
    StaticProbeClass->addMethod(nullptr, "touch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS,
        QDOM_UNCONTROLLED_API, boolTypeInfo);
    ProbeNs.addSystemClass(StaticProbeClass);
    ProbeNs.addBuiltinVariant(nullptr, "addStatic", f_addStatic, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "name");
    ProbeNs.addBuiltinVariant(nullptr, "addOwnedClass", f_addOwnedClass, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "name");
    ProbeNs.addBuiltinVariant(nullptr, "makeOwned", f_makeOwned, QCF_NO_FLAGS, QDOM_DEFAULT, objectTypeInfo, 1,
        stringTypeInfo, QORE_PARAM_NO_ARG, "name");
    ProbeNs.addBuiltinVariant(nullptr, "apiStaticCall", f_apiStaticCall, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo,
        4, QC_PROGRAM->getTypeInfo(), QORE_PARAM_NO_ARG, "pgm", stringTypeInfo, QORE_PARAM_NO_ARG, "cls",
        stringTypeInfo, QORE_PARAM_NO_ARG, "meth", boolTypeInfo, QORE_PARAM_NO_ARG, "fixed");
    ProbeNs.addBuiltinVariant(nullptr, "apiNormalCall", f_apiNormalCall, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo,
        4, QC_PROGRAM->getTypeInfo(), QORE_PARAM_NO_ARG, "pgm", objectTypeInfo, QORE_PARAM_NO_ARG, "obj",
        stringTypeInfo, QORE_PARAM_NO_ARG, "meth", boolTypeInfo, QORE_PARAM_NO_ARG, "fixed");
    ProbeNs.addBuiltinVariant(nullptr, "apiFunctionCall", f_apiFunctionCall, QCF_NO_FLAGS, QDOM_DEFAULT,
        autoTypeInfo, 3, QC_PROGRAM->getTypeInfo(), QORE_PARAM_NO_ARG, "pgm", stringTypeInfo, QORE_PARAM_NO_ARG,
        "func", boolTypeInfo, QORE_PARAM_NO_ARG, "fixed");
    ProbeNs.addBuiltinVariant(nullptr, "objStaticCall", f_objStaticCall, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo,
        5, objectTypeInfo, QORE_PARAM_NO_ARG, "obj", stringTypeInfo, QORE_PARAM_NO_ARG, "meth", boolTypeInfo,
        QORE_PARAM_NO_ARG, "fixed", boolTypeInfo, QORE_PARAM_NO_ARG, "ctx", boolTypeInfo, QoreSimpleValue(false),
        "null_variant");
    ProbeNs.addBuiltinVariant(nullptr, "objNormalCall", f_objNormalCall, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo,
        5, objectTypeInfo, QORE_PARAM_NO_ARG, "obj", stringTypeInfo, QORE_PARAM_NO_ARG, "meth", boolTypeInfo,
        QORE_PARAM_NO_ARG, "fixed", boolTypeInfo, QORE_PARAM_NO_ARG, "ctx", boolTypeInfo, QoreSimpleValue(false),
        "null_variant");
    // a builtin class of the module, which no Program owns, that the classes of addCopyClass() can inherit
    CopyBaseClass = new QoreClass("CopyBase", "RestrictedBuiltinProbe::CopyBase");
    probe_enforce_restriction_classes(*CopyBaseClass);
    CopyBaseClass->addConstructor(nullptr, (q_external_constructor_t)OwnedClass_constructor);
    CopyBaseClass->setCopy(nullptr, OwnedClass_copy);
    CopyBaseClass->addMethod(nullptr, "plainTouch", (q_external_method_t)ProbeClass_touch, Public, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo);
    ProbeNs.addSystemClass(CopyBaseClass);
    ProbeNs.addBuiltinVariant(nullptr, "addCopyClass", f_addCopyClass, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo,
        4, stringTypeInfo, QORE_PARAM_NO_ARG, "name", bigIntTypeInfo, QORE_PARAM_NO_ARG, "domain", boolTypeInfo,
        QORE_PARAM_NO_ARG, "with_copy", boolTypeInfo, QORE_PARAM_NO_ARG, "derived");
    ProbeNs.addBuiltinVariant(nullptr, "apiCopy", f_apiCopy, QCF_NO_FLAGS, QDOM_DEFAULT, objectTypeInfo, 1,
        objectTypeInfo, QORE_PARAM_NO_ARG, "obj");
    ProbeNs.addBuiltinVariant(nullptr, "classConstruct", f_classConstruct, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo,
        4, objectTypeInfo, QORE_PARAM_NO_ARG, "obj", boolTypeInfo, QORE_PARAM_NO_ARG, "fixed", listTypeInfo,
        QORE_PARAM_NO_ARG, "args", bigIntTypeInfo, QORE_PARAM_NO_ARG, "overload");
}

void restrictedbuiltinprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void restrictedbuiltinprobe_module_delete() {
}
}

extern "C" DLLEXPORT void restrictedbuiltinprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "restrictedbuiltinprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module that creates builtin classes for the calling Program";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = restrictedbuiltinprobe_module_init;
    mod_info.ns_init = restrictedbuiltinprobe_module_ns_init;
    mod_info.del = restrictedbuiltinprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
