/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file AbstractReflectionObject.cpp reflection base class definition */
/*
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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>
#include "AbstractReflectionObject.h"
#include "QC_Class.h"
#include "QC_Type.h"
#include "QC_TypedHash.h"
#include "QC_TypedHashMember.h"
#include "QC_Function.h"
#include "QC_NormalMethod.h"
#include "QC_Namespace.h"
#include "qore_reflection.h"

int get_access(ClassAccess access) {
    switch (access) {
        case Public: return MC_PUBLIC;
        case Private: return MC_PRIVATE;
        case Internal: return MC_PRIVATEINTERNAL;
        case Inaccessible: return 0;
        default: break;
    }
    assert(false);
    return 0;
}

AbstractReflectionObject::AbstractReflectionObject(QoreProgram* pgm) : pgm(pgm) {
    if (pgm) {
        pgm->depRef();
    }
}

AbstractReflectionObject::~AbstractReflectionObject() {
    if (pgm) {
        pgm->depDeref();
    }
}


int reflection_check_program_access(const QoreReflectionCaller& caller, const QoreProgram* pgm, const char* what,
        ExceptionSink* xsink) {
    return caller.checkProgramAccess(pgm, what, xsink);
}

int reflection_check_program_write_access(const QoreReflectionCaller& caller, const QoreProgram* pgm, const char* what,
        ExceptionSink* xsink) {
    return caller.checkProgramAccess(pgm, what, QoreReflectionCaller::Access::Write, xsink);
}

int reflection_check_structural_access(const QoreReflectionCaller& caller, const QoreProgram* pgm, const char* what,
        ExceptionSink* xsink) {
    return caller.checkProgramAccess(pgm, what, QoreReflectionCaller::Access::Structural, xsink);
}

//! returns the restriction classes that the uncontrolled-API runtime of \a cls does not enforce (qore#7832)
static int64 reflection_class_implied_domain(const QoreClass* cls) {
    return (cls->getDomain() & QDOM_UNCONTROLLED_API) ? qore_class_uncontrolled_api_refused_classes(*cls) : 0;
}

//! returns the restriction classes that the uncontrolled-API runtime of \a variant does not enforce (qore#7832)
static int64 reflection_variant_implied_domain(const QoreExternalVariant& variant) {
    return qore_variant_uncontrolled_api_refused_classes(variant);
}

//! returns true if the caller and the target Program allow the functional domain \a dom and the restriction classes
//! \a implied of an uncontrolled API whose runtime does not enforce them (qore#7832)
/** The caller is checked for the classes by its options; the target Program as the builtins check the code of a
    Program (qore_program_refuses_uncontrolled_apis()): a library module's Program that its header trusts with
    uncontrolled APIs does not refuse them for the classes that it has
*/
static bool reflection_allows(const QoreReflectionCaller& caller, int64 dom, int64 implied, const QoreProgram* target,
        bool* caller_refused) {
    if (!caller.allowsDomain(dom, target, caller_refused)) {
        return false;
    }
    if (!implied) {
        return true;
    }
    if (!caller.allowsDomain(implied, nullptr)) {
        if (caller_refused) {
            *caller_refused = true;
        }
        return false;
    }
    if (target
            && qore_program_refuses_uncontrolled_apis(target, QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~implied)) {
        if (caller_refused) {
            *caller_refused = false;
        }
        return false;
    }
    return true;
}

//! returns the restriction classes of \a implied that refuse an uncontrolled API whose runtime does not enforce
//! them (qore#7832): those that the caller restricts and, if the target Program refuses the API, those it restricts
static int64 reflection_denied_implied(const QoreReflectionCaller& caller, int64 implied, const QoreProgram* target) {
    int64 denied = 0;
    for (int i = 0; i < 64; ++i) {
        int64 bit = static_cast<int64>(1ULL << i);
        if ((implied & bit) && !caller.allowsDomain(bit, nullptr)) {
            denied |= bit;
        }
    }
    if (target
            && qore_program_refuses_uncontrolled_apis(target, QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~implied)) {
        denied |= target->getParseOptions().getLo() & implied;
    }
    return denied;
}

int reflection_check_class_call(const QoreReflectionCaller& caller, const QoreClass* cls, const QoreProgram* target,
        bool create, ExceptionSink* xsink) {
    bool caller_refused = false;
    // an uncontrolled API is refused for the restriction classes that its runtime does not enforce (qore#7832)
    if (reflection_allows(caller, cls->getDomain(), reflection_class_implied_domain(cls), target, &caller_refused)) {
        return caller.checkClassCallAccess(cls, target, xsink);
    }
    // the domains of the class that are refused, each checked as the class's domain was, and the restriction classes
    // of an uncontrolled API whose runtime does not enforce them (qore#7832)
    int64 denied = 0;
    int64 dom = cls->getDomain();
    for (int64 bit = 1; bit && bit <= dom; bit <<= 1) {
        bool refused_by_caller = false;
        if ((dom & bit) && !caller.allowsDomain(bit, target, &refused_by_caller)) {
            denied |= bit;
        }
    }
    if (!denied) {
        denied = reflection_denied_implied(caller, reflection_class_implied_domain(cls), target);
    }
    // the message of create_object() when the calling code's restrictions refuse the class, with the refused domains
    // and the options that refuse them (qore#152)
    xsink->raiseException(create ? "CREATE-OBJECT-ERROR" : "INVALID-FUNCTION-ACCESS", "%s sandboxing restrictions "
        "do not allow access to the '%s' class; functional domain: %s",
        caller_refused ? "current Program" : "the class's Program's", cls->getName(),
        qore_describe_functional_domains(denied ? denied : dom).c_str());
    return -1;
}

int reflection_check_class_export(const QoreReflectionCaller& caller, const QoreClass* cls,
        const QoreProgram* target, ExceptionSink* xsink, bool for_write) {
    bool visible = for_write ? caller.canSeeClassForWrite(target, cls) : caller.canSeeClass(target, cls);
    return caller.checkModuleExport(visible, "class", cls->getName(), xsink);
}

//! returns true if code in \a pgm could name the typed hash in the language
static bool reflection_program_can_name_typed_hash(const QoreProgram* pgm, const TypedHashDecl* th) {
    if (!pgm) {
        return false;
    }
    // it is declared in, imported into or inherited by the Program (a module's exported typed hash is imported into
    // the Programs that load the module; a non-exported one, or a parent's that a child does not inherit, is not
    // found there); by identity: a copy of the declaration (imported or inherited) has the same original, a
    // hashdecl with the same path and members declared in another Program does not
    if (th->getProgram() == pgm) {
        return true;
    }
    const QoreNamespace* pns = nullptr;
    const TypedHashDecl* found = pgm->findHashDecl(th->getNamespacePath().c_str(), pns);
    return found && (found == th || found->equal(th));
}

bool reflection_can_see_typed_hash(const QoreReflectionCaller& caller, const TypedHashDecl* th) {
    // a system hashdecl runs no user code, and a runtime hashdecl (qore#2152) has no initializers or namespace to
    // name it by: it is visible to the code that holds its handle
    if (th->isSystem() || th->isRuntime()) {
        return true;
    }
    // the caller could name the typed hash in the language
    return reflection_program_can_name_typed_hash(caller.getProgram(), th);
}

int reflection_check_typed_hash_init(const QoreReflectionCaller& caller, const QoreProgram* target,
        const TypedHashDecl* th, ExceptionSink* xsink, bool for_write) {
    // a typed hash that the caller could name: a cast that it could make itself in the language
    if (reflection_can_see_typed_hash(caller, th)) {
        return 0;
    }
    // otherwise the caller must have access to the Program of the handle, as for any initializer (MemberDefault keeps
    // the base condition for PO-restricted callers while retaining the trusted user-module exception for
    // explicitly-allowed domains, qore#7938)
    if (caller.checkProgramAccess(target, "evaluate typed hash initializers in",
            QoreReflectionCaller::Access::MemberDefault, xsink)) {
        return -1;
    }
    // and a caller to which the language's access rules apply must be able to name it
    if (!(for_write ? caller.appliesWriteMemberAccess() : caller.appliesMemberAccess())) {
        return 0;
    }
    // library module code acts for the application Program that calls it: through a handle of that Program, a typed
    // hash that the Program could name is one whose initializers it could run itself, as when a sandboxed Program
    // passes a member of its own typed hash to DataProvider's HashDataType::addField(), which reads the member's
    // default value (qore#7154).  The application is taken from the thread's call chain only
    // (QoreReflectionCaller::getModuleCallerProgram(), which fails closed with no Program for module code that runs
    // for no application), never from the handle or the typed hash; a handle of any other Program, and a typed hash
    // that the application could not name, are decided by the rules below.  The initializers run under the sandbox
    // and restrictions of the calling code
    if (target) {
        const QoreProgram* app_pgm = caller.getModuleCallerProgram(xsink);
        if (*xsink) {
            return -1;
        }
        if (app_pgm == target && reflection_program_can_name_typed_hash(app_pgm, th)) {
            return 0;
        }
    }
    // the Program that declares the typed hash can be another one than that of the handle, and it can be deleted in
    // another thread meanwhile: it is retained before its options are read, so that its object stays allocated
    // (qore#8591)
    ReflectionProgramDepRefHolder decl_pgm(th->getProgramDepRef());
    if (*decl_pgm && (*decl_pgm)->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
        // the namespaces of the typed hash are read in the Program that declares it, which keeps them from being
        // destroyed while the thread is in it; a Program being deleted cannot be entered (PROGRAM-ERROR)
        QoreExternalProgramContextHelper tch(xsink, *decl_pgm);
        if (*xsink) {
            return -1;
        }
        // a typed hash that the module exports can be named by any code that loads the module, as a class that it
        // exports can (see reflection_check_class_export()): a module whose code builds data types from another
        // module's typed hashes (DataProvider's HashDataType) evaluates their member defaults (qore#6481)
        const QoreNamespace* ns = th->getNamespace();
        // the declaring Program, which the thread is in, has not destroyed its namespaces, as its deletion waits for
        // the thread (qore_program_private::del()); canSeeDeclaration() answers that a null namespace is visible, so
        // the check fails closed should that ever break
        assert(ns);
        bool visible = ns && (for_write
            ? caller.canSeeDeclarationForWrite(*decl_pgm, ns, reflection_exported(th))
            : caller.canSeeDeclaration(*decl_pgm, ns, reflection_exported(th)));
        return caller.checkModuleExport(visible, "typed hash", th->getName(), xsink);
    }
    // a typed hash of another Program that the caller's Program does not inherit or import
    xsink->raiseException("REFLECTION-ACCESS-ERROR", "typed hash '%s' is not visible in the Program of the calling "
        "code and cannot be used through reflection by code that a sandbox governs or whose functional domains are "
        "restricted", th->getName());
    return -1;
}

int reflection_check_class_value_access(const QoreReflectionCaller& caller, const QoreClass* cls,
        const QoreProgram* target, ExceptionSink* xsink) {
    bool caller_refused = false;
    if (reflection_allows(caller, cls->getDomain(), reflection_class_implied_domain(cls), target, &caller_refused)) {
        return 0;
    }
    // the error names the domains of the class that are refused, and the options that refuse them (qore#152)
    int64 dom = cls->getDomain();
    int64 denied = reflection_denied_domains(caller, dom, target);
    xsink->raiseException("REFLECTION-ACCESS-ERROR", "%s sandboxing restrictions do not allow access to the members "
        "and constants of the '%s' class; functional domain: %s", caller_refused ? "current Program"
        : "the class's Program's", cls->getName(), qore_describe_functional_domains(denied ? denied : dom).c_str());
    return -1;
}

int reflection_check_method_access(const QoreReflectionCaller& caller, const QoreMethod* m,
        ExceptionSink* xsink) {
    if (!m) {
        return 0;
    }
    // the variant is selected for the arguments: a method of a class whose owning Program has been deleted is refused
    // if any of its variants has a functional domain, as a direct call is
    {
        int64 dom = 0;
        QoreExternalFunctionIterator i(*m->getFunction());
        while (i.next()) {
            dom |= i.getVariant()->getDomain();
        }
        if (qore_class_check_deleted_owner(*m->getClass(), dom, xsink)) {
            return -1;
        }
    }
    if (!caller.appliesWriteMemberAccess()) {
        return 0;
    }
    QoreExternalFunctionIterator i(*m->getFunction());
    while (i.next()) {
        const QoreExternalMethodVariant* v = reinterpret_cast<const QoreExternalMethodVariant*>(i.getVariant());
        if (caller.checkClassElementWriteAccess(m->getClass(), v->getAccess(), "method", m->getName(), xsink)) {
            return -1;
        }
    }
    return 0;
}

int64 reflection_denied_domains(const QoreReflectionCaller& caller, int64 dom, const QoreProgram* target) {
    int64 denied = 0;
    for (int i = 0; i < 64; ++i) {
        int64 bit = static_cast<int64>(1ULL << i);
        if ((dom & bit) && !caller.allowsDomain(bit, target)) {
            denied |= bit;
        }
    }
    return denied;
}

//! returns the functional domains of \a dom that the caller, the target Program or the Program that owns \a cls
//! does not allow
static int64 reflection_denied_class_domains(const QoreReflectionCaller& caller, int64 dom, const QoreClass* cls,
        const QoreProgram* target, ExceptionSink* xsink) {
    int64 denied = 0;
    for (int i = 0; i < 64; ++i) {
        int64 bit = static_cast<int64>(1ULL << i);
        if ((dom & bit) && !caller.allowsClassDomain(bit, cls, target, nullptr, xsink)) {
            denied |= bit;
        }
    }
    return denied;
}

int reflection_check_variant_call(const QoreReflectionCaller& caller, const QoreExternalVariant* variant,
        const char* cname, const char* fname, const QoreProgram* target, ExceptionSink* xsink) {
    // a method variant that is not public, used by a caller to which write/call member access applies (qore#7938)
    if (const QoreClass* cls = variant->getClass()) {
        const QoreExternalMethodVariant* mv = reinterpret_cast<const QoreExternalMethodVariant*>(variant);
        if (caller.checkClassElementWriteAccess(cls, mv->getAccess(), "method", fname, xsink)) {
            return -1;
        }
    }
    bool caller_refused = false;
    // the variant of a method is also checked against the Program that owns its class, which runs its code, as a
    // direct call is: that Program need not be the one of the reflection object (the class of an object that has no
    // Program or that another Program created)
    const QoreClass* vcls = variant->getClass();
    bool allowed = vcls ? caller.allowsClassDomain(variant->getDomain(), vcls, target, &caller_refused, xsink)
        : caller.allowsDomain(variant->getDomain(), target, &caller_refused);
    if (*xsink) {
        return -1;
    }
    // an uncontrolled API is refused for the restriction classes that its runtime does not enforce (qore#7832)
    const int64 implied = reflection_variant_implied_domain(*variant);
    if (allowed && implied) {
        allowed = reflection_allows(caller, 0, implied, target, &caller_refused);
    }
    if (allowed) {
        return caller.checkClassCallAccess(vcls, target, xsink);
    }
    int64 denied = vcls ? reflection_denied_class_domains(caller, variant->getDomain(), vcls, target, xsink)
        : reflection_denied_domains(caller, variant->getDomain(), target);
    if (*xsink) {
        return -1;
    }
    if (!denied) {
        denied = reflection_denied_implied(caller, implied, target);
    }
    // the message of a call resolved at run time when the calling code's restrictions refuse the variant
    xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s do not allow access to %s '%s%s%s(%s)'; functional domain: "
        "%s", caller_refused ? "parse options" : "the parse options of the Program it was found in",
        cname ? "method" : "function", cname ? cname : "", cname ? "::" : "", fname,
        variant->getSignatureText(), q_describe_functional_domains(denied).c_str());
    return -1;
}

const QoreNamespace* reflection_program_namespace(QoreProgram* pgm, const QoreNamespace* ns, ExceptionSink* xsink) {
    if (!ns) {
        xsink->raiseException("UNKNOWN-NAMESPACE", "the symbol has no namespace");
        return nullptr;
    }
    const QoreNamespace* rv = qore_program_find_namespace(*pgm, *ns);
    if (!rv) {
        xsink->raiseException("UNKNOWN-NAMESPACE", "namespace '%s' is not visible in the Program of the reflection "
            "object", ns->getPath(true).c_str());
    }
    return rv;
}

namespace {
//! Returns the values that \a add adds, or nullptr if the object must be refused (qore#6948)
/** The declarations are read while the Program of the reflection object is held against their release (qore#6948):
    the object keeps only a dependency reference to it; a Program that has started releasing them refuses the object
*/
template <typename F>
QoreListNode* reflection_declaration_values(QoreProgram* pgm, F add) {
    ExceptionSink xsink;
    ON_BLOCK_EXIT_OBJ(xsink, &ExceptionSink::clear);
    try {
        // released with the exception sink: the release of a value can run a destructor
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xsink);
        {
            QoreDeclarationValuesForCheck dv(**rv);
            if (dv.holdProgram(pgm) || add(dv)) {
                // the values already read are released with the walk: a release here could run a destructor while
                // the walk's caller holds a lock
                QoreDeclarationValuesForCheck::releaseAfterWalk(rv.release());
                return nullptr;
            }
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}
}

QoreListNode* reflection_class_values(AbstractPrivateData* pd) {
    const QoreClass* cls = static_cast<QoreReflectionClass*>(pd)->cls;
    return reflection_declaration_values(static_cast<QoreReflectionClass*>(pd)->pgm,
            [cls](QoreDeclarationValuesForCheck& dv) {
        return dv.addClass(cls);
    });
}

QoreListNode* reflection_type_values(AbstractPrivateData* pd) {
    const QoreType* t = static_cast<QoreType*>(pd);
    const QoreTypeInfo* ti = t->typeInfo;
    return reflection_declaration_values(t->source_pgm, [ti](QoreDeclarationValuesForCheck& dv) {
        return dv.addType(ti);
    });
}

QoreListNode* reflection_typed_hash_values(AbstractPrivateData* pd) {
    const TypedHashDecl* hd = static_cast<QoreReflectionTypedHash*>(pd)->th;
    return reflection_declaration_values(static_cast<QoreReflectionTypedHash*>(pd)->pgm,
            [hd](QoreDeclarationValuesForCheck& dv) {
        return dv.addTypedHashDecl(hd);
    });
}

QoreListNode* reflection_typed_hash_member_values(AbstractPrivateData* pd) {
    // the member gives its hashdecl (TypedHashMember::getTypedHash())
    const TypedHashDecl* hd = static_cast<QoreReflectionHashDeclMember*>(pd)->th;
    return reflection_declaration_values(static_cast<QoreReflectionHashDeclMember*>(pd)->pgm,
            [hd](QoreDeclarationValuesForCheck& dv) {
        return dv.addTypedHashDecl(hd);
    });
}

QoreListNode* reflection_function_values(AbstractPrivateData* pd) {
    const QoreExternalFunction* f = static_cast<QoreReflectionFunction*>(pd)->f;
    return reflection_declaration_values(static_cast<QoreReflectionFunction*>(pd)->pgm,
            [f](QoreDeclarationValuesForCheck& dv) {
        return dv.addFunction(f);
    });
}

QoreListNode* reflection_method_values(AbstractPrivateData* pd) {
    const QoreMethod* m = static_cast<QoreReflectionMethod*>(pd)->m;
    return reflection_declaration_values(static_cast<QoreReflectionMethod*>(pd)->pgm,
            [m](QoreDeclarationValuesForCheck& dv) {
        return dv.addMethod(m);
    });
}

QoreListNode* reflection_namespace_values(AbstractPrivateData* pd) {
    const QoreNamespace* ns = static_cast<QoreReflectionNamespace*>(pd)->ns;
    return reflection_declaration_values(static_cast<QoreReflectionNamespace*>(pd)->pgm,
            [ns](QoreDeclarationValuesForCheck& dv) {
        return dv.addNamespace(ns);
    });
}
