/* -*- indent-tabs-mode: nil -*- */
/*
    Variable.cpp

    Qore programming language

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

#include <optional>
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreStatementTemps.h"

#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_debug_narrowing.h"

#include <algorithm>
#include <cassert>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <utility>
#include <unordered_set>

#include <qore/QoreType.h>
#include "qore/intern/ParserSupport.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreLValue.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/BackgroundLValueRootNode.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreHashKeyHelper.h"
#include "qore/intern/QoreBufferNodePrivate.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"

typedef std::set<int64, std::greater<int64>> ind_set_t;

// global environment hash
QoreHashNode* ENV;

static std::atomic<uint64_t> qore_global_init_order{1};

// Debug flag for type narrowing - controlled by --debug-show-narrowing command-line flag
bool qore_debug_narrowing = false;

static bool split_static_lvalue_path(const std::string& full_name, std::string& class_path,
        std::string& var_name) {
    size_t sep = full_name.rfind("::");
    if (sep == std::string::npos) {
        return false;
    }

    class_path = full_name.substr(0, sep);
    var_name = full_name.substr(sep + 2);
    if (class_path.size() >= 2 && class_path[0] == ':' && class_path[1] == ':') {
        class_path.erase(0, 2);
    }

    return !class_path.empty() && !var_name.empty();
}

QoreVarInfo* qore_find_static_var_by_path(QoreProgram& pgm, const std::string& full_name,
        std::string& var_name) {
    std::string class_path;
    if (!split_static_lvalue_path(full_name, class_path, var_name)) {
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(pgm);
    const qore_ns_private* found_ns = nullptr;
    const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(*pp->RootNS, class_path.c_str(), found_ns);
    if (!qc) {
        return nullptr;
    }

    QoreVarInfo* vi = qore_class_private::get(*qc)->vars.find(var_name.c_str());
    if (vi) {
        return vi;
    }
    QoreClassHierarchyIterator hi(*qc);
    while (hi.next()) {
        vi = qore_class_private::get(hi.get())->vars.find(var_name.c_str());
        if (vi) {
            return vi;
        }
    }
    return nullptr;
}

static int resolve_runtime_static_lvalue_path(LValueHelper& lvh, const std::string& full_name,
        QoreVarInfo* aot_static_var_info = nullptr) {
    std::string class_path;
    std::string var_name;
    if (!split_static_lvalue_path(full_name, class_path, var_name)) {
        lvh.vl.xsink->raiseException("LVALUE-ERROR", "invalid static variable lvalue path root '%s'",
            full_name.c_str());
        return -1;
    }

    QoreProgram* pgm = getProgram();
    if (!pgm) {
        lvh.vl.xsink->raiseException("LVALUE-ERROR",
            "cannot resolve static variable lvalue path root '%s': no program context", full_name.c_str());
        return -1;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    const ConstantEntry* ce = nullptr;
    Var* var = qore_root_ns_private::runtimeFindGlobalVarOrConstant(*pp->RootNS, full_name.c_str(), ce);
    if (ce) {
        lvh.vl.xsink->raiseException("CONSTANT-ERROR", "cannot assign to constant '%s'", full_name.c_str());
        return -1;
    }
    if (var) {
        if (var->getLValue(lvh, false)) {
            lvh.clearPtr();
            return -1;
        }
        return 0;
    }

    const qore_ns_private* found_ns = nullptr;
    if (qore_root_ns_private::runtimeFindNamespaceConstant(*pp->RootNS, full_name.c_str(), found_ns)) {
        lvh.vl.xsink->raiseException("CONSTANT-ERROR", "cannot assign to constant '%s'", full_name.c_str());
        return -1;
    }

    const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(*pp->RootNS, class_path.c_str(), found_ns);
    if (!qc) {
        // a class that is private to its module is not present in the namespace of the program running the
        // module's code, so it can only be reached through the static resolved when the module's AOT image was
        // loaded; the by-name lookup above is tried first so that a public module class merged into the
        // importing program still resolves to that program's static
        if (aot_static_var_info) {
            if (aot_static_var_info->getLValue(lvh, var_name.c_str())) {
                lvh.clearPtr();
                return -1;
            }
            return 0;
        }
        lvh.vl.xsink->raiseException("LVALUE-ERROR",
            "cannot resolve class '%s' for static variable lvalue path root '%s'",
            class_path.c_str(), full_name.c_str());
        return -1;
    }

    QoreVarInfo* vi = qore_class_private::get(*qc)->vars.find(var_name.c_str());
    if (!vi) {
        QoreClassHierarchyIterator hi(*qc);
        while (hi.next()) {
            vi = qore_class_private::get(hi.get())->vars.find(var_name.c_str());
            if (vi) {
                break;
            }
        }
    }

    if (!vi) {
        if (qc->findConstant(var_name.c_str())) {
            lvh.vl.xsink->raiseException("CONSTANT-ERROR", "cannot assign to constant '%s'", full_name.c_str());
            return -1;
        }
        lvh.vl.xsink->raiseException("LVALUE-ERROR",
            "cannot resolve static variable '%s' in class '%s' for static variable lvalue path root '%s'",
            var_name.c_str(), class_path.c_str(), full_name.c_str());
        return -1;
    }

    if (vi->getLValue(lvh, var_name.c_str())) {
        lvh.clearPtr();
        return -1;
    }
    return 0;
}

void check_lvalue_object_in_out(AbstractQoreNode* in, AbstractQoreNode* out) {
    if (in && in->getType() == NT_OBJECT) {
        qore_object_private::get(*static_cast<QoreObject*>(in))->setRealReference();
    }
    if (out && out->getType() == NT_OBJECT) {
        qore_object_private::get(*static_cast<QoreObject*>(out))->unsetRealReference();
    }
}

void qore_release_real_reference_value(QoreValue& v, ExceptionSink* xsink) {
    if (v.getType() == NT_OBJECT) {
        // takeNode() ends the registration of an opaque value with its representation and keeps its reference, which
        // is released here with the real reference that the storage gave the object
        static_cast<QoreObject*>(v.takeNode())->realDeref(xsink);
        return;
    }
    v.discard(xsink);
}

// out of line: QoreIRInterpreter::execute() calls it, whose frame does not take the remove helper's (see
// qore/stack/recursion-frame-budget.qtest)
QORE_INTERN_NOINLINE QoreValue qore_ir_remove_storage_value(QoreValue& storage, bool real, ExceptionSink* xsink) {
    if (storage.getType() == NT_REFERENCE) {
        // the referenced lvalue is removed, as LocalVarValue::remove() removes it; the storage keeps the reference
        LValueRemoveHelper lvrh(*storage.get<const ReferenceNode>(), xsink, false);
        if (!lvrh) {
            return QoreValue();
        }
        return lvrh.removeValue();
    }
    QoreValue rv = storage;
    storage = QoreValue();
    if (real && rv.getType() == NT_OBJECT) {
        qore_object_private::get(*rv.get<QoreObject>())->unsetRealReference();
    }
    return rv;
}

static bool is_no_narrow_container_type(const QoreTypeInfo* ti) {
    return QoreTypeInfo::isNoNarrowContainer(ti);
}

void QoreTypeInfo::applyNoNarrowCoercion(const QoreTypeInfo* ti, QoreValue& n,
        ExceptionSink* xsink, LValueHelper* lvhelper) {
    // For hash<auto!>/list<auto!> (NoNarrow): always set to autoHashTypeInfo/autoListTypeInfo.
    // The point of auto! is to disable type narrowing at the variable level, so the top-level
    // hashdecl on the source value must also be discarded; otherwise the runtime would continue
    // to enforce hashdecl strictness (rejecting unknown keys / different value types) on a value
    // that the user declared as flexible. Nested hashdecl values are preserved because we only
    // strip the outer container's type info, not its members.
    if (ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo) {
        // hash<auto!> / *hash<auto!> - always strip to autoHashTypeInfo
        if (n.getType() == NT_HASH) {
            QoreHashNode* h = n.get<QoreHashNode>();
            qore_hash_private* hp = qore_hash_private::get(*h);
            if (hp->getHashDecl() || hp->complexTypeInfo != autoHashTypeInfo) {
                // the weak references are tested before the count (see q_apply_no_narrow_hash_type())
                const bool designated = qore_hash_private::weakShared(*h);
                const bool unique = h->is_unique();
                if (unique && designated) [[unlikely]] {
                    // other threads can read the hash through its weak references (qore#9670); the old type is
                    // released without the lock
                    ReferenceHolder<QoreHashNode> old_type(new QoreHashNode(autoTypeInfo), xsink);
                    qore_hash_private::get(**old_type)->complexTypeInfo = autoHashTypeInfo;
                    QoreWeakReadGuard guard(true);
                    hp->swapType(*qore_hash_private::get(**old_type));
                } else if (!unique) {
                    // room for the save first: the copy replaces the value before it is saved (qore#8081)
                    if (lvhelper) {
                        lvhelper->reserveTemp();
                    }
                    QoreHashNode* copy = h->copy();
                    qore_hash_private* cp = qore_hash_private::get(*copy);
                    if (cp->getHashDecl()) {
                        cp->setHashDecl(nullptr);
                    }
                    cp->complexTypeInfo = autoHashTypeInfo;
                    // the value replaced is released as it is held: a value read through an opaque reference ends
                    // its registration with its reference (see design/dgc.md, "Opaque references")
                    QoreValue old = n;
                    n = copy;
                    if (lvhelper) {
                        // lvalue locks may be held — defer the deref
                        lvhelper->saveTemp(old);
                    } else {
                        old.discard(xsink);
                    }
                } else {
                    if (hp->getHashDecl()) {
                        hp->setHashDecl(nullptr);
                    }
                    hp->complexTypeInfo = autoHashTypeInfo;
                }
            }
        }
    } else if (ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo) {
        // list<auto!> / *list<auto!> - always strip to autoListTypeInfo
        if (n.getType() == NT_LIST) {
            QoreListNode* l = n.get<QoreListNode>();
            qore_list_private* lp = qore_list_private::get(*l);
            // the weak references are tested before the count (see q_apply_no_narrow_list_type())
            const bool designated = qore_list_private::weakShared(*l);
            const bool unique = l->is_unique();
            if (lp->complexTypeInfo == autoListTypeInfo) {
                // Already no-narrow; no copy is needed just to preserve the
                // same container type.
            } else if (unique && designated) [[unlikely]] {
                // as for a hash
                QoreTypeRefSlot type(autoListTypeInfo);
                QoreWeakReadGuard guard(true);
                lp->complexTypeInfo.swap(type);
            } else if (!unique) {
                // room for the save first (qore#8081)
                if (lvhelper) {
                    lvhelper->reserveTemp();
                }
                QoreListNode* copy = l->copy();
                qore_list_private::get(*copy)->complexTypeInfo = autoListTypeInfo;
                // the value replaced is released as it is held (see above)
                QoreValue old = n;
                n = copy;
                if (lvhelper) {
                    // lvalue locks may be held — defer the deref
                    lvhelper->saveTemp(old);
                } else {
                    old.discard(xsink);
                }
            } else {
                lp->complexTypeInfo = autoListTypeInfo;
            }
        }
    }
}

int qore_gvar_ref_u::write(ExceptionSink* xsink) const {
    if (_refptr & 1) {
        xsink->raiseException("ACCESS-ERROR", "attempt to write to read-only imported global variable '%s'",
            getPtr()->getName());
        return -1;
    }
    return 0;
}

Var::Var(Var* ref, bool ro, bool is_thread_local, const char* import_as) : loc(ref->loc), val(QV_Ref),
        is_ref(true),
        name(import_as ? import_as : ref->name),
        typeInfo(ref->typeInfo.get()), pub(false), var_kind(0) {
    // a Program that imports a thread_local variable keeps the values of the threads (see clearLocal())
    if (ref->threadLocal()) {
        ref->tl_importers.fetch_add(1, std::memory_order_acq_rel);
    }
    ref->ROreference();
    // set local reference
    val.v.setPtr(ref, ro);
}

void qore_delete_type_decl_refs(QoreTypeDeclRefs* refs) {
    delete refs;
}

void Var::refTypeDecls() {
    assert(!type_decl_refs);
    if (!typeInfo) {
        return;
    }
    // released with the partial references if an allocation fails
    std::unique_ptr<QoreTypeDeclRefs> refs(new QoreTypeDeclRefs);
    refs->addMortal(typeInfo);
    if (!refs->empty()) {
        type_decl_refs = refs.release();
    }
}

const Var* Var::parseGetVar() const {
    QoreLValue<qore_gvar_ref_u>& val = getVal();
    return is_ref ? val.v.getPtr()->parseGetVar() : this;
}

void Var::preserveAOTInitExpr(const QoreValue& expr, bool self_storing) {
    if (aot_init_expr.isNothing() && !expr.isNothing()) {
        aot_init_expr = expr.refSelf();
        aot_init_order = qore_global_init_order.fetch_add(1, std::memory_order_relaxed);
        aot_init_self_storing = self_storing;
    }
}

bool Var::isAOTInitDone() const {
    QoreLValue<qore_gvar_ref_u>& value = getVal();
    return is_ref ? value.v.getPtr()->isAOTInitDone() : aot_init_done;
}

void Var::setAOTInitDone() {
    QoreLValue<qore_gvar_ref_u>& value = getVal();
    if (is_ref) {
        value.v.getPtr()->setAOTInitDone();
    } else {
        aot_init_done = true;
    }
}

void Var::checkAssignType(const QoreProgramLocation* loc, const QoreTypeInfo *n_typeInfo) {
    //printd(5, "Var::parseCheckAssignType() this=%p %s: type=%s %s new type=%s %s\n", this, name.c_str(), typeInfo->getTypeName(), typeInfo->getCID(), n_typeInfo->getTypeName(), n_typeInfo->getCID());
    if (!QoreTypeInfo::hasType(n_typeInfo))
        return;

    if (is_ref) {
        val.v.getPtr()->checkAssignType(loc, n_typeInfo);
        return;
    }

    // here we know that n_typeInfo is not null
    // if no previous type was declared, take the new type
    if (parseTypeInfo || typeInfo) {
        doDoubleDeclarationError(loc);
        return;
    }

    typeInfo = n_typeInfo;
    refTypeInfo = QoreTypeInfo::getReferenceTarget(typeInfo);

#ifdef DEBUG
    QoreLValue<qore_gvar_ref_u>& val = getVal();
    assert(!val.removeValue(true));
#endif
}

const QoreTypeInfo* Var::parseGetTypeInfoForInitialAssignment() {
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    // imported variables have already been initialized
    if (is_ref) {
        return val.v.getPtr()->getTypeInfo();
    }

    parseInit();
    return typeInfo;
}

const QoreTypeInfo* Var::parseGetTypeInfo() {
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    // imported variables have already been initialized
    if (is_ref)
        return val.v.getPtr()->getTypeInfo();

    parseInit();

    // Global and thread_local variables always have their declared type at parse time:
    // any call, thread, or later parse can assign them (issue #10450).
    return refTypeInfo ? refTypeInfo : typeInfo;
}

// the type queries below read no value: background threads (IR analysis, JIT compilation) call them while other
// threads assign the variable, and a variable that refers to another one is never thread-local, so its reference is
// in val itself
const QoreTypeInfo* Var::getTypeInfo() const {
    assert(!parseTypeInfo);
    if (is_ref) {
        return val.v.getPtr()->getTypeInfo();
    }

    return typeInfo;
}

bool Var::hasTypeInfo() const {
    if (is_ref) {
        return val.v.getPtr()->hasTypeInfo();
    }

    return parseTypeInfo || typeInfo;
}

bool Var::isRef() const {
    return is_ref;
}

// only called with a new object declaration expression (ie our <class> $x())
const char* Var::getClassName() const {
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    if (is_ref)
        return val.v.getPtr()->getClassName();

    if (typeInfo) {
        assert(QoreTypeInfo::getUniqueReturnClass(typeInfo));
        return QoreTypeInfo::getUniqueReturnClass(typeInfo)->getName();
    }
    assert(parseTypeInfo);
    assert(parseTypeInfo->cscope);
    return parseTypeInfo->cscope->getIdentifier();
}

//! Returns the lvalue type of a variable declared with auto!, which LValueHelper::assign() needs to see
/** A variable declared as \c hash<auto!> or \c list<auto!> stores the plain auto container type; its lvalue must
    have the no-narrow version of the type so that an assignment drops the narrowed type of the value assigned.

    Inlined explicitly: Var::getLValueIntern() and Var::getLValueFlagged() both call it, and with the second caller
    GCC called it out of line in getLValueIntern(), where the LValueHelper is live after the call, which made
    getLValueIntern() save a callee-saved register in its prologue on every path (qore#5565; tools/hot-inlining.txt)
*/
static QORE_INTERN_ALWAYS_INLINE const QoreTypeInfo* get_no_narrow_lvalue_type(const QoreTypeInfo* ti) {
    if (ti == autoHashTypeInfo) {
        return autoNoNarrowHashTypeInfo;
    }
    if (ti == autoHashOrNothingTypeInfo) {
        return autoNoNarrowHashOrNothingTypeInfo;
    }
    if (ti == autoListTypeInfo) {
        return autoNoNarrowListTypeInfo;
    }
    if (ti == autoListOrNothingTypeInfo) {
        return autoNoNarrowListOrNothingTypeInfo;
    }
    if (ti == autoTypeInfo) {
        return autoNoNarrowTypeInfo;
    }
    return ti;
}

void Var::setTrustedModuleVarImport(QoreProgram* importer, const char* module_name, const std::string& ns_path) {
    assert(is_ref);
    assert(importer);
    assert(!module_import);
    if (!module_name) {
        module_name = parseGetVar()->getModuleName();
    }
    std::string path;
    // the root namespace's path is "::"; a variable there is named by its name alone
    if (ns_path.size() > 2 && !ns_path.compare(0, 2, "::")) {
        path.assign(ns_path, 2, std::string::npos);
        path += "::";
    }
    path += name;
    module_import.reset(new ModuleVarImport{importer, module_name ? module_name : "", std::move(path)});
}

bool qore_module_state_write_restricted(const QoreProgram* writer) {
    return writer && qore_program_private::restrictsModuleVarWrites(*writer);
}

void qore_raise_module_state_read_only(ExceptionSink* xsink, const char* what, const char* path,
        const char* module_name) {
    if (!module_name || !*module_name) {
        module_name = "<unknown>";
    }
    xsink->raiseException("MODULE-VARIABLE-READ-ONLY", "cannot change %s '%s' of module '%s': sandboxed code, and "
        "code in a Program with PO_NO_PROCESS_CONTROL set, can read the %ss of a module but not change them, because "
        "every Program that uses the module shares them; to let such code change the value, the module must export a "
        "public function or method that sets it", what, path, module_name, what);
}

int Var::checkModuleStateWriter(const QoreProgram* writer, const QoreProgram* owner, ExceptionSink* xsink) const {
    if (writer == owner || !qore_module_state_write_restricted(writer)) {
        return 0;
    }
    if (is_ref) {
        // an import: the import of a module's public variable, or a chain of imports ending at one
        for (const Var* v = this; v->is_ref; v = v->val.v.getPtr()) {
            if (v->module_import) {
                qore_raise_module_state_read_only(xsink, "public variable", v->module_import->path.c_str(),
                    v->module_import->module_name.c_str());
                return -1;
            }
        }
        return 0;
    }
    // a variable of the Program of a trusted module, public or not
    if (owner && qore_program_private::isTrustedModuleProgram(*owner)) {
        qore_raise_module_state_read_only(xsink, "variable", name.c_str(), getModuleName());
        return -1;
    }
    return 0;
}

bool Var::moduleVarWriteRestricted() const {
    assert(module_import);
    return qore_module_state_write_restricted(module_import->importer);
}

bool Var::refWriteRefused(bool check_import) const {
    assert(is_ref);
    return val.v.isReadOnly() || (check_import && module_import && moduleVarWriteRestricted());
}

int Var::checkModuleVarWrite(ExceptionSink* xsink) const {
    if (!moduleVarWriteRestricted()) {
        return 0;
    }
    qore_raise_module_state_read_only(xsink, "public variable", module_import->path.c_str(),
        module_import->module_name.c_str());
    return -1;
}

int Var::getLValueFlagged(LValueHelper& lvh, QoreLValue<qore_gvar_ref_u>& val, bool check_process_info) const {
    // a thread_local variable is also finalized in a thread that is ending, for that thread only
    uint8_t flags = write_flags;
    if ((flags & VAR_FINALIZED) || (threadLocal() && thread_local_vars_finalizing())) {
        lvh.vl.xsink->raiseException("DESTRUCTOR-ERROR", "illegal variable assignment after second phase of " \
            "variable destruction");
        return -1;
    }
    // code that may not read the process information may not write it, nor read it through an lvalue (qore#9153)
    if ((flags & VAR_PROCESS_INFO) && check_process_info
            && processInfoWithheld(qore_runtime_withholds_external_info())) {
        raiseProcessInfoAccessError(lvh.vl.xsink);
        return -1;
    }
    // the thread compares the watches of the variable at its next debugger event (qore#5565)
    if (flags & VAR_WATCHED) {
        qore_data_watch_note_write(this);
    }
    // see getLValueIntern()
    lvh.setValue((QoreLValueGeneric&)val, no_narrowing ? get_no_narrow_lvalue_type(typeInfo) : typeInfo.get());
    return 0;
}

int Var::getLValue(LValueHelper& lvh, bool for_remove) const {
    return getLValueIntern(lvh, for_remove, true);
}

int Var::getProcessInfoLValue(LValueHelper& lvh) const {
    assert(isProcessInfo());
    QoreLValue<qore_gvar_ref_u>& val = getVal();
    lvh.setAndLock(rwl);
    return getLValueFlagged(lvh, val, false);
}

void Var::raiseProcessInfoAccessError(ExceptionSink* xsink) const {
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "Qore::%s cannot be written or referenced by code restricted from "
        "external information: the process information is external information (see "
        "SandboxManager::callerMayReadExternalInfo())", name.c_str());
}

QoreValue Var::evalProcessInfo() const {
    assert(isProcessInfo());
    assert(!is_ref);
    assert(!threadLocal());
    // decided before the variable's lock is taken
    bool runtime_withheld = qore_runtime_withholds_external_info();
    QoreAutoVarRWReadLocker al(rwl);
    // code that may not read external information reads the variable as it is in a Program restricted from it
    // (qore#9153)
    if (processInfoWithheld(runtime_withheld)) {
        return qore_get_restricted_process_info_value(this);
    }
    // the variables hold no weak references: ENV is a hash, ARGV and QORE_ARGV are lists
    return val.getReferencedValue();
}

int Var::getLValueIntern(LValueHelper& lvh, bool for_remove, bool check_import) const {
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    if (is_ref) {
        // only the reference that the code names is checked for a trusted module's variable: it belongs to the
        // code's Program, and a reference that it refers to in turn can belong to a Program that no longer exists
        // (qore#5664)
        switch (lvh.getReadAccess()) {
            case LValueHelper::RA_VAR:
                // a reference that only reads the variable needs no write access (see LValueHelper::ReadAccess)
                if (lvh.tracksWriteProtection() && refWriteRefused(check_import)) {
                    lvh.setWriteProtected();
                }
                break;
            case LValueHelper::RA_ELEMENT:
                // resolving an element or member could change the variable: the containers in it are then resolved
                // without being changed (see LValueHelper::setReadOnlyResolution())
                if (refWriteRefused(check_import)) {
                    lvh.setReadOnlyResolution();
                }
                break;
            case LValueHelper::RA_NONE:
                if (val.v.write(lvh.vl.xsink)) {
                    return -1;
                }
                if (check_import && module_import && checkModuleVarWrite(lvh.vl.xsink)) {
                    return -1;
                }
                break;
        }
        return val.v.getPtr()->getLValueIntern(lvh, for_remove, false);
    }

    if (!threadLocal()) {
        lvh.setAndLock(rwl);
    }

    // a variable that is finalized or watched is written by a tail call, which keeps nothing live here (qore#5565)
    if (hasWriteFlags()) {
        return getLValueFlagged(lvh, val);
    }

    // a global declared with auto! drops the narrowed type of the values assigned to it, as a local does
    lvh.setValue((QoreLValueGeneric&)val, no_narrowing ? get_no_narrow_lvalue_type(typeInfo) : typeInfo.get());
    return 0;
}

void Var::remove(LValueRemoveHelper& lvrh) {
    removeIntern(lvrh, true);
}

void Var::removeIntern(LValueRemoveHelper& lvrh, bool check_import) {
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    if (is_ref) {
        if (val.v.write(lvrh.getExceptionSink())) {
            return;
        }
        // see getLValueIntern()
        if (check_import && module_import && checkModuleVarWrite(lvrh.getExceptionSink())) {
            return;
        }
        val.v.getPtr()->removeIntern(lvrh, false);
        return;
    }

    if (threadLocal()) {
        lvrh.doRemove((QoreLValueGeneric&)val, typeInfo);
    } else {
        QoreAutoVarRWWriteLocker al(rwl);
        // the thread compares the watches of the variable at its next debugger event (qore#5565); a thread_local
        // variable is never watched
        if (write_flags & (VAR_WATCHED | VAR_PROCESS_INFO)) {
            // code that may not read the process information may not remove it (qore#9153)
            if ((write_flags & VAR_PROCESS_INFO) && processInfoWithheld(qore_runtime_withholds_external_info())) {
                raiseProcessInfoAccessError(lvrh.getExceptionSink());
                return;
            }
            if (write_flags & VAR_WATCHED) {
                qore_data_watch_note_write(this);
            }
        }
        lvrh.doRemove((QoreLValueGeneric&)val, typeInfo);
    }
}

void Var::del(ExceptionSink* xsink) {
    if (threadLocal()) {
        // the values of every thread are released with the variable
        release_thread_local_var(tl_serial, xsink);
        return;
    }
    QoreLValue<qore_gvar_ref_u>& val = getVal();

    if (is_ref) {
        printd(4, "Var::~Var() refptr: %p\n", val.v.getPtr());
        Var* target = val.v.getPtr();
        if (target->threadLocal()) {
            assert(target->tl_importers.load(std::memory_order_relaxed));
            target->tl_importers.fetch_sub(1, std::memory_order_acq_rel);
        }
        target->deref(xsink);
        // clear type so no further deleting will be done
    } else {
        val.removeValue(true).discard(xsink);
    }
}

bool Var::isImported() const {
    return is_ref;
}

const char* Var::getName() const {
    return name.c_str();
}

QoreValue Var::eval() const {
    // one test of the kind for thread_local and process-information variables before the value is found, so that a
    // global variable is read with no more tests than before process-information variables (qore#9153)
    if (var_kind) {
        if (var_kind & VK_PROCESS_INFO) {
            return evalProcessInfo();
        }
        QoreLValue<qore_gvar_ref_u>& val = getVal();
        if (is_ref) {
            return val.v.getPtr()->eval();
        }
        switch (val.getType()) {
            case NT_WEAKREF: {
                QoreObject* o = static_cast<WeakReferenceNode*>(val.v.n)->get();
                // Return NOTHING if the target object has been deleted
                if (!o->isValid()) {
                    return QoreValue();
                }
                return o->refSelf();
            }
            case NT_WEAKREF_HASH:
                return static_cast<WeakHashReferenceNode*>(val.v.n)->lock();
            case NT_WEAKREF_LIST:
                return static_cast<WeakListReferenceNode*>(val.v.n)->lock();
        }
        return val.getReferencedValue();
    }
    QoreLValue<qore_gvar_ref_u>& val = getVal();
    if (is_ref) {
        return val.v.getPtr()->eval();
    }
    QoreAutoVarRWReadLocker al(rwl);
    return evalHeldValue();
}

template <typename U>
QoreValue Var::evalHeldValue(const QoreLValue<U>& lv) {
    switch (lv.getType()) {
        case NT_WEAKREF: {
            QoreObject* o = static_cast<WeakReferenceNode*>(lv.v.n)->get();
            // Return NOTHING if the target object has been deleted
            if (!o->isValid()) {
                return QoreValue();
            }
            return o->refSelf();
        }
        case NT_WEAKREF_HASH:
            return static_cast<WeakHashReferenceNode*>(lv.v.n)->lock();
        case NT_WEAKREF_LIST:
            return static_cast<WeakListReferenceNode*>(lv.v.n)->lock();
    }
    return lv.getReferencedValue();
}

template QoreValue Var::evalHeldValue(const QoreLValue<qore_gvar_ref_u>& lv);
template QoreValue Var::evalHeldValue(const QoreLValueGeneric& lv);

int Var::evalForCheck(QoreValue& rv, bool no_wait) const {
    if (is_ref) {
        return getVal().v.getPtr()->evalForCheck(rv, no_wait);
    }
    // a thread_local variable takes no lock; the check gives the thread no value of it (evalThreadValueIfAny())
    if (threadLocal()) {
        rv = evalThreadValueIfAny();
        return 0;
    }
    if (!no_wait) {
        rv = eval();
        return 0;
    }
    if (qore_var_rwlock_ops(&rwl).tryrdlock()) {
        return -1;
    }
    rv = evalHeldValue();
    rwl.unlock();
    return 0;
}

QoreValue Var::evalThreadValueIfAny() const {
    assert(threadLocal());
    assert(!is_ref);
    const QoreLValue<qore_gvar_ref_u>* lvar = find_thread_local_lvalue(tl_serial);
    if (!lvar) {
        return QoreValue();
    }
    // as eval()
    switch (lvar->getType()) {
        case NT_WEAKREF: {
            QoreObject* o = static_cast<WeakReferenceNode*>(lvar->v.n)->get();
            // Return NOTHING if the target object has been deleted
            if (!o->isValid()) {
                return QoreValue();
            }
            return o->refSelf();
        }
        case NT_WEAKREF_HASH:
            return static_cast<WeakHashReferenceNode*>(lvar->v.n)->lock();
        case NT_WEAKREF_LIST:
            return static_cast<WeakListReferenceNode*>(lvar->v.n)->lock();
    }
    return lvar->getReferencedValue();
}

bool Var::referenceFastRead(QoreValue& rv) const {
    assert(referenceFastReadable());
    QoreAutoVarRWReadLocker al(rwl);
    switch (val.getType()) {
        case NT_REFERENCE:
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            return false;
        default:
            break;
    }
    // as eval()
    rv = val.getReferencedValue();
    return true;
}

int Var::evalInt(int64& result) const {
    // a process-information variable is read with eval() (see evalProcessInfo())
    if (var_kind) {
        return -1;
    }
    QoreAutoVarRWReadLocker al(rwl);
    QoreLValue<qore_gvar_ref_u>& val = getVal();
    if (is_ref) {
        return -1;
    }
    if (!val.assigned) {
        return 0;
    }
    if (val.getType() != NT_INT) {
        return -1;
    }
    result = val.getAsBigInt();
    return 1;
}

void Var::deref(ExceptionSink* xsink) {
    //printd(5, "Var::deref() this: %p '%s' %d -> %d\n", this, getName(), reference_count(), reference_count() - 1);
    if (ROdereference()) {
        del(xsink);
        delete this;
    }
}

void Var::assignModule() {
    const char* mod_name = get_module_context_name();
    if (mod_name) {
        from_module = mod_name;
    }
}

ObjCountRec::ObjCountRec(const QoreListNode* c) : con(c), before(qore_list_private::needsScan(*c)) {
    //printd(5, "ObjCountRec::ObjCountRec() list %p count: %d\n", c, qore_list_private::getScanCount(*c));
}

ObjCountRec::ObjCountRec(const QoreHashNode* c) : con(c), before(qore_hash_private::needsScan(*c)) {
    //printd(5, "ObjCountRec::ObjCountRec() hash %p count: %d\n", c, qore_hash_private::getScanCount(*c));
}

ObjCountRec::ObjCountRec(const QoreObject* c) : con(c), before((bool)qore_object_private::getScanCount(*c)),
        declared_members(true) {
    //printd(5, "ObjCountRec::ObjCountRec() object %p count: %d\n", c, qore_object_private::getScanCount(*c));
}

void LValueHelper::setPathInfo(bool declared_members, bool shared) {
    ObjCountRec& r = ocvec.back();
    r.declared_members = declared_members;
    r.shared = shared;
    r.holder_type = typeInfo;
    r.ref_type = ref_decl_type;
#ifdef DEBUG
    r.path_info = true;
#endif
    ref_list_type = nullptr;
    ref_decl_type = nullptr;
}

bool LValueHelper::containerHasDeclaredMembers(const QoreHashNode* h) {
    return qore_hash_private::get(*h)->hashdecl;
}

int ObjCountRec::getDifference() {
    bool after = needs_scan(con);
    if (after) {
        return !before ? 1 : 0;
    }
    return before ? -1 : 0;
}

bool LValueHelper::weakPathEdge(size_t c, const AbstractQoreNode* leaf) const {
    // a weak reference does not count for the container that holds it, so no change crosses a weak step
    if (ocvec[c].shared) {
        return false;
    }
    const AbstractQoreNode* holder = ocvec[c - 1].con;
    const AbstractQoreNode* con = ocvec[c].con;
    // the change of the value of the lvalue was written to the last container of the path, which holds it: a
    // container on the path that is that value, in that container, was reached again through a weak reference (ex:
    // remove c.holder.inner.wk.inner.k, which removes from inner)
    if (leaf && con == leaf && holder == ocvec.back().con) {
        return false;
    }
    // the path reached the holder again through a weak reference, then came down through containers it had passed
    // before (ex: c.holder.inner.wk.inner.k, where wk is a weak reference to c.holder): the first entry stands for
    // the edge
    for (size_t i = 1; i < c; ++i) {
        if (!ocvec[i].shared && ocvec[i - 1].con == holder && ocvec[i].con == con) {
            return false;
        }
    }
    return true;
}

void LValueHelper::writeWeakPathChanges(const AbstractQoreNode* leaf) {
    // each edge from a holder to a container that it holds strongly is written once (weakPathEdge()); a container's
    // change is final once the changes of the containers that it holds on the path were written to it, so the edges
    // are written from the bottom up.  A container has one strong holder, so the edges form a tree.  No memory is
    // allocated: the entries record which edges were written
    size_t left = 0;
    for (size_t c = 1, e = ocvec.size(); c < e; ++c) {
        ocvec[c].edge_written = !weakPathEdge(c, leaf);
        if (!ocvec[c].edge_written) {
            ++left;
        }
    }
    while (left) {
        bool progress = false;
        for (size_t c = 1, e = ocvec.size(); c < e; ++c) {
            if (ocvec[c].edge_written) {
                continue;
            }
            const AbstractQoreNode* con = ocvec[c].con;
            bool ready = true;
            for (size_t m = 1; m < e; ++m) {
                if (!ocvec[m].edge_written && ocvec[m - 1].con == con) {
                    ready = false;
                    break;
                }
            }
            if (!ready) {
                continue;
            }
            int dt = ocvec[c].getDifference();
            if (dt) {
                inc_container_obj(ocvec[c - 1].con, dt);
            }
            ocvec[c].edge_written = true;
            --left;
            progress = true;
        }
        if (!progress) {
            // strong containment has no cycle: the edges left are written from the end of the path
            assert(false);
            for (size_t c = ocvec.size(); c-- > 1;) {
                if (!ocvec[c].edge_written) {
                    int dt = ocvec[c].getDifference();
                    if (dt) {
                        inc_container_obj(ocvec[c - 1].con, dt);
                    }
                    ocvec[c].edge_written = true;
                }
            }
            break;
        }
    }
}

void LValueHelper::constructionFailed() noexcept {
    releaseWeakWrite();
    vl.del();
    if (cold_flags & ColdPendingRelease) {
        releasePending();
    }
    ref_pgms.release(nullptr);
}

LValueHelper::LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, bool for_remove,
        bool for_assignment)
        : vl(xsink), assignment_only(for_assignment) {
    if (for_remove) {
        startRemovalPath();
    }
    try {
        RuntimeReferenceHelper rh(ref, xsink);
        if (!*xsink && !doLValue(lvalue_ref::get(&ref)->vexp, for_remove)) {
            // the reference's Program is kept until the lvalue has been used, not only while it is resolved
            adoptReferenceProgram(rh.takeProgramEntry());
        }
    } catch (...) {
        constructionFailed();
        throw;
    }
}

LValueHelper::LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, WeakSourceAccess)
        : vl(xsink), weak_source_resolution(true) {
    startRemovalPath();
    try {
        RuntimeReferenceHelper rh(ref, xsink);
        if (!*xsink && !doLValue(lvalue_ref::get(&ref)->vexp, true)) {
            // see LValueHelper(const ReferenceNode&, ExceptionSink*, bool, bool)
            adoptReferenceProgram(rh.takeProgramEntry());
        }
    } catch (...) {
        constructionFailed();
        throw;
    }
}

LValueHelper::LValueHelper(const ReferenceNode& ref, RuntimeConfig& rc, ExceptionSink* xsink, bool for_remove,
        bool for_assignment)
        : vl(xsink), assignment_only(for_assignment) {
    if (for_remove) {
        startRemovalPath();
    }
    try {
        RuntimeReferenceHelper rh(ref, xsink);
        if (!*xsink && !doLValue(lvalue_ref::get(&ref)->vexp, rc, for_remove)) {
            // see LValueHelper(const ReferenceNode&, ExceptionSink*, bool, bool)
            adoptReferenceProgram(rh.takeProgramEntry());
        }
    } catch (...) {
        constructionFailed();
        throw;
    }
}

LValueHelper::LValueHelper(const ReferenceNode& ref, RuntimeConfig& rc, ExceptionSink* xsink, ReadAccess)
        : vl(xsink), read_access(RA_VAR) {
    // the value of the reference is only read: the containers are resolved without being changed, so a missing
    // element or key reads as no value and is not created (a list past its end is not extended; qore#6435)
    read_value_only = true;
    read_only_resolution = true;
    try {
        RuntimeReferenceHelper rh(ref, xsink);
        if (!*xsink) {
            doLValue(lvalue_ref::get(&ref)->vexp, rc, false);
        }
    } catch (...) {
        constructionFailed();
        throw;
    }
}

LValueHelper::LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, ReadAccess, bool for_remove)
        : vl(xsink), read_access(RA_VAR), track_write_protection(true) {
    if (for_remove) {
        startRemovalPath();
    }
    try {
        RuntimeReferenceHelper rh(ref, xsink);
        if (!*xsink) {
            doLValue(lvalue_ref::get(&ref)->vexp, for_remove);
        }
    } catch (...) {
        constructionFailed();
        throw;
    }
}

LValueHelper::LValueHelper(const QoreValue& exp, ExceptionSink* xsink, bool for_remove,
        bool for_assignment) : LValueHelper(InlineExpression{}, exp, xsink, for_remove, for_assignment) {
}

LValueHelper::LValueHelper(const QoreValue& exp, ExceptionSink* xsink, WeakSourceAccess)
        : vl(xsink), weak_source_resolution(true) {
    startRemovalPath();
    if (!exp.isNothing() && exp.hasNode()) {
        try {
            doLValue(exp, true);
        } catch (...) {
            constructionFailed();
            throw;
        }
    }
}

LValueHelper::LValueHelper(const QoreValue& exp, ExceptionSink* xsink, bool for_remove, int (*hook)(void*),
        void* hook_arg)
        : vl(xsink), root_hook(hook), root_hook_arg(hook_arg) {
    if (for_remove) {
        startRemovalPath();
    }
    if (!exp.isNothing() && exp.hasNode()) {
        try {
            doLValue(exp, for_remove);
        } catch (...) {
            constructionFailed();
            throw;
        }
    }
    // the hook is not called if a key or an index of the path raised an exception
    assert(!root_hook || *xsink || exp.isNothing() || !exp.hasNode());
    root_hook = nullptr;
}

LValueHelper::LValueHelper(const QoreValue& exp, RuntimeConfig& rc, ExceptionSink* xsink, bool for_remove,
        bool for_assignment)
        : vl(xsink), assignment_only(for_assignment) {
    // this constructor resolves lvalues to read or assign them (foreach, references, new objects): a path for delete
    // or remove is resolved by the other constructors and navigatePath(), which set up the removal path
    assert(!for_remove);
    // exp can be 0 when called from LValueRefHelper if the attach to the Program fails, for example
    if (!exp.isNothing() && exp.hasNode()) {
        try {
            doLValue(exp, rc, for_remove);
        } catch (...) {
            constructionFailed();
            throw;
        }
    }
}

// the binding of reference elements outside the lvalue locks of a store (qore#7391; see QoreReferenceBind.h)
thread_local constinit QoreReferenceBindProbe* qore_reference_bind_probe = nullptr;

//! the innermost bind of a reference in progress in the current thread (see QoreReferenceBindFrame)
static thread_local QoreReferenceBindFrame* qore_reference_bind_frame = nullptr;

QoreReferenceBindPairList::~QoreReferenceBindPairList() {
    // the normal paths empty the list with release() or releaseWith(); a reference left here is one that the value of
    // the store also holds, so this release frees nothing
    release(nullptr);
}

void QoreReferenceBindPairList::add(ReferenceNode* r, const QoreTypeInfo* ti, LexicalSemanticPolicy policy,
        bool lexical) {
    pairs.push_back({r, ti, policy, lexical});
    // the reference is taken once the pair is held, so that a failed allocation leaves nothing to release
    r->ref();
}

bool QoreReferenceBindPairList::contains(const ReferenceNode* r, const QoreTypeInfo* ti) const {
    for (const QoreReferenceBindPair& p : pairs) {
        if (p.ref == r && p.type == ti) {
            return true;
        }
    }
    return false;
}

void QoreReferenceBindPairList::moveTo(QoreReferenceBindPairList& other) {
    if (pairs.empty()) {
        return;
    }
    // the pairs are copied before they are removed here, so that a failed allocation leaves them in this list
    other.pairs.insert(other.pairs.end(), pairs.begin(), pairs.end());
    pairs.clear();
}

void QoreReferenceBindPairList::release(ExceptionSink* xsink) {
    while (!pairs.empty()) {
        ReferenceNode* r = pairs.back().ref;
        pairs.pop_back();
        r->deref(xsink);
    }
}

void QoreReferenceBindPairList::releaseWith(LValueHelper& lvh) {
    while (!pairs.empty()) {
        // the list keeps the reference until the helper holds it: a save that fails leaves it in the list (qore#8081)
        lvh.saveTempKept(QoreValue(pairs.back().ref));
        pairs.pop_back();
    }
}

QoreReferenceBindProbe::QoreReferenceBindProbe(const QoreBindRetry* retry, bool verify) : retry(retry),
        prev(qore_reference_bind_probe), verify(verify) {
    qore_reference_bind_probe = this;
}

QoreReferenceBindProbe::QoreReferenceBindProbe(const QoreBindRetry* retry, const QoreReferenceBindPairList* bound,
        bool locked) : retry(retry), bound(bound), prev(qore_reference_bind_probe), locked(locked) {
    qore_reference_bind_probe = this;
}

QoreReferenceBindProbe::~QoreReferenceBindProbe() {
    uninstall();
}

void QoreReferenceBindProbe::uninstall() {
    if (installed) {
        assert(qore_reference_bind_probe == this);
        qore_reference_bind_probe = prev;
        installed = false;
    }
}

QoreReferenceBindProbe::QoreReferenceBindProbe(const QoreReferenceBindPairList& bound, BindNow)
        : QoreReferenceBindProbe(nullptr, &bound, false) {
    bind_now = true;
}

constinit thread_local QoreConversionProbe* qore_conversion_probe = nullptr;

QoreConversionProbe::QoreConversionProbe(bool refuses) : prev(qore_conversion_probe), refuses(refuses) {
    qore_conversion_probe = this;
}

QoreConversionProbe::~QoreConversionProbe() {
    assert(qore_conversion_probe == this);
    qore_conversion_probe = prev;
}

void QoreConversionCodeScope::suspend() {
    qore_conversion_probe = nullptr;
    if (qore_reference_bind_probe && qore_reference_bind_probe->bindsNow()) {
        prev_bind = qore_reference_bind_probe;
        qore_reference_bind_probe = nullptr;
    }
}

void QoreConversionCodeScope::restore() {
    qore_conversion_probe = prev;
    if (prev_bind) {
        qore_reference_bind_probe = prev_bind;
    }
}

int qore_refuse_conversion_code(ExceptionSink* xsink) {
    // a conversion made with no exception sink reports its error itself, unless the store makes it again
    ExceptionSink local_xsink;
    if (QoreConversionProbe* probe = qore_conversion_probe) {
        probe->noteNeedsCode();
        if (!xsink) {
            return -1;
        }
    }
    (xsink ? xsink : &local_xsink)->raiseException("CONVERSION-ERROR", "the conversion of a value cannot run code "
        "while the thread changes a list or a hash through a weak reference");
    return -1;
}

bool QoreReferenceBindProbe::record(ReferenceNode* r, const QoreTypeInfo* ti, LexicalSemanticPolicy policy,
        bool lexical) {
    // a reference bound by an earlier round of the store, or being bound by a bind of this thread that runs this
    // check, is accepted as it is; a reference found twice in the value is recorded once
    if ((retry && retry->isBound(r, ti)) || (bound && bound->contains(r, ti)) || QoreReferenceBindFrame::active(r, ti)
            || pairs.contains(r, ti)) {
        return true;
    }
    // the probe of a container operation whose values were checked before it refuses a reference that needs a bind:
    // the operation's own check fails before it stores the value
    if (verify) {
        return false;
    }
    pairs.add(r, ti, policy, lexical);
    return true;
}

QoreReferenceBindFrame::QoreReferenceBindFrame(const ReferenceNode* r, const QoreTypeInfo* ti) : r(r), ti(ti),
        prev(qore_reference_bind_frame) {
    qore_reference_bind_frame = this;
}

QoreReferenceBindFrame::~QoreReferenceBindFrame() {
    assert(qore_reference_bind_frame == this);
    qore_reference_bind_frame = prev;
}

bool QoreReferenceBindFrame::active(const ReferenceNode* r, const QoreTypeInfo* ti) {
    for (const QoreReferenceBindFrame* f = qore_reference_bind_frame; f; f = f->prev) {
        if (f->r == r && f->ti == ti) {
            return true;
        }
    }
    return false;
}

QoreValue QoreBindRetry::takeValue() {
    assert(state && state->has_value);
    QoreValue rv = state->value;
    state->value = QoreValue();
    state->has_value = false;
    return rv;
}

void QoreBindRetry::setPending(QoreValue& value, QoreReferenceBindPairList& pairs, ExceptionSink& error,
        const QoreTypeInfo* ti, LValueHelper& lvh) {
    if (!state) {
        state = new QoreBindRetryState(lvh.vl.xsink);
    }
    QoreBindRetryState& st = *state;
    assert(!st.is_pending);
    assert(st.pending.empty());
    // the references are taken first, so that a failed allocation leaves the value with the caller
    pairs.moveTo(st.pending);
    keepValue(value, lvh);
    st.error.assimilate(error);
    st.target_type = ti;
    st.is_pending = true;
}

void QoreBindRetry::keepValue(QoreValue& value, LValueHelper& lvh) {
    QoreBindRetryState& st = *state;
    if (st.has_value) {
        // a value of an earlier round that the store site did not take (it gets its value again for each round) is
        // released after the lvalue's locks
        // room for the save first: the value is taken from the state before it is saved (qore#8081)
        lvh.reserveTemp();
        QoreValue old = st.value;
        st.value = QoreValue();
        st.has_value = false;
        lvh.saveTemp(old);
    }
    // an operation that checked its operand before it took it (a container store) gives no value: it takes the operand
    // again
    if (!value.isNothing()) {
        st.value = value;
        value = QoreValue();
        st.has_value = true;
    }
}

int QoreBindRetry::setConversion(QoreValue& operand, QoreStoreConversion::Kind kind, const QoreTypeInfo* type,
        const TypedHashDecl* context, std::string&& desc, q_lvalue_vts_e type_source,
        const LexicalSemanticPolicy* policy, bool native, LValueHelper& lvh) {
    if (!state) {
        state = new QoreBindRetryState(lvh.vl.xsink);
    }
    QoreBindRetryState& st = *state;
    assert(!st.is_pending);
    assert(st.pending.empty());
    QoreStoreConversion& c = st.conversion;
    // room for the saves first, and everything that can fail before the operand is taken (qore#8081)
    lvh.reserveTemp(5);
    c.desc = std::move(desc);
    c.type_source = type_source;
    c.type_pin.set(type);
    c.context_pin.set(context ? context->getTypeInfo() : nullptr);
    c.kind = kind;
    c.type = type;
    c.context = context;
    c.policy = policy ? *policy : LexicalSemanticPolicy();
    c.lexical = policy;
    c.native = native;
    // the value of an earlier round that the store site did not take, as in setPending()
    if (st.has_value) {
        QoreValue old = st.value;
        st.value = QoreValue();
        st.has_value = false;
        lvh.saveTemp(old);
    }
    // false if the operand of an earlier round is converted again
    bool take = true;
    if (!st.has_conversion) {
        // a value that is converted again comes from the same source
        st.converts_members = st.copy_members && operand.getInternalNode() == st.copy_members;
    } else {
        // the operand is copied once: it is converted again from that copy, unless its iterators have been read, also
        // if the check of this round was made on a value that was detached for a registered graph
        st.has_conversion = false;
        QoreValue old = st.converted;
        st.converted = QoreValue();
        if (st.iterator_read) {
            lvh.saveTemp(st.operand);
            st.operand = QoreValue();
            lvh.saveTemp(st.original);
            st.original = QoreValue();
        } else {
            lvh.saveTemp(operand);
            operand = QoreValue();
            take = false;
        }
        lvh.saveTemp(old);
    }
    if (take) {
        assert(!st.operand.hasNode());
        st.operand = operand;
        operand = QoreValue();
        // no change made through a weak reference reaches the operand from here on: the copy is taken before the locks
        // are released and before any code runs
        assert(!st.original.hasNode());
        st.original = st.operand.refSelf();
        st.designated_copies.clear();
        if (qore_weak_read_value(st.operand, st.xsink, &st.designated_copies)) {
            st.designated_copies.clear();
            return -1;
        }
        if (st.original.rawBits() == st.operand.rawBits()) {
            // not the last reference, but its release can wait for the lock of another thread
            lvh.saveTemp(st.original);
            st.original = QoreValue();
        }
    }
    st.target_type = kind == QoreStoreConversion::Kind::Assign ? type : nullptr;
    st.conversion_pending = true;
    st.is_pending = true;
    return 0;
}

QORE_INTERN_COLD void QoreBindRetry::checkConversionSource(const QoreValue& operand, bool is_hash, LValueHelper& lvh) {
    if (!hasConversion()) {
        return;
    }
    QoreBindRetryState& st = *state;
    // the operand of a round is the object, or the copy of its members for a hash if there is one
    const bool members = operand.getType() == NT_OBJECT
        ? is_hash
        : st.copy_members && operand.getInternalNode() == st.copy_members;
    if (members == st.converts_members) {
        return;
    }
    // the values are released after the lvalue's locks; room for the saves first (qore#8081)
    lvh.reserveTemp(3);
    st.has_conversion = false;
    st.iterator_read = false;
    st.designated_copies.clear();
    for (QoreValue* v : {&st.converted, &st.operand, &st.original}) {
        QoreValue old = *v;
        *v = QoreValue();
        lvh.saveTemp(old);
    }
}

//! checks the limits of the thread before the value of an element or member is converted; returns true on an exception
/** Each list or hash is counted on its own, as each one that holds an iterator is converted: the elements can be the
    same long list any number of times
*/
static bool qore_check_convert_operand(const QoreValue& v, ExceptionSink* xsink) {
    const qore_type_t t = v.getType();
    return (t == NT_LIST || t == NT_HASH) && qore_check_walk_limits(xsink, "type conversion", 1);
}

//! adds the value \a v to the list \a l, converted for its element type; takes the reference of the value
static int qore_convert_list_operand(QoreListNode& l, QoreValue v, const QoreStoreConversion& c, ExceptionSink* xsink) {
    if (c.lexical) {
        qore_list_private::pushRaising(l, v, xsink, c.policy);
    } else {
        qore_list_private::pushCanonicalRaising(l, v, xsink);
    }
    return *xsink ? -1 : 0;
}

//! converts a value for the member \a key of the hash that += merges it into, as the operation does
static void qore_convert_hash_operand(const typed_hash_decl_private* hd, const char* key, ValueHolder& value,
        const QoreStoreConversion& c, ExceptionSink* xsink) {
    if (hd) {
        if (c.lexical) {
            hd->runtimeAssignKey(key, value, xsink, c.policy);
        } else {
            hd->runtimeAssignKey(key, value, xsink);
        }
        return;
    }
    // the holder keeps the value: it is released also if the conversion throws std::bad_alloc
    if (c.lexical) {
        QoreTypeInfo::acceptInputKey(c.type, key, *value, xsink, c.policy);
    } else {
        QoreTypeInfo::acceptInputKey(c.type, key, *value, xsink);
    }
}

//! returns true if the exception of a conversion, if any, says nothing about the value that was converted
/** The thread was cancelled, reached a limit or got no memory; the operation ends with this exception
*/
static bool qore_conversion_ended_by_thread(ExceptionSink& xsink) {
    return xsink && (xsink.isThreadExit() || qore_thread_error_code(xsink)
        || qore_list_private::isAllocationError(&xsink));
}

//! returns true if the operation itself refuses a value for the member \a key of a hash with no code run
/** Such a value is left as it is: += of a hash stores the other members also when one is refused.  The conversion of
    the value raised the exception in \a xsink; one that says nothing about the value is no refusal
*/
static bool qore_hash_operand_refused(const typed_hash_decl_private* hd, const char* key, const QoreValue& value,
        const QoreStoreConversion& c, ExceptionSink* xsink) {
    if (qore_conversion_ended_by_thread(*xsink)) {
        return false;
    }
    QoreConversionProbe code_probe(true);
    ExceptionSink check_xsink;
    // what the check leaves is released with the exceptions of the store, not those of the check
    ValueHolder v(value.refSelf(), xsink);
    qore_convert_hash_operand(hd, key, v, c, &check_xsink);
    const bool rv = check_xsink && !code_probe.needsCode() && !qore_conversion_ended_by_thread(check_xsink);
    check_xsink.clear();
    return rv;
}

QORE_INTERN_COLD int QoreBindRetry::convertOperand() {
    QoreBindRetryState& st = *state;
    const QoreStoreConversion& c = st.conversion;
    ExceptionSink* xsink = st.xsink;
    // the readers of every container that a weak reference designates wait for this lock
    assert(!qore_weak_lock_depth);
    assert(!st.has_conversion && !st.has_value);
    st.conversion_pending = false;
    // the operand is held twice while it is converted: the conversion copies what it changes
    ValueHolder v(xsink);
    // the lists and hashes that the conversion left as they are, are stored themselves
    auto restore = [&st, xsink](QoreValue& n) {
        if (st.original.hasNode() && !*xsink) {
            qore_weak_restore_containers(n, st.original, st.operand, st.designated_copies, xsink);
        }
    };
    {
        QoreConversionProbe code_probe(false);
        QoreReferenceBindProbe bind_probe(st.bound, QoreReferenceBindProbe::BindNow());
        QoreWeakCopyHolders copy_holders(st.designated_copies);
        try {
            switch (c.kind) {
                case QoreStoreConversion::Kind::Assign: {
                    QoreValue n = st.operand.refSelf();
                    try {
                        QoreTypeInfo::acceptDeferredAssignment(c.type, c.desc.c_str(), n, c.type_source, c.native,
                            c.lexical ? &c.policy : nullptr, xsink);
                    } catch (std::bad_alloc&) {
                        qore_raise_allocation_failure(xsink, "the conversion of a value for an assignment");
                    }
                    if (*xsink && c.context) {
                        typed_hash_decl_private::get(*c.context)->appendAssignmentContext(xsink);
                    }
                    restore(n);
                    v = n;
                    break;
                }

                case QoreStoreConversion::Kind::Element:
                case QoreStoreConversion::Kind::ListMerge: {
                    ReferenceHolder<QoreListNode> l(new QoreListNode(c.type), xsink);
                    if (c.kind == QoreStoreConversion::Kind::ListMerge && st.operand.getType() == NT_LIST) {
                        ConstListIterator i(st.operand.get<const QoreListNode>());
                        while (i.next()) {
                            if (i.index() && !(i.index() % 100)
                                    && qore_check_cancel(xsink, "list element conversion")) {
                                break;
                            }
                            if (qore_check_convert_operand(i.getValue(), xsink)
                                    || qore_convert_list_operand(**l, i.getReferencedValue(), c, xsink)) {
                                break;
                            }
                        }
                    } else {
                        qore_convert_list_operand(**l, st.operand.refSelf(), c, xsink);
                    }
                    if (!*xsink) {
                        QoreValue n = *l;
                        restore(n);
                        // a value added in place of a list is given as a list: the converted value can be a list itself
                        v = c.kind == QoreStoreConversion::Kind::Element ? l->getReferencedEntry(0)
                            : QoreValue(l.release());
                    }
                    break;
                }

                case QoreStoreConversion::Kind::HashMerge:
                case QoreStoreConversion::Kind::HashDeclMerge: {
                    const typed_hash_decl_private* hd = c.kind == QoreStoreConversion::Kind::HashDeclMerge
                        ? typed_hash_decl_private::get(*QoreTypeInfo::getUniqueReturnHashDecl(c.type)) : nullptr;
                    // the values of a hash of a hashdecl have no common type
                    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hd ? autoTypeInfo : c.type), xsink);
                    ConstHashIterator i(st.operand.get<const QoreHashNode>());
                    size_t count = 0;
                    while (i.next()) {
                        if (!(++count % 100) && qore_check_cancel(xsink, "hash value conversion")) {
                            break;
                        }
                        if (qore_check_convert_operand(i.get(), xsink)) {
                            break;
                        }
                        ValueHolder e(i.getReferenced(), xsink);
                        qore_convert_hash_operand(hd, i.getKey(), e, c, xsink);
                        if (*xsink) {
                            if (!qore_hash_operand_refused(hd, i.getKey(), i.get(), c, xsink)) {
                                break;
                            }
                            // the operation raises the error of this value itself, and stores the others
                            xsink->clear();
                            e = i.getReferenced();
                            // the values have no common type then
                            qore_hash_private::get(**h)->complexTypeInfo = autoHashTypeInfo;
                        }
                        [[maybe_unused]] QoreValue old = qore_hash_private::get(**h)->swapKeyValue(i.getKey(),
                            e.release(), nullptr);
                        assert(old.isNothing());
                    }
                    if (!*xsink) {
                        QoreValue n = *h;
                        restore(n);
                        v = h.release();
                    }
                    break;
                }
            }
        } catch (std::bad_alloc&) {
            // the caller stores nothing with an exception raised; what was converted is released by its holder
            qore_raise_allocation_failure(xsink, "the conversion of a value for an assignment");
        }
        bind_probe.uninstall();
        st.iterator_read = st.iterator_read || code_probe.iteratorRead();
        // the store does not bind them again
        bind_probe.pairs.moveTo(st.bound);
    }
    if (*xsink) {
        return -1;
    }
    if (c.kind == QoreStoreConversion::Kind::Assign) {
        st.value = v->refSelf();
        st.has_value = true;
    }
    st.converted = v.release();
    st.has_conversion = true;
    return 0;
}

void QoreBindRetry::release() {
    std::unique_ptr<QoreBindRetryState> st(state);
    state = nullptr;
    st->pending.release(st->xsink);
    st->bound.release(st->xsink);
    if (st->has_value) {
        st->value.discard(st->xsink);
    }
    st->converted.discard(st->xsink);
    st->operand.discard(st->xsink);
    st->original.discard(st->xsink);
    // an exception kept here was not reported because the store ended with another one
    st->error.clear();
    if (st->copy_members) {
        st->copy_members->deref(st->xsink);
    }
    if (st->copy_object) {
        st->copy_object->deref(st->xsink);
    }
    for (auto* gates : {&st->gates, &st->old_gates}) {
        for (QoreBindRetryGate& gate : *gates) {
            gate.value.discard(st->xsink);
            if (gate.object) {
                gate.object->deref(st->xsink);
            }
        }
    }
}

QORE_INTERN_COLD void QoreBindRetry::setOperandCopy(QoreObject* o, ExceptionSink* xsink) {
    if (!state) {
        state = new QoreBindRetryState(xsink);
    }
    QoreBindRetryState& st = *state;
    assert(!st.is_pending);
    // the store site has taken the value of the last round
    assert(!st.has_value);
    // the members are copied once: the rounds after that add the copy
    assert(!st.copy_object);
    o->ref();
    st.copy_object = o;
    st.is_pending = true;
}

QORE_INTERN_COLD size_t QoreBindRetry::startGateValues(ExceptionSink* xsink) {
    if (!state) {
        state = new QoreBindRetryState(xsink);
    }
    QoreBindRetryState& st = *state;
    if (st.next_gate < st.gates.size()) {
        // the path of this round went elsewhere; released with the state, as a lock is held here
        st.old_gates.reserve(st.old_gates.size() + st.gates.size() - st.next_gate);
        std::move(st.gates.begin() + st.next_gate, st.gates.end(), std::back_inserter(st.old_gates));
        st.gates.resize(st.next_gate);
    }
    return st.next_gate;
}

QORE_INTERN_COLD void QoreBindRetry::addGateValue(QoreObject* o, const QoreVarInfo* var, const char* member,
        const QoreMemberInfo* info, const QoreValue& value) {
    assert(state);
    // the entry first, whose allocation can fail; the references are taken for it
    state->gates.push_back(QoreBindRetryGate{o, var, info, member ? member : "", value});
    if (o) {
        o->ref();
    }
    value.refSelf();
}

QORE_INTERN_COLD bool QoreBindRetry::takeGateValue(const QoreObject* o, const QoreVarInfo* var, const char* member,
        const QoreMemberInfo* info, QoreValue& value) {
    if (!state || state->next_gate >= state->gates.size()) {
        return false;
    }
    const QoreBindRetryGate& gate = state->gates[state->next_gate];
    if (gate.object != o || gate.var != var || gate.info != info || (member && gate.member != member)) {
        // the path goes elsewhere: the values left belong to the old one
        state->old_gates.reserve(state->old_gates.size() + state->gates.size() - state->next_gate);
        std::move(state->gates.begin() + state->next_gate, state->gates.end(), std::back_inserter(state->old_gates));
        state->gates.resize(state->next_gate);
        return false;
    }
    value = gate.value.refSelf();
    ++state->next_gate;
    return true;
}

QoreHashNode* qore_copy_operand_members(const QoreObject& o, ExceptionSink* xsink) {
    // an untyped hash, whose merge checks nothing; the values are checked when they are added to their target
    ReferenceHolder<QoreHashNode> members(new QoreHashNode(autoTypeInfo), xsink);
    {
        // a new hash replaces no value
        SafeDerefHelper sdh(xsink);
        qore_object_private::get(o)->mergeDataToHash(*members, sdh, xsink);
    }
    return *xsink ? nullptr : members.release();
}

bool QoreBindRetry::againIntern() {
    QoreBindRetryState& st = *state;
    if (!st.is_pending) {
        return false;
    }
    st.is_pending = false;
    ExceptionSink* xsink = st.xsink;
#ifdef DEBUG
    // the store site calls again() after its helper has been destroyed, so no lvalue lock is held
    assert(!qore_lvalue_write_locks_held);
#endif
    if (st.rounds >= MaxRounds) {
        // every round had references to bind or values to convert: the type of the target changed meanwhile
        st.pending.release(xsink);
        st.error.clear();
        xsink->raiseException("REFERENCE-BIND-ERROR", "the type of the target changed while the value was "
            "converted for it or its reference elements were bound");
        return false;
    }
    ++st.rounds;
    // the path of the next round takes the values from the first one on
    st.next_gate = 0;
    if (st.copy_object && !st.copy_members) {
        // the members of the operand are read with its lock alone (qore#9641)
        st.copy_members = qore_copy_operand_members(*st.copy_object, xsink);
        return st.copy_members;
    }
    if (st.conversion_pending) {
        // a destructor of a value that the last round released can have raised an exception: no more code runs then
        return !*xsink && !convertOperand();
    }
    {
        // the references are bound in the order that the check found them, with no lock held; code that the binds
        // run binds its own references inline or makes stores of its own
        QoreReferenceBindProbeSuspend suspend;
        QoreReferenceBindPairList pairs;
        st.pending.moveTo(pairs);
        for (size_t i = 0, e = pairs.size(); i < e; ++i) {
            qore_reference_bind_pair(pairs[i], xsink);
            if (*xsink) {
                // the error of an element is reported before that of a later element (the exception that the check
                // raised after it recorded the references); the referents bound before stay converted
                pairs.release(xsink);
                st.error.clear();
                return false;
            }
        }
        pairs.moveTo(st.bound);
    }
    if (st.error) {
        // the check raised an exception for a later element: reported now that the earlier ones have been bound
        xsink->assimilate(st.error);
        return false;
    }
    return true;
}

const QoreValue qore_store_no_lvalue = QoreValue();

//! returns the number of the keys and indices of the lvalue path \a n, as LValueHelper::getPathKeys() finds them
static size_t qore_lvalue_path_key_count(const QoreValue& n) {
    size_t count = 0;
    QoreValue c = n;
    while (c.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = c.getInternalNode();
        if (auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            ++count;
            c = op->getLeft();
        } else if (auto* hop = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            ++count;
            c = hop->getLeft();
        } else if (auto* cop = qore_get_cast_operator_node(node)) {
            c = cop->getExp();
        } else {
            break;
        }
    }
    return count;
}

QoreStorePathKeys::~QoreStorePathKeys() {
    LValueHelper::PathKey* keys = store.data();
    while (store.count) {
        LValueHelper::PathKey& key = keys[--store.count];
        if (key.needs_deref) {
            key.value.discard(xsink);
        }
    }
}

int QoreStorePathKeys::eval(const QoreValue& exp) {
    assert(!store.count);
    size_t count = qore_lvalue_path_key_count(exp);
    if (count > LValueHelper::PathKeyStore::BufSize) {
        store.more.resize(count);
    }
    return evalIntern(exp);
}

int QoreStorePathKeys::evalIntern(const QoreValue& n) {
    // the steps of the path as LValueHelper::getPathKeys() finds them; the keys nearer the root are evaluated first
    if (n.getType() != NT_OPERATOR) {
        return 0;
    }
    const AbstractQoreNode* node = n.getInternalNode();
    QoreValue key;
    if (auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
        if (evalIntern(op->getLeft())) {
            return -1;
        }
        key = op->getRight();
    } else if (auto* hop = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
        if (evalIntern(hop->getLeft())) {
            return -1;
        }
        key = hop->getRight();
    } else if (auto* cop = qore_get_cast_operator_node(node)) {
        return evalIntern(cop->getExp());
    } else {
        return 0;
    }
    // evaluated as LValueHelper::evalPathKeys() evaluates a key
    bool needs_deref = true;
    QoreValue v;
    if (key.needsEval()) {
        // each key is a statement of its own, whose temporaries are released when it has been evaluated
        QoreStatementTempScope temps(xsink);
        v = key.eval(needs_deref, xsink);
        // a value borrowed from a variable gets a reference of its own: a later key can assign the variable, and the
        // key keeps the value that it had when it was evaluated
        if (!needs_deref && v.needsRef()) {
            v.refSelf();
            needs_deref = true;
        }
    } else {
        v = key;
        needs_deref = false;
    }
    // kept before the exception is tested, so that the destructor releases it
    assert(store.count < (store.more.empty() ? LValueHelper::PathKeyStore::BufSize : store.more.size()));
    new (&store.data()[store.count++]) LValueHelper::PathKey{v, needs_deref};
    return *xsink ? -1 : 0;
}

//! returns true if the key expression \a key of a step of an lvalue path gives the same key with no side effect when it
//! is evaluated again for a retry of the store (qore#7391)
static bool qore_lvalue_store_key_reevaluable(const QoreValue& key) {
    // a constant is the key itself
    if (!key.needsEval()) {
        return true;
    }
    if (key.getType() != NT_VARREF) {
        return false;
    }
    // a read of a local variable: not a declaration, and not a variable of another kind
    const AbstractQoreNode* node = key.getInternalNode();
    if (typeid(*node) != typeid(VarRefNode)) {
        return false;
    }
    const VarRefNode* v = static_cast<const VarRefNode*>(node);
    if (v->getType() != VT_LOCAL) {
        return false;
    }
    // a local variable that is not closure-bound can be reached by no reference and no closure, nor by another
    // thread: only the code of its own frame changes it, and that code runs nothing between the rounds of the store
    // (the binds write through references, and the code that the resolution of the path and the binds run, such as a
    // write gate, an accessor or a member notification, runs in frames of its own); a top-level local variable, which
    // other code of its Program can use, is not; a variable of a scalar type holds no reference and no weak
    // reference, through which its read would read another lvalue
    const LocalVar* lv = v->ref.id;
    if (!lv || lv->closureUse() || lv->isTopLevel() || lv->isWeakAssigned()) {
        return false;
    }
    switch (QoreTypeInfo::getSingleReturnType(lv->getTypeInfo())) {
        case NT_INT:
        case NT_STRING:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_BOOLEAN:
        case NT_DATE:
        case NT_BINARY:
            return true;
        default:
            return false;
    }
}

bool qore_lvalue_store_keys_first(const QoreValue& exp) {
    QoreValue c = exp;
    while (c.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = c.getInternalNode();
        if (auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            if (!qore_lvalue_store_key_reevaluable(op->getRight())) {
                return true;
            }
            c = op->getLeft();
        } else if (auto* hop = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            if (!qore_lvalue_store_key_reevaluable(hop->getRight())) {
                return true;
            }
            c = hop->getLeft();
        } else if (auto* cop = qore_get_cast_operator_node(node)) {
            c = cop->getExp();
        } else {
            break;
        }
    }
    return false;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD uint8_t QoreStorePathMode::set(const QoreValue& exp, uint8_t site_flags) const {
    return setKeysFirst(qore_lvalue_store_keys_first(exp), site_flags);
}

int qore_store_resolve_lvalue(LValueHelper& lvh, const QoreValue& exp, const QoreStorePathKeys* keys) {
    // NOTHING, which check_lvalue() accepts as an lvalue, has no lvalue: it is not resolved, as by the helper
    // constructors, and the store changes nothing (issue #6480)
    if (exp.isNothing() || !exp.hasNode()) {
        return -1;
    }
    int rc = keys ? lvh.resolveWithKeys(exp, *keys) : lvh.doLValue(exp, false);
    return rc || !lvh ? -1 : 0;
}

int qore_store_resolve_lvalue(LValueHelper& lvh, const QoreValue& exp, RuntimeConfig& rc,
        const QoreStorePathKeys* keys) {
    // NOTHING has no lvalue (see above)
    if (exp.isNothing() || !exp.hasNode()) {
        return -1;
    }
    int rv = keys ? lvh.resolveWithKeys(exp, rc, *keys) : lvh.doLValue(exp, rc, false);
    return rv || !lvh ? -1 : 0;
}

template <typename F>
int LValueHelper::resolveWithKeysIntern(const QoreStorePathKeys& keys, F resolve) {
    size_t count = keys.size();
    if (!count) {
        return resolve();
    }
    // the steps take the keys as they take those that evalPathKeys() evaluated, the outermost step the last one; they
    // are borrowed from the store site, whose retries give them to the steps again
    PathKeyStore store;
    if (count > PathKeyStore::BufSize) {
        store.more.resize(count);
    }
    PathKey* data = store.data();
    for (size_t i = 0; i < count; ++i) {
        new (&data[i]) PathKey{keys.get(i), false};
    }
    store.count = count;

    // restores the state of the helper however the resolution ends
    class StorePathKeysScope {
    public:
        StorePathKeysScope(LValueHelper& lvh, PathKeyStore& store) : lvh(lvh), store(store) {
            assert(!lvh.path_keys);
            assert(!lvh.root_hook);
            lvh.path_keys = &store;
            lvh.root_hook = LValueHelper::storePathKeysRootHook;
            lvh.root_hook_arg = &lvh;
        }

        ~StorePathKeysScope() {
            lvh.root_hook = nullptr;
            lvh.root_hook_arg = nullptr;
            if (lvh.path_keys == &store) {
                lvh.path_keys = nullptr;
            }
        }

    private:
        LValueHelper& lvh;
        PathKeyStore& store;
    };

    StorePathKeysScope scope(*this, store);
    return resolve();
}

int LValueHelper::storePathKeysRootHook(void* arg) {
    LValueHelper& lvh = *static_cast<LValueHelper*>(arg);
    // the steps of the path have taken their keys; the path of a reference that the root holds, whose keys were
    // evaluated when the reference was made, is resolved as for any other use of the reference (qore#7391)
    assert(lvh.path_keys && !lvh.path_keys->count);
    lvh.path_keys = nullptr;
    return 0;
}

int LValueHelper::resolveWithKeys(const QoreValue& exp, const QoreStorePathKeys& keys) {
    return resolveWithKeysIntern(keys, [&]() { return doLValue(exp, false); });
}

int LValueHelper::resolveWithKeys(const QoreValue& exp, RuntimeConfig& rc, const QoreStorePathKeys& keys) {
    return resolveWithKeysIntern(keys, [&]() { return doLValue(exp, rc, false); });
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD void LValueHelper::releaseAllocatedBindRetry() {
    assert(cold_flags & ColdBindRetryAllocated);
    cold_flags &= ~ColdBindRetryAllocated;
    delete bind_retry;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD void LValueHelper::releaseForBindRetry(QoreBindRetry& retry) {
    assert(isBindPending());
    retry.takeFrom(*bind_retry);
    ExceptionSink* xsink = vl.xsink;
    bool for_assignment = assignment_only;
    // the helper is released as its destructor releases it, with its locks, and is left empty: the destructor of the
    // store site then has nothing to do
    this->~LValueHelper();
    new (this) LValueHelper(xsink, for_assignment);
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD void LValueHelper::adoptBindRetry(QoreBindRetry& retry) {
    assert(!(cold_flags & BindRetrySet));
    std::unique_ptr<QoreBindRetry> r = std::make_unique<QoreBindRetry>();
    r->takeFrom(retry);
    bind_retry = r.release();
    cold_flags |= ColdBindRetryAllocated | BindRetryEnabled;
}

void LValueHelper::dropMemberNotifications() {
    qore_auto_vlock_ops(vl).dropMemberNotifications();
}

// this constructor function is used to scan objects after initialization
LValueHelper::LValueHelper(QoreObject& self, ExceptionSink* xsink) : vl(xsink), before(true),
        robj(qore_object_private::get(self)) {
    ocvec.push_back(ObjCountRec(&self));
}

// Runtime native callbacks can race with other writers of the object's members. No parent-container count
// snapshot is needed here: only the final recursive-reference scan uses this root, under its own synchronization.
LValueHelper::LValueHelper(QoreObject& self, ExceptionSink* xsink, ObjectScan) : vl(xsink), before(true),
        robj(qore_object_private::get(self)) {
}

LValueHelper::LValueHelper(ExceptionSink* xsink, bool for_assignment) : vl(xsink), assignment_only(for_assignment) {
}

constinit thread_local void* qore_objcount_rec_block = nullptr;

void qore_free_objcount_rec_block() {
    if (reinterpret_cast<uintptr_t>(qore_objcount_rec_block) > 1) {
        std::allocator<ObjCountRec>().deallocate(static_cast<ObjCountRec*>(qore_objcount_rec_block), 1);
    }
    qore_objcount_rec_block = QORE_OBJCOUNT_REC_BLOCK_CLOSED;
}

void qore_open_objcount_rec_block() {
    if (qore_objcount_rec_block == QORE_OBJCOUNT_REC_BLOCK_CLOSED) {
        qore_objcount_rec_block = nullptr;
    }
}

#ifdef DEBUG
bool qore_dbg_objcount_rec_release(const QoreListNode* l) {
    {
        ocvec_t recs;
        recs.emplace_back(l);
    }
    return reinterpret_cast<uintptr_t>(qore_objcount_rec_block) > 1;
}
#endif

namespace {
//! the copies of the containers of a registered graph that the lvalues of the thread change through weak references,
//! by the helper that makes them (see LValueHelper::WeakRegisteredWrite): in the thread's table, not in the helper,
//! which is limited in size; helpers nest, and the entry of a helper is found from the newest
thread_local std::vector<std::pair<const LValueHelper*, LValueHelper::WeakRegisteredWrite*>> weak_registered_table;
}

//! the locks of the changes through weak references (see LValueHelper::lockWeakWrite()) that the helpers of this thread
//! hold, by helper; innermost last
namespace {
//! a lock of the changes through weak references that a lvalue helper of the thread holds
struct WeakWriteEntry {
    const LValueHelper* lvh;
    QoreWeakWriteLock* m;
    //! taken for a change that the owner of a registered container makes in place (LValueHelper::lockMemberChange())
    bool member;
};
}
static thread_local std::vector<WeakWriteEntry> weak_write_table;

namespace {
//! a release handed over to the end of the lock (see qore_weak_defer_release())
struct WeakDeferredRelease {
    //! with a weak reference of the entry
    RObject* obj;
    int fast;
    bool closure_var;
    bool real;
};
}

//! the releases that the thread makes when it no longer holds the lock
static thread_local std::vector<WeakDeferredRelease> weak_deferred_releases;

namespace {
//! room for releases handed over when there is no memory for weak_deferred_releases (see qore_weak_defer_release())
struct WeakDeferredReserve {
    static constexpr unsigned Size = 16;

    WeakDeferredRelease entries[Size];
    unsigned count;
};
static_assert(std::is_trivially_destructible_v<WeakDeferredReserve>);
}

//! the reserve of the thread; its entries are made after those of weak_deferred_releases
static thread_local constinit WeakDeferredReserve weak_deferred_reserve {};

//! returns true if the thread has releases to make when it no longer holds the lock
static inline bool weak_has_deferred_releases() noexcept {
    return !weak_deferred_releases.empty() || weak_deferred_reserve.count;
}

//! the helper that makes these releases when it has released its own locks (LValueHelper::releasePending()), or nullptr
//! if the end of the lock makes them; the outermost one of those that called LValueHelper::ownDeferredReleases()
static thread_local constinit const LValueHelper* weak_deferred_owner = nullptr;

namespace {
//! while a helper that has released its locks runs a setter, what the setter releases is not kept for that helper
/** The releases that the helper owns are put aside meanwhile, as they are made after its scan.  Nothing is done while a
    helper further out holds the lock: no release can be made then.
*/
class WeakDeferredOwnerScope {
public:
    explicit WeakDeferredOwnerScope(const LValueHelper* lvh) noexcept
            : owner(weak_deferred_owner == lvh && !qore_weak_lock_depth ? lvh : nullptr) {
        if (owner) [[unlikely]] {
            weak_deferred_owner = nullptr;
            kept.swap(weak_deferred_releases);
            kept_reserve = weak_deferred_reserve;
            weak_deferred_reserve.count = 0;
        }
    }

    ~WeakDeferredOwnerScope() {
        if (owner) [[unlikely]] {
            // what the setter handed over was made at the end of the lock or by a helper of the setter
            assert(!qore_weak_lock_depth && !weak_deferred_owner && !weak_has_deferred_releases());
            kept.swap(weak_deferred_releases);
            weak_deferred_reserve = kept_reserve;
            weak_deferred_owner = owner;
        }
    }

    WeakDeferredOwnerScope(const WeakDeferredOwnerScope&) = delete;
    WeakDeferredOwnerScope& operator=(const WeakDeferredOwnerScope&) = delete;

private:
    const LValueHelper* owner;
    std::vector<WeakDeferredRelease> kept;
    //! set only with an owner
    WeakDeferredReserve kept_reserve;
};
}

#ifdef DEBUG
//! the number of recursive-reference scans started by lvalue operations in the current thread
static thread_local int64 lvalue_scan_count = 0;
static thread_local int64 lvalue_removal_visit_count = 0;
static thread_local int64 lvalue_removal_probe_count = 0;
static thread_local int64 lvalue_removal_allocation_count = 0;
//! the number of old values of number lvalues copied by post-increments and post-decrements in the current thread
static thread_local int64 number_old_value_copy_count = 0;

int64 q_get_lvalue_scan_count() {
    return lvalue_scan_count;
}

int64 q_get_lvalue_removal_visit_count() {
    return lvalue_removal_visit_count;
}

int64 q_get_lvalue_removal_probe_count() {
    return lvalue_removal_probe_count;
}

int64 q_get_lvalue_removal_allocation_count() {
    return lvalue_removal_allocation_count;
}

int64 q_get_number_old_value_copy_count() {
    return number_old_value_copy_count;
}

void q_record_lvalue_removal_probe() {
    ++lvalue_removal_probe_count;
}
#endif

struct QoreRemovedValueTracker::ObjectEqual {
    bool operator()(const RObject* a, const RObject* b) const noexcept {
#ifdef DEBUG
        q_record_lvalue_removal_probe();
#endif
        return a == b;
    }
};

struct QoreRemovedValueTracker::State {
    std::unordered_set<const AbstractQoreNode*> containers;

    // Only identities are needed: an open-addressed table avoids one allocation per removed object.  At most
    // half the buckets are occupied, so every lookup has an empty bucket at which to stop.
    std::vector<const RObject*> objects;
    size_t count = 0;

    static size_t hash(const RObject* obj) {
        // Mix the address before masking: allocator alignment/size classes make the low pointer bits unsuitable
        // for power-of-two bucket counts.  This finalizer also works for zero-extended 32-bit addresses.
        uint64_t bits = reinterpret_cast<uintptr_t>(obj);
        bits ^= bits >> 33;
        bits *= UINT64_C(0xff51afd7ed558ccd);
        bits ^= bits >> 33;
        bits *= UINT64_C(0xc4ceb9fe1a85ec53);
        bits ^= bits >> 33;
        return static_cast<size_t>(bits);
    }

    static size_t slot(const std::vector<const RObject*>& table, const RObject* obj) {
        size_t mask = table.size() - 1;
        size_t pos = hash(obj) & mask;
        while (table[pos]) {
            if (ObjectEqual{}(table[pos], obj)) {
                break;
            }
            pos = (pos + 1) & mask;
        }
        return pos;
    }

    void grow() {
        // Build the new table before replacing the old one, so allocation failure leaves its membership intact.
        std::vector<const RObject*> next(objects.empty() ? 8 : objects.size() * 2, nullptr);
        for (const RObject* obj : objects) {
            if (obj) {
                next[slot(next, obj)] = obj;
            }
        }
        objects.swap(next);
    }

    void add(const RObject* obj) {
        if (objects.empty()) {
            grow();
        }
        size_t pos = slot(objects, obj);
        if (objects[pos]) {
            return;
        }
        if (count == objects.size() / 2) {
            grow();
            pos = slot(objects, obj);
        }
        objects[pos] = obj;
        ++count;
    }

    bool contains(const RObject* obj) const {
        return !objects.empty() && objects[slot(objects, obj)];
    }
};

QoreRemovedValueTracker::State& QoreRemovedValueTracker::getState() {
    if (!state) {
        state = new State;
#ifdef DEBUG
        ++lvalue_removal_allocation_count;
#endif
    }
    return *state;
}

void QoreRemovedValueTracker::releaseState() {
    delete state;
}

void QoreRemovedValueTracker::add(const RObject* obj) {
    assert(obj);
    if (!first) {
        first = obj;
    } else if (ObjectEqual{}(first, obj)) {
        return;
    } else if (!second) {
        second = obj;
    } else if (!ObjectEqual{}(second, obj)) {
        getState().add(obj);
    }
}

void QoreRemovedValueTracker::collectState(std::vector<RObject*>& out) const {
    // the objects are alive: the removed values that hold them are released only after the scans (see
    // ~LValueHelper())
    for (const RObject* o : state->objects) {
        if (o) {
            out.push_back(const_cast<RObject*>(o));
        }
    }
}

bool QoreRemovedValueTracker::contains(const RObject* obj) const {
    return (first && ObjectEqual{}(first, obj))
        || (second && ObjectEqual{}(second, obj))
        || (state && state->contains(obj));
}

bool QoreRemovedValueTracker::visit(const AbstractQoreNode* container) {
    return getState().containers.insert(container).second;
}

inline bool LValueHelper::incompleteVivification() const {
    // a list whose element type does not take NOTHING gets only the element at its end (a gap is refused), so only
    // the first element added is checked; a gap in another list starts with NOTHING there, and as no list type is
    // narrowed in place, the type check then finds a list that takes NOTHING
    for (const VivifiedEntry& entry : vivified) {
        if (entry.alternatives || (entry.rollback_on_error && *vl.xsink)) {
            return true;
        }
        if (entry.list && entry.list_size < entry.list->length && !entry.list->entry[entry.list_size]
            && entry.list->elementTypeRejectsNothing()) {
            return true;
        }
    }
    return false;
}

void LValueHelper::writeBufferElement() {
    if (!*vl.xsink) {
        buffer_target.buffer->setEntry(buffer_target.index, buffer_lvalue_value, vl.xsink);
    }
    buffer_lvalue_value.discard(vl.xsink);
    cold_flags &= ~ColdBufferElement;
    qv = nullptr;
    val = nullptr;
}

QORE_INTERN_ALWAYS_INLINE void LValueHelper::writeObjectCounts(bool& obj_chg) {
    // see if we have any object count changes
    if (!ocvec.empty()) {
        // v && qv could be nullptr if the constructor taking QoreObject& was used (to scan objects after
        // initialization)
        // the storage of an lvalue that the operation did not change is not read: its scan state is unchanged
        // (qore#7297, qore#7402)
        if (qv && !unchanged_lvalue) {
            if (rdt) {
                assert(qv && !qv->isNothing());
                if (!obj_chg) {
                    obj_chg = true;
                }
                inc_container_obj(ocvec[ocvec.size() - 1].con, rdt);
            } else {
                bool after = needs_scan(*qv);
                if (before) {
                    if (!after) {
                        inc_container_obj(ocvec[ocvec.size() - 1].con, -1);
                    }
                } else if (after) {
                    if (!obj_chg) {
                        obj_chg = true;
                    }
                    inc_container_obj(ocvec[ocvec.size() - 1].con, 1);
                }
            }
        }

        // write changes to container hierarchy
        if (path_has_weak_step) [[unlikely]] {
            // a path that crosses a weak reference can reach containers that are already on it (qore#7321)
            // the storage of an lvalue left unchanged is not read (it can have been freed, qore#7402), and its
            // change was not written to the last container of the path
            writeWeakPathChanges(qv && !unchanged_lvalue ? qv->getInternalNode() : nullptr);
        } else if (ocvec.size() > 1) {
            for (int i = ocvec.size() - 2; i >= 0; --i) {
                int dt = ocvec[i + 1].getDifference();
                if (dt) {
                    inc_container_obj(ocvec[i].con, dt);
                }

                //printd(5, "LValueHelper::~LValueHelper() %s %p has obj: %d\n", get_type_name(ocvec[i].con),
                //    ocvec[i].con, (int)needs_scan(ocvec[i].con));
            }
        }
    }
}

void LValueHelper::leaveWeakWriteForWait() {
    if (!(cold_flags & ColdWeakWriteLocked)) {
        return;
    }
    // what the destructor does with the lvalue's storage and the containers of its path, which another thread can
    // change or free once the lock is released
    if (cold_flags & ColdBufferElement) {
        writeBufferElement();
    }
    if (!vivified.empty()) {
        // an entry left with no value, which a list of the path can not hold, is removed
        finishVivified();
        vivified.clear();
    }
    noteBehindOpaque();
    if (path_has_weak_step && (val || qv)) {
        if ((cold_flags & ColdRegisteredPath) && !unchanged_lvalue && read_access == RA_NONE) {
            markRegisteredPathValue();
        }
        bool obj_chg = before;
        writeObjectCounts(obj_chg);
        if (obj_chg || (!unchanged_lvalue && (val ? val->needsScan() : needs_scan(*qv)))) {
            unchanged_lvalue_scan = true;
        }
        // neither the storage nor the path is read again
        leaveUnchangedLValue();
        ocvec.clear();
    }
    releaseWeakWriteLocked();
}

void LValueHelper::noteBehindOpaqueIntern() noexcept {
    // not getValue(), which makes a node for a large integer that the lvalue stores natively (qore#6094)
    const AbstractQoreNode* n = getInternalNode();
    if (n && (n->getType() == NT_LIST || n->getType() == NT_HASH)) {
        qore_weak_note_behind_opaque(QoreValue(const_cast<AbstractQoreNode*>(n)), BehindOpaqueEntries);
    }
}

LValueHelper::~LValueHelper() {
    noteBehindOpaque();

    // a write whose value was rejected must not leave behind the entries created to reach its target, as a rejected
    // assignment does not (see assign()): a compound assignment can store a default value in a new entry and then
    // fail to convert it, and navigation can fail after creating the entries leading to a target it cannot reach,
    // which it then releases.  An operation that reached its target and failed for another reason keeps them, as
    // the extract and splice operators do with a target that is not a list, string or binary object, except for an
    // element added to a list whose element type does not take NOTHING that still has no value, which such a list
    // cannot hold (qore#6435).  The entries are removed while the lvalue locks are still held
    // one test of the byte on the normal path for the work with the locks held (qore#7882)
    if (cold_flags & ColdLockedWork) [[unlikely]] {
        // the entries created on the path of a write of a member of a registered object that was moved down the path
        // are in the member, whose elements the write binds: they are removed after the write is committed or refused
        // (qore#9408)
        const bool vivified_after = (cold_flags & ColdRegisteredWrite) && registered_write->descended;
        if (!vivified.empty() && !vivified_after) {
            finishVivified();
        }
        // the write of a member of a registered object is committed or refused with the object's lock still held,
        // and the objects that host code added to it are marked before the lock is released (qore#7882); an element
        // of a binary object in the member is written below to the binary object that the member holds then
        if (cold_flags & ColdRegisteredWrite) {
            finishRegisteredWrite();
        }
        if (vivified_after && !vivified.empty()) {
            finishVivified();
        }
        // the same for the write of a variable that a registered closure captured (qore#7937)
        if (cold_flags & ColdRegisteredCell) {
            finishRegisteredCellWrite();
        }
    }

    if (cold_flags & ColdBufferElement) {
        writeBufferElement();
    }

    bool obj_chg = before;
    bool obj_ref = false;

    // the object counts and the scan follow the values that the lvalue's containers hold now, also when the operation
    // raised an exception: one that raised after changing a container, such as a merge that stored a key before it
    // refused another one, leaves the change in place, and the containers above it, and the recursive set of the
    // object holding them, must count it (qore#7322)
    if (val || qv) {
        writeObjectCounts(obj_chg);

        if (!obj_chg && (unchanged_lvalue ? unchanged_lvalue_scan : (val ? val->needsScan() : needs_scan(*qv)))) {
            obj_chg = true;
        } else if (obj_chg && removalKeptGraph()) {
            // the removal took out no value that can take part in a recursive graph
            obj_chg = false;
        }
        if (robj) {
            robj->tRef();
            obj_ref = true;
        }
        //printd(5, "LValueHelper::~LValueHelper() robj: %p before: %d rdt: %d obj_chg: %d (val: %s qv: %s v: %s)\n",
        //    robj, before, rdt, obj_chg, val ? val->getTypeName() : "n/a", qv ? qv->getTypeName() : "n/a",
        //    v ? get_type_name(*v) : "n/a");
    }

#ifdef DEBUG
    // a test can hold the thread here, after it has assigned an lvalue reached through a reference
    if (lvid_set && !*vl.xsink && (val || qv) && !unchanged_lvalue && getType() == NT_INT) {
        if (qore_dbg_reference_lvalue_hook_t hook = qore_dbg_reference_lvalue_hook.load()) {
            hook(getValue().getAsBigInt());
        }
    }
#endif

    // the copies of lists and hashes of a registered graph that code that no sandbox governs changed through weak
    // references are committed with the lvalue's locks held, after the object counts of the path were written to them
    // (qore#8936); the containers that a write of a registered member or captured variable copied then keep their
    // identity for the weak references that designate them (qore#9052).  Both take the lock of the changes through
    // weak references themselves: if the helper holds it, for a container that the path goes on to, it is released
    // first (below), as the marking of the graphs takes other locks, and no thread waits for a lock while it holds that
    // one
    if (cold_flags & (ColdWeakRegistered | ColdRegisteredWrite | ColdRegisteredCell)) [[unlikely]] {
        // what is given up under that lock is released after the locks of the lvalue
        ownDeferredReleases();
        if (!(cold_flags & ColdWeakWriteLocked)) {
            if (cold_flags & ColdWeakRegistered) {
                commitWeakRegistered();
            }
            restoreOwnerContainers();
        }
    }

    // the pinned containers of the value that a write of a path of a registered graph left there are marked as part of
    // the graph, whatever the rule of the write (qore#8936), also when the operation raised an exception after it
    // changed the value (a merge that stored a key before it refused another one keeps the change, see above); a
    // refused write of a registered member or captured variable leaves no value bound (val and qv are cleared)
    if ((cold_flags & ColdRegisteredPath) && (val || qv) && !unchanged_lvalue && read_access == RA_NONE) [[unlikely]] {
        markRegisteredPathValue();
    }

#ifndef NDEBUG
    // the changes through the weak reference end before the container is released (see getListForChange())
    if (weak_change_list) {
        --qore_list_private::get(*weak_change_list)->weak_change;
    }
    if (weak_change_hash) {
        --qore_hash_private::get(*weak_change_hash)->weak_change;
    }
#endif

    // the lock of the changes through weak references first (it was taken after the lvalue's)
    if (cold_flags & ColdWeakWriteLocked) [[unlikely]] {
        releaseWeakWriteLocked();
        if (cold_flags & ColdWeakRegistered) {
            // not committed above; the value of the lvalue is not read any more
            commitWeakRegistered();
        }
        // not done above either; the lock of the lvalue, whose owner holds the containers, is still held
        restoreOwnerContainers();
    }

    // first free any locks
    vl.del();

    if (static_var_lvalue) {
        WeakDeferredOwnerScope deferred_scope(this);
        // write the value back to the storage the variable mirrors, after the object-count bookkeeping above and
        // with the lvalue locks released: the module stores the value with its own code, which can run anywhere
        if (!*vl.xsink) {
            static_var_lvalue->static_var->setAccessorValue(static_var_lvalue->value.release(), vl.xsink);
        } else {
            static_var_lvalue->value.release().discard(vl.xsink);
        }
        static_var_lvalue = nullptr;
    }

    // the Programs of the references that the lvalue was reached through are left now that it has been used, before
    // the member write gates and accessors, the recursive-reference scan and the release of the values that the
    // write replaced, which run code of other Programs and of modules (a jni or python callback taking its lock)
    if (cold_flags & ColdPendingRelease) [[unlikely]] {
        WeakDeferredOwnerScope deferred_scope(this);
        ref_pgms.release(vl.xsink);
    } else {
        ref_pgms.release(vl.xsink);
    }

    if (member_lvalue && member_lvalue->write_back && member_lvalue_modified && !*vl.xsink) {
        // the value that the setter of a member of a registered object gets is checked first for trusted (governed)
        // code (qore#7882); what code that no sandbox governs gives a setter is marked by the setter's store, which
        // marks the graph of what it stores in the object before it stores it (qore_registered_object_mark_store()),
        // or by its own member writes, and nothing is marked here: a value that the setter rejects is not marked
        if (!(cold_flags & ColdRegisteredWrite) || !checkRegisteredGateWrite()) [[likely]] {
            WeakDeferredOwnerScope deferred_scope(this);
            const qore_class_private* cls = qore_class_private::get(*member_lvalue->object->getClass());
            if (member_lvalue->accessor_info) {
                cls->evalMemberAccessorSet(*member_lvalue->object, member_lvalue->member.c_str(),
                    *member_lvalue->accessor_info, *member_lvalue->value, vl.xsink);
            } else {
                cls->evalMemberWriteGate(*member_lvalue->object, member_lvalue->member.c_str(), *member_lvalue->value,
                    QoreMemberWriteOp::Assign, vl.xsink).discard(vl.xsink);
            }
        }
    }

    // Whether the write removed no value that a recursive set can count: then its scan can be handed to a member
    // of the root's set that has real references (RObject::deferScanToPinnedMember()).  Decided before the removed
    // values are released: a value that needs a scan qualifies only if it is an object in no recursive set.  The
    // containers of weak references that the helper keeps at the start of tvec (holdWeakLock()) are changed in place
    // and lost no edge; they are not read here, as another thread can change them now (qore#9641)
    bool insertion_only = removal_objects.empty();
    for (nvec_t::iterator i = tvec.begin() + weak_lock_count, e = tvec.end(); insertion_only && i != e; ++i) {
        if (needs_scan(*i) && ((*i)->getType() != NT_OBJECT
            || qore_object_private::get(*static_cast<QoreObject*>(*i))->rset.load(std::memory_order_acquire))) {
            insertion_only = false;
        }
    }

    delete lvid_set;

    // set if the scan of the root scanned the objects of the values removed and replaced
    bool removals_scanned = false;
    if (robj) {
        // a value kept for lack of memory counts as a removed value (qore#8081)
        if (hasPending()) [[unlikely]] {
            insertion_only = false;
        }
        // recalculate recursive references for objects if necessary
        // a member removed from an object that the lvalue holds through a weak reference changes the object's graph
        // as one removed through a strong reference does (objectRemoved(), which sets robj), although the weak
        // reference needs no scan itself (qore#7346); tested here, where robj is set, which a write to a local
        // variable does not do
        if ((obj_chg || removal_object_scan) && !no_object_scan) {
#ifdef DEBUG
            ++lvalue_scan_count;
#endif
            // a removed or replaced edge can be counted in a recursive set only if the root is in one (#6335)
            bool root_in_set = robj->rset.load(std::memory_order_acquire) != nullptr;
            bool deferred;
            {
                // the root's set does not count an edge this write added until a scan has followed its edges
                // again; see RObject::edgesAdded()
                robj->edgesAdded();
                if (insertion_only && robj->deferScanToPinnedMember()) {
                    // no value was removed, so there are no other objects to scan either
                    deferred = false;
                } else {
                    RSetHelper rsh(*robj, vl.xsink, removed_objects.empty() ? nullptr : &removed_objects);
                    deferred = rsh.deferred();
                }
            }
            // the scan of the root would have repaired the sets of the objects that values were removed from; a
            // deferred scan is made too late for them, so they are scanned now; see objectRemoved()
            if (deferred) {
                for (RObject* o : removal_objects) {
#ifdef DEBUG
                    ++lvalue_scan_count;
#endif
                    RSetHelper rsh(*o, vl.xsink, removed_objects.empty() ? nullptr : &removed_objects);
                }
            }
            // A removed object that is still in a recursive set is scanned too: the scan of the root does not reach
            // it when the removed edge was the root's only path to it, and its set would keep counting the removed
            // edge, so that a cycle that it is part of is never collected (#6335).  An object in no recursive set
            // has no set to repair, so the scan costs nothing for an ordinary removal.
            if (root_in_set) {
                removals_scanned = true;
                if (!removed_objects.empty()) {
                    removed_objects.forEach([this] (RObject* o) {
                        if (qore_removed_object_needs_scan(o, robj)) {
#ifdef DEBUG
                            ++lvalue_scan_count;
#endif
                            RSetHelper rsh(*o, vl.xsink, &removed_objects);
                        }
                    });
                }
                // the values that an assignment replaced are not tracked as removed; the objects they hold are
                // scanned the same way
                auto scan_replaced = [this] (AbstractQoreNode* n) {
                    if (!n) {
                        return;
                    }
                    // a replaced object, the common case, is tested here; a list or hash is walked
                    if (n->getType() == NT_OBJECT) {
                        qore_object_private* o = qore_object_private::get(*static_cast<QoreObject*>(n));
                        if (qore_removed_object_needs_scan(o, robj)) {
#ifdef DEBUG
                            ++lvalue_scan_count;
#endif
                            RSetHelper rsh(*o, vl.xsink);
                        }
                    } else if (needs_scan(n)) {
                        qore_scan_removed_value_objects(QoreValue(n), robj, vl.xsink);
                    }
                };
                // after the containers of weak references that the helper keeps (see above)
                for (size_t i = weak_lock_count, e = tvec.size(); i < e; ++i) {
                    scan_replaced(tvec[i]);
                }
                // the values kept for lack of memory are replaced values as well (qore#8081)
                if (hasPending()) [[unlikely]] {
                    forEachPending(scan_replaced);
                }
            }
        }
        if (obj_ref) {
            robj->tDeref();
        }
    }
    // the cold work: one test of the byte on the normal path, as for develop's flag of the weak locks (qore#7391)
    if (cold_flags & ColdDestructorWork) [[unlikely]] {
        if ((cold_flags & ColdHoldsWeakLocks) && !removals_scanned
                && (!insertion_only || !removed_objects.empty())) {
            // a value removed or replaced in a list or a hash reached through a weak reference, whose holders are not
            // known here: the root of the lvalue, if any, is not the holder of the container (qore#7373)
            scanWeakContainerRemovals();
        }
        {
            // code that these releases run makes the releases of its own writes itself
            WeakDeferredOwnerScope deferred_scope(this);
            // the retry allocated for a store that recorded references and that the store site did not take (an
            // exception) is released after the locks (qore#7391)
            if (cold_flags & ColdBindRetryAllocated) {
                releaseAllocatedBindRetry();
            }
            // the copy of a member value of a registered object whose write was refused or dropped, and the objects
            // that host code added to it, are released with no lvalue lock held (qore#7882)
            if (cold_flags & ColdRegisteredWrite) {
                releaseRegisteredWrite();
            }
            if (cold_flags & ColdRegisteredCell) {
                releaseRegisteredCellWrite();
            }
            // the record of the copies of lists and hashes of a registered graph; the copies and the originals are
            // released with the helper's weak locks below (qore#8936)
            if (cold_flags & ColdWeakRegistered) {
                releaseWeakRegistered();
            }
        }
        // the values that tvec could not take for lack of memory, after the scans, in the order in which they were
        // kept (qore#8081)
        if (cold_flags & ColdPendingRelease) {
            releasePending();
        }
    }

    // Release the values the write replaced or removed only now, after the scan: the recursive sets they were in
    // still count the edges that pointed at them until that scan has repaired them, so releasing one before it
    // would compare what is left of its references - from outside the set - with those counts, find them equal,
    // and collect objects that are still referenced (a cycle's back edge replaced while the root is held by a
    // local variable or a list).  A removed value that the scan did not reach keeps the reference held here, which
    // only makes it look held from outside while the scan runs.
    for (nvec_t::iterator i = tvec.begin(), e = tvec.end(); i != e; ++i) {
        discard(*i, vl.xsink);
    }

    for (RObject* o : removal_objects) {
        o->tDeref();
    }

    // a read of the source of a weak assignment that the caller did not take (qore#7351)
    if (weak_source_read) [[unlikely]] {
        weak_source_read->clear(vl.xsink);
    }
}

WeakSourceRead::~WeakSourceRead() {
    if (value.hasNode() || !steps.empty()) {
        ExceptionSink xsink;
        clear(&xsink);
    }
}

void WeakSourceRead::clear(ExceptionSink* xsink) {
    value.discard(xsink);
    value = QoreValue();
    for (Step& step : steps) {
        step.key.discard(xsink);
    }
    steps.clear();
}

void WeakSourceRead::addStep(const QoreValue& key, bool member, bool string_index_char, bool negative_offsets) {
    QoreValue k = key.refSelf();
    try {
        steps.push_back({k, member, string_index_char, negative_offsets});
    } catch (...) {
        k.discard(nullptr);
        throw;
    }
}

//! returns the value that a read of the next step of a path reads from \a v, with a reference: the container or the
//! object of a weak reference, as a read through the path gives it
static QoreValue qore_weak_source_read_operand(const QoreValue& v) {
    switch (v.getType()) {
        case NT_WEAKREF_HASH:
            return reinterpret_cast<const WeakHashReferenceNode*>(v.getInternalNode())->lock();
        case NT_WEAKREF_LIST:
            return reinterpret_cast<const WeakListReferenceNode*>(v.getInternalNode())->lock();
        case NT_WEAKREF: {
            QoreObject* o = reinterpret_cast<const WeakReferenceNode*>(v.getInternalNode())->get();
            return o ? QoreValue(o->refSelf()) : QoreValue();
        }
        default:
            return v.refSelf();
    }
}

QoreValue WeakSourceRead::read(QoreProgram* pgm, ExceptionSink* xsink) {
    ValueHolder rv(value, xsink);
    value = QoreValue();
    for (Step& step : steps) {
        ValueHolder key(step.key, xsink);
        step.key = QoreValue();
        if (*xsink) {
            continue;
        }
        ValueHolder operand(qore_weak_source_read_operand(*rv), xsink);
        QoreValue next = step.member
            ? QoreHashObjectDereferenceOperatorNode::evalOnValues(*operand, *key, xsink)
            : QoreSquareBracketsOperatorNode::evalOnValues(pgm, *operand, *key, step.string_index_char,
                step.negative_offsets, xsink);
        rv = next;
    }
    steps.clear();
    return *xsink ? QoreValue() : rv.release();
}

bool LValueHelper::finishWeakSourceRead(QoreValue& res) {
    if (!weak_source_read) {
        return false;
    }
    std::unique_ptr<WeakSourceRead> rest = std::move(weak_source_read);
    ExceptionSink* xsink = vl.xsink;
    // the steps left can run Qore code (memberGate(), accessors), which must not run under the lvalue's locks
    finishForCallback();
    if (*xsink) {
        rest->clear(xsink);
        return true;
    }
    {
        ValueHolder v(rest->read(getProgram(), xsink), xsink);
        if (!*xsink) {
            res = qore_weak_source_read_operand(*v);
        }
    }
    // a list or a hash that the path holds is held weakly while the target is resolved, as the source of a weak
    // assignment that an lvalue holds is, or copied if no weak reference designates it; one that the read made, which
    // only the operand holds once the read's value is released, is the statement's own (qore#7405)
    res = qore_weak_assignment_source_read(res, xsink);
    return true;
}

int LValueHelper::weakSourceReadStep(const QoreValue& key, bool member, bool string_index_char,
        bool negative_offsets) {
    assert(weak_source_resolution);
    if (!weak_source_read) {
        // the value reached, which the step is read from
        // allocated before the reference is taken, so that nothing is left behind if the allocation throws
        weak_source_read.reset(new WeakSourceRead);
        weak_source_read->setValue(getValue().refSelf());
        clearPtr();
    }
    weak_source_read->addStep(key, member, string_index_char, negative_offsets);
    return -1;
}

bool LValueHelper::weakSourceIndexNeedsRead(const QoreValue& index) const {
    if (index.getType() == NT_LIST) {
        return true;
    }
    switch (getType()) {
        case NT_LIST:
        case NT_WEAKREF_LIST:
        case NT_HASH:
        case NT_WEAKREF_HASH:
        case NT_NOTHING:
            return false;
        default:
            return true;
    }
}

bool LValueHelper::weakSourceMemberIsLValue(QoreObject* o, const char* mem) {
    // memberGate() gives a member that the object does not hold or that is not accessible, and an accessor runs Qore
    // code, which a read runs after the lvalue is released
    return qore_object_private::get(*o)->memberReadRunsNoCode(mem);
}

void LValueHelper::keepRemovedThroughWeak(const QoreValue& v) noexcept {
    // only a value that can hold an object is scanned
    if (!needs_scan(v)) {
        return;
    }
    AbstractQoreNode* n = const_cast<AbstractQoreNode*>(v.getInternalNode());
    assert(n);
    n->ref();
    // no exception leaves here: the caller holds the value taken out of the list in a plain QoreValue; if the entry
    // cannot be allocated, the value is not kept, and its objects are not scanned
    try {
        tvec.push_back(n);
    } catch (...) {
        n->deref(nullptr);
    }
}

__attribute__((cold, noinline)) void LValueHelper::scanWeakContainerRemovals() {
    // the objects removed: each one that is in a recursive set and referenced elsewhere is scanned, as the scan of
    // the holder of the container would have repaired its set, which still counts the removed edge, so that the
    // object would be collected while it is still referenced
    removed_objects.forEach([this] (RObject* o) {
        if (qore_removed_object_needs_scan(o, nullptr)) {
#ifdef DEBUG
            ++lvalue_scan_count;
#endif
            RSetHelper rsh(*o, vl.xsink, &removed_objects);
        }
    });
    // the values that an assignment replaced, after the helper's own locks of the containers of weak references at
    // the start of tvec (holdWeakLock()), which are changed in place and lost no edge; a replaced list or hash lost
    // its edge from the holder also when another holder still shares it
    for (size_t i = weak_lock_count, e = tvec.size(); i < e; ++i) {
        AbstractQoreNode* n = tvec[i];
        if (n && needs_scan(n)) {
            qore_scan_removed_value_objects(QoreValue(n), nullptr, vl.xsink);
        }
    }
    // and those kept for lack of memory (qore#8081)
    if (hasPending()) [[unlikely]] {
        forEachPending([this] (AbstractQoreNode* n) {
            if (needs_scan(n)) {
                qore_scan_removed_value_objects(QoreValue(n), nullptr, vl.xsink);
            }
        });
    }
}

//! the nesting depth from which removedValue() continues without recursion (qore#6117)
static constexpr unsigned QORE_REMOVED_VALUE_RECURSION_LIMIT = 64;

void LValueHelper::removedValue(const QoreValue& v) {
    removedValueIntern(v, 0);
}

const AbstractQoreNode* LValueHelper::removedContainerContents(const AbstractQoreNode* n) {
    if (!qore_weak_designated_container(n)) [[likely]] {
        return n;
    }
    // the objects removed are borrowed until they are scanned, which is before the values saved are released
    QoreValue copy = qore_weak_designated_snapshot(n, false, vl.xsink);
    const AbstractQoreNode* rv = copy.getInternalNode();
    saveTemp(copy);
    return rv;
}

// cold and not inlined: it must not change how the recursive visit, which visits the values met in practice, is
// compiled
__attribute__((cold, noinline)) void LValueHelper::removedValueWithoutRecursion(const QoreValue& v) {
    assert(v.getType() == NT_LIST || v.getType() == NT_HASH);
    // a container being visited and the position in it; this makes the same calls in the same order as the
    // recursion in removedValueIntern()
    class Frame {
    public:
        //! \a contents: the container that is read for \a container (see removedContainerContents())
        Frame(const AbstractQoreNode* container, const AbstractQoreNode* contents) : container(container),
                contents(contents) {
            if (get_node_type(contents) == NT_HASH) {
                hash_iter.reset(new ConstHashIterator(static_cast<const QoreHashNode*>(contents)));
            }
        }

        //! gets the next element of the container; returns false if there are no more
        bool next(QoreValue& value) {
            if (hash_iter) {
                if (!hash_iter->next()) {
                    return false;
                }
                value = hash_iter->get();
                return true;
            }
            const QoreListNode* list = static_cast<const QoreListNode*>(contents);
            if (list_pos == list->size()) {
                return false;
            }
            value = list->retrieveEntry(list_pos++);
            return true;
        }

        const AbstractQoreNode* container;

    private:
        const AbstractQoreNode* contents;
        size_t list_pos = 0;
        std::unique_ptr<ConstHashIterator> hash_iter;
    };

    std::vector<Frame> stack;
    auto enter = [this, &stack](const QoreValue& value) {
#ifdef DEBUG
        ++lvalue_removal_visit_count;
#endif
        const AbstractQoreNode* container = value.getInternalNode();
        if (removed_objects.tracking() && !removed_objects.visit(container)) {
            return;
        }
        stack.emplace_back(container, removedContainerContents(container));
    };
    enter(v);
    while (!stack.empty()) {
        QoreValue value;
        if (!stack.back().next(value)) {
            const AbstractQoreNode* container = stack.back().container;
            stack.pop_back();
            // see removedValueIntern()
            if (removed_objects.tracking()) {
                removed_objects.visit(container);
            }
            continue;
        }
        qore_type_t type = value.getType();
        if (type == NT_LIST || type == NT_HASH) {
            removed_objects.visit(stack.back().container);
            enter(value);
        } else {
#ifdef DEBUG
            ++lvalue_removal_visit_count;
#endif
            if (type == NT_OBJECT) {
                removed_objects.add(qore_object_private::get(*value.get<const QoreObject>()));
            }
        }
    }
}

void LValueHelper::removedValueIntern(const QoreValue& v, unsigned depth) {
#ifdef DEBUG
    ++lvalue_removal_visit_count;
#endif
    if (!v.isPointer()) {
        return;
    }
    // Flat containers need no visitation storage: only a nested container can share a traversal path.  Register
    // the parent before descending so every nested container is entered through the visited set.  Object/scalar
    // children are handled here without another recursive call.
    auto child = [this, depth](const QoreValue& value, const AbstractQoreNode* parent) {
        qore_type_t type = value.getType();
        if (type == NT_LIST || type == NT_HASH) {
            removed_objects.visit(parent);
            // a deeply nested value is visited without recursion, so that it cannot overflow the stack (qore#6117)
            if (depth + 1 >= QORE_REMOVED_VALUE_RECURSION_LIMIT) {
                removedValueWithoutRecursion(value);
            } else {
                removedValueIntern(value, depth + 1);
            }
        } else {
#ifdef DEBUG
            ++lvalue_removal_visit_count;
#endif
            if (type == NT_OBJECT) {
                removed_objects.add(qore_object_private::get(*value.get<const QoreObject>()));
            }
        }
    };
    switch (v.getType()) {
        case NT_OBJECT: {
            removed_objects.add(qore_object_private::get(*v.get<const QoreObject>()));
            break;
        }
        case NT_LIST: {
            const QoreListNode* list = v.get<const QoreListNode>();
            if (removed_objects.tracking() && !removed_objects.visit(list)) {
                break;
            }
            ConstListIterator i(static_cast<const QoreListNode*>(removedContainerContents(list)));
            while (i.next()) {
                child(i.getValue(), list);
            }
            // A third object can have started tracking without a nested container.  Remember this root too,
            // since the same write can report more than one removed value.
            if (removed_objects.tracking()) {
                removed_objects.visit(list);
            }
            break;
        }
        case NT_HASH: {
            const QoreHashNode* hash = v.get<const QoreHashNode>();
            if (removed_objects.tracking() && !removed_objects.visit(hash)) {
                break;
            }
            ConstHashIterator i(static_cast<const QoreHashNode*>(removedContainerContents(hash)));
            while (i.next()) {
                child(i.get(), hash);
            }
            if (removed_objects.tracking()) {
                removed_objects.visit(hash);
            }
            break;
        }
        default:
            break;
    }
}

void LValueHelper::startContainerRemoval() {
    assert(val || qv);
    if (removal_container) {
        return;
    }
    removal_container = getInternalNode();
    switch (get_node_type(removal_container)) {
        case NT_LIST:
            removal_scan_count =
                qore_list_private::getScanCount(*static_cast<const QoreListNode*>(removal_container));
            break;
        case NT_HASH:
            removal_scan_count =
                qore_hash_private::getScanCount(*static_cast<const QoreHashNode*>(removal_container));
            break;
        default:
            break;
    }
}

bool LValueHelper::removalKeptGraph() const {
    // a container copied by ensureUnique() is a new node that the recursive sets do not know yet; the node it
    // replaced is still held in tvec here, so its address cannot have been reused; the storage of an lvalue left
    // unchanged is not read: it can have been freed (qore#7402)
    if (removal_no_skip || !removal_container || unchanged_lvalue || getInternalNode() != removal_container) {
        return false;
    }
    switch (removal_container->getType()) {
        case NT_LIST:
            return qore_list_private::getScanCount(*static_cast<const QoreListNode*>(removal_container))
                == removal_scan_count;
        case NT_HASH:
            return qore_hash_private::getScanCount(*static_cast<const QoreHashNode*>(removal_container))
                == removal_scan_count;
        case NT_OBJECT:
        case NT_WEAKREF:
            return objectRemovalNeedsNoScan();
        default:
            break;
    }
    return false;
}

int LValueHelper::set(const ReferenceNode& ref) {
    assert(!val);
    assert(!qv);
    assert(!typeInfo);
    RuntimeReferenceHelper rh(ref, vl.xsink);
    if (!*vl.xsink && !doLValue(lvalue_ref::get(&ref)->vexp, /* for_remove */ false)) {
        // see LValueHelper(const ReferenceNode&, ExceptionSink*, bool, bool)
        adoptReferenceProgram(rh.takeProgramEntry());
    }
    return *vl.xsink ? -1 : 0;
}

int LValueHelper::keepReferenceProgram(const lvalue_ref& r) {
    QoreReferenceProgramHelper rph(r, vl.xsink);
    if (!rph) {
        return -1;
    }
    adoptReferenceProgram(rph.release());
    return 0;
}

void QoreLValueReferencePrograms::addMore(QoreProgram* p) {
    try {
        if (!more) {
            more = new std::vector<QoreProgram*>;
        }
        more->push_back(p);
    } catch (...) {
        // the entry is left, so that the Program's teardown does not wait for it
        qore_program_private::decThreadCount(*p, tid, nullptr);
        throw;
    }
}

void QoreLValueReferencePrograms::releaseIntern(ExceptionSink* xsink) {
    assert(first);
    QoreProgram* p = first;
    first = nullptr;
    qore_program_private::decThreadCount(*p, tid, xsink);
    if (more) {
        std::vector<QoreProgram*>* m = more;
        more = nullptr;
        for (QoreProgram* mp : *m) {
            qore_program_private::decThreadCount(*mp, tid, xsink);
        }
        delete m;
    }
}

int LValueHelper::refuseValue(const char* desc, const QoreValue& n) {
    assert(typeInfo);
    typeInfo->doTypeException("lvalue", 0, desc, n, vl.xsink);
    write_rejected = true;
    return -1;
}

int LValueHelper::replaceEnumForWrite(const QoreValue& current, const char* desc) {
    assert(current.isEnum());
    assert(val || qv);
    // the operation leaves a plain value of the enum's base type, which an enum lvalue type refuses as it refuses its
    // assignment (qore#6195)
    if (desc && typeInfo
            && !QoreTypeInfo::parseAccepts(typeInfo, current.getEnumMember()->getEnumDecl()->getBaseTypeInfo())) {
        typeInfo->doTypeException("lvalue", 0, desc, current.getEnumBaseValue(), vl.xsink);
        write_rejected = true;
        return -1;
    }
    // room for the save first: the copy replaces the value before it is saved (qore#8081)
    reserveTemp();
    QoreValue copy = qore_enum_value_copy_for_write(current);
    if (val) {
        // QoreLValue::assignAssume() takes the copy and releases the lvalue's reference to the enum member
        saveTemp(val->assignAssume(copy));
        return 0;
    }
    QoreValue old = *qv;
    *qv = copy;
    saveTemp(old);
    return 0;
}

int LValueHelper::ensureUniqueSlow(const QoreValue& current, const char* desc) {
    if (current.isEnum()) {
        // the enum member's base value is shared and constant: the lvalue takes an owned copy to modify
        return replaceEnumForWrite(current, desc);
    }
    // never a scalar that the lvalue stores natively (qore#6094)
    assert(!val || !val->optimized());
    if (current.isShortString()) {
        char buf[7];
        current.getShortString(buf);
        assignNodeIntern(new QoreStringNode(buf, current.shortStringLen(), QCS_UTF8));
        return 0;
    }
    // an opaque reference
    assert(current.isOpaque());
    path_has_opaque_step = true;
    ensureUniqueNode();
    return 0;
}

void LValueHelper::keepCreatedNode(QoreValue rv) const {
    assert(val && val->optimized());
    // a large int or a special float, which a value holds in a new node (qore#6094); a natively stored scalar is never
    // returned as an opaque reference
    assert(!rv.isOpaque());
    AbstractQoreNode* n = rv.getInternalNode();
    assert(n);
    try {
        tvec.push_back(n);
    } catch (...) {
        n->deref(nullptr);
        throw;
    }
}

namespace {
void qore_raise_registered_cell_error(ExceptionSink* xsink, const char* name, const char* desc) noexcept;
}

int LValueHelper::refuseRegisteredWeakWrite() {
    // a weak list or hash reference that a member of a registered object holds leads to a container that the change
    // would write in place, before the check of the member's new value runs: trusted (governed) code is refused before
    // anything is written, as for a reference (qore#7882); code that no sandbox governs is not affected
    if ((cold_flags & ColdRegisteredWrite) && registered_write->slot && registered_write->governed
            && robj == static_cast<RObject*>(registered_write->obj)) [[unlikely]] {
        registered_write->raise("write through a weak reference in", "a weak list or hash reference", vl.xsink);
        // the member keeps its value
        registered_write->governed_raised = true;
        return -1;
    }
    // the same for a variable that a registered closure captured (qore#7937): a weak container reference in its value
    // (a member of a hash, an element of a list) leads to a container that the change would write in place, which the
    // copy of the value does not protect
    if ((cold_flags & ColdRegisteredCell) && registered_cell->governed
            && (!robj || robj == static_cast<RObject*>(registered_cell->cell))) [[unlikely]] {
        qore_raise_registered_cell_error(vl.xsink, registered_cell->cell->id, "a weak list or hash reference");
        registered_cell->raised = true;
        return -1;
    }
    return 0;
}

int LValueHelper::recordCellWeakTarget(AbstractQoreNode* container) {
    if (!(cold_flags & ColdRegisteredCell) || registered_cell->governed
            || (robj && robj != static_cast<RObject*>(registered_cell->cell))) {
        return 0;
    }
    QoreValue v(container->refSelf());
    try {
        registered_cell->weak_targets.push_back(v);
    } catch (...) {
        v.discard(vl.xsink);
        vl.xsink->outOfMemory();
        return -1;
    }
    return 0;
}

int LValueHelper::refuseRegisteredWeakTarget(const AbstractQoreNode* container) {
    // a list or a hash that a process-wide registration or a publication reaches (qore_container_mark_registered()):
    // a change through a weak reference passes no check of its holder, so code that a sandbox governs cannot make it,
    // whoever holds the weak reference and however it was taken; code that no sandbox governs is not affected, as for
    // a weak reference in a member of a registered object (qore#6948).  The same applies to a list or a hash of an
    // object with the rule of lent objects (pinWeakTarget()), also for the owner of the object if a sandbox governs it:
    // the weak reference does not tell whose object it came from (qore#9701)
    if (!container || (!qore_container_is_registered(container) && !qore_container_is_lent(container))) [[likely]] {
        return 0;
    }
    int decision;
    try {
        decision = qore_registered_caller_decision();
    } catch (...) {
        // fails closed
        decision = -1;
    }
    if (!decision) {
        return 0;
    }
    vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot change a %s through a "
        "weak reference when a process-wide registration or a publication reaches it, or when it was taken from an "
        "object that only its owner can give code or objects to (see "
        "SandboxManager::restrictBorrowedMemberChanges()): the change was not made; change the member itself",
        get_node_type(container) == NT_LIST ? "list" : "hash");
    return -1;
}

QoreListNode* LValueHelper::lockWeakList() {
    if (refuseRegisteredWeakWrite()) {
        return nullptr;
    }
    const WeakListReferenceNode* ref = getValue().get<WeakListReferenceNode>();
    // a list of a registered graph: the reference is taken and the copy made in one hold of the lock, as the owner can
    // hold the lock for a change (see lockMemberChange()): it would leave a list that is referenced for a copy, and
    // this change would be made in the list that it has left.  The mark is kept while the weak reference exists
    if (qore_list_private::isWeakRegistered(*ref->borrow())) [[unlikely]] {
#ifdef DEBUG
        qore_dbg_locked_change_point("copy");
#endif
        QoreWeakReadGuard guard(true);
        return static_cast<QoreListNode*>(weakRegisteredTarget(ref->lock()));
    }
    QoreListNode* l = ref->lock();
    // registered meanwhile: the rule of its owner, which the write does not resolve (qore#8936)
    if (qore_list_private::isWeakRegistered(*l)) [[unlikely]] {
        return static_cast<QoreListNode*>(weakRegisteredTarget(l));
    }
    // held by the helper first, so that a refusal releases it with the helper's other temporaries
    holdWeakLock(l);
    lockWeakWrite();
    // checked after the wait for the lock: the container can be registered while the thread waits
    if (refuseRegisteredWeakTarget(l)) {
        return nullptr;
    }
    if (recordCellWeakTarget(l)) {
        return nullptr;
    }
    return l;
}

LValueHelper::WeakRegisteredWrite* LValueHelper::weakRegistered() const noexcept {
    assert(cold_flags & ColdWeakRegistered);
    for (auto i = weak_registered_table.rbegin(); i != weak_registered_table.rend(); ++i) {
        if (i->first == this) {
            return i->second;
        }
    }
    assert(false);
    return nullptr;
}

namespace {
//! the count of the commits of changes made through weak references to the list or hash \a n of a registered graph
//! (see LValueHelper::commitWeakRegistered()): a commit that waited with the lvalue's lock released tells by it that
//! another change of one of its originals was committed meanwhile
uint16_t weak_registered_commits(const AbstractQoreNode* n) {
    if (n->getType() == NT_LIST) {
        return qore_list_private::weakCommits(*static_cast<const QoreListNode*>(n));
    }
    assert(n->getType() == NT_HASH);
    return qore_hash_private::weakCommits(*static_cast<const QoreHashNode*>(n));
}

//! counts a commit of a change made through weak references to the list or hash \a n of a registered graph
void weak_registered_note_commit(const AbstractQoreNode* n) {
    if (n->getType() == NT_LIST) {
        qore_list_private::noteWeakCommit(*static_cast<const QoreListNode*>(n));
    } else {
        assert(n->getType() == NT_HASH);
        qore_hash_private::noteWeakCommit(*static_cast<const QoreHashNode*>(n));
    }
}
}

AbstractQoreNode* LValueHelper::weakRegisteredTarget(AbstractQoreNode* n) {
    // the reference of the lock is held with the helper's other weak locks, whatever the write does
    holdWeakLock(n);
    // a list or a hash that a registered object or a registered captured variable holds, which a weak reference
    // designates: the write would change it in place, without resolving its owner, whose rule it would skip; code that
    // a sandbox governs (under an isolation domain, trusted or restricted) changes it only through its owner
    if (qore_registered_caller_decision()) {
        vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot change a %s "
            "through a weak reference to it when a registered object, or a variable that a closure of a registered "
            "graph captured, holds it (a process-wide registration accepted its owner), or when it was reached through "
            "an object that only its owner can give code or objects to (see "
            "SandboxManager::restrictBorrowedMemberChanges()); it can be changed only through the member or the "
            "variable that holds it", n->getTypeName());
        return nullptr;
    }
    // code that no sandbox governs: the path changes a copy, which is committed once its graph is marked (see
    // WeakRegisteredWrite); a container that the path reached already is changed through the same copy
    if (cold_flags & ColdWeakRegistered) {
        for (const WeakRegisteredWrite::Entry& e : weakRegistered()->entries) {
            if (e.orig == n) {
                e.copy->ref();
                holdWeakLock(e.copy);
                return e.copy;
            }
        }
    } else {
        // the state is kept by the thread (see weakRegistered()): the helper is limited in size, and the lvalues that
        // change a container of a registered graph through a weak reference are rare
        std::unique_ptr<WeakRegisteredWrite> w(new WeakRegisteredWrite);
        weak_registered_table.reserve(weak_registered_table.size() + 1);
        weak_registered_table.emplace_back(this, w.release());
        cold_flags |= ColdWeakRegistered;
    }
    // room for the entry first, so that nothing fails after the copy is held
    weakRegistered()->entries.reserve(weakRegistered()->entries.size() + 1);
    AbstractQoreNode* copy;
    uint16_t commits;
    {
        // the lock of the changes through weak references for the time of the copy: another thread can commit a change
        // of the original meanwhile (see commitWeakRegistered(), qore#9701)
        QoreWeakReadGuard guard(true);
        copy = n->realCopy();
        commits = weak_registered_commits(n);
    }
    // pinned, as the original is: its holders count it as needing a scan whatever it holds (qore#7318)
    qore_weak_target_pin(QoreValue(copy));
    // the reference of the copy is held with the helper's weak locks; holdWeakLock() releases it if it throws
    holdWeakLock(copy);
    // the entry holds a reference to the original of its own, released after the locks
    n->ref();
    weakRegistered()->entries.push_back({n, copy, true, commits});
    return copy;
}

bool LValueHelper::reserveWeakRegisteredCopy(const AbstractQoreNode* n) {
    // a pinned container that only the original and its copy hold (the path's copy replaces it in the copy, so the
    // count is that of the original that holds it and of the copy that is changed): without the copy of its parent,
    // the change would have been made in place, and a weak reference to it would see it; one that something else
    // holds is copied by the rule of a shared container, as it would have been anyway (qore#7342)
    if (n->reference_count() != 2 || !qore_weak_target_is_pinned(n)) {
        return false;
    }
    weakRegistered()->entries.reserve(weakRegistered()->entries.size() + 1);
    return true;
}

void LValueHelper::noteWeakRegisteredCopy(AbstractQoreNode* orig, AbstractQoreNode* copy) noexcept {
    assert(weakRegistered()->entries.capacity() > weakRegistered()->entries.size());
    orig->ref();
    weakRegistered()->entries.push_back({orig, copy, false, weak_registered_commits(orig)});
}

int LValueHelper::markWeakRegisteredCopies() noexcept {
    static const char* what = "change a list or a hash of a registered graph through a weak reference";
    WeakRegisteredWrite& w = *weakRegistered();
    try {
        // the walk is kept, with the values that it read, until releaseWeakRegistered() releases it after the locks
        assert(!w.walk);
        w.walk = qore_registered_mark_walk_new(false, false, what, nullptr, true);
        QoreRegisteredMarkWalk* walk = w.walk;
        for (const WeakRegisteredWrite::Entry& e : w.entries) {
            if (e.root) {
                walk->addValue(QoreValue(e.copy));
                // a weak reference that the original held before the change can designate what the rest of the
                // registered value holds, which the walk does not read (qore#9599)
                walk->acceptWeakTargetsOfOriginal(QoreValue(e.orig), true);
            }
        }
        int rv = 0;
        QoreRegisteredWaitBound bound;
        for (;;) {
            // the thread holds the lvalue's lock: the walk takes no lock that another thread holds
            int rc = walk->run(nullptr, true);
            if (!rc) {
                break;
            }
            if (rc < 0) {
                qore_registered_raise_mark_error(walk->failure(), what, nullptr, vl.xsink);
                rv = -1;
                break;
            }
            // another thread holds a lock of the value that the walk reads (of an object that the change added, or of a
            // variable that a closure that it holds captured): the lvalue's lock, if it holds one, is released while
            // the thread waits for it, so that no thread waits for a lock while it holds an lvalue's lock, and taken
            // again, as for a write of a registered member (see markRegisteredWrite()).  The lock's owner stays
            // referenced (by the lvalue's lock container for an object; a variable by its Program or by the closure
            // that the thread runs), as do the originals and their copies (by the entries and the helper)
            // what the walk waits for, described before the wait, which forgets it
            std::string blocked = walk->blockedDesc();
            // the waits are bounded (qore#9346)
            if (!bound.mayWait(*walk)) {
                QoreRegisteredMarkFailure fail;
                fail.reason = QRMR_WAIT_TIMEOUT;
                fail.class_name = blocked;
                qore_registered_raise_mark_error(fail, what, nullptr, vl.xsink);
                rv = -1;
                break;
            }
            // an lvalue holds the write lock of its container (see setAndLock()), which is taken again after the wait
            // no thread waits while it holds the lock of the changes through weak references (lockWeakWrite())
            releaseWeakWrite();
            QoreVarRWLock* l = qore_auto_vlock_ops(&vl).getRWL();
            assert(!l || qore_var_rwlock_ops(l).writeLockedByCurrentThread());
            if (l) {
                l->unlock();
            }
            walk->waitBlocked();
#ifdef DEBUG
            // a test runs code here, with the lvalue's lock released (another thread changing an original)
            {
                ExceptionSink hxs;
                qore_dbg_run_registered_write_wait_hook(&hxs);
                hxs.clear();
            }
#endif
            if (l) {
                qore_var_rwlock_ops(l).wrlock();
            }
            // a change of an original committed meanwhile (through the same lvalue, whose lock the thread released, or
            // through another weak reference to it): the change, computed from the contents that it had before, is
            // refused, as it is not computed again
            // (tested again when it is committed)
            bool changed;
            {
                QoreWeakReadGuard guard(true);
                changed = weakRegisteredChanged();
            }
            if (changed) {
                vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s: the change was not made: changed "
                    "meanwhile: another change of the list or the hash was made while the thread waited, with the "
                    "lvalue's lock released, for the lock of %s, and the change was computed from the contents that it "
                    "had before; writers of the same list or hash of a registered graph must be serialized", what,
                    blocked.c_str());
                rv = -1;
                break;
            }
        }
        return rv;
    } catch (std::bad_alloc&) {
        vl.xsink->outOfMemory();
        return -1;
    }
}

bool LValueHelper::weakRegisteredChanged() const noexcept {
    for (const WeakRegisteredWrite::Entry& e : weakRegistered()->entries) {
        if (weak_registered_commits(e.orig) != e.commits) {
            return true;
        }
    }
    return false;
}

void LValueHelper::commitWeakRegistered() noexcept {
    WeakRegisteredWrite& w = *weakRegistered();
    // the whole graph of each copy is marked first: the objects of the original are registered, and those that the
    // change added are marked now, as are the pinned containers that it holds.  If a graph cannot be marked in full,
    // nothing is applied, with the exception raised: the originals are unchanged (the recorded copies are in the
    // graphs of the copies made by weakRegisteredTarget())
    if (markWeakRegisteredCopies()) {
        return;
    }
    // each original is read and changed with the lock of the changes through weak references held, so that a thread
    // that reads it with the lock sees no change in part (qore_weak_designated_snapshot(), qore#9701); it is held from
    // the test for another change until the last original of the path is changed, so that no other change is lost
    // (qore#9670)
    assert(!(cold_flags & ColdWeakWriteLocked));
    size_t room = 0;
    for (const WeakRegisteredWrite::Entry& e : w.entries) {
        QoreWeakReadGuard guard(true);
        if (e.orig->getType() == NT_LIST) {
            room += static_cast<const QoreListNode*>(e.orig)->size();
        } else {
            room += static_cast<const QoreHashNode*>(e.orig)->size();
        }
    }
    // room for the values that the changes release, and for the elements of each list, so that applying a list
    // cannot fail
    try {
        w.released.reserve(room);
        for (const WeakRegisteredWrite::Entry& e : w.entries) {
            if (e.orig->getType() == NT_LIST) {
                QoreWeakReadGuard guard(true);
                qore_list_private::reserveContents(*static_cast<QoreListNode*>(e.orig),
                    *static_cast<const QoreListNode*>(e.copy));
            }
        }
    } catch (std::bad_alloc&) {
        vl.xsink->outOfMemory();
        return;
    }
    // a slot of a copy that holds a recorded copy where the original of its parent holds the original of the
    // recorded copy, as the same kind of reference (ordinary or opaque), keeps the original, and so its identity for
    // every reference that designates it; the change of the recorded copy is applied to that original after its
    // parent, which comes first in the entries, as the path copied it first.  A recorded copy that the change moved
    // elsewhere is stored as it is
    auto keep = [&w] (const QoreValue& cv, const QoreValue& old) -> bool {
        if (!cv.isPointer() || !old.isPointer() || cv.isOpaque() != old.isOpaque()) {
            return false;
        }
        const AbstractQoreNode* c = cv.getInternalNode();
        const AbstractQoreNode* o = old.getInternalNode();
        for (WeakRegisteredWrite::Entry& e : w.entries) {
            if (!e.root && e.copy == c && e.orig == o) {
                e.reached = true;
                return true;
            }
        }
        return false;
    };
#ifdef DEBUG
    // a test runs code here: another thread that changes an original through another weak reference
    {
        ExceptionSink hxs;
        qore_dbg_run_registered_write_commit_hook(&hxs);
        hxs.clear();
    }
#endif
    bool changed;
    try {
        QoreWeakReadGuard guard(true);
        changed = weakRegisteredChanged();
        for (WeakRegisteredWrite::Entry& e : w.entries) {
            if (changed) {
                break;
            }
            // a recorded copy that the copy of its parent no longer holds is not part of the change
            if (!e.root && !e.reached) {
                continue;
            }
            // the room again, as another thread can have committed a change of the original since it was made
            w.released.reserve(w.released.size() + (e.orig->getType() == NT_LIST
                ? static_cast<const QoreListNode*>(e.orig)->size()
                : static_cast<const QoreHashNode*>(e.orig)->size()));
            if (e.orig->getType() == NT_LIST) {
                qore_list_private::reserveContents(*static_cast<QoreListNode*>(e.orig),
                    *static_cast<const QoreListNode*>(e.copy));
            }
            // counted before the change is applied (see markWeakRegisteredCopies())
            weak_registered_note_commit(e.orig);
            if (e.orig->getType() == NT_LIST) {
                qore_list_private::applyContents(*static_cast<QoreListNode*>(e.orig),
                    *static_cast<const QoreListNode*>(e.copy), keep, w.released);
            } else {
                assert(e.orig->getType() == NT_HASH);
                qore_hash_private::applyContents(*static_cast<QoreHashNode*>(e.orig),
                    *static_cast<const QoreHashNode*>(e.copy), keep, w.released);
            }
            // the original of a recorded copy takes its place in the graph again
            if (!e.root) {
                qore_weak_target_mark_registered(QoreValue(e.orig));
            }
        }
    } catch (std::bad_alloc&) {
        // lack of memory (a key that a hash did not hold could not be added) ends the process
        // (ExceptionSink::outOfMemory()), so no change applied in part can be observed
        vl.xsink->outOfMemory();
        return;
    }
    if (changed) {
        vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot change a list or a hash of a registered graph "
            "through a weak reference: the change was not made: changed meanwhile: another change of the list or the "
            "hash was made after this one was computed from the contents that it had before; writers of the same list "
            "or hash of a registered graph must be serialized");
    }
}

void LValueHelper::releaseWeakRegistered() {
    // the values that the originals no longer hold, then the references of the entries to the originals; the copies
    // are released with the helper's weak locks
    for (QoreValue& v : weakRegistered()->released) {
        v.discard(vl.xsink);
    }
    for (const WeakRegisteredWrite::Entry& e : weakRegistered()->entries) {
        e.orig->deref(vl.xsink);
    }
    // the values that the marking walk read (markWeakRegisteredCopies())
    if (weakRegistered()->walk) {
        weakRegistered()->walk->release(vl.xsink);
        delete weakRegistered()->walk;
    }
    // the entry of the table is the last one of the helper (see weakRegistered())
    for (auto i = weak_registered_table.rbegin(); i != weak_registered_table.rend(); ++i) {
        if (i->first == this) {
            delete i->second;
            weak_registered_table.erase(std::next(i).base());
            break;
        }
    }
    cold_flags &= ~ColdWeakRegistered;
}

LValueHelper::OwnerCopies::~OwnerCopies() {
    ExceptionSink xs;
    for (Entry& e : list) {
        e.orig->deref(&xs);
    }
    // an exception of a destructor that a released value runs is not the write's
    xs.clear();
}

LValueHelper::OwnerCopies** LValueHelper::ownerCopies() const noexcept {
    // a container that the path reached through a weak reference is not part of the owner's value
    if (cold_flags & (ColdHoldsWeakLocks | ColdWeakRegistered)) {
        return nullptr;
    }
    if ((cold_flags & ColdRegisteredWrite) && registered_write->slot && !registered_write->descend_pending
            && robj == static_cast<RObject*>(registered_write->obj)) {
        return &registered_write->copies;
    }
    if ((cold_flags & ColdRegisteredCell) && (!robj || robj == static_cast<RObject*>(registered_cell->cell)
            || robj == registered_cell->bound_robj)) {
        return &registered_cell->copies;
    }
    return nullptr;
}

bool LValueHelper::ownerHoldsAlone(const OwnerCopies* c, const AbstractQoreNode* n) const noexcept {
    if (!qv || !qv->isPlainPointer()) {
        return false;
    }
    if (!c || c->list.empty()) {
        // the value itself: held by the owner and by the two references of the write
        const QoreValue* temp = (cold_flags & ColdRegisteredWrite) && registered_write->slot
            && robj == static_cast<RObject*>(registered_write->obj) ? &registered_write->temp
            : ((cold_flags & ColdRegisteredCell) ? &registered_cell->temp : nullptr);
        return qv == temp && n->reference_count() == 3;
    }
    // a container below it: held by the original and by the copy of the container that holds it, and by the second copy
    // of that container if the write keeps one
    return c->list.back().sole && n->reference_count() == (c->list.back().second ? 3 : 2);
}

void LValueHelper::reserveOwnerCopy(OwnerCopies*& c, size_t n) {
    if (!c) {
        c = new OwnerCopies;
    }
    c->list.reserve(c->list.size() + n);
}

bool LValueHelper::ownerCopiesChanged(const OwnerCopies* c) noexcept {
    if (!c) {
        return false;
    }
    for (const OwnerCopies::Entry& e : c->list) {
        if (weak_registered_commits(e.orig) != e.commits) {
            return true;
        }
    }
    return false;
}

void LValueHelper::noteOwnerCommit(const OwnerCopies* c, const QoreValue& old) noexcept {
    const AbstractQoreNode* o = nullptr;
    if (old.isPlainPointer()) {
        const AbstractQoreNode* n = old.getInternalNode();
        if ((n->getType() == NT_LIST || n->getType() == NT_HASH) && qore_weak_designated_container(n)) {
            o = n;
            weak_registered_note_commit(n);
        }
    }
    if (c) {
        for (const OwnerCopies::Entry& e : c->list) {
            if (e.orig != o && qore_weak_designated_container(e.orig)) {
                weak_registered_note_commit(e.orig);
            }
        }
    }
}

bool LValueHelper::changesMember() const noexcept {
    return std::any_of(weak_write_table.begin(), weak_write_table.end(),
        [this](const WeakWriteEntry& e) { return e.lvh == this && e.member; });
}

namespace {
//! returns true if the copy \a c of the list or hash \a o still has the type of the original, whose contents can then
//! be replaced with those of the copy
bool owner_copy_same_type(const AbstractQoreNode* o, const AbstractQoreNode* c) {
    if (o->getType() == NT_LIST) {
        return static_cast<const QoreTypeInfo*>(
                qore_list_private::get(*static_cast<const QoreListNode*>(o))->complexTypeInfo)
            == static_cast<const QoreTypeInfo*>(
                qore_list_private::get(*static_cast<const QoreListNode*>(c))->complexTypeInfo);
    }
    const qore_hash_private* oh = qore_hash_private::get(*static_cast<const QoreHashNode*>(o));
    const qore_hash_private* ch = qore_hash_private::get(*static_cast<const QoreHashNode*>(c));
    return oh->hashdecl == ch->hashdecl && static_cast<const QoreTypeInfo*>(oh->complexTypeInfo)
        == static_cast<const QoreTypeInfo*>(ch->complexTypeInfo);
}

size_t owner_container_size(const AbstractQoreNode* n) {
    return n->getType() == NT_LIST ? static_cast<const QoreListNode*>(n)->size()
        : static_cast<const QoreHashNode*>(n)->size();
}
}

void LValueHelper::restoreOwnerContainers() noexcept {
    OwnerCopies* c;
    QoreValue* slot = nullptr;
    ClosureVarValue* cell = nullptr;
    // a captured variable is written this way only if it is registered; an object also if it is only lent (qore#9701)
    bool registered = true;
    // (not a write whose element was removed after the commit, see rollbackVivification())
    if ((cold_flags & ColdRegisteredWrite) && registered_write->committed && !registered_write->descend_pending) {
        c = registered_write->copies;
        slot = registered_write->slot;
        registered = registered_write->obj->isRegistered();
    } else if ((cold_flags & ColdRegisteredCell) && registered_cell->committed) {
        c = registered_cell->copies;
        cell = registered_cell->cell;
    } else {
        return;
    }
    if (!c) {
        return;
    }
    // the originals are read and changed with the lock of the changes through weak references held: a thread that
    // changes or reads one through a weak reference has that lock (qore#9641, qore#9701).  It is held from the test of
    // the reference counts until the owner holds the original again, so that nothing takes a container meanwhile
    // (qore#9670); nothing is released before the helper's locks are
    assert(!(cold_flags & ColdWeakWriteLocked));
    QoreWeakReadGuard guard(true);
    // the containers whose originals only the owner's value held, from the value itself down
    size_t n = 0;
    bool designated = false;
    size_t room = 0;
    while (n < c->list.size() && c->list[n].sole && c->list[n].orig->reference_count() == c->list[n].refs) {
        // a change that gives a typed container another type is refused before it is made; tested here too, as contents
        // of another type must not get into a container that weak references read
        if (!owner_copy_same_type(c->list[n].orig, c->list[n].copy)) {
            assert(false);
            break;
        }
        designated |= qore_weak_designated_container(c->list[n].orig);
        room += owner_container_size(c->list[n].orig);
        ++n;
    }
    // no weak reference sees the difference
    if (!designated) {
        return;
    }
    // the operation replaced the value (or an assignment did): the weak references to the original are not references
    // to the new value
    const QoreValue cur = cell ? cell->val.getValue() : *slot;
    if (!cur.isPlainPointer() || cur.getInternalNode() != c->list[0].copy) {
        return;
    }

    std::vector<QoreValue> released;
    try {
        // everything that can fail for lack of memory first, but for a key that an original does not have: that ends
        // the process, as for a change through a weak reference (commitWeakRegistered())
        released.reserve(room);
        reserveTemp(room + 1);
        for (size_t i = 0; i < n; ++i) {
            if (c->list[i].orig->getType() == NT_LIST) {
                qore_list_private::reserveContents(*static_cast<QoreListNode*>(c->list[i].orig),
                    *static_cast<const QoreListNode*>(c->list[i].copy));
            }
        }
        // the write counted a container that it pinned (a weak assignment from an element) in the copy of the
        // container that holds it; the originals count it here, from the last one up
        std::vector<char> scanned(n);
        for (size_t i = n; i-- > 0;) {
            const AbstractQoreNode* orig = c->list[i].orig;
            if (orig->getType() == NT_LIST) {
                qore_list_private::recountScan(*static_cast<const QoreListNode*>(orig));
            } else {
                qore_hash_private::recountScan(*static_cast<const QoreHashNode*>(orig));
            }
            scanned[i] = needs_scan(orig);
        }
        size_t next;
        auto keep = [&c, &next, n] (const QoreValue& cv, const QoreValue& old) -> bool {
            // the container below, if the new value still holds its copy where the original value held the original
            if (next < n && cv.isPlainPointer() && old.isPlainPointer() && cv.getInternalNode() == c->list[next].copy
                    && old.getInternalNode() == c->list[next].orig) {
                c->list[next].reached = true;
                return true;
            }
            return false;
        };
        c->list[0].reached = true;
        size_t done = 0;
        while (done < n && c->list[done].reached) {
            OwnerCopies::Entry& e = c->list[done];
            next = done + 1;
            // counted again where the contents are applied: a change through a weak reference that copied the original
            // after the commit (noteOwnerCommit()) was computed from the contents that it had before
            if (qore_weak_designated_container(e.orig)) {
                weak_registered_note_commit(e.orig);
            }
            if (e.orig->getType() == NT_LIST) {
                qore_list_private::applyContents(*static_cast<QoreListNode*>(e.orig),
                    *static_cast<const QoreListNode*>(e.copy), keep, released);
            } else {
                qore_hash_private::applyContents(*static_cast<QoreHashNode*>(e.orig),
                    *static_cast<const QoreHashNode*>(e.copy), keep, released);
            }
            // a list or a hash of a registered graph, as its copy is; only the ones that weak references designate have
            // the mark.  Most got it when they were pinned or came into the graph; one that was pinned before does not
            // have it yet while the contents of its object are still to be read.  One of an object that is only lent
            // does not get it; it still has the mark of the rule of lent objects if it had that one
            if (registered) {
                qore_weak_target_mark_registered_if_pinned(QoreValue(e.orig));
            }
            ++done;
        }
        // a container that was left in its parent counts there as it did before its own contents changed: the counts
        // are corrected from the last one up
        for (size_t i = done; i-- > 1;) {
            int dt = (needs_scan(c->list[i].orig) ? 1 : 0) - (scanned[i] ? 1 : 0);
            if (dt) {
                AbstractQoreNode* parent = c->list[i - 1].orig;
                if (parent->getType() == NT_LIST) {
                    qore_list_private::incScanCount(*static_cast<const QoreListNode*>(parent), dt);
                } else {
                    qore_hash_private::incScanCount(*static_cast<const QoreHashNode*>(parent), dt);
                }
            }
        }
        reserveTemp(released.size() + 1);
        // the owner holds the original again; the copy, and the values that the originals no longer hold, are released
        // after the locks, as the values that a write replaced are
        assert(needs_scan(c->list[0].orig) == needs_scan(c->list[0].copy));
        c->list[0].orig->ref();
        if (cell) {
            if (AbstractQoreNode* old = cell->val.assign(QoreValue(c->list[0].orig))) {
                saveTemp(QoreValue(old));
            }
        } else {
            QoreValue old = *slot;
            *slot = QoreValue(c->list[0].orig);
            saveTemp(old);
        }
        for (QoreValue& v : released) {
            if (v.hasNode()) {
                saveTemp(v);
            }
        }
    } catch (std::bad_alloc&) {
        // ends the process
        vl.xsink->outOfMemory();
    }
}

void LValueHelper::markRegisteredPathValue() noexcept {
    // a pinned container that the write left in a registered graph (also one that a weak reference designated before
    // it was stored there): a write through a weak reference to it applies the rule of its owner from now on
    try {
        // held already when the value is read: a change through a weak reference can replace it (qore#9670)
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        qore_weak_target_mark_pinned_graph(getValue());
    } catch (std::bad_alloc&) {
        // lack of memory ends the process (ExceptionSink::outOfMemory()), so no state in which a value is stored with
        // its pinned containers unmarked can be observed
        vl.xsink->outOfMemory();
    }
}

#ifdef DEBUG
void qore_dbg_weak_source_designated_point(const AbstractQoreNode* n) {
    // see dbg_hold_weak_source_copy()
    if (qore_dbg_weak_source_copy_hook_t hook = qore_dbg_weak_source_copy_hook.load()) [[unlikely]] {
        hook(n->getType() == NT_LIST ? "designated list" : "designated hash");
    }
}

void qore_dbg_weak_source_unique_point(const AbstractQoreNode* n) {
    // see dbg_hold_weak_source_copy()
    if (qore_dbg_weak_source_copy_hook_t hook = qore_dbg_weak_source_copy_hook.load()) [[unlikely]] {
        hook(n->getType() == NT_LIST ? "unique list" : "unique hash");
    }
}

void qore_dbg_weak_source_designating_point(const AbstractQoreNode* n) {
    // see dbg_hold_weak_source_copy()
    if (qore_dbg_weak_source_copy_hook_t hook = qore_dbg_weak_source_copy_hook.load()) [[unlikely]] {
        hook(n->getType() == NT_LIST ? "designating list" : "designating hash");
    }
}
#endif

QoreWeakSourceHold LValueHelper::pinWeakSource() {
    // the source of a weak assignment is resolved as for a write (WeakSourceAccess, setWeakSourceResolution()): a path
    // that is only read does not record its opaque references (see ensureUniqueImpl())
    assert(!(read_only_resolution | read_value_only));
    // the container is pinned behind an opaque reference: known before it is pinned
    if (path_has_opaque_step || getValue().isOpaque()) [[unlikely]] {
        qore_weak_set_behind_opaque();
    }
    // a pinned list or hash of a registered graph that the path reached through the copy of its parent (see
    // WeakRegisteredWrite) is held by the original and by that copy only: it is the container that a weak reference to
    // it designates, and making it unique here would copy it into the copy of its parent, which the commit discards
    // (the original of the entry stays in the graph), so that the new weak reference would designate a container that
    // is freed at the end of the statement (qore#8936); the weak reference is bound to the original, and the path
    // does not change it
    bool designates_original = false;
    if (cold_flags & ColdWeakRegistered) [[unlikely]] {
        const QoreValue cur = getValue();
        if (cur.isPointer()) {
            const AbstractQoreNode* n = cur.getInternalNode();
            designates_original = (n->getType() == NT_HASH || n->getType() == NT_LIST) && n->reference_count() == 2
                && qore_weak_target_is_pinned(n);
        }
    }
    QoreWeakSourceHold hold;
    bool designated = false;
    bool copied = false;
    // a container that is only read is left as it is, as ensureUnique() leaves it (see ensureUniqueImpl())
    if (!designates_original && !(read_only_resolution | read_value_only | weak_target_view)) {
        // as ensureUnique() does
        member_lvalue_modified = true;
        AbstractQoreNode* n = getNodeValue();
        assert(n && (n->getType() == NT_LIST || n->getType() == NT_HASH));
        // a container that weak references made from a variable that held it alone have designated continuously is
        // designated as it is: the references to it besides the lvalue's are held by its readers (the value of another
        // weak assignment from the lvalue, a read through a weak reference to it or to a container that holds it, an
        // iterator), also in other threads, and a copy for the lvalue would leave the weak references made to it with
        // the container that a reader holds, which is freed when the reader releases it (qore#9615).  The count of its
        // weak references is raised first, in the same step as the mark is read, and held until the caller has made
        // the weak reference: the release of the last weak reference to it in another thread meanwhile cannot clear
        // the mark and let another owner share it as any other value before the weak reference designates it.  The
        // count is also held before the reference count is read, so that a container that the lvalue holds alone is
        // not shared without a copy afterwards
        designated = hold.take(n);
        // the mark is set only on a pinned container (qore_weak_source_close())
        assert(!designated || qore_weak_target_is_pinned(n));
#ifdef DEBUG
        // the point between the decision that it is designated and the weak reference
        if (designated) {
            qore_dbg_weak_source_designated_point(n);
        }
#endif
        if (!designated) {
            // the window of the designation, opened before the reference count is read: a new owner that takes a
            // reference after the read keeps the window from designating the container, a reader does not
            // (QoreWeakSourceWord)
            hold.open();
            // the references that the helper itself holds to a container that it reached through a weak reference
            // earlier on its path do not make the container shared (see ensureUniqueNode(), qore#7352)
            bool shared = !n->is_unique() && !((cold_flags & ColdHoldsWeakLocks) && releaseOwnWeakLocks(n));
            // nor do the references of the write of a registered member or captured variable: the container that the
            // owner holds is designated, not a copy, which would take the container away from the weak references that
            // designate it already (qore#9052)
            if (shared && (cold_flags & (ColdRegisteredWrite | ColdRegisteredCell))) [[unlikely]] {
                OwnerCopies** oc = ownerCopies();
                shared = !oc || !ownerHoldsAlone(*oc, n);
            }
#ifdef DEBUG
            if (!shared) {
                // the point between the read of the reference count and the pin
                qore_dbg_weak_source_unique_point(n);
            }
#endif
            if (shared) {
#ifdef DEBUG
                // the point between the decision and the copy; see dbg_hold_weak_source_copy()
                if (qore_dbg_weak_source_copy_hook_t hook = qore_dbg_weak_source_copy_hook.load()) [[unlikely]] {
                    hook(n->getType() == NT_LIST ? "list" : "hash");
                }
#endif
                // another owner or a reader holds it: not designated
                hold.close(false);
                // a copy of its own for the lvalue, whose count is taken before it is stored and replaces the
                // count held for the original; the helper keeps the original until it releases its temporaries
                copyOnWriteNode(n, &hold);
                copied = true;
            }
        }
    }
    // the weak reference designates it: it is pinned, and the helper writes the change of its state up the path
    // (qore#7318); pinned before it is marked, as the mark is only set on a pinned container; also marked as
    // registered if the path passes a value that a process-wide registration or a publication reaches (qore#6948)
    pinWeakTarget();
    if (hold.get() && !designated) {
        // the lvalue holds it alone, and the count has been held since that was found
        if (copied) {
            hold.designateCopy();
        } else {
            hold.close(true);
        }
    }
    return hold;
}

int LValueHelper::viewWeakContainer() {
    if (weak_target_view) {
        return 0;
    }
    qore_type_t t = getType();
    if (t == NT_WEAKREF_LIST) [[unlikely]] {
        // the weak reference, as an assignment through it and a removal do (qore#7198): a member held through a write
        // gate or an accessor is written back
        ensureUnique();
        QoreListNode* l = lockWeakList();
        if (!l) {
            return -1;
        }
        // the lvalue keeps the weak reference; its storage can be an entry of the list
        leaveUnchangedLValue();
        qore_list_private* lp = qore_list_private::get(*l);
        if (lp->checkValid(vl.xsink)) {
            return -1;
        }
#ifndef NDEBUG
        assert(!weak_change_list);
        weak_change_list = l;
        ++lp->weak_change;
#endif
        new (&weak_view) QoreValue(l);
        typeInfo = l->getTypeInfo();
    } else if (t == NT_WEAKREF_HASH) [[unlikely]] {
        ensureUnique();
        QoreHashNode* h = lockWeakHash();
        if (!h) {
            return -1;
        }
        leaveUnchangedLValue();
        qore_hash_private* hp = qore_hash_private::get(*h);
        if (hp->checkValid(vl.xsink)) {
            return -1;
        }
#ifndef NDEBUG
        assert(!weak_change_hash);
        weak_change_hash = h;
        ++hp->weak_change;
#endif
        new (&weak_view) QoreValue(h);
        typeInfo = h->getTypeInfo();
    } else {
        return 0;
    }
    // the helper designates the container from now on; the lvalue's storage is not read again
    qv = &weak_view;
    val = nullptr;
    weak_target_view = true;
    return 0;
}

QoreListNode* LValueHelper::getListForChange() {
    if (viewWeakContainer()) {
        return nullptr;
    }
    assert(getType() == NT_LIST);
    ensureUnique();
    return getValue().get<QoreListNode>();
}

QoreHashNode* LValueHelper::getHashForChange() {
    if (viewWeakContainer()) {
        return nullptr;
    }
    assert(getType() == NT_HASH);
    ensureUnique();
    return getValue().get<QoreHashNode>();
}

QoreHashNode* LValueHelper::lockWeakHash() {
    if (refuseRegisteredWeakWrite()) {
        return nullptr;
    }
    const WeakHashReferenceNode* ref = getValue().get<WeakHashReferenceNode>();
    // a hash of a registered graph: the reference is taken and the copy made in one hold of the lock, as the owner can
    // hold the lock for a change (see lockMemberChange()): it would leave a hash that is referenced for a copy, and
    // this change would be made in the hash that it has left.  The mark is kept while the weak reference exists
    if (qore_hash_private::isWeakRegistered(*ref->borrow())) [[unlikely]] {
#ifdef DEBUG
        qore_dbg_locked_change_point("copy");
#endif
        QoreWeakReadGuard guard(true);
        return static_cast<QoreHashNode*>(weakRegisteredTarget(ref->lock()));
    }
    QoreHashNode* h = ref->lock();
    // registered meanwhile: the rule of its owner, which the write does not resolve (qore#8936)
    if (qore_hash_private::isWeakRegistered(*h)) [[unlikely]] {
        return static_cast<QoreHashNode*>(weakRegisteredTarget(h));
    }
    // held by the helper first, so that a refusal releases it with the helper's other temporaries
    holdWeakLock(h);
    lockWeakWrite();
    // checked after the wait for the lock: the container can be registered while the thread waits
    if (refuseRegisteredWeakTarget(h)) {
        return nullptr;
    }
    if (recordCellWeakTarget(h)) {
        return nullptr;
    }
    return h;
}

void LValueHelper::pinWeakTarget() {
    QoreValue v = getValue();
    qore_weak_target_pin(v);
    const AbstractQoreNode* target = v.getInternalNode();
    if (!target) {
        return;
    }
    // a weak reference taken through a path that a process-wide registration or a publication reaches (a variable
    // that a registered closure captured, a registered or published object, or a list or a hash that one reaches):
    // its target is marked as the walk of the registration would have marked it, as it may have been stored there
    // after the walk ran (qore#6948); if a registered cell or object of the path holds it, it is also a pinned
    // container of a registered graph (qore#8936), whose changes through a weak reference follow the rule of its owner;
    // the mark does not make a registration that holds it only through a weak reference accepted (qore#9599)
    // held: the path starts at a registered cell or passes a registered or published object, which holds the target
    // through the path (a list or a hash with the mark of its own may be a copy that unregistered code holds)
    bool held = cold_flags & ColdRegisteredCell;
    bool reached = held;
    // lent: the path passes an object with the rule of lent objects, or a list or a hash that one reaches (qore#9701)
    bool lent = isLentPath();
    for (size_t i = 0, e = ocvec.size(); !held && i < e; ++i) {
        const AbstractQoreNode* con = ocvec[i].con;
        if (con == target) {
            continue;
        }
        if (get_node_type(con) == NT_OBJECT) {
            const qore_object_private* opriv = qore_object_private::get(*static_cast<const QoreObject*>(con));
            if (opriv->isRegistered() || opriv->isShared()) {
                held = reached = true;
            }
        } else {
            reached = reached || qore_container_is_registered(con);
            lent = lent || qore_container_is_lent(con);
        }
    }
    if (reached && !qore_container_is_registered(target)) {
        qore_container_mark_registered(target);
    }
    // the change of a list or a hash in a public member of a lent object through the weak reference would pass no check
    // of the object: code that a sandbox governs cannot make it (refuseRegisteredWeakTarget(), qore#9701)
    if (lent && !qore_container_is_lent(target)) {
        qore_container_mark_lent(target);
    }
    if (held) {
        qore_weak_target_mark_registered_if_pinned(v);
    }
}

void LValueHelper::holdWeakLock(AbstractQoreNode* n) {
    // the reference is released with the helper's other temporaries; the helper's own locks are kept at the start of
    // tvec, so that scanWeakContainerRemovals() can tell them from the values that the change replaced (qore#7373)
    try {
        if (weak_lock_count < UINT8_MAX) {
            tvec.insert(tvec.begin() + weak_lock_count, n);
            ++weak_lock_count;
        } else {
            // more locks than the count holds: walked by the scan, which only costs time
            tvec.push_back(n);
        }
    } catch (...) {
        n->deref(nullptr);
        throw;
    }
    cold_flags |= ColdHoldsWeakLocks;
}

#ifndef NDEBUG
//! returns true if the thread changes a container of a registered object in place (LValueHelper::lockMemberChange())
static bool weak_thread_changes_member() {
    return std::any_of(weak_write_table.begin(), weak_write_table.end(),
        [](const WeakWriteEntry& e) { return e.member; });
}

bool qore_list_private::weakChangeAllowed() const {
    return weak_change.load(std::memory_order_relaxed) > 0
        || (weak_thread_changes_member()
            && (weak_holders.load(std::memory_order_relaxed) & QoreWeakSourceWord::Pinned));
}

bool qore_hash_private::weakChangeAllowed() const {
    return weak_change.load(std::memory_order_relaxed) > 0
        || (weak_thread_changes_member()
            && (weak_holders.load(std::memory_order_relaxed) & QoreWeakSourceWord::Pinned));
}
#endif

#ifdef DEBUG
bool qore_thread_holds_weak_write() noexcept {
    return qore_weak_lock_depth;
}

void qore_dbg_locked_change_point(const char* point) {
    // see dbg_hold_locked_change()
    if (qore_dbg_weak_source_copy_hook_t hook = qore_dbg_locked_change_hook.load()) [[unlikely]] {
        hook(point);
    }
}
#endif

thread_local constinit unsigned qore_weak_lock_depth = 0;

bool qore_weak_defer_release(RObject* obj, bool closure_var, bool real, int fast) noexcept {
    assert(qore_weak_lock_depth);
    try {
#ifdef DEBUG
        // counts with the saves of an lvalue helper: both keep a value to release it after the lock
        if (qore_dbg_lvalue_temp_save_fails()) {
            throw std::bad_alloc();
        }
#endif
        weak_deferred_releases.push_back({obj, fast, closure_var, real});
    } catch (std::bad_alloc&) {
        // The reserve needs no memory.  What is left: if it is full, too, which takes more releases with no memory in
        // one hold of the lock than it has entries, the caller makes the release with the lock held; a conversion that
        // runs code is then refused in a destructor that it calls (CONVERSION-ERROR)
        if (weak_deferred_reserve.count == WeakDeferredReserve::Size) {
            return false;
        }
        weak_deferred_reserve.entries[weak_deferred_reserve.count++] = {obj, fast, closure_var, real};
    }
    obj->tRef();
    return true;
}

//! makes the releases handed over while the thread held the lock, in their order
static __attribute__((cold, noinline)) void weak_make_deferred_releases(ExceptionSink* xsink) {
    assert(!qore_weak_lock_depth);
    assert(!weak_deferred_owner);
    // a release can run code that hands over others, which are made when that code releases the lock
    std::vector<WeakDeferredRelease> l;
    l.swap(weak_deferred_releases);
    const WeakDeferredReserve reserve = weak_deferred_reserve;
    weak_deferred_reserve.count = 0;
    auto release = [xsink](const WeakDeferredRelease& i) {
        if (i.closure_var) {
            static_cast<ClosureVarValue*>(i.obj)->derefSlow(xsink, i.real, i.fast);
        } else {
            static_cast<qore_object_private*>(i.obj)->customDerefSlow(xsink, i.real, i.fast);
        }
        i.obj->tDeref();
    };
    for (const WeakDeferredRelease& i : l) {
        release(i);
    }
    for (unsigned i = 0; i < reserve.count; ++i) {
        release(reserve.entries[i]);
    }
}

void qore_weak_read_lock() {
    qore_weak_write_lock().lock();
    ++qore_weak_lock_depth;
}

void qore_weak_read_unlock() noexcept {
    --qore_weak_lock_depth;
    qore_weak_write_lock().unlock();
    // with an owner, a helper of this thread can still hold the lock of an lvalue, or scan
    if (!qore_weak_lock_depth && !weak_deferred_owner && weak_has_deferred_releases()) [[unlikely]] {
        ExceptionSink xsink;
        weak_make_deferred_releases(&xsink);
    }
}

void LValueHelper::lockWeakWrite() {
    // room for the entry first, so that nothing fails after the lock is taken
    weak_write_table.reserve(weak_write_table.size() + 1);
    QoreWeakWriteLock& m = qore_weak_write_lock();
    // the lock is recursive: a path that goes from one container changed through a weak reference on to another one
    // holds it already
    m.lock();
    ++qore_weak_lock_depth;
    weak_write_table.push_back(WeakWriteEntry{this, &m, false});
    cold_flags |= ColdWeakWriteLocked;
}

void LValueHelper::lockMemberChangeIntern() {
    // a member with another value holds no container that a weak reference can designate
    qore_type_t t = getType();
    if (t != NT_LIST && t != NT_HASH) {
        return;
    }
    lockWeakWrite();
    weak_write_table.back().member = true;
#ifdef DEBUG
    qore_dbg_locked_change_point("member");
#endif
}

void LValueHelper::leaveWeakContainer() {
    // the lvalue exists, and so do the containers on its path: no entry is left to remove from a container that can be
    // freed
    assert(vivified.empty());
    assert(!weak_target_view);
    // the value as the lvalue holds it, with the tag of an opaque reference: an object is referenced, as the lvalue
    // references it; a weak reference is kept itself, which keeps its target allocated but does not reference it, as a
    // reference could make an object whose release has started reachable again
    const QoreValue view = getValue();
    // room for the save first: a failed allocation changes nothing (qore#8081)
    reserveTemp();
    saveTemp(view.refSelf());
    new (&weak_view) QoreValue(view);
    qv = &weak_view;
    val = nullptr;
    // the containers of the path can be freed by another thread from here on
    ocvec.clear();
    path_has_weak_step = false;
    releaseWeakWriteLocked();
}

void LValueHelper::leaveWeakContainerForReference(const ReferenceNode* ref) {
    assert(vivified.empty());
    assert(!weak_target_view);
    // another thread can replace the reference in the container from here on: its lvalue is used until the helper is
    // destroyed; room for the save first (qore#8081)
    reserveTemp();
    saveTemp(ref->refSelf());
    // the helper goes on to the lvalue of the reference
    qv = nullptr;
    val = nullptr;
    ocvec.clear();
    path_has_weak_step = false;
    releaseWeakWriteLocked();
}

void LValueHelper::releaseWeakWriteForObjectIntern(QoreObject* o) {
    assert(getType() == NT_OBJECT ? getValue().get<const QoreObject>() == o
        : getType() == NT_WEAKREF && getValue().get<const WeakReferenceNode>()->get() == o);
    // the lvalue keeps its value, whatever the operation does to the object
    leaveUnchangedLValue();
    leaveWeakContainer();
    weak_target_view = true;
#ifndef NDEBUG
    weak_object_view = true;
#endif
}

bool LValueHelper::holdsAnyLock() const noexcept {
    return holdsWeakWrite() || qore_auto_vlock_ops(&vl).getRWL();
}

void LValueHelper::releaseWeakWriteLocked() noexcept {
    assert(cold_flags & ColdWeakWriteLocked);
    // the helper holds more than one if its path crossed several containers changed through weak references
    for (size_t i = weak_write_table.size(); i-- > 0;) {
        if (weak_write_table[i].lvh == this) {
            QoreWeakWriteLock* m = weak_write_table[i].m;
            // an entry is moved without an exception
            weak_write_table.erase(weak_write_table.begin() + i);
            --qore_weak_lock_depth;
            m->unlock();
        }
    }
    cold_flags &= ~ColdWeakWriteLocked;
    if (!qore_weak_lock_depth && weak_has_deferred_releases()) {
        ownDeferredReleases();
    }
}

LValueHelper::CheckReleaseScope::CheckReleaseScope(LValueHelper* lvh) noexcept
        : lvh(lvh && !lvh->holdsWeakWrite() ? lvh : nullptr) {
    // the code that this makes the conversions refuse is refused already
    assert(!lvh || (qore_conversion_probe && qore_conversion_probe->refusesCode()));
    if (this->lvh) {
        ++qore_weak_lock_depth;
    }
}

LValueHelper::CheckReleaseScope::~CheckReleaseScope() {
    if (lvh) {
        --qore_weak_lock_depth;
        if (!qore_weak_lock_depth && weak_has_deferred_releases()) {
            lvh->ownDeferredReleases();
        }
    }
}

void LValueHelper::ownDeferredReleases() noexcept {
    // made after the helper's other locks (releasePending())
    initPending();
    if (!weak_deferred_owner) {
        weak_deferred_owner = this;
    }
}

bool LValueHelper::releaseOwnWeakLocks(AbstractQoreNode* n) {
    // each entry of tvec holds a reference of the helper: to a container that an lvalue of the path holds, the ones
    // taken as it was locked at weak steps, and the original that a copy-on-write step of the path replaced with a
    // copy, if the path reached it again; no one else can see a change of it
    int held = 0;
    for (const AbstractQoreNode* i : tvec) {
        if (i == n) {
            ++held;
        }
    }
    // a value kept for lack of memory is a reference of the helper as well (qore#8081)
    if (hasPending()) [[unlikely]] {
        forEachPending([&held, n] (AbstractQoreNode* p) {
            if (p == n) {
                ++held;
            }
        });
    }
    // the lvalue holding the node holds one reference
    if (!held || n->reference_count() != held + 1) {
        return false;
    }
    // vector::erase() neither allocates nor throws
    for (size_t i = tvec.size(); i-- > 0;) {
        if (tvec[i] == n) {
            tvec.erase(tvec.begin() + i);
            // one of the helper's own locks, which are at the start of tvec (holdWeakLock())
            if (i < weak_lock_count) {
                --weak_lock_count;
            }
            // not the last reference: the lvalue holds the node
            n->deref(nullptr);
        }
    }
    if (hasPending()) [[unlikely]] {
        for (AbstractQoreNode*& p : pending_release) {
            if (p == n) {
                p = nullptr;
                n->deref(nullptr);
            }
        }
        if (pending_values) {
            for (QoreValue& v : *pending_values) {
                if (v.hasNode() && v.getInternalNode() == n) {
                    v = QoreValue();
                    n->deref(nullptr);
                }
            }
        }
        // the slots are filled in order (see keepPendingRelease())
        if (!pending_release[0] && pending_release[1]) {
            pending_release[0] = pending_release[1];
            pending_release[1] = nullptr;
        }
    }
    return true;
}

QoreListNode* LValueHelper::getWeakRemovalList() {
    assert(getType() == NT_WEAKREF_LIST);
    // the weak reference, as an assignment through it does (qore#7198)
    ensureUnique();
    // held by the helper while the change through the weak reference is made (qore#7198)
    QoreListNode* l = lockWeakList();
    if (!l) {
        return nullptr;
    }
    // the lvalue keeps the weak reference, and its storage can be an entry of the list, which the removal frees or
    // moves: it is not read again (qore#7402)
    leaveUnchangedLValue();
    // a list freed under the weak reference cannot be changed (qore#7163)
    if (qore_list_private::get(*l)->checkValid(vl.xsink)) {
        return nullptr;
    }
    return l;
}

QoreHashNode* LValueHelper::getWeakRemovalHash() {
    assert(getType() == NT_WEAKREF_HASH);
    ensureUnique();
    QoreHashNode* h = lockWeakHash();
    if (!h) {
        return nullptr;
    }
    // as for a list: the lvalue's storage can be a key of the hash (qore#7402)
    leaveUnchangedLValue();
    if (qore_hash_private::get(*h)->checkValid(vl.xsink)) {
        return nullptr;
    }
    return h;
}

void LValueHelper::copyOnWriteNode(AbstractQoreNode* current_value, QoreWeakSourceHold* hold) {
    // another thread can change a list or a hash that a weak reference designates through the reference while it is
    // copied, with the lock of these changes only; nothing is released with that lock held (qore#9701)
    std::optional<QoreWeakReadGuard> weak_lock;
    // the number of saved values after the second copy was saved, or 0 without one
    size_t second_copy = 0;
    if (qore_weak_container_holders.load(std::memory_order_relaxed)
            && qore_weak_designated_container(current_value)) [[unlikely]] {
        weak_lock.emplace(true);
        // the write of a member that is checked before it is committed changes a copy (see bindRegisteredWrite()): what
        // the copy shares with this node must stay shared, as a container held by the copy only is changed in place,
        // and a weak reference to it would see the change before the check.  Another thread can replace the elements of
        // this node through a weak reference, so a second copy holds them until the write has ended
        if ((cold_flags & ColdRegisteredWrite) && registered_write->governed) {
            reserveTemp();
            saveTemp(QoreValue(current_value->realCopy()));
            second_copy = tvec.size();
        }
    }
    // the node replaced is released before the second copy, which can hold many values: a thread that finds the node
    // shared meanwhile copies it, and a weak reference to it then becomes empty.  There is no node to release if its
    // other holder released it meanwhile: the value is then changed in place (see qore_value_copy_on_write())
    auto releaseReplacedFirst = [&]() {
        if (second_copy && tvec.size() == second_copy + 1) [[unlikely]] {
            std::swap(tvec.end()[-1], tvec.end()[-2]);
        }
    };
    qore_trace_cow_copy(current_value);
    // the copy of a container of a registered graph that a weak reference changes (qore#8936): a pinned container in
    // it is recorded, so that the change is applied to the original (see WeakRegisteredWrite)
    bool record = (cold_flags & ColdWeakRegistered) && reserveWeakRegisteredCopy(current_value);
    // the owner of a registered container leaves it for a copy, which it changes (see lockMemberChange()): a change
    // through a weak reference that another thread has computed, but not made, holds references to the container, and
    // is refused, as it would be made in the container that the owner has left (see commitWeakRegistered())
    if (weak_lock && !record && !path_has_weak_step && changesMember()) [[unlikely]] {
        weak_registered_note_commit(current_value);
        // not for the change of this helper itself, whose path went through the same container before (w.o.owner.hv.k
        // with w := owner.hv)
        if (cold_flags & ColdWeakRegistered) {
            for (WeakRegisteredWrite::Entry& e : weakRegistered()->entries) {
                if (e.orig == current_value) {
                    ++e.commits;
                }
            }
        }
    }
    // the copy of a container of the value that a write of a registered member or captured variable changes: recorded,
    // so that the original keeps its place if a weak reference designates it (see OwnerCopies; qore#9052)
    OwnerCopies** owner = nullptr;
    bool sole = false;
    if ((cold_flags & (ColdRegisteredWrite | ColdRegisteredCell)) && qv
            && (current_value->getType() == NT_LIST || current_value->getType() == NT_HASH)) [[unlikely]] {
        owner = ownerCopies();
        if (owner) {
            sole = !hold && ownerHoldsAlone(*owner, current_value);
            reserveOwnerCopy(*owner);
            // the reference of the entry, released with it
            current_value->ref();
            (*owner)->list.push_back({current_value, nullptr, weak_registered_commits(current_value), false});
        }
    }
    // a copy made by a path of a registered graph stays in the graph (qore#8936)
    bool reg = (cold_flags & ColdRegisteredPath) || (cold_flags & (ColdRegisteredWrite | ColdRegisteredCell | ColdWeakRegistered));
    if (qv) {
        // a value stored in a container can be held through an opaque reference: the copy keeps its
        // representation, and the value replaced is released as it is held (see qore_value_copy_on_write())
        // room for the save first: the copy replaces the value in the slot before it is saved (qore#8081)
        reserveTemp();
        if (hold) {
            // the copy of a weak assignment: its count is held before it is stored, so that a new owner that takes it
            // from the slot (a shallow copy of the container of the slot in another thread) is seen by its
            // designation (qore#9615)
            AbstractQoreNode* copy = current_value->realCopy();
            QoreWeakSourceHold copy_hold;
            copy_hold.take(copy);
            QoreValue old = *qv;
            *qv = qore_value_with_copy(old, copy);
            saveTemp(old);
            *hold = std::move(copy_hold);
        } else {
            saveTemp(qore_value_copy_on_write(*qv));
        }
        releaseReplacedFirst();
        // the copy of a pinned container is pinned, as the container that holds it counts it so (qore#7318)
        qore_weak_target_pin_copy(current_value, qv->getInternalNode(), reg);
        if (record) [[unlikely]] {
            noteWeakRegisteredCopy(current_value, qv->getInternalNode());
        }
        if (owner) [[unlikely]] {
            (*owner)->list.back().copy = qv->getInternalNode();
            (*owner)->list.back().sole = sole;
            (*owner)->list.back().second = second_copy;
            (*owner)->list.back().refs = current_value->reference_count();
        }
        return;
    }
    // a variable holds its node as an ordinary reference (QoreLValue never holds an opaque value)
    assert(!val->getValue().isOpaque());
    // room for the save first: the copy replaces the node before it is saved (qore#8081)
    reserveTemp();
    AbstractQoreNode* old = current_value;
    AbstractQoreNode* copy = current_value->realCopy();
    // the copy of a weak assignment: its count is held before it is stored (see above, qore#9615)
    QoreWeakSourceHold copy_hold;
    if (hold) {
        copy_hold.take(copy);
    }
    assignNodeIntern(copy);
    qore_weak_target_pin_copy(old, val->getValue().getInternalNode(), reg);
    if (record) [[unlikely]] {
        noteWeakRegisteredCopy(old, val->getValue().getInternalNode());
    }
    saveTemp(old);
    releaseReplacedFirst();
    if (hold) {
        *hold = std::move(copy_hold);
    }
}

void LValueTempVec::grow(size_t n) {
    size_t want = cap ? static_cast<size_t>(cap) * 2 : 4;
    resize(want < n ? n : want);
}

void LValueTempVec::resize(size_t n) {
    if (n > UINT32_MAX) {
        throw std::bad_alloc();
    }
    // allocated as std::vector allocates its storage (operator new, which raises std::bad_alloc)
    AbstractQoreNode** p = static_cast<AbstractQoreNode**>(::operator new(n * sizeof(AbstractQoreNode*)));
    if (count) {
        memcpy(p, data, count * sizeof(AbstractQoreNode*));
    }
    if (data) {
        ::operator delete(data);
    }
    data = p;
    cap = static_cast<uint32_t>(n);
}

__attribute__((cold, noinline)) void LValueHelper::growTemps(size_t n) {
#ifdef DEBUG
    // as if the vector could not grow (qore#8034): through the failure of LValueTempVec::resize(), which raises
    // std::bad_alloc before it changes anything, as when operator new fails (qore#8081)
    if (qore_dbg_lvalue_temp_save_fails()) {
        tvec.reserve(static_cast<size_t>(UINT32_MAX) + 1);
        assert(false);
    }
#endif
    size_t cap = tvec.capacity();
    size_t want = tvec.size() + n;
    tvec.reserve(want > cap * 2 ? want : (cap ? cap * 2 : 4));
}

void LValueHelper::keepPendingRelease(AbstractQoreNode* n) noexcept {
    // the exception that follows ends the operation, so the helper keeps at most two such values: the value of the
    // save that failed or the value of the assignment, and the source of a weak or opaque assignment; another one is
    // released at once, as nothing else can hold it
    initPending();
    for (AbstractQoreNode*& slot : pending_release) {
        if (!slot) {
            slot = n;
            return;
        }
    }
    assert(false);
    discard(n, vl.xsink);
}

__attribute__((cold, noinline)) void LValueHelper::releasePending() {
    for (AbstractQoreNode*& n : pending_release) {
        if (n) {
            discard(n, vl.xsink);
            n = nullptr;
        }
    }
    if (pending_values) {
        for (QoreValue& v : *pending_values) {
            v.discard(vl.xsink);
        }
        delete pending_values;
        pending_values = nullptr;
    }
    if (weak_deferred_owner == this) {
        weak_deferred_owner = nullptr;
        if (!qore_weak_lock_depth && weak_has_deferred_releases()) {
            weak_make_deferred_releases(vl.xsink);
        }
    }
    cold_flags &= ~ColdPendingRelease;
}

void LValueHelper::adoptPendingValues(arg_vec_t* values) noexcept {
    // only a merge's helper gives its list, once
    initPending();
    assert(!pending_values);
    if (pending_values) [[unlikely]] {
        for (QoreValue& v : *values) {
            v.discard(vl.xsink);
        }
        delete values;
        return;
    }
    pending_values = values;
}

void LValueHelper::saveTemp(QoreValue val) {
    if (val.isEnum()) {
        val.discard(nullptr);
        return;
    }
    if (!val.isReferenceCounted()) {
        return;
    }
    // the helper owns the value: one that tvec cannot take is released after the locks all the same (qore#8081)
    try {
        reserveTemp();
    } catch (std::bad_alloc&) {
        keepPendingRelease(val.takeNode());
        throw;
    }
    // save for dereferencing later
    tvec.push_back(val.takeNode());
}

void LValueHelper::saveTempRef(QoreValue& val) {
    if (val.isEnum()) {
        val.discard(nullptr);
        return;
    }
    if (!val.isReferenceCounted()) {
        return;
    }
    // as saveTemp(): the node is taken from the caller's value in both cases (qore#8081)
    try {
        reserveTemp();
    } catch (std::bad_alloc&) {
        keepPendingRelease(val.takeNode());
        throw;
    }
    tvec.push_back(val.takeNode());
}

void LValueHelper::saveTempKept(const QoreValue& val) {
    if (val.isEnum()) {
        // as saveTemp()
        QoreValue(val).discard(nullptr);
        return;
    }
    if (!val.isReferenceCounted()) {
        return;
    }
    // a failure leaves the value with its holder (qore#8081)
    reserveTemp();
    QoreValue v(val);
    tvec.push_back(v.takeNode());
}

static int var_type_err(const QoreTypeInfo* typeInfo, const char* type, ExceptionSink* xsink) {
    if (QoreTypeInfo::isRefused(typeInfo)) {
        return qore_raise_type_limit_error(xsink, "use an lvalue as a", type, typeInfo);
    }
    xsink->raiseException("RUNTIME-TYPE-ERROR", "cannot convert lvalue declared as %s to a %s",
        QoreTypeInfo::getName(typeInfo), type);
    return -1;
}

static int raise_negative_buffer_index(int64 ind, ExceptionSink* xsink) {
    xsink->raiseException("NEGATIVE-BUFFER-INDEX", "buffer index " QLLD " is invalid (index must evaluate to a "
        "non-negative integer)", ind);
    return -1;
}

static int raise_negative_list_or_buffer_index(const QoreSquareBracketsOperatorNode* op, int64 ind,
        ExceptionSink* xsink) {
    const QoreTypeInfo* lti = op->getLeft().getTypeInfo();
    if (QoreTypeInfo::isType(lti, NT_BUFFER) || QoreTypeInfo::getReturnComplexBufferOrNothing(lti)) {
        return raise_negative_buffer_index(ind, xsink);
    }
    xsink->raiseException("NEGATIVE-LIST-INDEX", "list index " QLLD " is invalid (index must evaluate to a "
        "non-negative integer)", ind);
    return -1;
}

int LValueHelper::raiseNegativeIndex(const QoreSquareBracketsOperatorNode* op, int64 ind) {
    // the source of a weak assignment is read as an rvalue reads it: an index beyond the start is no element, as one
    // beyond the end is (qore#7242)
    if (weak_source_resolution) {
        return -1;
    }
    // The expression need not have type information, even for a typed variable captured by a closure.
    if (getType() == NT_BUFFER) {
        return raise_negative_buffer_index(ind, vl.xsink);
    }
    return raise_negative_list_or_buffer_index(op, ind, vl.xsink);
}

const QoreLValuePathKeys* LValueHelper::getPathKeys(QoreLValuePathKeyCache& cache, const QoreValue& n) {
    int8_t state = cache.state.load(std::memory_order_acquire);
    if (state >= 0) {
        return state ? cache.keys.load(std::memory_order_relaxed) : nullptr;
    }
    // the keys are collected only for a path that needs them: count the keys to evaluate first
    size_t evaluated = 0;
    QoreValue c = n;
    while (c.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = c.getInternalNode();
        if (auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            evaluated += op->getRight().needsEval() ? 1 : 0;
            c = op->getLeft();
        } else if (auto* hop = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            evaluated += hop->getRight().needsEval() ? 1 : 0;
            c = hop->getLeft();
        } else if (auto* cop = qore_get_cast_operator_node(node)) {
            c = cop->getExp();
        } else {
            break;
        }
    }
    if (evaluated < 2) {
        cache.state.store(0, std::memory_order_release);
        return nullptr;
    }
    // the keys of the path, the last step's first
    std::vector<QoreValue> keys;
    c = n;
    while (c.getType() == NT_OPERATOR) {
        const AbstractQoreNode* node = c.getInternalNode();
        if (auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
            keys.push_back(op->getRight());
            c = op->getLeft();
        } else if (auto* hop = qore_exact_node_cast<QoreHashObjectDereferenceOperatorNode>(node)) {
            keys.push_back(hop->getRight());
            c = hop->getLeft();
        } else if (auto* cop = qore_get_cast_operator_node(node)) {
            c = cop->getExp();
        } else {
            break;
        }
    }
    std::unique_ptr<QoreLValuePathKeys> pk = std::make_unique<QoreLValuePathKeys>();
    pk->keys.assign(keys.rbegin(), keys.rend());
    // a concurrent first resolution of the same path computes the same keys: the first one is kept
    const QoreLValuePathKeys* expected = nullptr;
    if (cache.keys.compare_exchange_strong(expected, pk.get(), std::memory_order_acq_rel)) {
        pk.release();
    }
    cache.state.store(1, std::memory_order_release);
    return cache.keys.load(std::memory_order_acquire);
}

//! the evaluation of the keys of a path at its outermost step, and the release of the keys that no step took
class LValueHelper::PathKeyScope {
public:
    DLLLOCAL explicit PathKeyScope(LValueHelper& lvh) : lvh(lvh) {
    }

    DLLLOCAL ~PathKeyScope() {
        if (store) {
            lvh.clearPathKeys();
            lvh.path_keys = nullptr;
        }
    }

    //! evaluates the keys \a keys of the path into the store of this scope; returns -1 if a key raised an exception
    DLLLOCAL int begin(const QoreLValuePathKeys& keys) {
        assert(!lvh.path_keys);
        store.emplace();
        lvh.path_keys = &*store;
        return lvh.evalPathKeys(keys);
    }

private:
    LValueHelper& lvh;
    std::optional<PathKeyStore> store;
};

// out of line, so that the frame of doLValue() does not hold the store of the keys
template <typename Step>
__attribute__((noinline)) int LValueHelper::doStepWithPathKeys(const QoreValue& n, QoreLValuePathKeyCache& cache,
        Step step) {
    const QoreLValuePathKeys* keys = getPathKeys(cache, n);
    PathKeyScope scope(*this);
    if ((keys && scope.begin(*keys)) || step()) {
        // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
        clearPtr();
        return -1;
    }
    return 0;
}

int LValueHelper::evalPathKeys(const QoreLValuePathKeys& keys) {
    assert(path_keys && !path_keys->count);
    size_t count = keys.keys.size();
    if (count > PathKeyStore::BufSize) {
        path_keys->more.resize(count);
    }
    PathKey* store = path_keys->data();
    for (const QoreValue& key : keys.keys) {
        bool needs_deref = true;
        QoreValue v;
        if (key.needsEval()) {
            // each key is a statement of its own, whose temporaries are released when it has been evaluated
            QoreStatementTempScope temps(vl.xsink);
            v = key.eval(needs_deref, vl.xsink);
            // a value borrowed from a variable gets a reference of its own: a later key can assign the variable
            // (h.(key).(key = "b") = 1), and the key keeps the value that it had when it was evaluated; this
            // includes an enum value, which holds a reference to its declaration
            if (!needs_deref && v.needsRef()) {
                v.refSelf();
                needs_deref = true;
            }
        } else {
            v = key;
            needs_deref = false;
        }
        new (&store[path_keys->count++]) PathKey{v, needs_deref};
        if (*vl.xsink) {
            return -1;
        }
    }
    return 0;
}

void LValueHelper::clearPathKeys() {
    assert(path_keys);
    PathKey* store = path_keys->data();
    while (path_keys->count) {
        PathKey& key = store[--path_keys->count];
        if (key.needs_deref) {
            key.value.discard(vl.xsink);
        }
    }
}

// Do not give an ambiguous slot the first member's default value. For example, an initial
// += "a" must see an empty slot even when the first alternative is a list of integers.
struct UnionContainerChoice {
    qore_type_t kind;
    bool gap;
    const QoreValue* value = nullptr;
    qore_type_t next = NT_NOTHING;
    const char* key = nullptr;
    const QoreTypeInfo* first = nullptr;
    const QoreTypeInfo* converting = nullptr;
    const QoreTypeInfo* selected = nullptr;
    const TypedHashDecl* decl = nullptr;
    bool several = false;
    bool has_declarations = false;
    //! if set, only an alternative with elements of this type is selected (qore#9672)
    const QoreTypeInfo* only = nullptr;

    const QoreTypeInfo* element(const QoreTypeInfo* member) const {
        if (kind == NT_HASH) {
            return QoreTypeInfo::getReturnComplexHashOrNothing(member);
        }
        return QoreTypeInfo::getReturnComplexListOrNothing(member);
    }

    void visit(const QoreUnionTypeInfo* u) {
        for (const QoreTypeInfo* member : orphanable_type_vec_view_t(u->getOrphanableMemberTypes())) {
            if (const QoreUnionTypeInfo* nested = QoreTypeInfo::getUnionType(member)) {
                visit(nested);
                if (selected) {
                    return;
                }
                continue;
            }
            if (!QoreTypeInfo::parseAcceptsReturns(member, kind)) {
                continue;
            }
            if (kind == NT_HASH) {
                if (auto hd = QoreTypeInfo::getUniqueReturnHashDecl(qore_get_value_type(member))) {
                    // A hashdecl initializer cannot run under the lvalue lock.
                    has_declarations = true;
                    const HashDeclMemberInfo* field = typed_hash_decl_private::get(*hd)->findMember(key);
                    if (!decl && field && (!value
                            || QoreTypeInfo::runtimeAcceptsValueOrFold(field->getTypeInfo(), *value) > QTI_NOT_EQUAL)
                            && (next == NT_NOTHING || QoreTypeInfo::parseAcceptsReturns(field->getTypeInfo(), next))) {
                        decl = hd;
                    }
                    continue;
                }
            }
            const QoreTypeInfo* ti = element(member);
            if (gap && !QoreTypeInfo::runtimeTakesNothing(ti)) {
                continue;
            }
            if (only) {
                if (ti == only) {
                    selected = member;
                    return;
                }
                continue;
            }
            if (!first) {
                first = member;
            } else {
                several = true;
            }
            if (value) {
                auto score = QoreTypeInfo::runtimeAcceptsValueOrFold(ti, *value);
                if (!QoreTypeInfo::hasType(ti) || score == QTI_IDENT) {
                    selected = member;
                    return;
                }
                if (!converting && score > QTI_NOT_EQUAL) {
                    converting = member;
                }
            } else if (next != NT_NOTHING && QoreTypeInfo::parseAcceptsReturns(ti, next)) {
                selected = member;
                return;
            }
        }
    }
};

// Only the container created for this step can change type. Its rollback entry immediately
// precedes the entry for its first key or index. Existing lists and hashes never participate.
// Known limit: a store that is made again looks for an alternative with exactly the element type that its first round
// had, and does not find that of a softlist, whose element was stored as a list.  For example, with the type
// *union<list<softlist<int>>, *softlist<list<int>>>, a member can get list<softlist<int>> where a local variable gets
// list<list<int>>; the value is the same.
QORE_INTERN_NOINLINE int LValueHelper::selectUnionContainer(const QoreValue* value, qore_type_t next) {
    cold_flags &= ~ColdUnionChoice;
    if (vivified.size() < 2 || !vivified[vivified.size() - 2].alternatives
            || (!vivified.back().list && !vivified.back().hash)) [[unlikely]] {
        vl.xsink->raiseException("LVALUE-ERROR", "Missing container for the first write to a union");
        write_rejected = true;
        return -1;
    }
    auto& container = vivified[vivified.size() - 2];
    auto& slot = vivified.back();
    UnionContainerChoice choice{slot.list ? NT_LIST : NT_HASH, slot.list && slot.list->length > 1, value, next};
    choice.key = slot.key.c_str();
    // a store that is made again takes the alternative that the value selected in its first round: the value can be
    // converted already and select another one.  A container on the way to the target is selected by the next step
    // alone, which is the same in each round (qore#9672)
    if (value) {
        if (const QoreBindRetry* retry = getBindRetry()) {
            choice.only = retry->getTargetType();
            if (choice.only) {
                choice.visit(container.alternatives);
                choice.only = nullptr;
            }
        }
    }
    if (!choice.selected) {
        choice.visit(container.alternatives);
    }
    container.alternatives = nullptr;
    const QoreTypeInfo* member = choice.selected ? choice.selected : choice.converting;
    if (!member) {
        if (choice.decl) {
            vl.xsink->raiseException("HASHDECL-IMPLICIT-CONSTRUCTION-ERROR",
                "Cannot implicitly create typed hash '%s' with an assignment; to address this error, "
                "declare the typed hash before the assignment", choice.decl->getName());
        } else if (slot.list) {
            vl.xsink->raiseException("RUNTIME-TYPE-ERROR", "No list alternative accepts the element at index %zu",
                slot.list->length - 1);
        } else {
            vl.xsink->raiseException("RUNTIME-TYPE-ERROR", "No hash alternative accepts the value for key '%s'",
                choice.key);
        }
        write_rejected = true;
        return -1;
    }
    if (choice.element(member) != typeInfo) {
        typeInfo = choice.element(member);
        if (slot.list) {
            slot.list->complexTypeInfo = typeInfo ? qore_get_complex_list_type(typeInfo) : nullptr;
            setValueTypeSource(typeInfo ? QLVTS_List : QLVTS_None);
        } else {
            slot.hash->complexTypeInfo = typeInfo ? qore_get_complex_hash_type(typeInfo) : nullptr;
            if (typeInfo) {
                setHashKey(slot.key.c_str(), nullptr);
            } else {
                setValueTypeSource(QLVTS_None);
            }
        }
    }
    return 0;
}

QORE_INTERN_NOINLINE const QoreTypeInfo* LValueHelper::getNewListTypeInfo() const {
    if (!(cold_flags & ColdUnionChoice) || vivified.size() < 2) [[likely]] {
        return typeInfo;
    }
    const auto& container = vivified[vivified.size() - 2];
    const auto& slot = vivified.back();
    if (!container.alternatives || (!slot.list && !slot.hash)) {
        return typeInfo;
    }
    // as selectUnionContainer() selects it for the empty list that push and unshift assign to an "auto" lvalue
    ValueHolder list(new QoreListNode(autoTypeInfo), nullptr);
    UnionContainerChoice choice{slot.list ? NT_LIST : NT_HASH, slot.list && slot.list->length > 1, &*list,
        NT_NOTHING};
    choice.key = slot.key.c_str();
    choice.visit(container.alternatives);
    const QoreTypeInfo* member = choice.selected ? choice.selected : choice.converting;
    const QoreTypeInfo* ti = member ? choice.element(member) : nullptr;
    return ti ? ti : autoTypeInfo;
}

void LValueHelper::trackUnionContainer(const QoreUnionTypeInfo* alternatives) {
    assert(val || qv);
    std::unique_ptr<ValueHolder> previous;
    if (!isNothing()) {
        previous = std::make_unique<ValueHolder>(vl.xsink);
        *previous = getValue().refSelf();
        reserveTemp();
    }
    trackVivifiedContainer();
    if (alternatives) {
        cold_flags |= ColdUnionChoice;
        vivified.back().alternatives = alternatives;
    }
    vivified.back().rollback_on_error = !*vl.xsink;
    vivified.back().previous = std::move(previous);
    if (!isNothing()) {
        saveCurrentValue();
    }
}

QORE_INTERN_NOINLINE QoreListNode* LValueHelper::vivifyList(size_t index) {
    const QoreUnionTypeInfo* u = QoreTypeInfo::getUnionType(typeInfo);
    UnionContainerChoice choice{NT_LIST, index != 0};
    if (u) {
        choice.visit(u);
        if (!choice.first && index) {
            // Let the usual gap check report a declaration with no optional element type.
            choice.gap = false;
            choice.visit(u);
            choice.several = false;
        }
    }
    const QoreTypeInfo* element = nullptr;
    if (choice.first) {
        element = choice.several ? autoTypeInfo : choice.element(choice.first);
    } else if (!qore_lvalue_vivifies_untyped_list(typeInfo)) {
        element = isNothing() ? QoreTypeInfo::getReturnComplexListOrNothing(typeInfo) : nullptr;
        if (!element) {
            element = autoTypeInfo;
        }
    }
    ReferenceHolder<QoreListNode> l(new QoreListNode(element), vl.xsink);
    if (choice.first) {
        trackUnionContainer(choice.several ? u : nullptr);
    } else if (isNothing()) {
        trackVivifiedContainer();
    } else {
        saveCurrentValue();
    }
    QoreListNode* rv = l.release();
    assignNodeIntern(rv);
    return rv;
}

template <bool WeakSource>
int LValueHelper::doListLValueImpl(const QoreSquareBracketsOperatorNode* op, bool for_remove) {
    // the key or index is a statement of its own: its temporaries are released before the lvalue is changed, as
    // in the other execution modes; evalPathKeys() evaluated it already, with the others of the path, from the root
    // out (qore#5753)
    ValueEvalOptimizedRefHolder rh(vl.xsink);
    if (!takePathKey(rh)) {
        QoreStatementTempScope temps(vl.xsink);
        rh.eval(op->getRight());
    }
    if (*vl.xsink)
        return -1;

    // a list of indexes is a slice, which is not an lvalue; the source of a weak assignment reads it as the operator
    // reads it (qore#7351)
    if (!WeakSource && qore_check_lvalue_key_not_slice(*rh, vl.xsink)) {
        return -1;
    }

    int64 ind = rh->getAsBigInt();
    int64 original_ind = ind;
    bool negative_offsets = op->hasNegativeOffsets();

    // now get left hand side
    bool final_assignment = assignment_only;
    assignment_only = false;
    int parent_rc = doLValue(op->getLeft(), for_remove);
    assignment_only = final_assignment;
    if (parent_rc) {
        // the source of a weak assignment that stopped before reads this step as the operator does (qore#7351)
        return WeakSource && weak_source_read ? weakSourceReadStep(*rh, false, op->hasStringIndexChar(), negative_offsets) : -1;
    }
    // the source of a weak assignment reads a slice, and an index of a value that is not a list or a hash, as the
    // operator reads them (qore#7351)
    if (WeakSource && weakSourceIndexNeedsRead(*rh)) [[unlikely]] {
        return weakSourceReadStep(*rh, false, op->hasStringIndexChar(), negative_offsets);
    }
    // an element of a write-protected variable is resolved without creating it (see setReadOnlyResolution()), as is
    // one on the path of a reference whose value is read
    // a path resolved for delete or remove records the path information of its containers (qore#6435)
    const bool removal_path_info = for_remove;
    if (read_only_resolution) {
        for_remove = true;
    }

    QoreListNode* l = nullptr;
    // true if the list is reached through a weak reference (qore#6435)
    bool shared = false;
    // true if the write of a member of a registered object binds the element (qore#9408)
    bool descended = false;
    if (getType() == NT_LIST) {
        descended = descendRegisteredWrite(for_remove);
        ensureUnique();
        // the value is a list (NT_LIST)
        l = reinterpret_cast<QoreListNode*>(getValue().getPtr());
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(l->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
    } else if (getType() == NT_WEAKREF_LIST) {
        ensureUnique();
        shared = true;
        // held by the helper while the change through the weak reference is made (qore#7198)
        l = lockWeakList();
        if (!l) {
            return -1;
        }
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(l->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
    } else if (getType() == NT_HASH) {
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        descended = descendRegisteredWrite(for_remove);
        ensureUnique();
        QoreHashNode* h = getValue().get<QoreHashNode>();
        pushPathContainer(h, false, removal_path_info);
        // Convert the index to a hash key in the default encoding for hash member access
        QoreHashKeyHelper key(*rh, vl.xsink);
        if (*vl.xsink) {
            return -1;
        }
        // the write of a member of a registered object binds the element; the ordinary step ends with the call
        if (descended) [[unlikely]] {
            return bindDescendedRegisteredWrite(qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove,
                vl.xsink), h, key.c_str(), 0);
        }
        return qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove, vl.xsink);
    } else if (getType() == NT_WEAKREF_HASH) {
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        ensureUnique();
        // held by the helper while the change through the weak reference is made (qore#7198)
        QoreHashNode* h = lockWeakHash();
        // nullptr: the write is refused (an exception was raised)
        if (!h) {
            return -1;
        }
        pushPathContainer(h, true, removal_path_info);
        // Convert the index to a hash key in the default encoding for hash member access
        QoreHashKeyHelper key(*rh, vl.xsink);
        if (*vl.xsink) {
            return -1;
        }
        return qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove, vl.xsink);
    } else if (getType() == NT_BUFFER) {
        if (for_remove) {
            return -1;
        }
        QoreBufferNode* b = getValue().get<QoreBufferNode>();
        if (!qore_buffer_node_private(b).isUniqueForMutation()) {
            if (qore_buffer_node_private(b).checkCopySize(b->size(), vl.xsink)) {
                return -1;
            }
            ensureUnique();
            b = getValue().get<QoreBufferNode>();
        }
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(b->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        return setBufferElementLValue(b, static_cast<size_t>(ind));
    } else {
        if (for_remove)
            return -1;

        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }

        // if the lvalue is not already a list, then make it one
        // but first make sure the lvalue can be converted to a list
        if ((cold_flags & ColdUnionChoice) && selectUnionContainer(nullptr, NT_LIST)) [[unlikely]] {
            clearPtr();
            return -1;
        }
        if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_LIST)) {
            var_type_err(typeInfo, "list", vl.xsink);
            clearPtr();
            return -1;
        }

        //printd(5, "LValueHelper::doListLValue() this: %p saving old value: %p '%s'\n", this, vp, get_type_name(vp));
        l = vivifyList(static_cast<size_t>(ind));
    }

    pushPathContainer(l, shared, removal_path_info);

    // the write of a member of a registered object binds the element; the ordinary step ends with the call
    if (descended) [[unlikely]] {
        return bindDescendedRegisteredWrite(qore_list_private::get(*l)->getLValue((size_t)ind, *this, for_remove,
            vl.xsink), l, nullptr, (size_t)ind);
    }
    return qore_list_private::get(*l)->getLValue((size_t)ind, *this, for_remove, vl.xsink);
}

int LValueHelper::doListLValue(const QoreSquareBracketsOperatorNode* op, bool for_remove) {
    // the steps of the source of a weak assignment are an instantiation of their own, so that the steps of any
    // other path have no test of it (qore#7351)
    return weak_source_resolution ? doListLValueImpl<true>(op, for_remove) : doListLValueImpl<false>(op, for_remove);
}

template <bool WeakSource>
int LValueHelper::doListLValueImpl(const QoreSquareBracketsOperatorNode* op, RuntimeConfig& rc, bool for_remove) {
    // the key or index is a statement of its own: its temporaries are released before the lvalue is changed, as
    // in the other execution modes; evalPathKeys() evaluated it already, with the others of the path, from the root
    // out (qore#5753)
    ValueEvalOptimizedRefHolder rh(vl.xsink);
    if (!takePathKey(rh)) {
        QoreStatementTempScope temps(vl.xsink);
        rh.eval(op->getRight());
    }
    if (*vl.xsink) {
        return -1;
    }

    // a list of indexes is a slice, which is not an lvalue; the source of a weak assignment reads it as the operator
    // reads it (qore#7351)
    if (!WeakSource && qore_check_lvalue_key_not_slice(*rh, vl.xsink)) {
        return -1;
    }

    int64 ind = rh->getAsBigInt();
    int64 original_ind = ind;
    bool negative_offsets = op->hasNegativeOffsets();

    // now get left hand side
    bool final_assignment = assignment_only;
    assignment_only = false;
    int parent_rc = doLValue(op->getLeft(), rc, for_remove);
    assignment_only = final_assignment;
    if (parent_rc) {
        // the source of a weak assignment that stopped before reads this step as the operator does (qore#7351)
        return WeakSource && weak_source_read ? weakSourceReadStep(*rh, false, op->hasStringIndexChar(), negative_offsets) : -1;
    }
    // the source of a weak assignment reads a slice, and an index of a value that is not a list or a hash, as the
    // operator reads them (qore#7351)
    if (WeakSource && weakSourceIndexNeedsRead(*rh)) [[unlikely]] {
        return weakSourceReadStep(*rh, false, op->hasStringIndexChar(), negative_offsets);
    }
    // an element of a write-protected variable is resolved without creating it (see setReadOnlyResolution()), as is
    // one on the path of a reference whose value is read
    // a path resolved for delete or remove records the path information of its containers (qore#6435)
    const bool removal_path_info = for_remove;
    if (read_only_resolution) {
        for_remove = true;
    }

    QoreListNode* l = nullptr;
    // true if the list is reached through a weak reference (qore#6435)
    bool shared = false;
    // true if the write of a member of a registered object binds the element (qore#9408)
    bool descended = false;
    if (getType() == NT_LIST) {
        descended = descendRegisteredWrite(for_remove);
        ensureUnique();
        // the value is a list (NT_LIST)
        l = reinterpret_cast<QoreListNode*>(getValue().getPtr());
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(l->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
    } else if (getType() == NT_WEAKREF_LIST) {
        ensureUnique();
        shared = true;
        // held by the helper while the change through the weak reference is made (qore#7198)
        l = lockWeakList();
        if (!l) {
            return -1;
        }
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(l->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
    } else if (getType() == NT_HASH) {
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        descended = descendRegisteredWrite(for_remove);
        ensureUnique();
        QoreHashNode* h = getValue().get<QoreHashNode>();
        pushPathContainer(h, false, removal_path_info);
        // Convert the index to a hash key in the default encoding for hash member access
        QoreHashKeyHelper key(*rh, vl.xsink);
        if (*vl.xsink) {
            return -1;
        }
        // the write of a member of a registered object binds the element; the ordinary step ends with the call
        if (descended) [[unlikely]] {
            return bindDescendedRegisteredWrite(qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove,
                vl.xsink), h, key.c_str(), 0);
        }
        return qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove, vl.xsink);
    } else if (getType() == NT_WEAKREF_HASH) {
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        ensureUnique();
        // held by the helper while the change through the weak reference is made (qore#7198)
        QoreHashNode* h = lockWeakHash();
        // nullptr: the write is refused (an exception was raised)
        if (!h) {
            return -1;
        }
        pushPathContainer(h, true, removal_path_info);
        // Convert the index to a hash key in the default encoding for hash member access
        QoreHashKeyHelper key(*rh, vl.xsink);
        if (*vl.xsink) {
            return -1;
        }
        return qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove, vl.xsink);
    } else if (getType() == NT_BUFFER) {
        if (for_remove) {
            return -1;
        }
        ensureUnique();
        QoreBufferNode* b = getValue().get<QoreBufferNode>();
        if (negative_offsets && ind < 0) {
            ind += static_cast<int64>(b->size());
        }
        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }
        return setBufferElementLValue(b, static_cast<size_t>(ind));
    } else {
        if (for_remove)
            return -1;

        if (ind < 0) {
            return raiseNegativeIndex(op, original_ind);
        }

        // if the lvalue is not already a list, then make it one
        // but first make sure the lvalue can be converted to a list
        if ((cold_flags & ColdUnionChoice) && selectUnionContainer(nullptr, NT_LIST)) [[unlikely]] {
            clearPtr();
            return -1;
        }
        if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_LIST)) {
            var_type_err(typeInfo, "list", vl.xsink);
            clearPtr();
            return -1;
        }

        l = vivifyList(static_cast<size_t>(ind));
    }

    pushPathContainer(l, shared, removal_path_info);

    // the write of a member of a registered object binds the element; the ordinary step ends with the call
    if (descended) [[unlikely]] {
        return bindDescendedRegisteredWrite(qore_list_private::get(*l)->getLValue((size_t)ind, *this, for_remove,
            vl.xsink), l, nullptr, (size_t)ind);
    }
    return qore_list_private::get(*l)->getLValue((size_t)ind, *this, for_remove, vl.xsink);
}

int LValueHelper::doListLValue(const QoreSquareBracketsOperatorNode* op, RuntimeConfig& rc, bool for_remove) {
    // the steps of the source of a weak assignment are an instantiation of their own, so that the steps of any
    // other path have no test of it (qore#7351)
    return weak_source_resolution ? doListLValueImpl<true>(op, rc, for_remove) : doListLValueImpl<false>(op, rc, for_remove);
}

int LValueHelper::setBufferElementLValue(QoreBufferNode* b, size_t index) {
    assert(b);
    if (index >= b->size()) {
        vl.xsink->raiseException("BUFFER-INDEX-ERROR", "buffer<%s> index " QLLD " is out of range for buffer "
            "length " QLLD, qore_buffer_element_type_name(b->getElementType()), (int64)index, (int64)(b->size()));
        clearPtr();
        return -1;
    }

    buffer_target = {b, index};
    cold_flags |= ColdBufferElement;
    buffer_lvalue_value = b->getReferencedEntry(index, vl.xsink);
    if (*vl.xsink) {
        clearPtr();
        return -1;
    }
    resetValue(buffer_lvalue_value, b->getElementTypeInfo());
    return 0;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD LValueHelper::MemberLValue::~MemberLValue() = default;

int LValueHelper::setMemberWriteGateLValue(QoreObject* object, const char* member,
        const QoreMemberInfo* accessor_info) {
    // a write of a member of another (registered) object is dropped: the path goes on to this object (qore#7882)
    dropRegisteredWrite(qore_object_private::get(*object));
    // the path has no object of its own from here on (see isLentPath())
    if (!qore_object_private::get(*object)->hasLentMembers()) {
        setLentPath(false);
    }
    auto entry = std::make_unique<MemberLValue>(object, member, accessor_info, vl.xsink);
    // Keep the receiver before unlocking the parent lvalue; a gate can call external or Qore code.
    releaseWeakWrite();
    vl.del();
    clearPtr();
    clearPathContainers();
    robj = nullptr;
    rdt = 0;
    if (*vl.xsink) {
        return -1;
    }
    const qore_class_private* cls = qore_class_private::get(*object->getClass());
    // the write of trusted (governed) code to a member of a registered object needs the member's value before the
    // write, which the check compares the new value to (qore#7882)
    bool registered_old = (cold_flags & ColdRegisteredWrite) && registered_write->governed && !registered_write->slot
        && registered_write->obj == qore_object_private::get(*object);
    if (!assignment_only || registered_old) {
        // a store made again takes the value that its last round read (keepGateValues())
        QoreValue read;
        QoreBindRetry* retry = getBindRetry();
        if (retry && retry->takeGateValue(object, nullptr, member, accessor_info, read)) {
            entry->value = read;
        } else {
            entry->value = accessor_info
                ? cls->evalMemberAccessorGet(object, member, *accessor_info, vl.xsink)
                : cls->evalMemberGate(object, member, vl.xsink);
        }
        if (*vl.xsink) {
            return -1;
        }
        entry->value_read = true;
        if (registered_old) {
            registered_write->temp = entry->value->refSelf();
        }
    }
    // a declared member keeps its type: a value that it does not accept is rejected before the setter is called
    setValue(*entry->value, accessor_info ? accessor_info->getTypeInfo() : autoTypeInfo);
    // Crossing an object boundary mutates that object, not the external member holding its reference.
    // Only the final object's temporary is written back; any containing hash/list copies are unchanged by that
    // mutation.  The values read before it are kept for a store that is made again (keepGateValues())
    entry->prev = std::move(member_lvalue);
    member_lvalue = std::move(entry);
    member_lvalue_modified = false;
    return 0;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int LValueHelper::setStaticVarAccessorLValue(QoreVarInfo& vi) {
    // A reference can lead from one static variable to another. Keep each read in path order, just like
    // an instance member, so a retry can reuse it and the helper releases it after unlocking (qore#9684).
    auto entry = std::make_unique<MemberLValue>(vi, vl.xsink);
    QoreValue read;
    QoreBindRetry* retry = getBindRetry();
    if (retry && retry->takeGateValue(nullptr, &vi, nullptr, nullptr, read)) {
        entry->value = read;
    } else {
        entry->value = vi.getAccessorValue(vl.xsink);
    }
    if (*vl.xsink) {
        clearPtr();
        return -1;
    }
    setValue(*entry->value, vi.getTypeInfo());
    entry->prev = std::move(member_lvalue);
    static_var_lvalue = entry.get();
    member_lvalue = std::move(entry);
    return 0;
}

int LValueHelper::doHashLValue(qore_type_t t, const char* mem, bool for_remove) {
    QoreHashNode* h;
    // true if the hash is reached through a weak reference (qore#6435)
    bool shared = t == NT_WEAKREF_HASH;
    // true if the write of a member of a registered object binds the element (qore#9408)
    bool descended = false;
    if (t == NT_HASH) {
        descended = descendRegisteredWrite(for_remove);
        ensureUnique();
        h = getValue().get<QoreHashNode>();
    } else if (t == NT_WEAKREF_HASH) {
        ensureUnique();
        // held by the helper while the change through the weak reference is made (qore#7198)
        h = lockWeakHash();
        if (!h) {
            return -1;
        }
    } else {
        if (for_remove)
            return -1;

        // if the variable's value is not already a hash or an object, then make it a hash
        // but first make sure the lvalue can be converted to a hash
        if ((cold_flags & ColdUnionChoice) && selectUnionContainer(nullptr, NT_HASH)) [[unlikely]] {
            clearPtr();
            return -1;
        }
        if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_HASH)) {
            var_type_err(typeInfo, "hash", vl.xsink);
            clearPtr();
            return -1;
        }

        h = nullptr;
        const QoreUnionTypeInfo* u = QoreTypeInfo::getUnionType(typeInfo);
        UnionContainerChoice choice{NT_HASH, false};
        if (u) {
            choice.key = mem;
            choice.visit(u);
        }
        if (choice.first || choice.has_declarations) {
            // When only declarations are available, use a temporary slot to check the value. No
            // declaration is initialized under the lock and the temporary hash is never committed.
            bool pending = choice.several || choice.has_declarations;
            ReferenceHolder<QoreHashNode> hash(new QoreHashNode(pending ? autoTypeInfo
                : choice.element(choice.first)), vl.xsink);
            trackUnionContainer(pending ? u : nullptr);
            assignNodeIntern((h = hash.release()));
        } else if (isNothing()) {
            if (!typeInfo || typeInfo == anyTypeInfo || typeInfo == hashTypeInfo
                || typeInfo == hashOrNothingTypeInfo) {
                // issue #3429 assign an untyped hash if required
                assignNodeIntern((h = new QoreHashNode));
                // the container was created for this assignment; a rejected assignment removes it again
                trackVivifiedContainer();
            } else {
                // issue #2652: assign the current runtime type based on the declared complex hash type
                const QoreTypeInfo* sti = typeInfo == autoTypeInfo
                    ? autoTypeInfo
                    : QoreTypeInfo::getReturnComplexHashOrNothing(typeInfo);
                if (sti) {
                    assignNodeIntern((h = new QoreHashNode(sti)));
                    // the container was created for this assignment; a rejected assignment removes it again
                    trackVivifiedContainer();
                } else {
                    const TypedHashDecl* thd = QoreTypeInfo::getUniqueReturnHashDecl(qore_get_value_type(typeInfo));
                    if (thd) {
                        // we cannot initialize a hashdecl value here while holding lvalue locks
                        // so we have to throw an exception
                        QoreStringNode* desc = new QoreStringNodeMaker("Cannot implicitly create typed hash '%s' "
                            "with an assignment; to address this error, declare the typed hash before the assignment",
                            thd->getName());
                        vl.xsink->raiseException("HASHDECL-IMPLICIT-CONSTRUCTION-ERROR", desc);
                        clearPtr();
                        return -1;
                    }
                }
            }
        }

        if (!h) {
            //printd(5, "LValueHelper::doHashLValue() this: %p saving value to dereference before making hash: %p "
            //    "'%s'\n", this, vp, get_type_name(vp));
            saveCurrentValue();
            assignNodeIntern((h = new QoreHashNode(QoreTypeInfo::getElementType(
                QoreTypeInfo::getReturnComplexHashOrNothing(typeInfo)
            ))));

            /*
            const QoreTypeInfo* valueTypeInfo;
            if (!typeInfo || typeInfo == anyTypeInfo || typeInfo == hashTypeInfo
                || typeInfo == hashOrNothingTypeInfo) {
                valueTypeInfo = nullptr;
            } else {
                valueTypeInfo = autoTypeInfo;
            }
            assignNodeIntern((h = new QoreHashNode(valueTypeInfo)));
            */
        }
    }

    pushPathContainer(h, shared, for_remove);

    //printd(5, "LValueHelper::doHashLValue() def: %s member %s \"%s\"\n", QCS_DEFAULT->getCode(),
    //    mem->getEncoding()->getCode(), mem->getBuffer());
    // the write of a member of a registered object binds the element; the ordinary step ends with the call
    if (descended) [[unlikely]] {
        return bindDescendedRegisteredWrite(qore_hash_private::get(*h)->getLValue(mem, *this, for_remove, vl.xsink), h,
            mem, 0);
    }
    return qore_hash_private::get(*h)->getLValue(mem, *this, for_remove, vl.xsink);
}

int LValueHelper::doObjLValue(QoreObject* o, const char* mem, bool for_remove) {
    return doObjLValue(o, mem, for_remove, runtime_get_class());
}

int LValueHelper::doObjLValue(QoreObject* o, const char* mem, bool for_remove, const qore_class_private* class_ctx) {
    //printd(5, "LValueHelper::doObjLValue() o: %p v: %p ('%s', refs: %d)\n", o, getTypeName(),
    //    getValue() ? getValue()->reference_count() : 0);
    //printd(5, "LValueHelper::doObjLValue() obj: %p member: '%s'\n", o, mem.c_str());

    // clear ocvec when we get to an object
    clearPathContainers();
    clearPtr();

    const qore_class_private* ctx = class_ctx;
    if (ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*o->getClass(), ctx)) {
        // a class on the private:internal path to the member uses it (issue #6800)
        ctx = qore_class_private::runtimeGetMemberStorageContext(*o->getClass(), mem, ctx);
    }
    int rc = qore_object_private::getLValue(*o, mem, *this, ctx, for_remove, vl.xsink);
    if (!rc && !ctx) {
        qore_auto_vlock_ops(vl).addMemberNotification(o, mem); // add member notification for external updates
    }
    if (*vl.xsink) {
        return -1;
    }

    // without an exception, this means that there is no lvalue: the member does not exist and was not created because
    // for_remove is set; there is no value for the caller to read, as with a missing hash key in doHashLValue()
    return rc;
}

//! Raises the exception for an lvalue that is a value, not a variable or a step of an access path
static void qore_raise_background_value_lvalue_error(ExceptionSink* xsink, const QoreValue& v) {
    xsink->raiseException("BACKGROUND-LVALUE-ERROR", "a value of type '%s' is not an lvalue", v.getFullTypeName());
}

int LValueHelper::doBackgroundRootLValue(const QoreValue& n) {
    if (n.getType() != BackgroundLValueRootNode::getNodeType()) {
        qore_raise_background_value_lvalue_error(vl.xsink, n);
        clearPtr();
        return -1;
    }
    // the root of the lvalue of a background expression: the value that the thread took for a variable or a member,
    // as a temporary lvalue of the variable's declared type, so that a path through an object modifies the object,
    // which the thread shares, as in the other execution modes (issue #5723).  The lvalue's storage is a node of its
    // own for this evaluation, which the helper releases with its other temporary values (tvec): the node of the
    // copied expression is never written, so a value that it gave out stays valid, and the helper of any other
    // lvalue does nothing for it
    const BackgroundLValueRootNode* root = n.get<const BackgroundLValueRootNode>();
    ReferenceHolder<BackgroundLValueRootNode> storage(new BackgroundLValueRootNode(root->loc,
        root->getValue().refSelf(), root->getValueTypeInfo()), vl.xsink);
    tvec.push_back(*storage);
    BackgroundLValueRootNode* storage_node = storage.release();
    setValue(storage_node->getLValueStorage(), root->getValueTypeInfo());
    return 0;
}

template <bool WeakSource>
int LValueHelper::doHashObjLValueImpl(const QoreHashObjectDereferenceOperatorNode* op, bool for_remove) {
    // the key or index is a statement of its own: its temporaries are released before the lvalue is changed, as
    // in the other execution modes; evalPathKeys() evaluated it already, with the others of the path, from the root
    // out (qore#5753)
    ValueEvalOptimizedRefHolder rh(vl.xsink);
    if (!takePathKey(rh)) {
        QoreStatementTempScope temps(vl.xsink);
        rh.eval(op->getRight());
    }
    if (*vl.xsink) {
        return -1;
    }

    // a list of keys is a slice, which is not an lvalue, as doListLValue() checks for a list of indexes; the source of
    // a weak assignment reads it as the operator reads it (qore#7351)
    bool weak_slice = WeakSource && rh->getType() == NT_LIST;
    if (!weak_slice && qore_check_lvalue_key_not_slice(*rh, vl.xsink)) {
        return -1;
    }

    // convert to default character encoding
    QoreHashKeyHelper mem(weak_slice ? QoreValue() : *rh, vl.xsink);
    if (*vl.xsink) {
        return -1;
    }

    bool final_assignment = assignment_only;
    assignment_only = false;
    int parent_rc = doLValue(op->getLeft(), for_remove);
    assignment_only = final_assignment;
    if (parent_rc) {
        // the source of a weak assignment that stopped before reads this step as the operator does (qore#7351)
        return WeakSource && weak_source_read ? weakSourceReadStep(*rh, true) : -1;
    }
    if (weak_slice) [[unlikely]] {
        return weakSourceReadStep(*rh, true);
    }

    qore_type_t t = getType();
    QoreObject* o;
    if (t == NT_WEAKREF) {
        o = getValue().get<const WeakReferenceNode>()->get();
    } else if (t == NT_OBJECT) {
        o = getValue().get<QoreObject>();
    } else {
        // a member of a write-protected variable's hash is resolved without creating it (see
        // setReadOnlyResolution())
        if (read_only_resolution && !for_remove) {
            // resolved without creating its entries: the path information is recorded, from set-up reference
            // types (qore#6435)
            startRemovalPath();
        }
        return doHashLValue(t, mem.c_str(), read_only_resolution || for_remove);
    }
    // an object is not part of the variable that holds it: its members are resolved, and can be written, as for any
    // other reference, under the object's own access control
    // (except on the path of a reference whose value is only read)
    read_only_resolution = read_value_only;
    write_protected = false;

    // the source of a weak assignment reads a member that an lvalue does not give as a read does (through memberGate()
    // or an accessor) as the operator reads it (qore#7351)
    if (WeakSource && (!o || !weakSourceMemberIsLValue(o, mem.c_str()))) [[unlikely]] {
        return weakSourceReadStep(*rh, true);
    }

    return doObjLValue(o, mem.c_str(), for_remove || read_value_only);
}

int LValueHelper::doHashObjLValue(const QoreHashObjectDereferenceOperatorNode* op, bool for_remove) {
    // the steps of the source of a weak assignment are an instantiation of their own, so that the steps of any
    // other path have no test of it (qore#7351)
    return weak_source_resolution ? doHashObjLValueImpl<true>(op, for_remove) : doHashObjLValueImpl<false>(op, for_remove);
}

template <bool WeakSource>
int LValueHelper::doHashObjLValueImpl(const QoreHashObjectDereferenceOperatorNode* op, RuntimeConfig& rc, bool for_remove) {
    // the key or index is a statement of its own: its temporaries are released before the lvalue is changed, as
    // in the other execution modes; evalPathKeys() evaluated it already, with the others of the path, from the root
    // out (qore#5753)
    ValueEvalOptimizedRefHolder rh(vl.xsink);
    if (!takePathKey(rh)) {
        QoreStatementTempScope temps(vl.xsink);
        rh.eval(op->getRight());
    }
    if (*vl.xsink) {
        return -1;
    }

    // a list of keys is a slice, which is not an lvalue, as doListLValue() checks for a list of indexes; the source of
    // a weak assignment reads it as the operator reads it (qore#7351)
    bool weak_slice = WeakSource && rh->getType() == NT_LIST;
    if (!weak_slice && qore_check_lvalue_key_not_slice(*rh, vl.xsink)) {
        return -1;
    }

    // convert to default character encoding
    QoreHashKeyHelper mem(weak_slice ? QoreValue() : *rh, vl.xsink);
    if (*vl.xsink) {
        return -1;
    }

    bool final_assignment = assignment_only;
    assignment_only = false;
    int parent_rc = doLValue(op->getLeft(), rc, for_remove);
    assignment_only = final_assignment;
    if (parent_rc) {
        // the source of a weak assignment that stopped before reads this step as the operator does (qore#7351)
        return WeakSource && weak_source_read ? weakSourceReadStep(*rh, true) : -1;
    }
    if (weak_slice) [[unlikely]] {
        return weakSourceReadStep(*rh, true);
    }

    qore_type_t t = getType();
    QoreObject* o;
    if (t == NT_WEAKREF) {
        o = getValue().get<const WeakReferenceNode>()->get();
    } else if (t == NT_OBJECT) {
        o = getValue().get<QoreObject>();
    } else {
        // a member of a write-protected variable's hash is resolved without creating it (see
        // setReadOnlyResolution())
        if (read_only_resolution && !for_remove) {
            // resolved without creating its entries: the path information is recorded, from set-up reference
            // types (qore#6435)
            startRemovalPath();
        }
        return doHashLValue(t, mem.c_str(), read_only_resolution || for_remove);
    }
    // an object is not part of the variable that holds it: its members are resolved, and can be written, as for any
    // other reference, under the object's own access control
    // (except on the path of a reference whose value is only read)
    read_only_resolution = read_value_only;
    write_protected = false;

    const qore_class_private* class_ctx = rc.getClass() ? rc.getClass() : runtime_get_class();
    // see doHashObjLValue() above (qore#7351)
    if (WeakSource && (!o || !weakSourceMemberIsLValue(o, mem.c_str()))) [[unlikely]] {
        return weakSourceReadStep(*rh, true);
    }
    return doObjLValue(o, mem.c_str(), for_remove || read_value_only, class_ctx);
}

int LValueHelper::doHashObjLValue(const QoreHashObjectDereferenceOperatorNode* op, RuntimeConfig& rc, bool for_remove) {
    // the steps of the source of a weak assignment are an instantiation of their own, so that the steps of any
    // other path have no test of it (qore#7351)
    return weak_source_resolution ? doHashObjLValueImpl<true>(op, rc, for_remove) : doHashObjLValueImpl<false>(op, rc, for_remove);
}

void LValueHelper::setRegisteredWrite(qore_object_private* obj, const char* mem, bool governed, bool reg,
        bool lent) {
    assert(governed == (reg || lent));
    // a write set up for another object on the path is dropped: the path goes on to this one
    if (cold_flags & ColdRegisteredWrite) {
        dropRegisteredWriteIntern();
    }
    registered_write = new RegisteredMemberWrite(obj, mem, governed, reg, lent);
    cold_flags |= ColdRegisteredWrite;
}

int LValueHelper::RegisteredMemberWrite::check(const QoreValue& ov, const QoreValue& nv, QoreWeakTargetHolder& held,
        std::string& desc, ExceptionSink* xsink) {
    if (reg) {
        if (int rc = qore_registered_changes_check(&ov, &nv, 1, &desc, xsink)) {
            return rc;
        }
    }
    if (lent) {
        if (int rc = qore_lent_changes_check(&ov, &nv, 1, held, &desc, xsink)) {
            lent_refused = true;
            return rc;
        }
    }
    return 0;
}

void LValueHelper::RegisteredMemberWrite::raise(const char* what, const char* reason, ExceptionSink* xsink) const {
    std::string str = what;
    str += " member '" + member + "' of";
    if (lent_refused || !reg) {
        obj->raiseLentChangeError(str.c_str(), reason, xsink);
    } else {
        obj->raiseRegisteredChangeError(str.c_str(), reason, xsink);
    }
}

LValueHelper::RegisteredMemberWrite::~RegisteredMemberWrite() {
    delete copies;
    // released with no lock held in releaseRegisteredWrite(); here only if the write ends otherwise
    if (walk) {
        ExceptionSink xs;
        walk->release(&xs);
        delete walk;
        xs.clear();
    }
    if (held) {
        ExceptionSink xs;
        held->deref(&xs);
        xs.clear();
    }
}

void LValueHelper::RegisteredMemberWrite::holdObject() {
    if (!held) {
        obj->obj->ref();
        held = obj->obj;
    }
}

void LValueHelper::releaseRegisteredWrite() {
    assert(registered_write);
    // released however this ends, with no lock of the lvalue held: the values that the walk kept, the copy and the
    // member's value when the lvalue was bound (qore#7882)
    std::unique_ptr<RegisteredMemberWrite> rw(registered_write);
    registered_write = nullptr;
    cold_flags &= ~ColdRegisteredWrite;
    if (rw->walk) {
        rw->walk->release(vl.xsink);
        delete rw->walk;
        rw->walk = nullptr;
    }
    rw->temp.discard(vl.xsink);
    rw->temp = QoreValue();
    rw->orig.discard(vl.xsink);
    rw->orig = QoreValue();
    // the reference that kept the object while its lock was released during the write, released last
    if (rw->held) {
        QoreObject* o = rw->held;
        rw->held = nullptr;
        o->deref(vl.xsink);
    }
}

void LValueHelper::bindRegisteredWrite(QoreValue& slot, const QoreTypeInfo* ti) {
    assert(registered_write);
    assert(!registered_write->slot);
    registered_write->slot = &slot;
    // the lvalue changes a copy; the reference that the copy holds makes every container of the value that the change
    // reaches be copied before it is changed, so the member's value is not changed until the copy is committed, with
    // the object's lock held, once the change has been checked (governed code) or its objects collected to be marked
    // (code that no sandbox governs)
    registered_write->temp = slot.refSelf();
    registered_write->orig = slot.refSelf();
    // the member hash that holds the member, in which a plain assignment finds it again (see markRegisteredWrite())
    registered_write->slot_hash = registered_write->obj->registeredSlotHash(registered_write->member.c_str(), &slot);
    setValue(registered_write->temp, ti);
}

void LValueHelper::dropRegisteredWriteIntern() {
    assert(registered_write);
    // the member keeps its value: the copy, if any, is released after the lvalue's locks, as a replaced value is
    saveReplaced(registered_write->temp);
    registered_write->temp = QoreValue();
    saveReplaced(registered_write->orig);
    registered_write->orig = QoreValue();
    // the reference that kept the object while its lock was released, released after the lvalue's locks too; the
    // entry first, so that an allocation failure leaves it to the destructor
    if (registered_write->held) {
        tvec.reserve(tvec.size() + 1);
        tvec.push_back(registered_write->held);
        registered_write->held = nullptr;
    }
    delete registered_write;
    registered_write = nullptr;
    cold_flags &= ~ColdRegisteredWrite;
}

int LValueHelper::leaveRegisteredWriteForReference() {
    assert(registered_write);
    // a reference that a member of a registered object holds leads out of the object: what is written through it is
    // not the member, and the object's lock is released to follow it (qore#7882)
    if (registered_write->governed) {
        registered_write->raise("write through a reference in", "a reference", vl.xsink);
        return -1;
    }
    dropRegisteredWriteIntern();
    return 0;
}

void LValueHelper::readInsertedList(QoreValue& v) {
    if (v.getType() == NT_LIST) {
        v = const_cast<QoreListNode*>(getOperandForRead<qore_list_private>(v.get<const QoreListNode>()));
    }
}

bool LValueHelper::descendRegisteredWriteIntern(bool for_remove) {
    RegisteredMemberWrite& rw = *registered_write;
    // only for code that no sandbox governs: the change of trusted code is checked against the whole member, whose
    // bound and objects it must keep are those of the member; and only on the path to the target of a write, at the
    // object (not one that the path left for another object), before the write changed the value
    if (rw.governed || for_remove || read_only_resolution || weak_source_resolution || !rw.slot || rw.walk
            || robj != static_cast<RObject*>(rw.obj)) {
        return false;
    }
    if (!rw.temp.isPointer() || rw.temp.isOpaque() || rw.temp.rawBits() != rw.orig.rawBits()
            || rw.slot->rawBits() != rw.temp.rawBits()) {
        return false;
    }
    AbstractQoreNode* n = rw.temp.getInternalNode();
    qore_type_t t = n->getType();
    if (t != NT_HASH && t != NT_LIST) {
        return false;
    }
    // the member (or the element) and the two references of the transaction hold it, and nothing else: the step
    // changes it in place, as no other value can see the change, and the change is made to it only once the new
    // value of the element is marked
    if (n->reference_count() != 3) {
        return false;
    }
    // a weak reference reads and changes the container without a reference that the count shows, with the lock of
    // these changes only, and a pinned one is treated as one (qore_stable_view_needs_copy()): such a container is
    // changed in a copy, whose contents it gets under that lock (restoreOwnerContainers(), qore#9670)
    if (qore_weak_designated_container(n) || qore_weak_target_is_pinned(n)) {
        return false;
    }
    // the slot still holds the container: these are not its last references
    rw.temp = QoreValue();
    rw.orig = QoreValue();
    n->deref(vl.xsink);
    n->deref(vl.xsink);
    assert(n->is_unique());
    if (!rw.descended) {
        rw.member_slot = rw.slot;
        rw.viv_mark = vivified.size();
        rw.descended = true;
    }
    rw.descend_pending = true;
    // the step works on the container in its slot
    qv = rw.slot;
    return true;
}

int LValueHelper::bindDescendedRegisteredWrite(int rc, AbstractQoreNode* con, const char* key, size_t index) {
    assert(cold_flags & ColdRegisteredWrite);
    RegisteredMemberWrite& rw = *registered_write;
    assert(rw.descend_pending);
    // the step bound no element: nothing is written (see finishRegisteredWrite())
    if (rc || !qv || *vl.xsink) {
        return rc;
    }
    // an element held in another form of storage is not bound by the steps that move the transaction down
    assert(!val);
    try {
        rw.path.push_back(RegisteredMemberWrite::DescendedStep{con, key ? key : "", index});
    } catch (const std::bad_alloc&) {
        // the element is not written unchecked: the write fails, as for any failed allocation of a step
        clearPtr();
        vl.xsink->outOfMemory();
        return -1;
    }
    rw.slot = qv;
    rw.temp = qv->refSelf();
    rw.orig = qv->refSelf();
    rw.descend_pending = false;
    // the operation works on the copy of the element's value, as on that of a member
    qv = &rw.temp;
    return 0;
}

void LValueHelper::undescendRegisteredWrite(RegisteredMemberWrite& rw) {
    assert(rw.descended && !rw.descend_pending && !rw.path.empty());
    const size_t k = rw.path.size();
    AbstractQoreNode* last = rw.path[k - 1].con;
    qore_hash_private* last_hash = last->getType() == NT_HASH
        ? qore_hash_private::get(*static_cast<QoreHashNode*>(last))
        : nullptr;
    qore_list_private* last_list = last_hash ? nullptr : qore_list_private::get(*static_cast<QoreListNode*>(last));

    // room for every value released first, and then the copies: a failed allocation changes nothing
    size_t saves = 2;
    for (size_t i = rw.viv_mark, e = vivified.size(); i < e; ++i) {
        const VivifiedEntry& ve = vivified[i];
        if (ve.hash && ve.hash == last_hash) {
            ++saves;
        } else if (ve.list && ve.list == last_list) {
            saves += ve.list->length - ve.list_size;
        }
    }
    reserveTemp(saves);
    std::vector<AbstractQoreNode*> copies;
    copies.reserve(k);
    // the containers of the path are copied now: recorded before the copies that the operation made below them
    // (qore#9052)
    reserveOwnerCopy(rw.copies, k);
    // no other thread changes the containers through weak references while they are copied, and their commits are
    // counted as of the copies (qore#9670); nothing is released here
    QoreWeakReadGuard guard(true);
    // the value of the element before the write; its slot can be removed below
    const AbstractQoreNode* elem = rw.orig.hasNode() ? rw.orig.getInternalNode() : nullptr;
    try {
        for (const RegisteredMemberWrite::DescendedStep& step : rw.path) {
            AbstractQoreNode* c = step.con->getType() == NT_HASH
                ? static_cast<AbstractQoreNode*>(static_cast<QoreHashNode*>(step.con)->copy())
                : static_cast<AbstractQoreNode*>(static_cast<QoreListNode*>(step.con)->copy());
            copies.push_back(c);
        }
    } catch (...) {
        // the copies hold references to values that the member holds: their release runs no destructor
        for (AbstractQoreNode* c : copies) {
            c->deref(vl.xsink);
        }
        throw;
    }

    // each copy holds the copy of the next container of the path, and the last one the new value
    QoreValue* leaf = nullptr;
    for (size_t i = 0; i < k; ++i) {
        const RegisteredMemberWrite::DescendedStep& step = rw.path[i];
        // the copy of a pinned container is pinned, as the step's copy on write does (qore#7318)
        // and it stays in the registered graph, as it replaces the container there (qore#8936)
        qore_weak_target_pin_copy(step.con, copies[i], true);
        QoreValue* e;
        if (copies[i]->getType() == NT_HASH) {
            HashMember* m = qore_hash_private::get(*static_cast<QoreHashNode*>(copies[i]))->findMember(
                step.key.c_str());
            assert(m);
            e = &m->val;
        } else {
            qore_list_private* lp = qore_list_private::get(*static_cast<QoreListNode*>(copies[i]));
            assert(step.index < lp->length);
            e = &lp->entry[step.index];
        }
        if (i + 1 < k) {
            assert(e->getInternalNode() == rw.path[i + 1].con);
            // the reference of the copy: the member still holds the container
            rw.path[i + 1].con->deref(vl.xsink);
            *e = QoreValue(copies[i + 1]);
        } else {
            assert(e->rawBits() == rw.slot->rawBits());
            // the reference of the copy to the value that the element holds in the member
            QoreValue old = *e;
            *e = rw.temp;
            rw.temp = QoreValue();
            saveReplaced(old);
            leaf = e;
        }
    }

    // the entry that the last step created is removed from the member, and the copy holds it: the entry is the copy's
    // from now on, as is the container that the operation created in the new value
    for (size_t i = rw.viv_mark, e = vivified.size(); i < e; ++i) {
        VivifiedEntry& ve = vivified[i];
        if (ve.hash && ve.hash == last_hash) {
            bool exists;
            QoreValue v = ve.hash->takeKeyValueIntern(ve.key.c_str(), exists);
            saveReplaced(v);
            ve.hash = qore_hash_private::get(*static_cast<QoreHashNode*>(copies[k - 1]));
        } else if (ve.list && ve.list == last_list) {
            for (size_t j = ve.list->length; j > ve.list_size; --j) {
                QoreValue v = ve.list->takeExists(j - 1);
                saveReplaced(v);
            }
            ve.list->resize(ve.list_size);
            ve.list = qore_list_private::get(*static_cast<QoreListNode*>(copies[k - 1]));
        } else if (ve.slot_qv == &rw.temp) {
            ve.slot_qv = leaf;
        }
    }

    // the object counts of the path are written to the copies, which the member takes
    for (ObjCountRec& r : ocvec) {
        for (size_t i = 0; i < k; ++i) {
            if (r.con == rw.path[i].con) {
                r.con = copies[i];
                break;
            }
        }
    }

    // the transaction is the member's again: its copy holds the change
    if (qv == &rw.temp) {
        qv = leaf;
    }
    saveReplaced(rw.orig);
    {
        // only the member held each of them (see descendRegisteredWriteIntern()); no allocation: reserved above
        std::vector<OwnerCopies::Entry>& l = rw.copies->list;
        // the copy of the last container referenced the value of the element, which is kept until the locks are
        // released (saveReplaced() above)
        if (!l.empty() && elem && l[0].orig == elem) {
            ++l[0].refs;
        }
        for (size_t i = 0; i < k; ++i) {
            AbstractQoreNode* con = rw.path[i].con;
            con->ref();
            l.insert(l.begin() + i, OwnerCopies::Entry{con, copies[i], weak_registered_commits(con), true});
            // the member or the container above, and the entry; the transaction holds the member's value too
            // (rw.orig, below)
            l[i].refs = i ? 2 : 3;
        }
    }
    rw.slot = rw.member_slot;
    rw.orig = rw.slot->refSelf();
    rw.temp = QoreValue(copies[0]);
    rw.path.clear();
    rw.descended = false;
    rw.undescended = true;
}

void LValueHelper::removeRefusedRegisteredEntries(RegisteredMemberWrite& rw) {
    if (rw.undescended) {
        // the copy of the member, which is released, holds them all
        vivified.resize(rw.viv_mark);
        return;
    }
    assert(!rw.path.empty());
    AbstractQoreNode* last = rw.path.back().con;
    qore_hash_private* last_hash = last->getType() == NT_HASH
        ? qore_hash_private::get(*static_cast<QoreHashNode*>(last))
        : nullptr;
    qore_list_private* last_list = last_hash ? nullptr : qore_list_private::get(*static_cast<QoreListNode*>(last));
    // the entries of the new value first (no allocation), so that only those of the member are left if the removal
    // of one of them fails; finishVivified() removes those again then
    vivified.erase(std::remove_if(vivified.begin() + rw.viv_mark, vivified.end(), [=](const VivifiedEntry& ve) {
        return !((last_hash && ve.hash == last_hash) || (last_list && ve.list == last_list));
    }), vivified.end());
    rollbackVivificationTo(rw.viv_mark);
}

void LValueHelper::finishRegisteredWrite() {
    RegisteredMemberWrite& rw = *registered_write;
    // not bound to the member: nothing was written to it (a write through the member's write gate or accessors is
    // checked when it is written back, see checkRegisteredGateWrite())
    if (!rw.slot) {
        return;
    }
    // the path went on from the member to another object, whose member was written (the member of the registered
    // object holds the same object as before): the write is dropped, and the other object's own rule applied to it;
    // also when a step that moved the transaction down the path bound no element (nothing was written, qore#9408)
    if (robj != static_cast<RObject*>(rw.obj) || rw.descend_pending) {
        dropRegisteredWriteIntern();
        return;
    }
#ifdef DEBUG
    // a write whose element was removed was dropped above
    assert(!rw.entries_removed);
#endif
    // trusted (governed) code: the new value is committed only if it is plain data or registered objects and drops
    // no object or code that the member held; a change that the operation itself refused (an exception) keeps what it
    // changed before, as an lvalue does, if that passes the check.  Code that no sandbox governs: the whole graph of
    // the new value is marked first (markRegisteredWrite()), and the change is made only if it can be marked in full
    // (fails closed; the objects that the walk marked stay marked)
    // this runs in the destructor: an allocation failure refuses the change (fails closed) and raises no C++ exception
    std::string desc;
    std::optional<QoreWeakReadGuard> commit_guard;
    bool ok;
    try {
        if (rw.governed) {
            // an object whose contents are still to be read is not read for the change, which is checked with its
            // lock held (qore#8153).  The limits are not checked again if the operation raised an exception already
            // (a pending cancellation would be raised twice)
            ExceptionSink* check_xsink = *vl.xsink ? nullptr : vl.xsink;
            int rc = holdWeakTargets([&](QoreWeakTargetHolder& held) {
                return rw.check(*rw.slot, rw.temp, held, desc, check_xsink);
            });
            ok = !rc;
            // -2: a limit of the caller's sandbox or a cancellation stopped the check (raised)
            if (rc == -2) {
                rw.governed_raised = true;
            }
        } else {
            ok = !markRegisteredWrite(rw);
        }
        // a change through a weak reference to a list or a hash of the value that was made after the write copied it
        // would be lost (qore#9052)
        // The lock of these changes is held from here until the member holds the new value, so that none is made
        // between the test and the store (qore#9670); nothing is released meanwhile
        if (ok && rw.copies) {
            commit_guard.emplace(true);
        }
        if (ok && ownerCopiesChanged(rw.copies)) {
            commit_guard.reset();
            ok = false;
            rw.governed_raised = true;
            vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot change member '%s' of an object of class "
                "'%s': the change was not made: changed meanwhile: a list or a hash of the member's value was changed "
                "through a weak reference after the change was computed from the contents that it had before; writers "
                "of the same member of a registered object must be serialized", rw.member.c_str(),
                rw.obj->theclass->getName());
        }
    } catch (...) {
        commit_guard.reset();
        ok = false;
        qore_raise_allocation_failure(vl.xsink, "the check of a value for an assignment");
        rw.governed_raised = true;
    }
    if (ok) {
        // not if the write left the value as it is (a weak reference taken to it)
        if (rw.slot->rawBits() != rw.temp.rawBits()) {
            noteOwnerCommit(rw.copies, *rw.slot);
        }
        rw.committed = true;
        QoreValue old = *rw.slot;
        *rw.slot = rw.temp;
        rw.temp = QoreValue();
        // the lvalue's own storage is now the member
        if (qv == &rw.temp) {
            qv = rw.slot;
        }
        // a container that the operation created in the new value of an element is in the element now, where it is
        // removed if the write was rejected (the entries are removed after the commit when the transaction was moved
        // down, see ~LValueHelper(), qore#9408)
        if (rw.descended) {
            for (size_t i = rw.viv_mark, e = vivified.size(); i < e; ++i) {
                if (vivified[i].slot_qv == &rw.temp) {
                    vivified[i].slot_qv = rw.slot;
                }
            }
        }
        // the value replaced is released after the scan, as any value that a write replaced
        saveReplaced(old);
        return;
    }
    // refused: the member keeps its value, and the copy, with what the operation changed in it, is released after
    // the lvalue's locks; the object counts and the scan of the object are those of the unchanged member
    // (the exception of a change of code that no sandbox governs was raised by markRegisteredWrite())
    if (rw.governed && !rw.governed_raised) {
        try {
            rw.raise("change", desc.c_str(), vl.xsink);
        } catch (...) {
            qore_raise_allocation_failure(vl.xsink, "the check of a value for an assignment");
        }
    }
    qv = nullptr;
    val = nullptr;
    ocvec.clear();
    robj = nullptr;
    rw.slot = nullptr;
    // the entries that the write created in the member are removed, and those in the new value are released with it
    // (qore#9408)
    if (rw.descended || rw.undescended) {
        try {
            removeRefusedRegisteredEntries(rw);
        } catch (...) {
            vl.xsink->outOfMemory();
        }
    }
    saveReplaced(rw.temp);
    rw.temp = QoreValue();
}

int LValueHelper::markRegisteredWrite(RegisteredMemberWrite& rw) {
    std::string what = "change member '" + rw.member + "' of";
    if (!rw.walk) {
        rw.walk = qore_registered_mark_walk_new(false, false, what.c_str(), rw.obj->theclass->getName(), true);
        rw.walk->addValue(rw.temp);
        // a weak reference to a list or a hash that another member of the registered object holds (qore#6948)
        rw.walk->acceptWeakTargetsOfLockedObject(rw.member);
    }
    QoreRegisteredWaitBound bound;
    for (;;) {
        // and one that the member's value held before the change (qore#9599); the value is another one if the member
        // was changed while the thread waited
        rw.walk->acceptWeakTargetsOfOriginal(rw.orig, false);
        // the thread holds the object's lock: the walk takes no lock that another thread holds
        int rc = rw.walk->run(rw.obj, true);
        if (!rc) {
            return 0;
        }
        if (rc < 0) {
            qore_registered_raise_mark_error(rw.walk->failure(), what.c_str(), rw.obj->theclass->getName(),
                vl.xsink);
            return -1;
        }
        // another thread holds a lock of the value that the walk reads (of an object, or of a variable that a closure
        // captured): the object's lock is released while the thread waits for it, so that no thread waits for a lock
        // while it holds an object's lock, and taken again (qore#7882)
        QoreRegisteredMarkFailure fail;
        try {
            fail.class_name = rw.walk->blockedDesc();
        } catch (...) {
        }
        QoreVarRWLock* l = qore_auto_vlock_ops(&vl).getRWL();
        if (l != static_cast<QoreVarRWLock*>(&rw.obj->rml)) {
            // the lvalue holds another lock, which it cannot release here (busy).  Believed unreachable: the lvalue
            // paths hand the lock of the container or object that a path leaves over before they take the lock of the
            // next object (qore_object_lock_handoff_helper), so that the lvalue of a member of an object holds only
            // that object's lock; this was checked for the members of objects reached through global and local
            // variables, hash and list elements, other objects, references, closure-captured variables, and with
            // push and += (AST, IR, JIT).  Fails closed in a release build
            assert(false);
            fail.reason = QRMR_BUSY;
            qore_registered_raise_mark_error(fail, what.c_str(), rw.obj->theclass->getName(), vl.xsink);
            return -1;
        }
        // the waits are bounded, so that threads that keep locking the value cannot keep the write from ending
        // (qore#9346)
        if (!bound.mayWait(*rw.walk)) {
            fail.reason = QRMR_WAIT_TIMEOUT;
            qore_registered_raise_mark_error(fail, what.c_str(), rw.obj->theclass->getName(), vl.xsink);
            return -1;
        }
        // the change made to the member in place is made to a copy of the member instead, so that no other thread sees
        // it before it is made (qore#9408)
        if (rw.descended) {
            undescendRegisteredWrite(rw);
        }
        // the object stays referenced while its lock is released; the reference is released with no lock of the lvalue
        // held
        rw.holdObject();
        leaveWeakWriteForWait();
        l->unlock();
        rw.walk->waitBlocked();
#ifdef DEBUG
        // a test runs code here, with the object's lock released (another thread writing the object)
        {
            ExceptionSink hxs;
            qore_dbg_run_registered_write_wait_hook(&hxs);
            hxs.clear();
        }
#endif
        qore_var_rwlock_ops(l).wrlock();
        // the thread waited with the object's lock released between the note of a watched write and the store: code
        // that it ran meanwhile can have compared the watches before the store (qore#5565).  Today only the hook of a
        // test runs code here (waitBlocked() releases no last reference), and the walk itself runs none (run() with
        // no_wait releases no value before the store); the note is made again in every build, as it is idempotent
        rw.obj->noteWatchedWriteAfterWalk();
        if (rw.obj->status == OS_DELETED) {
            qore_raise_deleted_object_for(vl.xsink, rw.obj->obj,
                "write attempted to member \"%s\" in an already-deleted object",
                rw.member.c_str());
            return -1;
        }
        if (rw.obj->registeredSlotHolds(rw.member.c_str(), rw.slot, rw.orig)) {
            continue;
        }
        // the member was changed meanwhile: a plain assignment of the member, whose new value does not depend on the
        // value that it held, is made whatever it holds now; a change computed from the value that it held is refused
        // (changed meanwhile), as it is not computed again
        if (assignment_only && qv == &rw.temp) {
            bool no_memory;
            QoreValue* slot = rw.obj->registeredSlotRebind(rw.member.c_str(), rw.slot_hash, no_memory);
            if (no_memory) {
                fail.reason = QRMR_OUT_OF_MEMORY;
                qore_registered_raise_mark_error(fail, what.c_str(), rw.obj->theclass->getName(), vl.xsink);
                return -1;
            }
            if (slot) {
                rw.slot = slot;
                // the member's value that the assignment replaces now
                before = needs_scan(*slot);
                // the value compared on the next wait; the one compared before is released after the lvalue's locks,
                // as any value that a write replaced, as its release can run a destructor (it can be the last
                // reference to a value that another thread stored and replaced meanwhile)
                // the entry first, so that an allocation failure leaves the value referenced in orig
                tvec.reserve(tvec.size() + 1);
                saveReplaced(rw.orig);
                rw.orig = slot->refSelf();
                continue;
            }
        }
        fail.reason = QRMR_CHANGED;
        qore_registered_raise_mark_error(fail, what.c_str(), rw.obj->theclass->getName(), vl.xsink);
        return -1;
    }
}

LValueHelper::RegisteredCellWrite::RegisteredCellWrite(ClosureVarValue* cell, bool governed)
        : cell(cell), governed(governed) {
    cell->ref();
}

LValueHelper::RegisteredCellWrite::~RegisteredCellWrite() {
    delete copies;
    // released with no lock held in releaseRegisteredCellWrite(); here only if the write ends otherwise
    for (QoreValue& t : weak_targets) {
        ExceptionSink txs;
        t.discard(&txs);
        txs.clear();
    }
    if (walk) {
        ExceptionSink xs;
        walk->release(&xs);
        delete walk;
        xs.clear();
    }
    // a dropped write that releaseRegisteredCellWrite() did not take (qore#9043)
    delete dropped;
    ExceptionSink xs;
    cell->deref(&xs);
    xs.clear();
}

namespace {
//! sets the variable whose write the thread walks the new value of (ClosureVarValue::writeWalkCell(); qore#7937)
struct CellWriteWalkScope {
    const ClosureVarValue* prev;

    explicit CellWriteWalkScope(const ClosureVarValue* cell) : prev(ClosureVarValue::writeWalkCell()) {
        ClosureVarValue::writeWalkCell() = cell;
    }

    ~CellWriteWalkScope() {
        ClosureVarValue::writeWalkCell() = prev;
    }
};

//! raises the exception of a refused write of a variable that a registered closure captured (qore#7937) or that a
//! registered value holds a reference to (qore#9043)
void qore_raise_registered_cell_error(ExceptionSink* xsink, const char* name, const char* desc_in) noexcept {
    try {
        // the description of a change that drops what a member held is worded for a variable here
        std::string desc_str;
        if (desc_in) {
            desc_str = desc_in;
            // a constant array, not a std::string: no destructible function-local static (qore#8450)
            static constexpr char member_held[] = "the member held";
            constexpr size_t member_held_len = sizeof(member_held) - 1;
            size_t pos = desc_str.find(member_held, 0, member_held_len);
            if (pos != std::string::npos) {
                desc_str.replace(pos, member_held_len, "the variable held");
            }
        }
        const char* desc = desc_in ? desc_str.c_str() : nullptr;
        if (desc && *desc) {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot change the "
                "variable '%s', which a process-wide registration reaches (a registered closure captured it, or a "
                "registered value holds a reference to it): the change was not made because it would store %s; a "
                "process-wide registration is shared by the code of every Program in the process", name, desc);
        } else {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot change the "
                "variable '%s', which a process-wide registration reaches (a registered closure captured it, or a "
                "registered value holds a reference to it): the change was not made; a process-wide registration is "
                "shared by the code of every Program in the process", name);
        }
    } catch (...) {
        xsink->outOfMemory();
    }
}
}

//! checks the removal of the value that a variable captured by a registered closure holds (qore#7937)
/** the variable's lock is held; the value is checked against NOTHING, as the removal of a member of a registered
    object is (qore_object_private::checkRegisteredMemberRemoval()): code that no sandbox governs drops nothing that
    it could not drop before, code under an isolation domain changes no registered variable, and trusted (governed)
    code removes plain data only

    @return true if the value may be removed, false if the removal was refused (raised in \a xsink)
*/
static bool qore_registered_cell_removal_allowed(const char* id, QoreValue cur, ExceptionSink* xsink) {
    int decision = qore_registered_caller_decision();
    if (!decision) {
        return true;
    }
    if (decision < 0) {
        qore_raise_registered_cell_error(xsink, id, nullptr);
        return false;
    }
    std::string desc;
    int rc;
    try {
        QoreValue nv;
        rc = qore_registered_changes_check(&cur, &nv, 1, &desc, xsink);
    } catch (...) {
        // fails closed
        xsink->outOfMemory();
        return false;
    }
    if (rc) {
        // -2: a limit of the caller's sandbox or a cancellation stopped the check, and raised
        if (rc != -2) {
            qore_raise_registered_cell_error(xsink, id, desc.c_str());
        }
        return false;
    }
    return true;
}

int LValueHelper::setRegisteredCellWrite(ClosureVarValue* cell, QoreLValueGeneric& cv, const QoreTypeInfo* ti) {
    // the lock of the variable is held (a registered variable is never frame-exclusive): the decision is made with it,
    // as the flag was set before the walk of the registration read the value (qore#7937)
    int decision = qore_registered_caller_decision();
    if (decision < 0) {
        qore_raise_registered_cell_error(vl.xsink, cell->id, nullptr);
        return -1;
    }
    // a weak reference to a value is not plain data and its target is not the variable's value: trusted (governed)
    // code is refused (fails closed).  Code that no sandbox governs writes it like any other value: the new value is
    // what its walk marks, and a write through a weak reference to a list or hash changes the container that it
    // designates, which the walk reads then
    qore_type_t t = cv.getType();
    if (decision == 1 && (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST)) {
        qore_raise_registered_cell_error(vl.xsink, cell->id, "a weak reference");
        return -1;
    }
    try {
        std::unique_ptr<RegisteredCellWrite> rw(new RegisteredCellWrite(cell, decision == 1));
        // referenced: for a natively stored scalar that does not fit in a QoreValue, a new node (qore#9804)
        rw->orig = cv.getReferencedValue();
        // the lvalue changes a copy; the reference that the copy holds makes every container of the value that the
        // change reaches be copied before it is changed, so the variable is not changed until the copy is committed
        rw->temp = rw->orig.refSelf();
        rw->bound_robj = robj;
        // the path went through another registered variable to this one, by a reference that its value held: the
        // write of that variable is dropped, as its value is not changed, and released with this one (qore#9043)
        if (cold_flags & ColdRegisteredCell) {
            rw->dropped = registered_cell;
        }
        registered_cell = rw.release();
        cold_flags |= ColdRegisteredCell;
    } catch (...) {
        vl.xsink->outOfMemory();
        return -1;
    }
    setValue(registered_cell->temp, ti);
    return 0;
}

void LValueHelper::finishRegisteredCellWrite() {
    RegisteredCellWrite& rw = *registered_cell;
    // the path went on to another object (the variable holds the same object as before): the write is dropped, and the
    // other object's own rule applies to it; not the object of the path before the variable (the holder of a
    // reference to the variable, a closure-bound variable or an object member, which the path set before it reached
    // the variable: the write is the variable's own, qore#9043)
    if (robj && robj != static_cast<RObject*>(rw.cell) && robj != rw.bound_robj) {
        return;
    }
    // trusted (governed) code: the new value is committed only if it is plain data or registered objects and drops no
    // object or code that the variable held.  Code that no sandbox governs: the whole graph of the new value is marked
    // first, and the change is made only if it can be marked in full (fails closed).  This runs in the destructor: an
    // allocation failure refuses the change and raises no C++ exception
    std::string desc;
    std::optional<QoreWeakReadGuard> commit_guard;
    bool ok;
    try {
        if (rw.governed && rw.raised) {
            // refused before anything was written (a weak container reference in the value)
            ok = false;
        } else if (rw.governed) {
            int rc = qore_registered_changes_check(&rw.orig, &rw.temp, 1, &desc, *vl.xsink ? nullptr : vl.xsink);
            ok = !rc;
            // -2: a limit of the caller's sandbox or a cancellation stopped the check (raised)
            if (rc == -2) {
                rw.raised = true;
            }
        } else {
            ok = !markRegisteredCellWrite(rw);
        }
        // as for a member (qore#9052, qore#9670)
        if (ok && rw.copies) {
            commit_guard.emplace(true);
        }
        if (ok && ownerCopiesChanged(rw.copies)) {
            commit_guard.reset();
            ok = false;
            rw.raised = true;
            vl.xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot change the variable '%s' that a closure "
                "registered process-wide captured: the change was not made: changed meanwhile: a list or a hash of the "
                "variable's value was changed through a weak reference after the change was computed from the contents "
                "that it had before; writers of the same registered variable must be serialized", rw.cell->id);
        }
    } catch (...) {
        commit_guard.reset();
        ok = false;
        if (!rw.governed) {
            vl.xsink->outOfMemory();
        }
    }
    if (ok) {
        if (rw.cell->val.getValue().rawBits() != rw.temp.rawBits()) {
            noteOwnerCommit(rw.copies, rw.cell->val.getValue());
        }
        rw.committed = true;
        QoreValue nv = rw.temp;
        rw.temp = QoreValue();
        if (nv.isNothing() && rw.cell->val.fixed_type) {
            // remove or delete of a variable of a fixed scalar type (int, float or bool): the variable is left with no
            // value, as without the registered cell; assign() would store 0, 0.0 or False (qore#7937).  The value
            // removed is a scalar, but one that does not fit in a QoreValue is returned in a new node, which is
            // released here: nothing else has it (qore#9804)
            const valtype_t type = rw.cell->val.type;
            assert(type == QV_Int || type == QV_Float || type == QV_Bool);
            bool was_static_assignment = false;
            QoreValue removed = rw.cell->val.remove(was_static_assignment);
            if (type == QV_Int || type == QV_Float) {
                removed.discard(nullptr);
            }
        } else if (AbstractQoreNode* old = rw.cell->val.assign(nv)) {
            // the value replaced is released after the scan, as any value that a write replaced
            tvec.push_back(old);
        }
        // the lvalue's own storage is now the variable; an element of its value stays bound, as for a member, so that
        // the change of its scan state is written to the container that holds it (see ~LValueHelper())
        if (qv == &rw.temp) {
            qv = nullptr;
            val = &rw.cell->val;
        }
        return;
    }
    // refused: the variable keeps its value, and the copy, with what the operation changed in it, is released after
    // the lvalue's locks
    if (rw.governed && !rw.raised) {
        qore_raise_registered_cell_error(vl.xsink, rw.cell->id, desc.c_str());
    }
    qv = nullptr;
    val = nullptr;
    robj = nullptr;
    saveReplaced(rw.temp);
    rw.temp = QoreValue();
}

//! Returns true if the variable, whose lock the caller holds, still holds \a value, which was read from it
/** A natively stored scalar that does not fit in a QoreValue is returned in a new node each time, so its value is
    compared, not its address (qore#9804).  A node is only borrowed: releasing a reference to an object, also when it is
    not the last one, can scan its recursive set, which waits for the locks of other threads
*/
static bool qore_registered_cell_holds(const QoreLValueGeneric& val, const QoreValue& value) {
    if (val.assigned && val.type == QV_Int) {
        // an enum value has the type of its base value, but is another value
        return value.getType() == NT_INT && !value.isEnum() && value.getAsBigInt() == val.v.i;
    }
    if (val.assigned && val.type == QV_Float) {
        return value.getType() == NT_FLOAT && !value.isEnum()
            && std::bit_cast<uint64_t>(value.getAsFloat()) == std::bit_cast<uint64_t>(val.v.f);
    }
    return val.getValue().rawBits() == value.rawBits();
}

int LValueHelper::markRegisteredCellWrite(RegisteredCellWrite& rw) {
    std::string what = std::string("change the variable '") + rw.cell->id + "' that a closure registered "
        "process-wide captured";
    if (!rw.walk) {
        rw.walk = qore_registered_mark_walk_new(false, false, what.c_str(), nullptr, true);
        rw.walk->addValue(rw.temp);
        // a weak reference that the variable's value held before the change can designate what the rest of the
        // registered value holds, such as another variable that a closure captured (qore#9599)
        rw.walk->acceptWeakTargetsOfOriginal(rw.orig, false);
        // the walk does not follow a weak reference to a list or hash: the containers that the write changed through
        // such references are walked as values of their own
        for (const QoreValue& t : rw.weak_targets) {
            rw.walk->addValue(t);
        }
    }
    QoreRegisteredWaitBound bound;
    for (;;) {
        int rc;
        {
            // the thread holds the variable's lock: the walk takes no lock that another thread holds, and does not
            // read the value of the variable (it reads the new value)
            CellWriteWalkScope scope(rw.cell);
            rc = rw.walk->run(nullptr, true);
        }
        if (!rc) {
            return 0;
        }
        if (rc < 0) {
            qore_registered_raise_mark_error(rw.walk->failure(), what.c_str(), nullptr, vl.xsink);
            return -1;
        }
        // another thread holds a lock of the value that the walk reads: the variable's lock is released while the
        // thread waits for it, so that no thread waits for a lock while it holds the variable's, and taken again
        QoreRegisteredMarkFailure fail;
        try {
            fail.class_name = rw.walk->blockedDesc();
        } catch (...) {
        }
        QoreVarRWLock* l = qore_auto_vlock_ops(&vl).getRWL();
        if (l != static_cast<QoreVarRWLock*>(&rw.cell->rml)) {
            // the lvalue holds another lock, which it cannot release here (busy); fails closed
            fail.reason = QRMR_BUSY;
            qore_registered_raise_mark_error(fail, what.c_str(), nullptr, vl.xsink);
            return -1;
        }
        // the waits are bounded (qore#9346)
        if (!bound.mayWait(*rw.walk)) {
            fail.reason = QRMR_WAIT_TIMEOUT;
            qore_registered_raise_mark_error(fail, what.c_str(), nullptr, vl.xsink);
            return -1;
        }
        // the variable stays referenced by the write while its lock is released; the lock of the changes through weak
        // references first: no thread waits while it holds that one (lockWeakWrite())
        leaveWeakWriteForWait();
        l->unlock();
        rw.walk->waitBlocked();
#ifdef DEBUG
        // a test runs code here, with the variable's lock released (another thread writing the variable)
        {
            ExceptionSink hxs;
            qore_dbg_run_registered_write_wait_hook(&hxs);
            hxs.clear();
        }
#endif
        qore_var_rwlock_ops(l).wrlock();
        // the value is the one that the copy was made from: the walk goes on; otherwise another thread changed the
        // variable meanwhile, and the change, computed from the value that it held, is refused
        if (qore_registered_cell_holds(rw.cell->val, rw.orig)) {
            continue;
        }
        fail.reason = QRMR_CHANGED;
        qore_registered_raise_mark_error(fail, what.c_str(), nullptr, vl.xsink);
        return -1;
    }
}

void LValueHelper::releaseRegisteredCellWrite() {
    assert(registered_cell);
    // released however this ends, with no lock of the lvalue held: the values that the walk kept, the copy and the
    // variable's value when the lvalue was bound (qore#7937), also for the writes of the variables that the path went
    // through before by a reference, which were dropped (qore#9043)
    std::unique_ptr<RegisteredCellWrite> rw(registered_cell);
    registered_cell = nullptr;
    cold_flags &= ~ColdRegisteredCell;
    while (rw) {
        if (rw->walk) {
            rw->walk->release(vl.xsink);
            delete rw->walk;
            rw->walk = nullptr;
        }
        rw->temp.discard(vl.xsink);
        rw->temp = QoreValue();
        rw->orig.discard(vl.xsink);
        rw->orig = QoreValue();
        for (QoreValue& t : rw->weak_targets) {
            t.discard(vl.xsink);
        }
        rw->weak_targets.clear();
        std::unique_ptr<RegisteredCellWrite> next(rw->dropped);
        rw->dropped = nullptr;
        rw = std::move(next);
    }
}

bool LValueHelper::checkRegisteredGateWrite() {
    RegisteredMemberWrite& rw = *registered_write;
    if (rw.slot || rw.obj != qore_object_private::get(**member_lvalue->object)) {
        return false;
    }
    // code that no sandbox governs: the setter marks what it stores (see ~LValueHelper())
    if (!rw.governed) {
        return false;
    }
    // this runs in the destructor: an allocation failure refuses the change (fails closed) and raises no C++ exception
    try {
        // an object whose contents are still to be read is not read for the change (qore#8153)
        std::string desc;
        // rw.temp holds the value that the getter gave when the lvalue was bound (see setMemberWriteGateLValue())
        QoreValue nv = *member_lvalue->value;
        int rc = holdWeakTargets([&](QoreWeakTargetHolder& held) {
            return rw.check(rw.temp, nv, held, desc, vl.xsink);
        });
        if (!rc) {
            return false;
        }
        // -2: a limit of the caller's sandbox or a cancellation stopped the check (raised)
        if (rc == -2) {
            return true;
        }
        rw.raise("change", desc.c_str(), vl.xsink);
    } catch (...) {
        qore_raise_allocation_failure(vl.xsink, "the check of a value for an assignment");
    }
    return true;
}

void LValueHelper::setObjectContext(qore_object_private* obj) {
    // a reference that named the object does not name a container of the path
    ref_list_type = nullptr;
    ref_decl_type = nullptr;
    if (isMemberWriteGateLValue()) {
        return;
    }
    robj = obj;
    ocvec.push_back(ObjCountRec(obj->obj));
}

const lvalue_ref* LValueHelper::startReferenceLValue(const ReferenceNode* ref) {
    // each reference in a chain of references is resolved by a recursion here, so the stack is checked for each one:
    // a recursion that passes on a reference makes the chain as long as the recursion is deep, and resolving it at
    // the deepest call overflowed the stack instead of raising STACK-LIMIT-EXCEEDED where the frames are large
    if (check_stack(vl.xsink)) {
        return nullptr;
    }
    if (holdsWeakWrite()) [[unlikely]] {
        // the path goes on from a reference that a container changed through a weak reference holds: the lvalue of the
        // reference has a lock of its own, which is not taken with the container's lock held (qore#9641)
        leaveWeakContainerForReference(ref);
    }
    // a reference that a member of a registered object holds (qore#7882)
    // (the path is still at the object: it has not gone on to another one)
    if ((cold_flags & ColdRegisteredWrite) && registered_write->slot
            && robj == static_cast<RObject*>(registered_write->obj) && leaveRegisteredWriteForReference())
            [[unlikely]] {
        return nullptr;
    }
    // the path starts anew at the lvalue of the reference: what is changed there is not behind an opaque reference that
    // the path to the reference crossed
    path_has_opaque_step = false;
    const lvalue_ref* r = lvalue_ref::get(ref);
    if (!lvid_set) {
        lvid_set = new lvid_set_t;
    }
    // issue 1617: the lvalue_id might already be present in the set in case there is
    // a reference to a reference, however it's safe to insert it multiple times;
    // the reference count for the lvalue_id object is handled elsewhere
    lvid_set->insert(r->lvalue_id);
    //printd(5, "LValueHelper::doLValue() this: %p ReferenceNode: %p r->vexp: %s ti: %s\n", this, ref,
    //    r->vexp.getFullTypeName(), QoreTypeInfo::getName(r->typeInfo));
    return r;
}

int LValueHelper::doLValue(const ReferenceNode* ref, bool for_remove) {
    const lvalue_ref* r = startReferenceLValue(ref);
    // the lvalue of a reference of a deleted Program is freed with it: the Program is kept until the lvalue has been
    // used
    if (!r || keepReferenceProgram(*r)) {
        return -1;
    }
    if (r->has_member_path) {
        ObjectSubstitutionHelper osh(r->self, r->cls_own_use_only ? r->getUseClass(runtime_get_class()) : r->cls);
        return doLValue(r->vexp, for_remove);
    }
    return doLValue(r->vexp, for_remove);
}

int LValueHelper::doEnteredReferenceLValue(const ReferenceNode* ref, bool for_remove) {
    const lvalue_ref* r = startReferenceLValue(ref);
    // the caller's RuntimeReferenceHelper entered the reference's Program, which the caller keeps until the lvalue
    // has been used (see adoptReferenceProgram())
    if (!r) {
        return -1;
    }
    return doLValue(r->vexp, for_remove);
}

int LValueHelper::doLValue(const ReferenceNode* ref, RuntimeConfig& rc, bool for_remove) {
    const lvalue_ref* r = startReferenceLValue(ref);
    // see doLValue(const ReferenceNode*, bool)
    if (!r || keepReferenceProgram(*r)) {
        return -1;
    }
    if (r->has_member_path) {
        ObjectSubstitutionHelper osh(r->self, r->cls_own_use_only
            ? r->getUseClass(rc.getClass() ? rc.getClass() : runtime_get_class()) : r->cls);
        return doLValue(r->vexp, rc, for_remove);
    }
    return doLValue(r->vexp, rc, for_remove);
}

int LValueHelper::doLValue(const QoreValue& n, bool for_remove) {
    // a path that goes on from a reference in a container changed through a weak reference has left the container
    assert(!holdsWeakWrite());
    // if we are already locked, then save the value and unlock before processing
    if (vl) {
        // room for the save first: the reference is taken for it (qore#8081)
        reserveTemp();
        saveTemp(n.refSelf());
        vl.del();
    }
    qore_type_t ntype = n.getType();
    // the root of the lvalue is resolved and locked after the keys and indices of its path have been evaluated,
    // unless the root hook stops the resolution
    if (ntype != NT_OPERATOR && runRootHook()) {
        clearPtr();
        return -1;
    }
    //printd(5, "LValueHelper::doLValue() n: %s (%d)\n", n.getFullTypeName(), n.getType());
    if (ntype == NT_VARREF) {
        const VarRefNode* v = n.get<const VarRefNode>();

        //printd(5, "LValueHelper::doLValue() this: %p vref: %s (%p) vtype: %d ti: %s\n", this, v->getName(), v,
        //    v->getType(), QoreTypeInfo::getName(v->getTypeInfo()));
        if (v->getLValue(*this, for_remove)) {
            // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
            clearPtr();
            return -1;
        }
    } else if (ntype == NT_SELF_VARREF) {
        const SelfVarrefNode* v = n.get<const SelfVarrefNode>();
        // note that getStackObject() is guaranteed to return a value here (self varref is only valid in a method)
        QoreObject* obj = runtime_get_stack_object();
        assert(obj);

        // clear ocvec when we get to an object
        clearPathContainers();
        clearPtr();

        // a member of self (see qore_object_private::getSelfLValue())
        // getSelfLValue() sets the object context, as getLValue() does: the object is on the path once (qore#7348)
        if (qore_object_private::getSelfLValue(*obj, v->str, *this, runtime_get_class(), for_remove, vl.xsink)) {
            // here the object has already been cleared above
            return -1;
        }
    } else if (ntype == NT_CLASS_VARREF) {
        const AbstractQoreNode* node = n.getInternalNode();
        const StaticClassVarRefNode* static_var = qore_exact_node_cast<StaticClassVarRefNode>(node);
        const DeferredStaticClassMemberRefNode* deferred_static =
            static_var ? nullptr : qore_exact_node_cast<DeferredStaticClassMemberRefNode>(node);
        if (!static_var && !deferred_static) {
            vl.xsink->raiseException("REFERENCE-ERROR", "invalid static class variable reference node");
            clearPtr();
            return -1;
        }
        int rc = static_var ? static_var->getLValue(*this) : deferred_static->getLValue(*this);
        if (rc) {
            assert(*vl.xsink);
            clearPtr();
            return -1;
        }
    } else if (ntype == NT_REFERENCE) {
        if (doLValue(n.get<const ReferenceNode>(), for_remove)) {
            // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
            clearPtr();
            return -1;
        }
    } else if (ntype != NT_OPERATOR) {
        if (doBackgroundRootLValue(n)) {
            return -1;
        }
    } else {
        // resolving an element or member can change the variable that holds it (see read_access)
        if (read_access == RA_VAR) {
            read_access = RA_ELEMENT;
        }
        const QoreSquareBracketsOperatorNode* op =
            qore_exact_node_cast<QoreSquareBracketsOperatorNode>(n.getInternalNode());
        if (op) {
            // the keys and indices of the path are evaluated from the root out, before the path is resolved, at the
            // outermost step of a path that needs it (qore#5753)
            if (!path_keys && op->lvalue_path_keys.state.load(std::memory_order_acquire)) {
                if (doStepWithPathKeys(n, op->lvalue_path_keys, [&]() { return doListLValue(op, for_remove); })) {
                    return -1;
                }
            } else if (doListLValue(op, for_remove)) {
                // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
                clearPtr();
                return -1;
            }
        } else {
            const QoreCastOperatorNode* cast_op = qore_get_cast_operator_node(n.getInternalNode());
            if (cast_op) {
                if (doLValue(cast_op->getExp(), for_remove)) {
                    clearPtr();
                    return -1;
                }
                if (cast_op->checkValue(vl.xsink, getValue(), true)) {
                    clearPtr();
                    return -1;
                }
            } else {
                assert(dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode()));
                const QoreHashObjectDereferenceOperatorNode* hop =
                    n.get<const QoreHashObjectDereferenceOperatorNode>();
                // the keys and indices of the path are evaluated from the root out, before the path is resolved, at the
                // outermost step of a path that needs it (qore#5753)
                if (!path_keys && hop->lvalue_path_keys.state.load(std::memory_order_acquire)) {
                    if (doStepWithPathKeys(n, hop->lvalue_path_keys, [&]() { return doHashObjLValue(hop, for_remove); })) {
                        return -1;
                    }
                } else if (doHashObjLValue(hop, for_remove)) {
                    // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
                    clearPtr();
                    return -1;
                }
            }
        }
    }

#if 0
    if (val) {
        printd(0, "LValueHelper::doLValue() val: %s %d\n", val->getTypeName(), val->getType());
    } else if (qv) {
        printd(0, "LValueHelper::doLValue() qv: %s %d\n", qv->getTypeName(), qv->getType());
    }
#endif
    assert(!*vl.xsink);

    const ReferenceNode* ref = getReference();
    //printd(5, "LValueHelper::doLValue() this: %p ref: %p\n", this, ref);
    if (ref) {
        if (val) {
            val = nullptr;
        } else if (qv) {
            qv = nullptr;
        }
        if (typeInfo) {
            typeInfo = nullptr;
        }
        return doLValue(ref, for_remove);
    }

    return 0;
}

int LValueHelper::doLValue(const QoreValue& n, RuntimeConfig& rc, bool for_remove) {
    // a path that goes on from a reference in a container changed through a weak reference has left the container
    assert(!holdsWeakWrite());
    // if we are already locked, then save the value and unlock before processing
    if (vl) {
        // room for the save first: the reference is taken for it (qore#8081)
        reserveTemp();
        saveTemp(n.refSelf());
        vl.del();
    }
    qore_type_t ntype = n.getType();
    // the root of the lvalue is resolved and locked after the keys and indices of its path have been evaluated,
    // unless the root hook stops the resolution
    if (ntype != NT_OPERATOR && runRootHook()) {
        clearPtr();
        return -1;
    }
    if (ntype == NT_VARREF) {
        const VarRefNode* v = n.get<const VarRefNode>();
        if (v->getLValue(*this, for_remove)) {
            // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
            clearPtr();
            return -1;
        }
    } else if (ntype == NT_SELF_VARREF) {
        const SelfVarrefNode* v = n.get<const SelfVarrefNode>();
        // note that getStackObject() is guaranteed to return a value here (self varref is only valid in a method)
        QoreObject* obj = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
        assert(obj);

        // clear ocvec when we get to an object
        clearPathContainers();
        clearPtr();

        const qore_class_private* class_ctx = rc.getClass() ? rc.getClass() : runtime_get_class();
        // a member of self, also of a reference's: the object and class of the code that created it (see
        // qore_object_private::getSelfLValue())
        // getSelfLValue() sets the object context, as getLValue() does: the object is on the path once (qore#7348)
        if (qore_object_private::getSelfLValue(*obj, v->str, *this, class_ctx, for_remove, vl.xsink)) {
            // here the object has already been cleared above
            return -1;
        }
    } else if (ntype == NT_CLASS_VARREF) {
        const AbstractQoreNode* node = n.getInternalNode();
        const StaticClassVarRefNode* static_var = qore_exact_node_cast<StaticClassVarRefNode>(node);
        const DeferredStaticClassMemberRefNode* deferred_static =
            static_var ? nullptr : qore_exact_node_cast<DeferredStaticClassMemberRefNode>(node);
        if (!static_var && !deferred_static) {
            vl.xsink->raiseException("REFERENCE-ERROR", "invalid static class variable reference node");
            clearPtr();
            return -1;
        }
        int rc = static_var ? static_var->getLValue(*this) : deferred_static->getLValue(*this);
        if (rc) {
            assert(*vl.xsink);
            clearPtr();
            return -1;
        }
    } else if (ntype == NT_REFERENCE) {
        if (doLValue(n.get<const ReferenceNode>(), rc, for_remove)) {
            // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
            clearPtr();
            return -1;
        }
    } else if (ntype != NT_OPERATOR) {
        if (doBackgroundRootLValue(n)) {
            return -1;
        }
    } else {
        // resolving an element or member can change the variable that holds it (see read_access)
        if (read_access == RA_VAR) {
            read_access = RA_ELEMENT;
        }
        const QoreSquareBracketsOperatorNode* op =
            qore_exact_node_cast<QoreSquareBracketsOperatorNode>(n.getInternalNode());
        if (op) {
            // the keys and indices of the path are evaluated from the root out, before the path is resolved, at the
            // outermost step of a path that needs it (qore#5753)
            if (!path_keys && op->lvalue_path_keys.state.load(std::memory_order_acquire)) {
                if (doStepWithPathKeys(n, op->lvalue_path_keys, [&]() { return doListLValue(op, rc, for_remove); })) {
                    return -1;
                }
            } else if (doListLValue(op, rc, for_remove)) {
                // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
                clearPtr();
                return -1;
            }
        } else {
            const QoreCastOperatorNode* cast_op = qore_get_cast_operator_node(n.getInternalNode());
            if (cast_op) {
                if (doLValue(cast_op->getExp(), rc, for_remove)) {
                    clearPtr();
                    return -1;
                }
                if (cast_op->checkValue(vl.xsink, getValue(), true)) {
                    clearPtr();
                    return -1;
                }
            } else {
                assert(dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode()));
                const QoreHashObjectDereferenceOperatorNode* hop =
                    n.get<const QoreHashObjectDereferenceOperatorNode>();
                // the keys and indices of the path are evaluated from the root out, before the path is resolved, at the
                // outermost step of a path that needs it (qore#5753)
                if (!path_keys && hop->lvalue_path_keys.state.load(std::memory_order_acquire)) {
                    if (doStepWithPathKeys(n, hop->lvalue_path_keys, [&]() { return doHashObjLValue(hop, rc, for_remove); })) {
                        return -1;
                    }
                } else if (doHashObjLValue(hop, rc, for_remove)) {
                    // issue #2891 if the lvalue retrieval fails in a complex reference, make sure to clear the object
                    clearPtr();
                    return -1;
                }
            }
        }
    }

    assert(!*vl.xsink);

    const ReferenceNode* ref = getReference();
    if (ref) {
        if (val) {
            val = nullptr;
        } else if (qv) {
            qv = nullptr;
        }
        if (typeInfo) {
            typeInfo = nullptr;
        }
        return doLValue(ref, rc, for_remove);
    }

    return 0;
}

void LValueHelper::setAndLock(QoreVarRWLock& rwl) {
    qore_var_rwlock_ops(rwl).wrlock();
    qore_auto_vlock_ops(vl).set(&rwl);
}

void LValueHelper::set(QoreVarRWLock& rwl) {
    qore_auto_vlock_ops(vl).set(&rwl);
}

QoreValue LValueHelper::getReferencedValue() const {
    if (val)
        return val->getReferencedValue();
    return qv->refSelf();
}

/*
AbstractQoreNode* LValueHelper::getReferencedNodeValue() const {
    if (val)
        return val->getReferencedNodeValue();
    return qv->getReferencedValue();
}
*/

int64 LValueHelper::getAsBigInt() const {
    if (val) return val->getAsBigInt();
    return qv->getAsBigInt();
}

bool LValueHelper::getAsBool() const {
    if (val) return val->getAsBool();
    return qv->getAsBool();
}

double LValueHelper::getAsFloat() const {
    if (val) return val->getAsFloat();
    return qv->getAsFloat();
}

// documented in Variable.h
bool qore_weak_local_container_store(const LocalVar* lv, const AbstractQoreNode* container, const char* key,
        int64 index, const QoreValue& val, ExceptionSink* xsink, QoreValue* res) {
    LocalVarValue* lvv = thread_try_find_lvar(lv);
    if (!lvv) {
        return false;
    }
    switch (lvv->val.getType()) {
        case NT_WEAKREF_LIST:
            if (lvv->val.get<const WeakListReferenceNode>()->borrow() != container) {
                return false;
            }
            break;
        case NT_WEAKREF_HASH:
            if (lvv->val.get<const WeakHashReferenceNode>()->borrow() != container) {
                return false;
            }
            break;
        default:
            return false;
    }
    LVPathStep steps[2];
    steps[0].kind = LVPathStepKind::LocalVar;
    steps[0].ref_ptr = lv;
    if (key) {
        steps[1].kind = LVPathStepKind::HashKeyConst;
        steps[1].name = key;
    } else {
        steps[1].kind = LVPathStepKind::ListIndex;
        steps[1].index = index;
    }
    // navigatePath() follows a reference that an element holds, as the AST interpreter assigns it (qore#6661)
    // a store whose check records reference elements is made again after they have been bound: the lock of the changes
    // through weak references is held, with which no reference is bound (qore#9641)
    qore_store_with_bind_retry_lazy(xsink, false, [&val]() -> QoreValue { return val.refSelf(); },
        [&steps](LValueHelper& lvh) -> int {
            return lvh.navigatePath(steps, 2, false);
        },
        [res](LValueHelper& lvh, QoreValue stored) -> int {
            if (lvh.assign(stored, "<lvalue>")) {
                return -1;
            }
            if (res) {
                *res = lvh.getReferencedValue();
            }
            return 0;
        });
    return true;
}

//! reads the unique list or hash of a simple thread-local lvalue path with a strong reference (qore#7301)
static bool qore_try_read_unique_weak_path_intern(const LVPathStep* steps, size_t size, QoreValue& result) {
    if (size != 2 || steps[0].kind != LVPathStepKind::LocalVar || !steps[0].ref_ptr) {
        return false;
    }
    const auto* local = static_cast<const LocalVar*>(steps[0].ref_ptr);
    if (local->closureUse() || local->isReadOnly()) {
        return false;
    }
    LocalVarValue* slot = thread_try_find_lvar(local);
    if (!slot || slot->finalized || !slot->val.assigned || slot->val.static_assignment
            || slot->val.type != QV_Node) {
        return false;
    }
    // This root belongs to this thread. A reference, captured local, opaque value or shared
    // container needs the ordinary navigation and its locking or copy-on-write.
    QoreValue root = slot->val.getValue();
    if (!root.isPlainPointer()) {
        return false;
    }
    const LVPathStep& key = steps[1];
    QoreValue value;
    if (key.kind == LVPathStepKind::HashKeyConst) {
        if (root.getType() == NT_OBJECT) {
            return qore_object_private::get(*root.get<QoreObject>())->tryReadUniqueWeakMember(key.name, result);
        }
        if (root.getType() != NT_HASH || !root.get<const QoreHashNode>()->is_unique()) {
            return false;
        }
        value = root.get<const QoreHashNode>()->getKeyValue(key.name.c_str());
    } else if (key.kind == LVPathStepKind::ListIndex && root.getType() == NT_LIST
            && (key.slice_values.empty() || key.slice_values.front().getType() == NT_INT)
            && key.index >= 0 && root.get<const QoreListNode>()->is_unique()) {
        const auto* list = root.get<const QoreListNode>();
        if (static_cast<uint64_t>(key.index) >= list->size()) {
            return false;
        }
        value = list->retrieveEntry(key.index);
    } else {
        return false;
    }
    return qore_try_ref_unique_container(value, result);
}

bool qore_try_read_unique_weak_path(const LVPathStep* steps, size_t size, QoreValue& result,
        ExceptionSink* xsink) {
    QoreValue v;
    if (!qore_try_read_unique_weak_path_intern(steps, size, v)) {
        return false;
    }
    // the container that the weak reference designates is pinned, and the lvalue helper writes the change of its state
    // up the path (qore#7318): a container that no weak reference designates now takes the path of the helper, which
    // decides on it under the locks of the path (pinWeakSource()), also if it was pinned before: another thread can
    // have taken a reference since the test above, and reads it without a guard (qore#9670); one that is designated
    // is held weakly while the target is resolved, as by the helper (qore#7405)
    // released after the count
    ValueHolder strong(v, xsink);
    QoreWeakSourceHold hold;
    if (!hold.takeCounted(v.getInternalNode())) {
        // another thread can have released the member of an object that held the container meanwhile: an exception
        // that its release raises ends the read, without a value
        strong.release().discard(xsink);
        return static_cast<bool>(*xsink);
    }
    result = qore_weak_assignment_source_borrowed(v, xsink);
    return true;
}

int LValueHelper::navigatePath(const LVPathStep* steps, uint32_t num_steps, bool for_remove, bool remove_root,
        const QoreValue* last_index, bool initial_assignment) {
    assert(num_steps > 0);
    assert(!last_index || (num_steps > 1 && steps[num_steps - 1].kind == LVPathStepKind::ListIndex));
    // a path resolved without creating its entries (for delete or remove, or only to read it) sets up the reference
    // types that references on it note (qore#6435)
    if (for_remove) {
        startRemovalPath();
    }

    const bool final_assignment = assignment_only;
    assignment_only = final_assignment && num_steps == 1;
    // Step 0: resolve root variable
    const LVPathStep& root = steps[0];
    switch (root.kind) {
        case LVPathStepKind::LocalVar: {
            auto* lv = reinterpret_cast<const LocalVar*>(root.ref_ptr);
            if (!lv) {
                vl.xsink->raiseException("LVALUE-ERROR",
                    "cannot resolve local lvalue root '%s'", root.name.c_str());
                return -1;
            }
            if (lv->getLValue(*this, for_remove, initial_assignment)) {
                clearPtr();
                return -1;
            }
            break;
        }
        case LVPathStepKind::ClosureVar: {
            auto* lv = reinterpret_cast<const LocalVar*>(root.ref_ptr);
            if (!lv) {
                vl.xsink->raiseException("LVALUE-ERROR",
                    "cannot resolve closure lvalue root '%s'", root.name.c_str());
                return -1;
            }
            // there is no runtime closure environment outside a closure body
            ClosureVarValue* cvv = thread_try_get_runtime_closure_var(lv);
            if (!cvv) {
                cvv = thread_try_find_closure_var(root.name.c_str());
            }
            if (!cvv) {
                vl.xsink->raiseException("LVALUE-ERROR",
                    "cannot find closure variable '%s'", root.name.c_str());
                return -1;
            }
            if (cvv->getLValue(*this, for_remove, initial_assignment)) {
                clearPtr();
                return -1;
            }
            break;
        }
        case LVPathStepKind::GlobalVar:
        case LVPathStepKind::ThreadLocalVar: {
            auto* var = reinterpret_cast<const Var*>(root.ref_ptr);
            if (!var) {
                // compiled code whose parse left the name to the link, as another source declares it
                const ConstantEntry* ce = nullptr;
                if (QoreProgram* pgm = getProgram()) {
                    var = qore_root_ns_private::runtimeFindGlobalVarOrConstant(
                        *qore_program_private::get(*pgm)->RootNS, root.name.c_str(), ce);
                }
                if (ce) {
                    vl.xsink->raiseException("CONSTANT-ERROR", remove_root && num_steps == 1
                        ? "cannot remove constant '%s'" : "cannot assign to constant '%s'", root.name.c_str());
                    return -1;
                }
            }
            if (!var) {
                vl.xsink->raiseException("LVALUE-ERROR",
                    "cannot resolve %s lvalue root '%s'",
                    root.kind == LVPathStepKind::GlobalVar ? "global" : "thread-local",
                    root.name.c_str());
                return -1;
            }
            if (const_cast<Var*>(var)->getLValue(*this, for_remove)) {
                clearPtr();
                return -1;
            }
            break;
        }
        case LVPathStepKind::SelfMember: {
            QoreObject* obj = runtime_get_stack_object();
            if (!obj) {
                vl.xsink->raiseException("LVALUE-ERROR",
                    "no object context for self member access");
                return -1;
            }
            if (qore_closure_self_context(obj)
                    && qore_object_private::get(*obj)->checkClosureSelfValid(vl.xsink)) {
                return -1;
            }
            clearPathContainers();
            clearPtr();
            // a member of self (see qore_object_private::getSelfLValue())
            // getSelfLValue() sets the object context, as getLValue() does: the object is on the path once (qore#7348)
            if (qore_object_private::getSelfLValue(*obj, root.name.c_str(), *this,
                    runtime_get_class(), for_remove, vl.xsink)) {
                // object already cleared above
                return -1;
            }
            break;
        }
        case LVPathStepKind::StaticVar: {
            auto* svar = reinterpret_cast<const StaticClassVarRefNode*>(root.ref_ptr);
            if (svar) {
                if (svar->getLValue(*this)) {
                    clearPtr();
                    return -1;
                }
                break;
            }

            if (resolve_runtime_static_lvalue_path(*this, root.name, root.aot_static_var_info)) {
                return -1;
            }
            break;
        }
        default:
            vl.xsink->raiseException("LVALUE-ERROR",
                "invalid root step kind %d in lvalue path", (int)root.kind);
            return -1;
    }

    if (*vl.xsink) {
        return -1;
    }

    // Check if root resolved to a reference — if so, follow it via AST path.  The remove or delete of a global,
    // thread_local or static class variable itself removes the variable's own value, the reference, as Var::remove()
    // and StaticClassVarRefNode::remove() do in the AST interpreter (LValueRemoveHelper does not follow it), while
    // the remove of a local variable holding a reference removes the referenced value (LocalVar::remove())
    if (!(remove_root && num_steps == 1
            && (root.kind == LVPathStepKind::GlobalVar || root.kind == LVPathStepKind::ThreadLocalVar
                || root.kind == LVPathStepKind::StaticVar))) {
        const ReferenceNode* ref = getReference();
        if (ref) {
            if (val) {
                val = nullptr;
            } else if (qv) {
                qv = nullptr;
            }
            if (typeInfo) {
                typeInfo = nullptr;
            }
            if (doLValue(ref, for_remove)) {
                return -1;
            }
        }
    }

    // Steps 1..N: navigate hash/list members
    for (uint32_t i = 1; i < num_steps; ++i) {
        assignment_only = final_assignment && i + 1 == num_steps;
        const LVPathStep& step = steps[i];
        // the source of a weak assignment that reached a step that an lvalue cannot take reads the rest of the path
        // as the operators read it (qore#7351)
        // the value of a dynamic list index given separately for the last step of a path read in place
        const QoreValue* step_index_value = (last_index && i + 1 == num_steps) ? last_index : nullptr;
        if (weak_source_read) [[unlikely]] {
            weakSourceReadPathStep(step, step_index_value);
            continue;
        }
        qore_type_t t = val ? val->getType() : qv->getType();
        switch (step.kind) {
            case LVPathStepKind::HashKeyConst:
            case LVPathStepKind::HashKey: {
                if (step.slice_values.size() == 1) {
                    // the source of a weak assignment reads a slice as the operator does (qore#7351)
                    if (weak_source_resolution && step.slice_values[0].getType() == NT_LIST) [[unlikely]] {
                        weakSourceReadPathStep(step);
                        continue;
                    }
                    // a list of keys is a slice, which is not an lvalue (remove and delete take a slice at the end
                    // of the path without navigating it), as doHashObjLValue() checks
                    if (qore_check_lvalue_key_not_slice(step.slice_values[0], vl.xsink)) {
                        return -1;
                    }
                }
                // Check if the target is an object — use doObjLValue instead of doHashLValue
                QoreObject* o = nullptr;
                if (t == NT_WEAKREF) {
                    o = getValue().get<const WeakReferenceNode>()->get();
                } else if (t == NT_OBJECT) {
                    o = getValue().get<QoreObject>();
                }
                // the source of a weak assignment reads a member that an lvalue does not give as a read does (through
                // memberGate() or an accessor) as the operator reads it, as doHashObjLValue() does (qore#7351)
                if (weak_source_resolution && (t == NT_WEAKREF || t == NT_OBJECT)
                        && (!o || !weakSourceMemberIsLValue(o, step.name.c_str()))) [[unlikely]] {
                    weakSourceReadPathStep(step);
                    continue;
                }
                if (o) {
                    if (doObjLValue(o, step.name.c_str(), for_remove)) {
                        return -1;
                    }
                } else {
                    if (doHashLValue(t, step.name.c_str(), for_remove)) {
                        return -1;
                    }
                }
                break;
            }
            case LVPathStepKind::ListIndex: {
                // the evaluated value of a dynamic index, if any
                const QoreValue* index_value = step_index_value
                    ? step_index_value
                    : (step.slice_values.size() == 1 ? &step.slice_values[0] : nullptr);
                // the source of a weak assignment reads a slice, and an index of a value that is not a list or a
                // hash, as the operator reads them, as doListLValue() does (qore#7351)
                if (weak_source_resolution
                        && weakSourceIndexNeedsRead(index_value ? *index_value : QoreValue(step.index)))
                        [[unlikely]] {
                    weakSourceReadPathStep(step, step_index_value);
                    continue;
                }
                // a list of indexes is a slice, as doListLValue() checks
                if (index_value && qore_check_lvalue_key_not_slice(*index_value, vl.xsink)) {
                    return -1;
                }
                int64_t idx = step_index_value ? step_index_value->getAsBigInt() : step.index;
                int64_t original_idx = idx;
                bool negative_offsets = runtime_check_parse_option(PO_NEGATIVE_OFFSETS);
                if (t == NT_BUFFER) {
                    if (for_remove) {
                        return -1;
                    }
                    QoreBufferNode* b = getValue().get<QoreBufferNode>();
                    if (negative_offsets && idx < 0) {
                        idx += static_cast<int64_t>(b->size());
                    }
                    if (idx < 0) {
                        return raise_negative_buffer_index(original_idx, vl.xsink);
                    }
                    if (!qore_buffer_node_private(b).isUniqueForMutation()) {
                        if (qore_buffer_node_private(b).checkCopySize(b->size(), vl.xsink)) {
                            return -1;
                        }
                        ensureUnique();
                        b = getValue().get<QoreBufferNode>();
                    }
                    if (setBufferElementLValue(b, static_cast<size_t>(idx))) {
                        return -1;
                    }
                    break;
                }

                // a hash, also through a weak reference, takes the index as a key, as doListLValue() does
                if (t == NT_HASH || t == NT_WEAKREF_HASH) {
                    if (idx < 0) {
                        // the source of a weak assignment reads an index beyond the start as no element (qore#7242)
                        if (weak_source_resolution) {
                            return -1;
                        }
                        vl.xsink->raiseException("NEGATIVE-LIST-INDEX", "list index " QLLD " is invalid "
                            "(index must evaluate to a non-negative integer)", (int64)original_idx);
                        return -1;
                    }
                    // true if the write of a member of a registered object binds the element (qore#9408)
                    const bool descended = t == NT_HASH && descendRegisteredWrite(for_remove);
                    ensureUnique();
                    QoreHashNode* h = t == NT_HASH
                        ? getValue().get<QoreHashNode>()
                        : getValue().get<WeakHashReferenceNode>()->borrow();
                    if (t == NT_WEAKREF_HASH) [[unlikely]] {
                        // held by the helper while the change through the weak reference is made (qore#7198); not in
                        // the expression above, which keeps the code of the path of a hash as it is
                        h = lockWeakHash();
                        if (!h) {
                            return -1;
                        }
                    }
                    pushPathContainer(h, t == NT_WEAKREF_HASH, for_remove);
                    // a dynamic index keeps the value it was given
                    QoreHashKeyHelper key(index_value ? *index_value : QoreValue(original_idx), vl.xsink);
                    if (*vl.xsink) {
                        return -1;
                    }
                    int step_rc = qore_hash_private::get(*h)->getLValue(key.c_str(), *this, for_remove, vl.xsink);
                    if (descended) {
                        step_rc = bindDescendedRegisteredWrite(step_rc, h, key.c_str(), 0);
                    }
                    if (step_rc) {
                        return -1;
                    }
                    break;
                }

                // For list index, we need to ensure unique and access the element; a weak reference to a list
                // gives its list, as doListLValue() does
                QoreListNode* l = nullptr;
                // true if the write of a member of a registered object binds the element (qore#9408)
                bool descended = false;
                if (t == NT_LIST || t == NT_WEAKREF_LIST) {
                    descended = t == NT_LIST && descendRegisteredWrite(for_remove);
                    ensureUnique();
                    l = t == NT_LIST
                        ? reinterpret_cast<QoreListNode*>(getValue().getPtr())
                        : getValue().get<WeakListReferenceNode>()->borrow();
                    if (t == NT_WEAKREF_LIST) [[unlikely]] {
                        // held by the helper while the change through the weak reference is made (qore#7198); see
                        // above
                        l = lockWeakList();
                        if (!l) {
                            return -1;
                        }
                    }
                    if (negative_offsets && idx < 0) {
                        idx += static_cast<int64_t>(l->size());
                    }
                    if (idx < 0) {
                        // the source of a weak assignment reads an index beyond the start as no element (qore#7242)
                        if (weak_source_resolution) {
                            return -1;
                        }
                        vl.xsink->raiseException("NEGATIVE-LIST-INDEX", "list index " QLLD " is invalid "
                            "(index must evaluate to a non-negative integer)", (int64)original_idx);
                        return -1;
                    }
                } else {
                    if (for_remove) {
                        return -1;
                    }
                    if (idx < 0) {
                        // the source of a weak assignment reads an index beyond the start as no element (qore#7242)
                        if (weak_source_resolution) {
                            return -1;
                        }
                        vl.xsink->raiseException("NEGATIVE-LIST-INDEX", "list index " QLLD " is invalid "
                            "(index must evaluate to a non-negative integer)", (int64)original_idx);
                        return -1;
                    }
                    // if the lvalue is not already a list, then make it one
                    // but first make sure the lvalue can be converted to a list
                    if ((cold_flags & ColdUnionChoice) && selectUnionContainer(nullptr, NT_LIST)) [[unlikely]] {
                        clearPtr();
                        return -1;
                    }
                    if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_LIST)) {
                        if (QoreTypeInfo::isRefused(typeInfo)) {
                            return var_type_err(typeInfo, "list", vl.xsink);
                        }
                        vl.xsink->raiseException("LVALUE-ERROR",
                            "cannot convert to list for index access");
                        return -1;
                    }
                    l = vivifyList(static_cast<size_t>(idx));
                }
                pushPathContainer(l, t == NT_WEAKREF_LIST, for_remove);
                int step_rc = qore_list_private::get(*l)->getLValue(static_cast<size_t>(idx), *this, for_remove,
                    vl.xsink);
                if (descended) {
                    step_rc = bindDescendedRegisteredWrite(step_rc, l, nullptr, static_cast<size_t>(idx));
                }
                if (step_rc) {
                    // the entries created on the way are rolled back, as by doListLValue()'s callers
                    clearPtr();
                    return -1;
                }
                break;
            }
            case LVPathStepKind::Cast:
                // the value so far must have the cast's type, as doLValue() checks a cast in an lvalue
                assert(step.cast_node);
                if (step.cast_node->checkValue(vl.xsink, getValue(), true)) {
                    clearPtr();
                    return -1;
                }
                break;
            default:
                vl.xsink->raiseException("LVALUE-ERROR",
                    "invalid navigation step kind %d in lvalue path", (int)step.kind);
                return -1;
        }

        if (*vl.xsink) {
            return -1;
        }

        // Check for reference at this level too
        const ReferenceNode* ref = getReference();
        if (ref) {
            if (val) {
                val = nullptr;
            } else if (qv) {
                qv = nullptr;
            }
            if (typeInfo) {
                typeInfo = nullptr;
            }
            if (doLValue(ref, for_remove)) {
                return -1;
            }
        }
    }

    // the source of a weak assignment that the caller reads (qore#7351)
    return weak_source_read ? -1 : 0;
}

void LValueHelper::weakSourceReadPathStep(const LVPathStep& step, const QoreValue* index_value) {
    assert(!index_value || step.kind == LVPathStepKind::ListIndex);
    if (step.kind == LVPathStepKind::ListIndex) {
        weakSourceReadStep(index_value
                ? *index_value
                : (step.slice_values.size() == 1 ? step.slice_values[0] : QoreValue(step.index)), false,
            !runtime_check_parse_option(QoreParseOptions::NO_STRING_INDEX_CHAR),
            runtime_check_parse_option(PO_NEGATIVE_OFFSETS));
        return;
    }
    assert(step.kind == LVPathStepKind::HashKeyConst || step.kind == LVPathStepKind::HashKey);
    // the evaluated key of a dynamic step, or the name of a constant one
    if (step.slice_values.size() == 1) {
        weakSourceReadStep(step.slice_values[0], true);
        return;
    }
    ValueHolder key(new QoreStringNode(step.name.c_str()), vl.xsink);
    weakSourceReadStep(*key, true);
}

//! Returns the source of the type and sets the diagnostic name for a hash key
/** Declared in QoreTypeInfo.h, defined here because LValueHelper is only complete in this file.
*/
q_lvalue_vts_e QoreTypeInfo::lvalueValueTypeSource(LValueHelper* lvhelper, const char*& name) {
    return lvhelper ? lvhelper->getValueTypeSource(name) : QLVTS_None;
}

void LValueHelper::trackVivifiedKey(qore_hash_private* h, const char* key) {
    assert(h && key);
    VivifiedEntry entry;
    entry.hash = h;
    entry.key = key;
    vivified.push_back(std::move(entry));
    cold_flags |= ColdVivified;
}

void LValueHelper::finishVivified() {
    if (!*vl.xsink && vivified.size() == 1) {
        // the common cases without an exception: one key added to a hash, or one element added at the end of a list
        // that has a value now
        const VivifiedEntry& e = vivified.front();
        if (!e.list || (e.list_size < e.list->length && e.list->entry[e.list_size])) {
            return;
        }
    }
    if ((*vl.xsink && (write_rejected || (!val && !qv))) || incompleteVivification()) {
        rollbackVivification();
    }
}

__attribute__((noinline)) void LValueHelper::trackVivifiedListSize(qore_list_private* l, size_t size) {
    assert(l);
    vivified.emplace_back();
    cold_flags |= ColdVivified;
    VivifiedEntry& entry = vivified.back();
    entry.list = l;
    entry.list_size = size;
}

void LValueHelper::trackVivifiedContainer() {
    if (!val && !qv) {
        return;
    }
    VivifiedEntry entry;
    entry.slot_val = val;
    entry.slot_qv = val ? nullptr : qv;
    vivified.push_back(std::move(entry));
    cold_flags |= ColdVivified;
}

// returns true if an lvalue whose declared type is \a ht can hold a list with NOTHING elements (qore#6435)
static bool holder_takes_or_nothing_list(const QoreTypeInfo* ht) {
    if (!ht || ht == autoTypeInfo || ht == anyTypeInfo || ht == listTypeInfo || ht == listOrNothingTypeInfo
        || ht == softListTypeInfo || ht == softListOrNothingTypeInfo || !QoreTypeInfo::hasType(ht)) {
        return true;
    }
    const QoreTypeInfo* he = QoreTypeInfo::getReturnComplexListOrNothing(ht);
    if (!he) {
        he = QoreTypeInfo::getReturnComplexSoftListOrNothing(ht);
    }
    // a type that is not a list type (ex: a union) requires the type of the list
    return he && QoreTypeInfo::runtimeTakesNothing(he);
}

// returns true if an lvalue whose declared type is \a ht can hold a container of the path with a widened list in it:
// a type that does not declare the types of the container's elements or values (qore#6435)
static bool holder_takes_widened_container(const QoreTypeInfo* ht) {
    if (!QoreTypeInfo::hasType(ht) || ht == autoTypeInfo || ht == anyTypeInfo || ht == listTypeInfo
        || ht == listOrNothingTypeInfo || ht == softListTypeInfo || ht == softListOrNothingTypeInfo
        || ht == hashTypeInfo || ht == hashOrNothingTypeInfo) {
        return true;
    }
    const QoreTypeInfo* e = QoreTypeInfo::getReturnComplexListOrNothing(ht);
    if (!e) {
        e = QoreTypeInfo::getReturnComplexSoftListOrNothing(ht);
    }
    if (!e) {
        e = QoreTypeInfo::getReturnComplexHashOrNothing(ht);
    }
    return e == autoTypeInfo || e == anyTypeInfo;
}

void LValueHelper::noteReferenceType(const QoreTypeInfo* ti) {
    // the reference types are set up on a path resolved for delete or remove
    assert(removal_path);
    // with nested references, the type of the inner reference is noted first; for each check, a type that refuses is
    // kept, so that a more permissive outer type does not replace it
    if (!ref_list_type || holder_takes_or_nothing_list(ref_list_type)) {
        ref_list_type = ti;
    }
    if (!ref_decl_type || holder_takes_widened_container(ref_decl_type)) {
        ref_decl_type = ti;
    }
}

inline int LValueHelper::prepareListElementRemoval(QoreListNode& l, size_t ind, bool for_del, bool weak) {
    qore_list_private* priv = qore_list_private::get(l);
    if (!priv->elementTypeRejectsNothing()) {
        return 0;
    }
    return prepareTypedListElementRemoval(*priv, ind, for_del, weak);
}

int LValueHelper::prepareTypedListElementRemoval(qore_list_private& l, size_t ind, bool for_del, bool weak) {
    // the list of a weak reference is shared with its owners, whose declared types it has: it is not retyped
    // (qore#7306)
    if (weak) {
        l.raiseWeakElementRemovalError(ind, for_del, vl.xsink);
        return -1;
    }
    // the path was resolved for delete or remove: the reference types and the path information are set
    assert(removal_path);
    // the list is held in a list or a hash of the path whose type comes from its value: the declared type is that of
    // the lvalue holding the outermost such container
    // a reference that names the list decides with its declared type as well
    if (ref_list_type && !holder_takes_or_nothing_list(ref_list_type)) {
        l.raiseElementRemovalError(ind, for_del, ref_list_type, vl.xsink);
        return -1;
    }
    bool chained = !ocvec.empty() && !ocvec.back().declared_members;
    // the containers of the chain holding the list: from the first one after the root, an object or a hashdecl hash
    // (chain_start) to the one holding the list
    size_t chain_start = ocvec.size();
    bool chain_shared = false;
    if (chained) {
        while (chain_start && !ocvec[chain_start - 1].declared_members) {
            --chain_start;
            // the containers of a path resolved for delete or remove have their path information
            assert(ocvec[chain_start].path_info);
            chain_shared |= ocvec[chain_start].shared;
        }
    }
    // the new types of the containers of the path from the one holding the list outwards, up to the first whose
    // element or value type takes the widened value; empty if the chain cannot be retyped (a container reached through
    // a weak reference, which is shared, or one whose element type is not a list or a hash type)
    std::vector<std::pair<size_t, const QoreTypeInfo*>> retype;
    bool chain_ok = chained && !chain_shared;
    // the declared type that refused the widened value
    const QoreTypeInfo* refused = typeInfo;
    if (chain_ok) {
        const QoreTypeInfo* child = QoreTypeInfo::getOrNothingListType(l.complexTypeInfo);
        bool child_is_list = true;
        for (size_t i = ocvec.size(); i-- > chain_start;) {
            const AbstractQoreNode* con = ocvec[i].con;
            const QoreTypeInfo* et;
            if (con->getType() == NT_LIST) {
                et = qore_list_private::get(*static_cast<const QoreListNode*>(con))->getValueTypeInfo();
            } else if (con->getType() == NT_HASH) {
                const qore_hash_private* hp = qore_hash_private::get(*static_cast<const QoreHashNode*>(con));
                et = hp->complexTypeInfo ? QoreTypeInfo::getUniqueReturnComplexHash(hp->complexTypeInfo) : nullptr;
            } else {
                chain_ok = false;
                break;
            }
            if (!QoreTypeInfo::hasType(et) || et == autoTypeInfo || et == anyTypeInfo) {
                break;
            }
            // a container whose element or value type takes the widened value keeps its type (ex: list<auto>,
            // hash<auto> or a plain list or hash), as retyping it would narrow it
            if (QoreTypeInfo::outputAccepts(et, child)) {
                break;
            }
            // the element type must be the list or hash type of the value (or its or-nothing type); a soft list type
            // is not retyped, as the new type would not convert the values assigned to the container's elements
            if (!(child_is_list ? QoreTypeInfo::getReturnComplexListOrNothing(et)
                    : QoreTypeInfo::getReturnComplexHashOrNothing(et))
                || (child_is_list && QoreTypeInfo::getReturnComplexSoftListOrNothing(et))) {
                chain_ok = false;
                break;
            }
            const QoreTypeInfo* net = QoreTypeInfo::runtimeTakesNothing(et) ? get_or_nothing_type_check(child) : child;
            if (net == et) {
                break;
            }
            child = con->getType() == NT_LIST ? qore_get_complex_list_type(net) : qore_get_complex_hash_type(net);
            child_is_list = con->getType() == NT_LIST;
            // a reference that names the container must take its new type
            const QoreTypeInfo* rt = ocvec[i].ref_type;
            if (rt && !holder_takes_widened_container(rt)) {
                refused = rt;
                chain_ok = false;
                break;
            }
            retype.push_back(std::make_pair(i, child));
        }
        // the lvalue holding the first container of the chain must take its new type
        if (chain_ok && !retype.empty() && retype.back().first == chain_start
                && !holder_takes_widened_container(ocvec[chain_start].holder_type)) {
            refused = ocvec[chain_start].holder_type;
            chain_ok = false;
        }
    }
    if (!chain_ok) {
        // the list is decided by the declared type of its own lvalue
        if (!holder_takes_or_nothing_list(typeInfo)) {
            l.raiseElementRemovalError(ind, for_del, refused, vl.xsink);
            return -1;
        }
        retype.clear();
    }
    l.setOrNothingElementType();
    for (auto& i : retype) {
        const AbstractQoreNode* con = ocvec[i.first].con;
        if (con->getType() == NT_LIST) {
            qore_list_private::get(*const_cast<QoreListNode*>(static_cast<const QoreListNode*>(con)))
                ->complexTypeInfo = i.second;
        } else {
            qore_hash_private::get(*const_cast<QoreHashNode*>(static_cast<const QoreHashNode*>(con)))
                ->complexTypeInfo = i.second;
        }
    }
    return 0;
}

void LValueHelper::rollbackVivification() {
    if (vivified.empty()) {
        return;
    }
    rollbackVivificationTo(0);
    // a write of a member of a registered object that was moved down its path is bound to an element that may have
    // been removed with them, or released with a container that was: nothing is written to it (see
    // finishRegisteredWrite())
    if ((cold_flags & ColdRegisteredWrite) && registered_write->descended) [[unlikely]] {
        registered_write->descend_pending = true;
    }
    // the lvalue target was removed with the entries that led to it
    clearPtr();
}

void LValueHelper::rollbackVivificationTo(size_t mark) {
#ifdef DEBUG
    const bool removes = vivified.size() > mark;
#endif
    while (vivified.size() > mark) {
        VivifiedEntry& entry = vivified.back();
        if (entry.hash) {
            bool exists;
            // room for the save first: the entry is taken for it (qore#8081)
            reserveTemp();
            saveTemp(entry.hash->takeKeyValueIntern(entry.key.c_str(), exists));
        } else if (entry.list) {
            for (size_t i = entry.list->length; i > entry.list_size; --i) {
                // room for the save first: the entry is taken for it (qore#8081)
                reserveTemp();
                saveTemp(entry.list->takeExists(i - 1));
            }
            entry.list->resize(entry.list_size);
        } else if (entry.slot_val) {
            // room for the save first: the entry is taken for it (qore#8081)
            reserveTemp();
            QoreValue previous = entry.previous ? entry.previous->release() : QoreValue();
            saveTemp(entry.slot_val->assignAssume(previous));
        } else if (entry.slot_qv) {
            // room for the save first: the entry is taken for it (qore#8081)
            reserveTemp();
            saveTemp(entry.slot_qv->takeIfNode());
            *entry.slot_qv = entry.previous ? entry.previous->release() : QoreValue();
        }
        if (entry.alternatives) {
            cold_flags &= ~ColdUnionChoice;
        }
        vivified.pop_back();
    }
#ifdef DEBUG
    if (removes && (cold_flags & ColdRegisteredWrite) && registered_write->descended) {
        registered_write->entries_removed = true;
    }
#endif
}

bool qore_make_opaque_value(QoreValue& val) {
    switch (val.getType()) {
        case NT_OBJECT:
            val = QoreValue::makeOpaqueObject(val.get<QoreObject>());
            return true;
        case NT_HASH:
            val = QoreValue::makeOpaqueHash(val.get<QoreHashNode>());
            return true;
        case NT_LIST:
            val = QoreValue::makeOpaqueList(val.get<QoreListNode>());
            return true;
        default:
            return false;
    }
}

// documented in Variable.h
QoreValue qore_lvalue_remove_index(LValueHelper& lvh, int64 index, ExceptionSink* xsink, bool for_del) {
    int64 original_index = index;
    bool negative_offsets = runtime_check_parse_option(PO_NEGATIVE_OFFSETS);
    const qore_type_t lt = lvh.getType();
    if (lt == NT_LIST || lt == NT_STRING || lt == NT_BINARY || lt == NT_WEAKREF_LIST) {
        // a list that the lvalue holds through a weak reference is changed itself (qore#7306)
        const qore_type_t t = LValueHelper::getRemovalType(lt);
        // only a list is changed: the element of a string or a binary is only read, and making a string unique would
        // replace an enum value with a plain string, which a string enum lvalue does not hold (qore#6195)
        QoreListNode* l = nullptr;
        QoreValue container;
        if (t == NT_LIST) {
            l = lvh.getRemovalList(lt);
            if (!l) {
                return QoreValue();
            }
        } else {
            container = lvh.getValue();
        }
        // a string can be a short string held inline or an enum value, which the helper reads
        std::optional<QoreStringNodeValueHelper> str;
        size_t size;
        if (t == NT_LIST) {
            size = l->size();
        } else if (t == NT_STRING) {
            str.emplace(container);
            // a string that is not valid in its encoding has no character count to resolve the index against
            // (qore#6595)
            int64 clen = qore_string_private::getCheckedLength(***str, for_del ? "<delete operator>"
                : "<remove operator>", xsink);
            if (clen < 0) {
                return QoreValue();
            }
            size = static_cast<size_t>(clen);
        } else {
            size = container.get<BinaryNode>()->size();
        }
        if (negative_offsets && index < 0) {
            index += static_cast<int64>(size);
        }
        if (index < 0) {
            // a list freed under a weak reference, which is empty, cannot be changed, with any index
            if (!l || !qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                xsink->raiseException("NEGATIVE-LIST-INDEX", "list index " QLLD " is invalid (index must evaluate to "
                    "a non-negative integer)", original_index);
            }
            return QoreValue();
        }
        QoreValue rv;
        if (t == NT_LIST) {
            if (static_cast<size_t>(index) < size) {
                // an element of a list whose element type does not take NOTHING cannot be left without a value: the
                // list is widened to list<*T> if the declared type of its lvalue allows it (qore#6435)
                if (lvh.prepareListElementRemoval(*l, static_cast<size_t>(index), for_del, lt == NT_WEAKREF_LIST)) {
                    return QoreValue();
                }
                // as the AST interpreter does (LValueRemoveHelper::doRemove()); the list of a weak reference is shared
                // with its owners (qore#7306)
                rv = qore_list_private::get(*l)->takeExists(static_cast<size_t>(index));
            } else if (qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                // nothing is removed: a list freed under a weak reference, which is empty, cannot be changed
                return QoreValue();
            }
        } else if (t == NT_STRING) {
            rv = static_cast<size_t>(index) < size
                ? (*str)->substr(index, 1, xsink)
                : new QoreStringNode((*str)->getEncoding());
        } else {
            SimpleRefHolder<BinaryNode> v(new BinaryNode);
            if (static_cast<size_t>(index) < size) {
                container.get<BinaryNode>()->substr(**v, index, 1);
            }
            rv = v.release();
        }
        lvh.removedValue(rv);
        return rv;
    }
    // any other value is removed from the lvalue itself
    bool static_assignment = false;
    QoreValue rv = lvh.remove(static_assignment);
    if (static_assignment) {
        rv.ref();
    }
    return rv;
}

QoreStringNode* qore_weak_store_conversion_desc(bool weak, const char* value_type, const char* target_type) {
    return new QoreStringNodeMaker("the %s assignment operator '%s' cannot store a reference to a value of type '%s' "
        "in an lvalue of type '%s': the lvalue's type converts the value to a copy of its own, so the %s reference "
        "would designate that copy, a temporary, instead of the value assigned; declare the lvalue with a type that "
        "keeps the value as it is, such as 'auto', 'hash<auto>' or 'list<auto>', or the value's own type '%s'",
        weak ? "weak" : "opaque", weak ? ":=" : "@=", value_type, target_type, weak ? "weak" : "opaque", value_type);
}

QoreStringNode* qore_weak_store_wrap_desc(bool weak, const char* value_type, const char* target_type,
        QoreWeakWrapKind kind) {
    const char* op_desc = weak ? "weak" : "opaque";
    const char* op = weak ? ":=" : "@=";
    switch (kind) {
        case QoreWeakWrapKind::NoValue:
            return new QoreStringNodeMaker("the %s assignment operator '%s' cannot store a reference to a value of "
                "type '%s' in an lvalue of type '%s': the lvalue's type converts no value to a new empty list, so the "
                "%s reference would designate that list, a temporary, instead of the value assigned; declare the lvalue "
                "with a type that keeps no value as it is, such as 'auto' or '*softlist', or assign a list, such as a "
                "'list<auto>'", op_desc, op, value_type, target_type, op_desc);
        case QoreWeakWrapKind::Either:
            return new QoreStringNodeMaker("the %s assignment operator '%s' cannot store a reference to a value of "
                "type '%s' in an lvalue of type '%s': the lvalue's type wraps a value in a new list, and converts no "
                "value to a new empty list, so the %s reference would designate that list, a temporary, instead of the "
                "value assigned; declare the lvalue with a type that keeps the value as it is, such as 'auto' or the "
                "value's own type '%s', or assign a list that holds the value, such as a 'list<auto>'", op_desc, op,
                value_type, target_type, op_desc, value_type);
        default:
            break;
    }
    return new QoreStringNodeMaker("the %s assignment operator '%s' cannot store a reference to a value of type '%s' "
        "in an lvalue of type '%s': the lvalue's type wraps the value in a new list, so the %s reference would "
        "designate that list, a temporary, instead of the value assigned; declare the lvalue with a type that keeps "
        "the value as it is, such as 'auto' or the value's own type '%s', or assign a list that holds the value, such "
        "as a 'list<auto>'", op_desc, op, value_type, target_type, op_desc, value_type);
}

QoreStringNode* qore_weak_store_iterator_desc(bool weak, const char* value_type, const char* target_type) {
    return new QoreStringNodeMaker("the %s assignment operator '%s' cannot store a reference to a value of type '%s' "
        "in an lvalue of type '%s': the lvalue's type builds a new list from the iterator, so the %s reference would "
        "designate that list, a temporary, instead of the value assigned; assign a list instead, or declare the lvalue "
        "with type 'auto' to keep the iterator", weak ? "weak" : "opaque", weak ? ":=" : "@=", value_type, target_type,
        weak ? "weak" : "opaque");
}

bool qore_weak_value_may_wrap(qore_type_t value_type) {
    switch (value_type) {
        case NT_LIST:
        case NT_WEAKREF_LIST:
        case NT_WEAKREF_HASH:
        case NT_REFERENCE:
            return false;
        default:
            return true;
    }
}

bool qore_lvalue_vivifies_untyped_list(const QoreTypeInfo* ti) {
    return !ti || ti == anyTypeInfo || ti == listTypeInfo || ti == listOrNothingTypeInfo || ti == softListTypeInfo
        || ti == softListOrNothingTypeInfo;
}

static QORE_INTERN_ALWAYS_INLINE bool qore_assign_through_element_reference_intern(const QoreValue& cur,
        const QoreValue& val, ExceptionSink* xsink, QoreValue* res) {
    if (cur.getType() != NT_REFERENCE) {
        return false;
    }
    // the reference is held for the assignment, which can replace the container that holds it
    ValueHolder ref(cur.refSelf(), xsink);
    // an assignment: a member behind a write gate is not read first, as the AST interpreter assigns it; a store whose
    // check records reference elements is made again after they have been bound with no lvalue lock held (qore#7391);
    // the value of the assignment is the value stored (qore#7589)
    qore_reference_store_with_bind_retry_lazy(*ref->get<const ReferenceNode>(), xsink,
        [&val]() -> QoreValue { return val.refSelf(); },
        [res](LValueHelper& lvh, QoreValue v) -> int {
            if (lvh.assign(v, "<lvalue>")) {
                return -1;
            }
            if (res) {
                *res = lvh.getReferencedValue();
            }
            return 0;
        }, true);
    return true;
}

bool qore_assign_through_element_reference(const QoreValue& cur, const QoreValue& val, ExceptionSink* xsink) {
    return qore_assign_through_element_reference_intern(cur, val, xsink, nullptr);
}

bool qore_assign_through_element_reference(const QoreValue& cur, const QoreValue& val, ExceptionSink* xsink,
        QoreValue& res) {
    return qore_assign_through_element_reference_intern(cur, val, xsink, &res);
}

bool qore_is_indirect_ref_value(const QoreValue& val) {
    if (val.isOpaque()) {
        return true;
    }
    switch (val.getType()) {
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            return true;
        default:
            return false;
    }
}

//! Returns the container that the weak assignment of \a source assigns: the target of a weak reference, borrowed
static QoreValue qore_weak_assign_source_container(const QoreValue& source) {
    switch (source.getType()) {
        case NT_WEAKREF_LIST:
            return QoreValue(reinterpret_cast<const WeakListReferenceNode*>(source.getInternalNode())->borrow());
        case NT_WEAKREF_HASH:
            return QoreValue(reinterpret_cast<const WeakHashReferenceNode*>(source.getInternalNode())->borrow());
        default:
            return source;
    }
}

//! Returns true if \a v is a list or hash without a complex type of its own (not one of auto, nor a hashdecl's)
static bool qore_weak_assign_is_untyped_container(const QoreValue& v) {
    switch (v.getType()) {
        case NT_LIST:
            return !qore_list_private::get(*v.get<const QoreListNode>())->complexTypeInfo;
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*v.get<const QoreHashNode>());
            return !hp->complexTypeInfo && !hp->getHashDecl();
        }
        default:
            return false;
    }
}

//! raises the exception for a weak or opaque assignment of \a container, which the lvalue's type converts to a copy
static void qore_weak_assignment_refuse_copy(const QoreValue& container, bool weak, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink);

int qore_weak_assignment_conversion(const QoreValue& source, const QoreValue& converted, bool weak,
        const QoreTypeInfo* target_ti, ExceptionSink* xsink) {
    assert(xsink);
    if (converted.getInternalNode() == source.getInternalNode()) {
        return 0;
    }
    // the container that a weak reference designates is compared, which a type converts as it converts the reference
    QoreValue container = qore_weak_assign_source_container(source);
    assert(container.getType() == NT_LIST || container.getType() == NT_HASH);
    if (converted.getInternalNode() == container.getInternalNode()) {
        return 0;
    }
    // a container without a type of its own that a hash<auto!> or list<auto!> lvalue copied only to tag it as a
    // container of auto, as it is shared: no type is stripped, and the container assigned is kept as it is
    if (qore_weak_assign_is_untyped_container(container) && converted.getType() == container.getType()
        && (container.getType() == NT_HASH
            ? qore_hash_private::get(*converted.get<const QoreHashNode>())->complexTypeInfo == autoHashTypeInfo
            : qore_list_private::get(*converted.get<const QoreListNode>())->complexTypeInfo == autoListTypeInfo)) {
        return 1;
    }
    // every other copy is refused, also one that only strips the container's type: the reference would designate the
    // copy, a temporary, instead of the value assigned (qore#7572)
    qore_weak_assignment_refuse_copy(container, weak, target_ti, xsink);
    return -1;
}

static void qore_weak_assignment_refuse_copy(const QoreValue& container, bool weak, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink) {
    QoreString value_type;
    if (container.getType() == NT_HASH) {
        const qore_hash_private* hp = qore_hash_private::get(*container.get<const QoreHashNode>());
        const TypedHashDecl* hd = hp->getHashDecl();
        if (hd) {
            value_type.sprintf("hash<%s>", hd->getName());
        } else if (hp->complexTypeInfo) {
            value_type.concat(QoreTypeInfo::getName(hp->complexTypeInfo));
        } else {
            value_type.concat("hash");
        }
    } else {
        const QoreTypeInfo* ti = qore_list_private::get(*container.get<const QoreListNode>())->complexTypeInfo;
        value_type.concat(ti ? QoreTypeInfo::getName(ti) : "list");
    }
    xsink->raiseException("RUNTIME-TYPE-ERROR", qore_weak_store_conversion_desc(weak, value_type.c_str(),
        QoreTypeInfo::getName(target_ti)));
}

bool LValueHelper::isLentPath() const {
    if (!(cold_flags & ColdLentPath)) [[likely]] {
        return false;
    }
    // the path can go on from the member of the lent object to another object, which has its own rule: the write gate
    // of that object sets or clears the flag, but an object without one is not asked (see setLentPath())
    for (size_t i = ocvec.size(); i-- > 0;) {
        if (get_node_type(ocvec[i].con) == NT_OBJECT) {
            return qore_object_private::get(*static_cast<const QoreObject*>(ocvec[i].con))->hasLentMembers();
        }
    }
    return true;
}

int LValueHelper::detachRegisteredStore(QoreValue& v) {
    // no weak reference designates a container in the process: nothing to detach
    if (!qore_weak_container_holders.load(std::memory_order_relaxed)) [[likely]] {
        return 0;
    }
    const bool lent = isLentPath();
    // the path left the lent object for one without a rule: an ordinary store, also if the write of the member of the
    // lent object is still set up (it is dropped when the lvalue ends), unless a registered graph holds that object
    if (!lent && !(cold_flags & (ColdRegisteredPath | ColdRegisteredCell | ColdWeakRegistered))
            && (!(cold_flags & ColdRegisteredWrite)
                || ((cold_flags & ColdLentPath) && registered_write->lent && !registered_write->reg))) {
        return 0;
    }
    const int rc = holdWeakTargets([&](QoreWeakTargetHolder& held) {
        return lent ? qore_lent_value_prepare(v, held, vl.xsink)
            : qore_weak_target_detach(v, held, vl.xsink);
    });
    if (rc) {
        // the entries that the path created for the value are removed, as for a value that the lvalue's type refuses
        write_rejected = true;
    }
    return rc;
}

int LValueHelper::markLentWeakSource(const QoreValue& v) {
    if (v.getType() != NT_LIST && v.getType() != NT_HASH) {
        return 0;
    }
    // the rule refuses a new weak reference to a list or a hash of code that does not own the object: nothing is marked
    // for it, as the mark is never removed, and other code can hold the list or hash
    if ((cold_flags & ColdRegisteredWrite) && registered_write->lent
            && robj == static_cast<RObject*>(registered_write->obj)) {
        return 0;
    }
    qore_container_mark_lent(v.getInternalNode());
    // and the ones behind the weak references that it holds; the list or hash itself is designated, not stored
    const int rc = holdWeakTargets([&](QoreWeakTargetHolder& held) {
        return qore_lent_weak_targets_mark(v, held, vl.xsink);
    });
    if (rc) {
        write_rejected = true;
    }
    return rc;
}

template <typename F>
int LValueHelper::holdWeakTargets(F f) {
    // the lists and hashes read through weak references are released with the helper's temporaries, after its locks
    QoreWeakTargetHolder held(vl.xsink);
    int rc;
    try {
        rc = f(held);
    } catch (std::bad_alloc&) {
        // fails closed (-2: raised); what was held is still released after the locks
        qore_raise_allocation_failure(vl.xsink, "the check of a value for an assignment");
        rc = -2;
    }
    if (!held.values.empty()) {
        try {
            reserveTemp(held.values.size());
        } catch (std::bad_alloc&) {
            // once: the check, or the operation before it, can have raised an exception already
            if (!*vl.xsink) {
                qore_raise_allocation_failure(vl.xsink, "the check of a value for an assignment");
            }
            rc = -2;
        }
        if (tvec.capacity() - tvec.size() >= held.values.size()) {
            for (QoreValue& i : held.values) {
                saveTemp(i);
            }
            held.values.clear();
        }
    }
    return rc;
}

void LValueHelper::keepFailedInput(QoreValue& n) noexcept {
    // the value that the operation owns and has not stored or saved: the assignment makes room for each save before
    // the step that gives up the value, so a failure leaves it in n; released after the locks (qore#8081)
    if (n.isEnum()) {
        n.discard(nullptr);
        return;
    }
    if (n.isReferenceCounted()) {
        keepPendingRelease(n.takeNode());
    }
}

__attribute__((cold, noinline)) int LValueHelper::failAllocationKeepingInput(QoreValue& n, const char* context) {
    keepFailedInput(n);
    rollbackVivification();
    if (!vl.xsink) {
        throw std::bad_alloc();
    }
    qore_raise_allocation_failure(vl.xsink, context);
    return -1;
}

__attribute__((cold, noinline)) void LValueHelper::growTempsKeeping(QoreValue n) {
    try {
        growTemps(1);
    } catch (std::bad_alloc&) {
        // n is the caller's copy of the value that it owns: nothing holds it but the helper after the failure
        keepFailedInput(n);
        throw;
    }
}

int LValueHelper::assign(QoreValue n, const char* desc, bool check_types, AssignmentMode mode) {
    return assignImpl<false>(n, desc, check_types, mode, {});
}

int LValueHelper::assign(QoreValue n, const char* desc, LexicalSemanticPolicy policy, bool check_types,
        AssignmentMode mode) {
    return assignImpl<true>(n, desc, check_types, mode, policy);
}

int LValueHelper::assignNative(QoreValue n, const char* desc) {
    return assignImpl<false, true>(n, desc, true, AssignmentMode::Normal, {});
}

QoreValue qore_weak_assignment_source_borrowed(const QoreValue& v, ExceptionSink* xsink) {
    switch (v.getType()) {
        // a weak reference changes only the container's weak count, not its value
        case NT_HASH:
            return new WeakHashReferenceNode(
                static_cast<QoreHashNode*>(const_cast<AbstractQoreNode*>(v.getInternalNode())));
        case NT_LIST:
            return new WeakListReferenceNode(
                static_cast<QoreListNode*>(const_cast<AbstractQoreNode*>(v.getInternalNode())));
        case NT_WEAKREF:
            return QoreValue(v.get<const WeakReferenceNode>()->get()).refSelf();
        case NT_REFERENCE: {
            // the lvalue that the reference designates is the source, read under its lock as the source given as an
            // expression is: a missing element or key is no lvalue, and nothing is created
            LValueHelper source(*v.get<const ReferenceNode>(), xsink, LValueHelper::WeakSourceAccess());
            if (!source) {
                return QoreValue();
            }
            // the count of the weak references to the container, held until the weak reference is made (qore#9615)
            QoreWeakSourceHold hold;
            if (source.getType() == NT_HASH || source.getType() == NT_LIST) {
                // the weak reference designates it: it is pinned, as by the step of any other source (qore#7318), and
                // marked if it is part of a registered graph (qore#8936)
                hold = source.pinWeakSource();
            }
            return qore_weak_assignment_source(source.getReferencedValue(), xsink);
        }
        default:
            return v.refSelf();
    }
}

void LValueHelper::lockWeakAssignmentSource(QoreValue& n) {
    if (n.getType() != NT_WEAKREF_HASH && n.getType() != NT_WEAKREF_LIST) {
        return;
    }
    // room for the save first, before the container is locked (qore#8081)
    reserveTemp();
    QoreValue target;
    // the weak reference stored is made from this one, whose record it takes over (qore#9599)
    switch (n.getType()) {
        case NT_WEAKREF_HASH:
            target = n.get<const WeakHashReferenceNode>()->lock();
            if (n.get<const WeakHashReferenceNode>()->isSandboxMade()) {
                weak_source_sandbox_made = true;
            }
            break;
        case NT_WEAKREF_LIST:
            target = n.get<const WeakListReferenceNode>()->lock();
            if (n.get<const WeakListReferenceNode>()->isSandboxMade()) {
                weak_source_sandbox_made = true;
            }
            break;
        default:
            return;
    }
    // the weak reference is released with the helper's temporaries, after the lvalue is unlocked
    saveTempRef(n);
    n = target;
}

template <bool Lexical, bool Native, bool WeakOrOpaque>
int LValueHelper::assignImpl(QoreValue n, const char* desc, bool check_types, AssignmentMode mode,
        LexicalSemanticPolicy policy) {
    // a weak or opaque assignment takes the instantiation that refuses a value converted to a copy (qore#7572); the
    // test is here, where the arguments are in place for the call, so that a normal assignment pays only for it (the
    // assign() wrappers make no dispatch of their own)
    if constexpr (!WeakOrOpaque && !Native) {
        if (mode == AssignmentMode::Weak || mode == AssignmentMode::Opaque) [[unlikely]] {
            return assignImpl<Lexical, false, true>(n, desc, check_types, mode, policy);
        }
    }
    // a weak or opaque assignment runs in its own instantiation
    assert(WeakOrOpaque == (mode == AssignmentMode::Weak || mode == AssignmentMode::Opaque));
    // an assignment that fails for lack of memory (std::bad_alloc) keeps the value that it was given, or what is left
    // of it, until the locks are released (qore#8081): n is the frame's own value, which each step that gives it up
    // clears; each step that can fail for lack of memory before it is stored is caught with rethrowKeepingInput(), so
    // that the normal path pays for no owner
    // the container of the lvalue's weak reference is changed in place, never replaced (see viewWeakContainer()):
    // no operation assigns through a helper that designates it
    assert(!weak_target_view);
    member_lvalue_modified = true;
    assert(!*vl.xsink);
    // An ordinary assignment creates an edge the collector follows. A value read through @= can
    // arrive tagged here even when no type conversion is needed.
    if constexpr (!WeakOrOpaque) {
        if (n.isOpaque() && mode == AssignmentMode::Normal) [[unlikely]] {
            n = QoreValue(n.takeNode());
        }
    }
    if (n.hasNode() && n.getInternalNode() == &Nothing) {
        n.set(static_cast<AbstractQoreNode*>(nullptr));
    }
    // a value stored on the path of a registered graph holds no container that a weak reference designates (it is
    // copied, with the containers on the path to it): a write through that reference, made outside the graph, cannot
    // reach what the graph holds (qore#8936); tested only if a weak reference designates a container at all
    if constexpr (!WeakOrOpaque) {
        if (needsRegisteredDetach()) [[unlikely]] {
            if (detachRegisteredStore(n)) {
                keepFailedInput(n);
                return -1;
            }
        }
    }
    // the source of a weak assignment, held weakly while the path was resolved (qore#7405), is assigned as its
    // container, which the lvalue's type checks as it checks any other value, or as a new empty one that cannot be
    // changed if another thread released it meanwhile (qore#7163)
    if constexpr (WeakOrOpaque) {
        if (mode == AssignmentMode::Weak) {
            try {
                lockWeakAssignmentSource(n);
            } catch (std::bad_alloc&) {
                return failAllocationKeepingInput(n, "a weak assignment");
            }
            // the list or hash that a weak reference in a lent object designates is marked: code that a sandbox governs
            // reads the weak reference there and must not change the list or hash with it (qore#9701)
            if (isLentPath()) [[unlikely]] {
                if (markLentWeakSource(n)) {
                    keepFailedInput(n);
                    return -1;
                }
            }
        } else if (needsRegisteredDetach() && detachRegisteredStore(n)) [[unlikely]] {
            // an opaque reference holds the value as an ordinary one does (qore#9701)
            keepFailedInput(n);
            return -1;
        }
    }

    //printd(5, "LValueHelper::assign() this: %p '%s' ti: %p '%s' check_types: %d n: '%s' (%d) val: %p qv: %p\n",
    //    this, desc, typeInfo, QoreTypeInfo::getName(typeInfo), check_types, n.getFullTypeName(), n.getType(), val,
    //    qv);
    // the container that a weak or opaque assignment stores a reference to: the lvalue's type must not convert it to
    // a copy, which the reference would designate instead of it (qore#7572); a reference of its own is kept to compare
    // it, as the conversion can release it; a weak reference assigned as it is (a store of the IR interpreter) is kept
    // to compare the container that it designates
    QoreValue weak_source;
    // the source holds a reference of its own: one that a failure for lack of memory leaves held is kept by the
    // helper until its locks are released (qore#8081); each save of the source takes it from weak_source
    struct WeakSourceOwner {
        LValueHelper& helper;
        QoreValue& source;
        WeakSourceOwner(LValueHelper& helper, QoreValue& source) : helper(helper), source(source) {
        }
        ~WeakSourceOwner() {
            if (source.hasNode()) [[unlikely]] {
                helper.keepFailedInput(source);
            }
        }
    };
    // nothing in the frame of an assignment that is neither weak nor opaque
    struct NoWeakSourceOwner {
        NoWeakSourceOwner(LValueHelper&, QoreValue&) {
        }
    };
    [[maybe_unused]] std::conditional_t<WeakOrOpaque, WeakSourceOwner, NoWeakSourceOwner> weak_source_owner(*this,
        weak_source);
    if constexpr (WeakOrOpaque) {
        switch (n.getType()) {
            case NT_LIST:
            case NT_HASH:
                weak_source = n.refSelf();
                break;
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH:
                if (mode == AssignmentMode::Weak) {
                    weak_source = n.refSelf();
                }
                break;
            default:
                break;
        }
    }
    try {
        // tested with one instruction; the retry given by a store site that has none to make costs a call
        if (cold_flags & (ColdUnionChoice | ColdWeakWriteLocked | BindRetrySet)) [[unlikely]] {
            if (cold_flags & ColdUnionChoice) {
                if (selectUnionContainer(&n, NT_NOTHING)) {
                    saveTempRef(n);
                    rollbackVivification();
                    return -1;
                }
                check_types = true;
            }
            // a conversion that runs code is not made with the lock of the changes through weak references held
            // (qore#9670)
            if (check_types && assignmentMayRunCode()) {
                if (checkTypesMayBind<Lexical, Native>(n, desc, policy, weak_source, mode)) {
                    if constexpr (WeakOrOpaque) {
                        if (weak_source.hasNode()) {
                            saveTempRef(weak_source);
                        }
                    }
                    return -1;
                }
                check_types = false;
            }
        }
        if (check_types) {
            // a type that can bind a reference element, or whose cached byte is not known yet, is checked out of line:
            // references are not bound under the lvalue lock that this helper holds (qore#7391).  The normal path is
            // one test of the cached byte; the policy is given only by the lexical instantiation, so that the others
            // take no use of it and keep their specialized clones
            // A type that can only convert an iterator to a list is checked there if the value can hold one (qore#9672)
            const signed char store_check = QoreTypeInfo::getStoreCheck(typeInfo);
            if (store_check != QoreTypeInfo::StoreCheckPlain
                    && (store_check == QoreTypeInfo::StoreCheckNestedIterator
                        ? QoreTypeInfo::storeMayReadIterator(typeInfo, n)
                        : (store_check < 0 || store_check == QoreTypeInfo::StoreCheckBind
                            || n.getType() == NT_OBJECT))) [[unlikely]] {
                int rc;
                if constexpr (Lexical) {
                    rc = checkTypesMayBind<Lexical, Native>(n, desc, policy, weak_source, mode);
                } else {
                    rc = checkTypesMayBind<Lexical, Native>(n, desc, LexicalSemanticPolicy(), weak_source, mode);
                }
                if (rc) {
                    // the reference of a weakly assigned container is released after the locks, as the value is
                    if constexpr (WeakOrOpaque) {
                        if (weak_source.hasNode()) {
                            saveTempRef(weak_source);
                        }
                    }
                    return -1;
                }
            } else {
                // check type for assignment; the conversion of a weak or opaque assignment refuses to wrap the value
                // in a new list (qore#7619)
                if constexpr (Native) {
                    QoreTypeInfo::acceptAssignmentNative(typeInfo, desc, n, vl.xsink, this);
                } else if constexpr (WeakOrOpaque && Lexical) {
                    QoreTypeInfo::acceptAssignmentWeak(typeInfo, desc, n, vl.xsink, policy,
                        mode == AssignmentMode::Weak, this);
                } else if constexpr (WeakOrOpaque) {
                    QoreTypeInfo::acceptAssignmentWeak(typeInfo, desc, n, vl.xsink, mode == AssignmentMode::Weak, this);
                } else if constexpr (Lexical) {
                    QoreTypeInfo::acceptAssignment(typeInfo, desc, n, vl.xsink, policy, this);
                } else {
                    QoreTypeInfo::acceptAssignment(typeInfo, desc, n, vl.xsink, this);
                }
                if (*vl.xsink) {
                    if (value_type_source == QLVTS_HashDecl) {
                        typed_hash_decl_private::get(*hash_target.decl)->appendAssignmentContext(vl.xsink);
                    }
                    //printd(5, "LValueHelper::assign() this: %p saving type-rejected value: %p '%s'\n", this, n,
                    //    get_type_name(n));
                    if constexpr (WeakOrOpaque) {
                        if (weak_source.hasNode()) {
                            saveTempRef(weak_source);
                        }
                    }
                    saveTempRef(n);
                    // the containers navigated to reach the target must not keep the entries created for this
                    // assignment
                    rollbackVivification();
                    return -1;
                }
            }
        }
    } catch (std::bad_alloc&) {
        return failAllocationKeepingInput(n, "the conversion of a value for an assignment");
    }

    // a weakly designated container is assigned as a copy of its own (qore#7342): to a local variable while another
    // holder holds it (one that nothing else holds is moved), to any other lvalue always; a weak assignment designates
    // it, and an opaque one keeps the reference
    if constexpr (!WeakOrOpaque) {
        if ((val && val == local_var_lvalue ? qore_weak_shared_local(n) : qore_weak_shared(n))
                // the value of a += of the local, which is what the local takes (keepWeakContainer()), unless the local
                // holds a reference now: no copy is made only if the first flag is set and the second is not
                && (cold_flags & (KeepWeakContainer | LocalHoldsReference)) != KeepWeakContainer) [[unlikely]] {
            // qore_weak_share_copy() takes ownership of n and releases it if copying throws std::bad_alloc;
            // roll back any vivified container entries and report via vl.xsink so compiled code never aborts
            // across extern "C" frames and AST does not keep a vivified list extension (qore#9538, qore#9557)
            try {
                n = qore_weak_share_copy(n, vl.xsink);
            } catch (std::bad_alloc&) {
                rollbackVivification();
                qore_raise_allocation_failure(vl.xsink, "the copy of a container for an assignment");
                return -1;
            }
        }
    }

    if (lvid_set && n.getType() == NT_REFERENCE
        && (lvid_set->find(lvalue_ref::get(reinterpret_cast<const ReferenceNode*>(n.getInternalNode()))->lvalue_id)
            != lvid_set->end())) {
        // a reference is never a container assigned weakly
        assert(!weak_source.hasNode());
        saveTempRef(n);
        int rc = doRecursiveException();
        // as for a rejected type, the containers navigated to reach the target keep no entry for this assignment
        rollbackVivification();
        return rc;
    }

    // Strip narrowed type from hash/list when assigning to hash<auto!>/list<auto!> variables
    // (shared with parameter binding — see QoreTypeInfo::applyNoNarrowCoercion()); the type is tested inline, so that
    // the conversion, which can copy the value, and its failure for lack of memory (qore#8081) are off the normal path
    if (QoreTypeInfo::isNoNarrowContainer(typeInfo)) [[unlikely]] {
        try {
            QoreTypeInfo::applyNoNarrowCoercion(typeInfo, n, vl.xsink, this);
        } catch (std::bad_alloc&) {
            return failAllocationKeepingInput(n, "the conversion of a value for an assignment");
        }
    }

    // a weak or opaque assignment whose value the lvalue's type converted to a copy is refused (qore#7572): every
    // copy, also one that only strips the container's type, which qore#7237 kept the container assigned in place of;
    // a container without a type of its own that the lvalue copied only to tag it is kept in place of the copy
    if constexpr (WeakOrOpaque) {
        try {
            if (weak_source.hasNode()) {
                if (!*vl.xsink && qore_weak_assignment_conversion(weak_source, n, mode == AssignmentMode::Weak,
                        typeInfo, vl.xsink) > 0) {
                    // the copy is released as it is held, and the container assigned takes its place; n holds no value
                    // if the save fails (qore#8081)
                    saveTempRef(n);
                    n = weak_source;
                    weak_source.clear();
                } else {
                    saveTempRef(weak_source);
                }
                if (*vl.xsink) [[unlikely]] {
                    saveTempRef(n);
                    rollbackVivification();
                    return -1;
                }
            }
        } catch (std::bad_alloc&) {
            return failAllocationKeepingInput(n, "a weak assignment");
        }
    }

    // process weak assignment
    // the value replaced by its weak or opaque form is released through the temporary list as it is held, as the
    // target cannot be dereferenced while the lvalue lock is held: a value read through an opaque reference keeps its
    // opaque representation, and releasing it as a plain node would leave its registration with the opaque target
    // registry (see design/dgc.md, "Opaque references")
    if constexpr (WeakOrOpaque) {
        try {
            // room for the saves first: the value is replaced by its weak or opaque form before it is saved (qore#8081)
            reserveTemp(2);
            QoreValue old = n;
            if (mode == AssignmentMode::Weak) {
                if (n.getType() == NT_OBJECT) {
                    n = new WeakReferenceNode(n.get<QoreObject>());
                    saveTemp(old);
                } else if (n.getType() == NT_HASH || n.getType() == NT_LIST) {
                    // the container that the weak reference designates: pinned, or a pinned copy of the container of an
                    // expression, which the helper holds until the caller has taken it as the value of the assignment
                    // (qore#7318)
                    // n no longer holds the value once it is saved, so that a failure that follows does not keep it
                    // again
                    saveTempRef(n);
                    // held until the weak reference is made
                    QoreWeakSourceHold hold;
                    QoreValue target = qore_weak_source_container(old, hold);
                    saveTemp(target);
                    n = target.getType() == NT_HASH
                        ? QoreValue(new WeakHashReferenceNode(target.get<QoreHashNode>(), weak_source_sandbox_made))
                        : QoreValue(new WeakListReferenceNode(target.get<QoreListNode>(), weak_source_sandbox_made));
                }
            } else {
                // an opaque reference keeps the strong reference the value already carries but stores it in
                // a representation the DGC scanner does not follow; the reference taken by the make*()
                // calls replaces the one held by "n"
                if (n.getType() == NT_OBJECT) {
                    n = QoreValue::makeOpaqueObject(n.get<QoreObject>());
                    saveTemp(old);
                } else if (n.getType() == NT_HASH) {
                    n = QoreValue::makeOpaqueHash(n.get<QoreHashNode>());
                    saveTemp(old);
                } else if (n.getType() == NT_LIST) {
                    n = QoreValue::makeOpaqueList(n.get<QoreListNode>());
                    saveTemp(old);
                }
            }
        } catch (std::bad_alloc&) {
            return failAllocationKeepingInput(n, "a weak assignment");
        }
    }

    // perform assignment; room for the save of the value replaced first, if it holds a node (the value that
    // takeIfNode() gives), so that a failure changes nothing (qore#8081); an immediate value needs none; tested inline
    if (val ? val->getInternalNode() != nullptr : qv->isPointer()) {
        try {
            reserveTempKeeping(n);
        } catch (std::bad_alloc&) {
            rollbackVivification();
            if (!vl.xsink) {
                throw;
            }
            qore_raise_allocation_failure(vl.xsink, "an assignment");
            return -1;
        }
    }
    if (val) {
        saveTemp(val->assignAssume(n));
        return 0;
    }
    saveTemp(qv->takeIfNode());
    *qv = n;
    return 0;
}

template <bool Lexical, bool Native>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int LValueHelper::checkTypesMayBind(QoreValue& n, const char* desc,
        LexicalSemanticPolicy policy, const QoreValue& weak_source, AssignmentMode mode) {
    const bool weak = mode == AssignmentMode::Weak;
    // the conversion of a weak or opaque assignment refuses to wrap the value in a new list (qore#7619)
    const bool weak_or_opaque = weak || mode == AssignmentMode::Opaque;
    auto check = [&]() {
        if constexpr (Native) {
            QoreTypeInfo::acceptAssignmentNative(typeInfo, desc, n, vl.xsink, this);
        } else if constexpr (Lexical) {
            if (weak_or_opaque) {
                QoreTypeInfo::acceptAssignmentWeak(typeInfo, desc, n, vl.xsink, policy, weak, this);
            } else {
                QoreTypeInfo::acceptAssignment(typeInfo, desc, n, vl.xsink, policy, this);
            }
        } else {
            if (weak_or_opaque) {
                QoreTypeInfo::acceptAssignmentWeak(typeInfo, desc, n, vl.xsink, weak, this);
            } else {
                QoreTypeInfo::acceptAssignment(typeInfo, desc, n, vl.xsink, this);
            }
        }
    };

    QoreBindRetry* const retry = getBindRetry();
    if (retry && retry->hasConversion() && n.rawBits() == retry->getConverted().rawBits()) {
        // the value was converted with no lock held (qore#9670)
        if (retry->isConvertedFor(QoreStoreConversion::Kind::Assign, typeInfo)) {
            return 0;
        }
        // for another type: the target has changed meanwhile
        const QoreValue source = retry->getConversionSource();
        if (source.rawBits() != n.rawBits()) {
            saveTempRef(n);
            n = source.refSelf();
        }
    }

    // what the check must not run with the locks held: with that of the weak references, all code, which only a
    // container or an iterator needs; with that of an lvalue alone, the methods of an iterator (qore#9672)
    bool may_run_code = false;
    if (holdsWeakWrite()) {
        switch (n.getType()) {
            case NT_LIST:
            case NT_HASH:
            case NT_OBJECT:
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH:
                may_run_code = QoreTypeInfo::convertMayRunCode(typeInfo);
                break;
            default:
                break;
        }
    } else if (vl && canRetry()) {
        may_run_code = QoreTypeInfo::storeReadsIterator(typeInfo, n);
    }

    if (!may_run_code && !QoreTypeInfo::mayBindReference(typeInfo)) {
        // the type binds no reference: its cached byte was not known yet, or it can convert an iterator
        check();
    } else if (!vl && !holdsWeakWrite()) {
        // no lvalue lock is held (a local variable), nor the lock of the changes through weak references, with which no
        // lock of an lvalue is taken (qore#9641): the references are bound inline
        QoreReferenceBindProbeSuspend suspend;
        check();
    } else {
        // the check records the references that it would bind under the lock that this helper holds; if it can need
        // code, it is made on a value that is held twice, so that the operand stays as it is (qore#9670); the helper
        // releases the second reference after its locks, as the release can wait for the lock of another thread
        QoreValue operand;
        std::optional<QoreConversionProbe> code_probe;
        if (may_run_code) {
            // room for the save first (qore#8081)
            reserveTemp();
            operand = n;
            saveTemp(operand.refSelf());
            code_probe.emplace(true);
        }
        QoreReferenceBindProbe probe(retry);
        {
            // the check releases what it has made up to the value that needs code
            CheckReleaseScope releases(may_run_code ? this : nullptr);
            check();
        }
        probe.uninstall();
        const bool needs_code = code_probe && code_probe->needsCode();
        code_probe.reset();
        if (needs_code) {
            // whatever the check ended with: the operand is converted as a whole with no lock held
            vl.xsink->clear();
            probe.pairs.releaseWith(*this);
            saveTempRef(n);
            if (weak_or_opaque) {
                // the conversion would make a copy, which is refused with no code run
                if (weak_source.hasNode()) {
                    const QoreValue container = qore_weak_assign_source_container(weak_source);
                    qore_weak_assignment_refuse_copy(container, weak, typeInfo, vl.xsink);
                } else {
                    qore_refuse_conversion_code(vl.xsink);
                }
                rollbackVivification();
                return -1;
            }
            n = operand.refSelf();
            try {
                return deferConversion(n, QoreStoreConversion::Kind::Assign, typeInfo,
                    value_type_source == QLVTS_HashDecl ? hash_target.decl : nullptr, desc,
                    Lexical ? &policy : nullptr, Native);
            } catch (std::bad_alloc&) {
                return failAllocationKeepingInput(n, "the conversion of a value for an assignment");
            }
        }
        if (probe.recorded()) {
            // a reference to the target itself is refused as without references to bind, and nothing is bound for
            // it (x = \x): the recursive-reference check comes first
            if (lvid_set && n.getType() == NT_REFERENCE
                    && (lvid_set->find(lvalue_ref::get(reinterpret_cast<const ReferenceNode*>(n.getInternalNode()))
                        ->lvalue_id) != lvid_set->end())) {
                probe.pairs.releaseWith(*this);
                saveTempRef(n);
                int rc = *vl.xsink ? -1 : doRecursiveException();
                rollbackVivification();
                return rc;
            }
            // the retry assigns the value converted here, in which the conversion to a copy can no longer be seen: a
            // weak or opaque assignment refuses it now, as assignImpl() does after the check (qore#7572)
            if (weak_source.hasNode() && !*vl.xsink) {
                int conv = qore_weak_assignment_conversion(weak_source, n, weak, typeInfo, vl.xsink);
                if (conv < 0) {
                    probe.pairs.releaseWith(*this);
                    saveTempRef(n);
                    rollbackVivification();
                    return -1;
                }
                if (conv > 0) {
                    // the container assigned takes the place of the copy that only tagged it; the retry tags it again
                    // (n holds no value if the save fails, qore#8081)
                    saveTempRef(n);
                    n = weak_source.refSelf();
                }
            }
            // the value has selected the alternative of a new container of a union already
            return deferBinds(n, probe.pairs, typeInfo);
        }
    }
    if (*vl.xsink) {
        if (value_type_source == QLVTS_HashDecl) {
            typed_hash_decl_private::get(*hash_target.decl)->appendAssignmentContext(vl.xsink);
        }
        saveTempRef(n);
        // the containers navigated to reach the target must not keep the entries created for this assignment
        rollbackVivification();
        return -1;
    }
    return 0;
}

bool LValueHelper::assignmentMayRunCode() const {
    return (holdsWeakWrite() && QoreTypeInfo::convertMayRunCode(typeInfo)) || hasConversion();
}

bool LValueHelper::operandMayRunCodeIntern() const {
    assert(holdsWeakWrite());
    const QoreValue container = getValue();
    switch (container.getType()) {
        case NT_LIST: {
            const QoreTypeInfo* ti = qore_list_private::get(*container.get<const QoreListNode>())->complexTypeInfo;
            return ti && QoreTypeInfo::convertMayRunCode(QoreTypeInfo::getUniqueReturnComplexList(ti));
        }
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*container.get<const QoreHashNode>());
            if (hp->hashdecl) {
                return QoreTypeInfo::convertMayRunCode(hp->hashdecl->getTypeInfo());
            }
            return hp->complexTypeInfo
                && QoreTypeInfo::convertMayRunCode(QoreTypeInfo::getUniqueReturnComplexHash(hp->complexTypeInfo));
        }
        case NT_NOTHING:
        case NT_NULL:
            return QoreTypeInfo::convertMayRunCode(typeInfo);
        default:
            return false;
    }
}

int LValueHelper::deferConversion(QoreValue& n, QoreStoreConversion::Kind kind, const QoreTypeInfo* type,
        const TypedHashDecl* context, const char* desc, const LexicalSemanticPolicy* policy, bool native) {
    // the name of the key, if the value is that of a hash key, as in the check that is made with the lock held
    const q_lvalue_vts_e type_source = desc ? getValueTypeSource(desc) : QLVTS_None;
    // copied first: the name of a key that this store made goes with the key when the store is taken back
    std::string text(desc ? desc : "");
    assert(vl || holdsWeakWrite());
    assert(!*vl.xsink);
    if (!allocBindRetry()) {
        // a store that cannot be made again fails closed
        rollbackVivification();
        qore_refuse_conversion_code(vl.xsink);
        saveTempRef(n);
        return -1;
    }
    // nothing is stored, as in deferBinds()
    leaveStoreUnmade();
    bind_retry->setConversion(n, kind, type, context, std::move(text), type_source, policy, native, *this);
    return -1;
}

int LValueHelper::deferBinds(QoreValue& n, QoreReferenceBindPairList& pairs, const QoreTypeInfo* ti) {
    assert(!pairs.empty());
    if (!allocBindRetry()) {
        // a store that cannot bind outside its locks fails closed: binding here would lock the referenced lvalue
        // under the lock of the target, which can deadlock
        pairs.releaseWith(*this);
        if (!*vl.xsink) {
            vl.xsink->raiseException("REFERENCE-BIND-ERROR", "internal error: a reference element of a value stored "
                "into an lvalue of type '%s' cannot be bound while the lvalue is locked by a store that cannot bind it "
                "after releasing the lock", QoreTypeInfo::getName(typeInfo));
        }
        saveTempRef(n);
        rollbackVivification();
        return -1;
    }
    // nothing is stored: the entries created to reach the target are removed, the target, its member notifications and
    // its write-back are left as they are, and the retry of the store takes the value, the references and any exception
    // that the check raised after it recorded them; the store site leaves this helper, which releases the locks, and
    // QoreBindRetry::again() binds the references and has the store made again.  -1 is returned with no exception:
    // every caller of assign() already stops at a non-zero return value without storing, so no intermediate code needs
    // a new result code, and the store site tells a store made again from a failure with its retry
    leaveStoreUnmade();
    bind_retry->setPending(n, pairs, *vl.xsink, ti, *this);
    assert(!*vl.xsink);
    return -1;
}

bool LValueHelper::allocBindRetry() {
    if (cold_flags & BindRetrySet) {
        return true;
    }
    if (!(cold_flags & BindRetryEnabled) && !assignment_only) {
        return false;
    }
    // the retry of a store site that has one (it enabled it, or the helper is that of an assignment) is allocated only
    // when it is needed: the normal path of the store costs nothing for it; the store site takes it after assign()
    // failed (isBindPending())
    bind_retry = new QoreBindRetry;
    cold_flags |= ColdBindRetryAllocated;
    return true;
}

void LValueHelper::leaveStoreUnmade() {
    // Keep accessor reads across a static variable as well: binding a reference can retry even a store
    // through a strong reference (qore#9684).
    rollbackVivification();
    if (holdsWeakWrite() || static_var_lvalue) [[unlikely]] {
        keepGateValues();
    }
    dropWriteBack();
    dropMemberNotifications();
}

QORE_INTERN_COLD void LValueHelper::deferOperandCopy(QoreObject* o) {
    assert(holdsAnyLock());
    // the store site has a retry: it tests isBindPending() after the operation
    assert(cold_flags & (BindRetrySet | BindRetryEnabled));
    if (!(cold_flags & BindRetrySet)) {
        bind_retry = new QoreBindRetry;
        cold_flags |= ColdBindRetryAllocated;
    }
    // nothing is stored, as in deferBinds()
    rollbackVivification();
    keepGateValues();
    dropWriteBack();
    dropMemberNotifications();
    bind_retry->setOperandCopy(o, vl.xsink);
}

QORE_INTERN_COLD void LValueHelper::keepGateValues() {
    assert(cold_flags & BindRetrySet);
    std::vector<MemberLValue*> path;
    for (MemberLValue* m = member_lvalue.get(); m; m = m->prev.get()) {
        // the value of the target of an assignment is not read
        if (m->value_read) {
            path.push_back(m);
        }
    }
    // the values in the order in which the path read them; the first ones are those that the retry has already
    size_t kept = bind_retry->startGateValues(vl.xsink);
    assert(kept <= path.size());
    for (size_t i = path.size(); i > kept; --i) {
        MemberLValue& m = *path[i - kept - 1];
        bind_retry->addGateValue(*m.object, m.static_var, m.static_var ? nullptr : m.member.c_str(),
            m.accessor_info, *m.value);
    }
}

QORE_INTERN_COLD void LValueHelper::dropWriteBack() {
    member_lvalue_modified = false;
    // The path still owns the values until the locks have been released.
    static_var_lvalue = nullptr;
}

bool qore_container_store_needs_probe(const QoreValue& container, const QoreValue& operand) {
    switch (container.isPlainPointer() ? container.getPtr()->getType() : container.getType()) {
        case NT_LIST: {
            const qore_list_private* lp = qore_list_private::get(*container.get<const QoreListNode>());
            return lp->elementStoreNeedsProbe(operand, true);
        }
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*container.get<const QoreHashNode>());
            if (hp->hashdecl) {
                const QoreTypeInfo* ti = hp->hashdecl->getTypeInfo();
                return QoreTypeInfo::storeNeedsProbe(ti, ti, operand, true);
            }
            return hp->complexTypeInfo && QoreTypeInfo::storeNeedsProbe(
                QoreTypeInfo::getUniqueReturnComplexHash(hp->complexTypeInfo), hp->complexTypeInfo, operand, true);
        }
        default:
            return false;
    }
}

//! returns the element type of the list that push and unshift make for an lvalue of the type \a vti with no value
/** The operation assigns the lvalue an empty list (see QorePushOperatorNode), which a union converts to one of its list
    types: found by converting an empty list in the same way.

    @return nullptr if the list has no element type, or one that needs no check
*/
static const QoreTypeInfo* qore_list_push_nothing_element(const QoreTypeInfo* vti) {
    if (const QoreTypeInfo* eti = QoreTypeInfo::getReturnComplexListOrNothing(vti)) {
        return eti;
    }
    if (QoreTypeInfo::getStoreCheckIntern(vti) == QoreTypeInfo::StoreCheckPlain) {
        return nullptr;
    }
    // the operation raises the exception if the type takes no list
    ExceptionSink check_xsink;
    ValueHolder list(new QoreListNode(static_cast<const QoreTypeInfo*>(nullptr)), &check_xsink);
    QoreTypeInfo::acceptAssignment(vti, "<lvalue>", *list, &check_xsink);
    const QoreTypeInfo* cti = !check_xsink && list->getType() == NT_LIST
        ? qore_list_private::get(*list->get<const QoreListNode>())->complexTypeInfo.get()
        : nullptr;
    check_xsink.clear();
    return cti ? QoreTypeInfo::getUniqueReturnComplexList(cti) : nullptr;
}

QORE_INTERN_NOINLINE bool qore_list_push_nothing_needs_probe(const LValueHelper& lvh, const QoreValue& operand) {
    // see QorePushOperatorNode: an "auto" lvalue is given a list of "auto" elements, which binds nothing
    const QoreTypeInfo* vti = lvh.getNewListTypeInfo();
    if (vti == autoTypeInfo) {
        return false;
    }
    if (QoreTypeInfo::getStoreCheckIntern(vti) != QoreTypeInfo::StoreCheckBind) {
        // most values hold no object: no need to find the type of the elements
        unsigned entries = QoreTypeInfo::StoreEntriesMax;
        if (!QoreTypeInfo::valueMayHoldIterator(operand, entries)) {
            return false;
        }
    }
    if (!QoreTypeInfo::parseAcceptsReturns(vti, NT_LIST)) {
        return false;
    }
    return QoreTypeInfo::storeNeedsProbe(qore_list_push_nothing_element(vti),
            get_or_nothing_base_type(vti), operand, false);
}

//! copies the members of the object \a operand that += on a hash merges, for the check of their values (qore#7391)
/** The members are read as the operation reads them: under the object's read lock, or with the lock that the helper
    holds already if the object is the one whose member is the lvalue (qore#7107).  The copy is an untyped hash, whose
    merge checks nothing; it is released after the locks of the helper.

    @return the copy, or nullptr if the members could not be read: the operation raises the error then; also nullptr if
    the lvalue holds a lock: the store is then made again with a copy that is made with no lock held
    (LValueHelper::deferOperandCopy(), qore#9641, qore#9672)
*/
static QoreHashNode* qore_container_store_object_members(LValueHelper& lvh, const QoreValue& operand,
        ExceptionSink* xsink) {
    const qore_object_private* op = qore_object_private::get(*operand.get<const QoreObject>());
    const bool held = qore_auto_vlock_ops(&lvh.getAutoVLock()).getRWL() == &op->rml;
    if (!held && lvh.holdsAnyLock()) [[unlikely]] {
        lvh.deferOperandCopy(const_cast<QoreObject*>(operand.get<const QoreObject>()));
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> members(new QoreHashNode(autoTypeInfo), xsink);
    {
        // a new hash replaces no value
        SafeDerefHelper sdh(xsink);
        if (held) {
            op->mergeDataToHashHeld(*members, sdh, xsink);
        } else {
            op->mergeDataToHash(*members, sdh, xsink);
        }
    }
    if (*xsink) {
        lvh.saveTemp(members.release());
        return nullptr;
    }
    QoreHashNode* rv = *members;
    lvh.saveTemp(members.release());
    return rv;
}

//! returns true if the check of a value of \a operand for a container would read an iterator (qore#9672)
/** @param list true if the container is a list, false if it is a hash and \a operand a hash
    @param merge true if the elements of a list operand are stored
    @param ti the type of the elements or members, or nullptr
    @param hd the hashdecl of the container, or nullptr
*/
static bool qore_container_store_reads_iterator(const QoreValue& operand, bool merge, bool list,
        const QoreTypeInfo* ti, const TypedHashDecl* hd) {
    // for all elements together: they can hold the same lists and hashes
    QoreStoreContainers found;
    if (list) {
        if (!merge || operand.getType() != NT_LIST) {
            return QoreTypeInfo::storeReadsIterator(ti, operand, found);
        }
        // no other thread changes the operand through a weak reference while it is read (qore#9670)
        QoreWeakReadGuard guard(qore_list_private::get(*operand.get<const QoreListNode>())->weak_holders);
        ConstListIterator i(operand.get<const QoreListNode>());
        while (i.next()) {
            if (QoreTypeInfo::storeReadsIterator(ti, i.getValue(), found)) {
                return true;
            }
        }
        return false;
    }
    QoreWeakReadGuard guard(qore_hash_private::get(*operand.get<const QoreHashNode>())->weak_holders);
    ConstHashIterator i(operand.get<const QoreHashNode>());
    while (i.next()) {
        const QoreTypeInfo* mti = ti;
        if (hd) {
            const HashDeclMemberInfo* m = typed_hash_decl_private::get(*hd)->findMember(i.getKey());
            if (!m) {
                continue;
            }
            mti = m->getTypeInfo();
        }
        if (QoreTypeInfo::storeReadsIterator(mti, i.get(), found)) {
            return true;
        }
    }
    return false;
}

int qore_container_store_probe(LValueHelper& lvh, QoreValue& operand, bool merge,
        const LexicalSemanticPolicy* policy, std::optional<QoreReferenceBindProbe>& probe) {
    assert(!probe);
    const bool locked = lvh.vl || lvh.holdsWeakWrite();
    if (!locked && !lvh.hasConversion()) {
        // no lvalue lock is held, nor that of the changes through weak references (qore#9641): the operation binds the
        // references itself
        return 0;
    }
    const QoreValue container = lvh.getValue();
    // a list, or the element type of the list that the operation makes for an lvalue with no value
    const qore_list_private* lp = nullptr;
    const QoreTypeInfo* list_elem = nullptr;
    // the hashdecl or the value type of a hash, or of the hash that the operation makes for an lvalue with no value
    const TypedHashDecl* hd = nullptr;
    const QoreTypeInfo* hash_value = nullptr;
    bool is_list = false;
    bool is_hash = false;
    switch (container.getType()) {
        case NT_LIST:
            lp = qore_list_private::get(*container.get<const QoreListNode>());
            if (const QoreTypeInfo* cti = lp->complexTypeInfo) {
                list_elem = QoreTypeInfo::getUniqueReturnComplexList(cti);
            }
            is_list = true;
            break;
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*container.get<const QoreHashNode>());
            hd = hp->hashdecl;
            if (!hd && hp->complexTypeInfo) {
                hash_value = QoreTypeInfo::getUniqueReturnComplexHash(hp->complexTypeInfo);
            }
            is_hash = true;
            break;
        }
        case NT_NOTHING:
        case NT_NULL: {
            // the operation stores the default value of the lvalue's type first (+=), or an empty list (push,
            // unshift); += to a new container of a union assigns its operand, which looks for an iterator itself
            const QoreTypeInfo* ti = merge ? lvh.getTypeInfo() : lvh.getNewListTypeInfo();
            if ((list_elem = merge ? QoreTypeInfo::getReturnComplexListOrNothing(ti)
                    : qore_list_push_nothing_element(ti))) {
                is_list = true;
            } else if ((hd = QoreTypeInfo::getUniqueReturnHashDecl(get_or_nothing_base_type(ti)))) {
                is_hash = true;
            } else if ((hash_value = QoreTypeInfo::getReturnComplexHashOrNothing(ti))) {
                is_hash = true;
            }
            break;
        }
        default:
            break;
    }
    if (lvh.hasConversion()) [[unlikely]] {
        // the members of an object were converted, but the target is no hash any more, or the other way round: the
        // operation takes the other value (qore_plus_equals_take_operand_copy(), qore#9672)
        lvh.getBindRetry()->checkConversionSource(operand, is_hash, lvh);
        if (!locked && !lvh.hasConversion()) {
            return 0;
        }
    }
    const QoreBindRetry* conversion = lvh.hasConversion() ? lvh.getBindRetry() : nullptr;
    // the type that the values are converted for, and how (qore#9670)
    const QoreTypeInfo* const type = is_list ? list_elem : (hd ? hd->getTypeInfo() : hash_value);
    const QoreStoreConversion::Kind kind = is_list
        ? (merge ? QoreStoreConversion::Kind::ListMerge : QoreStoreConversion::Kind::Element)
        : (hd ? QoreStoreConversion::Kind::HashDeclMerge : QoreStoreConversion::Kind::HashMerge);
    bool converted = false;
    if (conversion) {
        // converted with no lock held; if the container has another type now, the values are checked again, those of
        // the operand itself unless the conversion read an iterator
        converted = (is_list || is_hash) && conversion->isConvertedFor(kind, type);
        operand = converted ? conversion->getConverted() : conversion->getConversionSource();
        // the values that member initializers gave have not been prepared for a registered graph
        if (lvh.needsRegisteredDetach()) {
            QoreValue detached = operand.refSelf();
            const int rc = lvh.detachRegisteredStore(detached);
            lvh.saveTemp(detached);
            if (rc) {
                return -1;
            }
            operand = detached;
        }
        if (!locked) {
            return 0;
        }
    }

    // a hash takes the members of a hash operand or of an object operand (+=), and an lvalue of another type is
    // assigned the operand by the operation, whose assignment binds outside the lock itself
    qore_type_t ot = operand.getType();
    if (!is_list && !(is_hash && (ot == NT_HASH || (merge && ot == NT_OBJECT)))) {
        return 0;
    }
    const signed char store_check = QoreTypeInfo::getStoreCheckIntern(type);
    const bool may_bind = store_check == QoreTypeInfo::StoreCheckBind;
    bool may_run_code = !converted && lvh.holdsWeakWrite() && QoreTypeInfo::convertMayRunCode(type);
    if (!converted && !lvh.holdsWeakWrite() && store_check != QoreTypeInfo::StoreCheckPlain && lvh.canRetry()) {
        // with the lock of an lvalue alone: only an iterator is not read (qore#9672)
        QoreValue values = operand;
        if (ot == NT_OBJECT && !is_list) {
            ExceptionSink check_xsink;
            values = qore_container_store_object_members(lvh, operand, &check_xsink);
            check_xsink.clear();
            if (lvh.isRetryPending()) {
                // the members of the operand are copied first, and the store is made again with them
                return -1;
            }
        }
        may_run_code = !values.isNothing()
            && qore_container_store_reads_iterator(values, merge, is_list, type, hd);
    }
    if (!may_bind && !may_run_code) {
        return 0;
    }

    probe.emplace(lvh.getBindRetry());
    std::optional<QoreConversionProbe> code_probe;
    if (may_run_code) {
        code_probe.emplace(true);
    }
    // the check ends where a conversion would run code
    auto needs_code = [&code_probe]() -> bool {
        return code_probe && code_probe->needsCode();
    };
    if (!converted) {
        // it releases what it has made up to that value
        LValueHelper::CheckReleaseScope releases(may_run_code ? &lvh : nullptr);
        // the values are checked as the operation checks them, each on a reference of its own, which is released after
        // the locks of the helper; the exceptions of this check are dropped: the operation raises them itself, but for
        // one of the thread: it can be gone when the operation is made, which would find another reason to refuse the
        // value then, such as code that the conversion cannot run with the lock held
        ExceptionSink check_xsink;
        if (is_list) {
            auto check = [&](const QoreValue& value) {
                ValueHolder holder(value.refSelf(), &check_xsink);
                if (lp) {
                    if (policy) {
                        lp->checkVal(holder, nullptr, &check_xsink, *policy);
                    } else {
                        lp->checkVal(holder, &check_xsink);
                    }
                } else {
                    // as qore_list_private::checkVal() checks a value for the list that the operation makes
                    const QoreTypeInfo* src_ti = holder->getTypeInfo();
                    if (QoreTypeInfo::hasType(list_elem)
                            && !QoreTypeInfo::storesListElementUnchecked(list_elem, src_ti, *holder)) {
                        QoreValue v(holder.release());
                        if (policy) {
                            QoreTypeInfo::acceptAssignment(list_elem, "<list element assignment>", v, &check_xsink,
                                *policy, QLVTS_List);
                        } else {
                            QoreTypeInfo::acceptAssignment(list_elem, "<list element assignment>", v, &check_xsink,
                                QLVTS_List);
                        }
                        holder = v;
                    }
                }
                lvh.saveTemp(holder.release());
            };
            if (merge && ot == NT_LIST) {
                ConstListIterator i(lvh.getOperandForRead<qore_list_private>(operand.get<const QoreListNode>()));
                while (!check_xsink && !needs_code() && i.next()) {
                    check(i.getValue());
                }
            } else {
                check(operand);
            }
        } else {
            // the members of an object operand are checked as those of a hash operand (qore#7391)
            const QoreHashNode* h = ot == NT_OBJECT
                ? qore_container_store_object_members(lvh, operand, &check_xsink)
                : lvh.getOperandForRead<qore_hash_private>(operand.get<const QoreHashNode>());
            if (h) {
                ConstHashIterator i(h);
                // the operation goes on after a value that it refuses
                while (!needs_code() && !qore_conversion_ended_by_thread(check_xsink) && i.next()) {
                    check_xsink.clear();
                    const QoreTypeInfo* member_type;
                    if (hd) {
                        const HashDeclMemberInfo* m = typed_hash_decl_private::get(*hd)->findMember(i.getKey());
                        // a key that the hashdecl does not declare is refused by the operation
                        if (!m) {
                            continue;
                        }
                        member_type = m->getTypeInfo();
                    } else {
                        member_type = hash_value;
                    }
                    ValueHolder holder(i.getReferenced(), &check_xsink);
                    QoreValue v(holder.release());
                    if (policy) {
                        QoreTypeInfo::acceptInputKey(member_type, i.getKey(), v, &check_xsink, *policy);
                    } else {
                        QoreTypeInfo::acceptInputKey(member_type, i.getKey(), v, &check_xsink);
                    }
                    holder = v;
                    lvh.saveTemp(holder.release());
                }
            }
        }
        if (!needs_code() && qore_conversion_ended_by_thread(check_xsink)) [[unlikely]] {
            lvh.vl.xsink->assimilate(check_xsink);
            code_probe.reset();
            probe.reset();
            return -1;
        }
        check_xsink.clear();
    }
    probe->uninstall();
    if (needs_code()) [[unlikely]] {
        // the operand is converted as a whole with no lock held, and the store is made again (qore#9670)
        code_probe.reset();
        probe->pairs.releaseWith(lvh);
        probe.reset();
        if (ot == NT_OBJECT && !is_list) {
            // the members of the object that holds the lvalue were read with its lock: they are copied for the next
            // rounds as those of another object, so that the operation takes the object if the code changes the target
            // (qore_plus_equals_take_operand_copy(), qore#9672)
            lvh.deferOperandCopy(const_cast<QoreObject*>(operand.get<const QoreObject>()));
            return -1;
        }
        QoreValue n = operand.refSelf();
        try {
            return lvh.deferConversion(n, kind, type, nullptr, nullptr, policy, false);
        } catch (std::bad_alloc&) {
            return lvh.failAllocationKeepingInput(n, "the conversion of a value for a container");
        }
    }
    code_probe.reset();
    if (lvh.isRetryPending()) [[unlikely]] {
        // the members of the operand are copied first, and the store is made again with them (qore#9641)
        probe.reset();
        return -1;
    }
    if (probe->recorded()) {
        // the operation is made again after the references have been bound; it takes its operand again
        QoreValue none;
        // No type is taken again: the operation finds the container of its next round itself.  If that is a new one of
        // a union, the empty list of push and unshift selects its alternative, as getNewListTypeInfo() tells the
        // probe of that round (qore#9672)
        lvh.deferBinds(none, probe->pairs, nullptr);
        probe.reset();
        return -1;
    }
    if (!may_bind) {
        probe.reset();
        return 0;
    }
    // installed again for the operation, whose check finds the same references, which need no bind or were bound
    // already; a reference that needs a bind anyway is refused by the operation's check before it stores the value
    probe.reset();
    probe.emplace(lvh.getBindRetry(), true);
    return 0;
}

//! returns true if an operation's result is stored converted to the lvalue's declared type
/** a typed lvalue holds only its declared type: the result is stored as an assignment of the result would store it
    (ex: a float result converted to a number for a number lvalue, an int result to a float for a float lvalue)
*/
static bool is_typed_lvalue_type(const QoreTypeInfo* ti) {
    return QoreTypeInfo::hasType(ti);
}

bool LValueHelper::intResultNeedsConversion() const {
    if (cold_flags & ColdUnionChoice) [[unlikely]] {
        return true;
    }
    return typeInfo && is_typed_lvalue_type(typeInfo)
        && QoreTypeInfo::parseReturnsInline(typeInfo, NT_INT) == QTI_NOT_EQUAL
        && QoreTypeInfo::parseAccepts(typeInfo, bigIntTypeInfo);
}

int64 LValueHelper::storeIntResult(int64 newVal, const char* desc) {
    // the assignment converts the value to the lvalue's type
    assign(QoreValue(newVal), desc);
    return newVal;
}

bool LValueHelper::floatResultNeedsConversion() const {
    if (cold_flags & ColdUnionChoice) [[unlikely]] {
        return true;
    }
    return typeInfo && is_typed_lvalue_type(typeInfo)
        && QoreTypeInfo::parseReturns(typeInfo, NT_FLOAT) == QTI_NOT_EQUAL
        && QoreTypeInfo::parseAccepts(typeInfo, floatTypeInfo);
}

double LValueHelper::storeFloatResult(double newVal, const char* desc) {
    // the assignment converts the value to the lvalue's type
    assign(QoreValue(newVal), desc);
    return newVal;
}

bool LValueHelper::numberResultNeedsConversion() const {
    if (cold_flags & ColdUnionChoice) [[unlikely]] {
        return true;
    }
    return typeInfo && is_typed_lvalue_type(typeInfo)
        && QoreTypeInfo::parseReturns(typeInfo, NT_NUMBER) == QTI_NOT_EQUAL
        && QoreTypeInfo::parseAccepts(typeInfo, numberTypeInfo);
}

int LValueHelper::storeNumberResult(QoreNumberNode* n, const char* desc) {
    // the assignment converts the value to the lvalue's type and takes the reference
    return assign(QoreValue(n), desc);
}

int LValueHelper::makeIntVal(const char* desc) {
    member_lvalue_modified = true;
    assert(val);
    // the type is checked first: isInt() gives an lvalue with no value the int 0, which its type may not accept
    if (val->getType() != NT_INT && typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, bigIntTypeInfo)) {
        // the 4th arg to doTypeException() is needed only for the type
        typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1), vl.xsink);
        write_rejected = true;
        return -1;
    }

    if (val->isInt()) {
        return 0;
    }

    if (typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, bigIntTypeInfo)) {
        // the 4th arg to doTypeException() is needed only for the type
        typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1), vl.xsink);
        write_rejected = true;
        return -1;
    }

    // room for the save first: the conversion replaces the value before it is saved (qore#8081)
    reserveTemp();
    saveTemp(val->makeInt());
    return 0;
}

int LValueHelper::makeIntQv(const char* desc) {
    member_lvalue_modified = true;
    assert(qv);
    // an inline int, the common case, is checked without the type lookup
    if (qv->isInt()) {
        return 0;
    }
    // a member of an int enum has the base type int, but it is an enum value, which the operation replaces with a
    // plain int: the lvalue's type is checked for it, as an enum type refuses a plain int (qore#6197)
    if (!qv->isEnum() && qv->getType() == NT_INT) {
        return 0;
    }

    if (typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, bigIntTypeInfo)) {
        // the 4th arg to doTypeException() is needed only for the type
        typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1), vl.xsink);
        write_rejected = true;
        return -1;
    }

    // room for the save first: the conversion replaces the value before it is saved (qore#8081)
    reserveTemp();
    saveTemp(qv->assign(qv->getAsBigInt()));
    return 0;
}

int LValueHelper::makeFloat(const char* desc) {
    member_lvalue_modified = true;
    assert(val || qv);
    if (val) {
        // the type is checked first: isFloat() gives an lvalue with no value the float 0.0, which its type may not
        // accept (ex: int, timeout)
        if (val->getType() != NT_FLOAT && typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, floatTypeInfo)) {
            // the 4th arg to doTypeException() is needed only for the type
            typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1.0), vl.xsink);
            write_rejected = true;
            return -1;
        }

        if (val->isFloat()) {
            return 0;
        }

        if (typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, floatTypeInfo)) {
            // the 4th arg to doTypeException() is needed only for the type
            typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1.0), vl.xsink);
            write_rejected = true;
            return -1;
        }

        // room for the save first: the conversion replaces the value before it is saved (qore#8081)
        reserveTemp();
        saveTemp(val->makeFloat());
    } else {
        // an inline float; a member of a float enum is an enum value, which the operation replaces with a plain float
        // (see makeIntQv())
        if (qv->isFloat()) {
           return 0;
        }

        // the lvalue must accept the float result, as for the value case above
        if (typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, floatTypeInfo)) {
            // the 4th arg to doTypeException() is needed only for the type
            typeInfo->doTypeException("lvalue", 0, desc, QoreValue(1.0), vl.xsink);
            write_rejected = true;
            return -1;
        }

        // room for the save first: the conversion replaces the value before it is saved (qore#8081)
        reserveTemp();
        saveTemp(qv->assign(qv->getAsFloat()));
    }

    return 0;
}

int LValueHelper::makeNumber(const char* desc) {
    member_lvalue_modified = true;
    assert(val || qv);
    if ((val && val->type == QV_Node && val->getType() == NT_NUMBER)
            || (qv && !qv->isEnum() && qv->getType() == NT_NUMBER)) {
        return 0;
    }

    if (typeInfo && !QoreTypeInfo::parseAccepts(typeInfo, numberTypeInfo)) {
            // the 4th arg to doTypeException() is needed only for the type
        typeInfo->doTypeException("lvalue", 0, desc, QoreValue(ZeroNumber), vl.xsink);
        write_rejected = true;
        return -1;
    }

    if (val) {
        // room for the save first: the conversion replaces the value before it is saved (qore#8081)
        reserveTemp();
        saveTemp(val->makeNumber());
    } else {
        // room for the save first: the conversion replaces the value before it is saved (qore#8081)
        reserveTemp();
        saveTemp(qv->assign(new QoreNumberNode(*qv)));
    }
    return 0;
}

int64 LValueHelper::plusEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_add(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->plusEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_add(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::minusEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_sub(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->minusEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_sub(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::multiplyEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_mul(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->multiplyEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_mul(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::divideEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_div(getAsBigInt(), va), desc);
    }
    assert(va);
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->divideEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_div(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::orEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(getAsBigInt() | va, desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->orEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qv->getAsBigInt() | va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::xorEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(getAsBigInt() ^ va, desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->xorEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qv->getAsBigInt() ^ va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::modulaEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_mod(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->modulaEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_mod(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::andEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(getAsBigInt() & va, desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->andEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qv->getAsBigInt() & va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::shiftLeftEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_shl(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->shiftLeftEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_shl(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::shiftRightEqualsBigInt(int64 va, const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_shr(getAsBigInt(), va), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->shiftRightEqualsBigInt(va);
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 newVal = qore_int_shr(qv->getAsBigInt(), va);
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

int64 LValueHelper::preIncrementBigInt(const char* desc) {
    return preIncrementBigIntInline(desc);
}

int64 LValueHelper::preDecrementBigInt(const char* desc) {
    if (intResultNeedsConversion()) {
        return storeIntResult(qore_int_sub(getAsBigInt(), 1), desc);
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->preDecrementBigInt();
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    // computed from the old value, as in postDecrementBigInt(): the compiler keeps one register less than for a new
    // value that is both stored and returned
    int64 oldVal = qv->getAsBigInt();
    saveTempKept(*qv);
    qv->set(qore_int_sub(oldVal, 1));
    return qore_int_sub(oldVal, 1);
}

int64 LValueHelper::postIncrementBigInt(const char* desc) {
    if (intResultNeedsConversion()) {
        int64 oldVal = getAsBigInt();
        storeIntResult(qore_int_add(oldVal, 1), desc);
        return oldVal;
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        assert(val->isInt());
        return val->postIncrementBigInt();
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 oldVal = qv->getAsBigInt();
    saveTempKept(*qv);
    qv->set(qore_int_add(oldVal, 1));
    return oldVal;
}

int64 LValueHelper::postDecrementBigInt(const char* desc) {
    if (intResultNeedsConversion()) {
        int64 oldVal = getAsBigInt();
        storeIntResult(qore_int_sub(oldVal, 1), desc);
        return oldVal;
    }
    if (val) {
        if (makeIntVal(desc)) {
            return 0;
        }
        return val->postDecrementBigInt();
    }
    if (makeIntQv(desc)) {
        return 0;
    }
    int64 oldVal = qv->getAsBigInt();
    saveTempKept(*qv);
    qv->set(qore_int_sub(oldVal, 1));
    return oldVal;
}

double LValueHelper::preIncrementFloat(const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() + 1.0, desc);
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->preIncrementFloat();
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() + 1.0;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

double LValueHelper::preDecrementFloat(const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() - 1.0, desc);
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->preDecrementFloat();
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() - 1.0;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

double LValueHelper::postIncrementFloat(const char* desc) {
    if (floatResultNeedsConversion()) {
        double oldVal = getAsFloat();
        storeFloatResult(oldVal + 1.0, desc);
        return oldVal;
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->postIncrementFloat();
    }
    if (makeFloat(desc))
        return 0.0;
    double oldVal = qv->getAsFloat();
    saveTempKept(*qv);
    qv->set(oldVal + 1.0);
    return oldVal;
}

double LValueHelper::postDecrementFloat(const char* desc) {
    if (floatResultNeedsConversion()) {
        double oldVal = getAsFloat();
        storeFloatResult(oldVal - 1.0, desc);
        return oldVal;
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->postDecrementFloat();
    }
    if (makeFloat(desc))
        return 0.0;
    double oldVal = qv->getAsFloat();
    saveTempKept(*qv);
    qv->set(oldVal - 1.0);
    return oldVal;
}

double LValueHelper::plusEqualsFloat(double va, const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() + va, desc);
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->plusEqualsFloat(va);
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() + va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

double LValueHelper::minusEqualsFloat(double va, const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() - va, desc);
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->minusEqualsFloat(va);
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() - va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

double LValueHelper::multiplyEqualsFloat(double va, const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() * va, desc);
    }
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->multiplyEqualsFloat(va);
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() * va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

double LValueHelper::divideEqualsFloat(double va, const char* desc) {
    if (floatResultNeedsConversion()) {
        return storeFloatResult(getAsFloat() / va, desc);
    }
    assert(va);
    if (val) {
        if (makeFloat(desc))
            return 0.0;
        return val->divideEqualsFloat(va);
    }
    if (makeFloat(desc))
        return 0.0;
    double newVal = qv->getAsFloat() / va;
    saveTempKept(*qv);
    qv->set(newVal);
    return newVal;
}

void LValueHelper::preIncrementNumber(const char* desc) {
    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::inc(*nn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n) {
        qore_number_private::inc(*n);
    }
}

void LValueHelper::preDecrementNumber(const char* desc) {
    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::dec(*nn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n) {
        qore_number_private::dec(*n);
    }
}

QoreNumberNode* LValueHelper::postIncrementNumber(bool ref_rv, const char* desc) {
    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        SimpleRefHolder<QoreNumberNode> rv(ref_rv ? new QoreNumberNode(*nn) : nullptr);
#ifdef DEBUG
        number_old_value_copy_count += ref_rv;
#endif
        qore_number_private::inc(*nn);
        if (storeNumberResult(n.release(), desc)) {
            // the lvalue's type refused the result: no old value is returned
            return nullptr;
        }
        return rv.release();
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (!n)
        return nullptr;
    QoreNumberNode* rv = ref_rv ? new QoreNumberNode(*n) : 0;
#ifdef DEBUG
    number_old_value_copy_count += ref_rv;
#endif
    qore_number_private::inc(*n);
    return rv;
}

QoreNumberNode* LValueHelper::postDecrementNumber(bool ref_rv, const char* desc) {
    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        SimpleRefHolder<QoreNumberNode> rv(ref_rv ? new QoreNumberNode(*nn) : nullptr);
#ifdef DEBUG
        number_old_value_copy_count += ref_rv;
#endif
        qore_number_private::dec(*nn);
        if (storeNumberResult(n.release(), desc)) {
            // the lvalue's type refused the result: no old value is returned
            return nullptr;
        }
        return rv.release();
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (!n)
        return nullptr;
    QoreNumberNode* rv = ref_rv ? new QoreNumberNode(*n) : 0;
#ifdef DEBUG
    number_old_value_copy_count += ref_rv;
#endif
    qore_number_private::dec(*n);
    return rv;
}

void LValueHelper::plusEqualsNumber(QoreValue r, const char* desc) {
    SimpleRefHolder<QoreNumberNode> rn_holder;
    QoreNumberNode* rn;
    // a number operand is a node (an enum is converted below, by its base value)
    const AbstractQoreNode* r_node = r.isPointer() ? r.get<const AbstractQoreNode>() : nullptr;
    if (r_node && r_node->getType() == NT_NUMBER) {
        rn = const_cast<QoreNumberNode*>(static_cast<const QoreNumberNode*>(r_node));
    } else if (r.isChar()) {
        // += adds a char as its one-character string is
        SimpleRefHolder<QoreStringNode> str(qore_plus_equals_char_string(r));
        rn_holder = (rn = new QoreNumberNode(QoreValue(*str)));
    } else {
        rn_holder = (rn = new QoreNumberNode(r));
    }

    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::plusEquals(*nn, *rn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n)
        qore_number_private::plusEquals(*n, *rn);
}

void LValueHelper::minusEqualsNumber(QoreValue r, const char* desc) {
    SimpleRefHolder<QoreNumberNode> rn_holder;
    QoreNumberNode* rn;
    if (r.getType() == NT_NUMBER)
        rn = r.get<QoreNumberNode>();
    else
        rn_holder = (rn = new QoreNumberNode(r));

    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::minusEquals(*nn, *rn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n)
        qore_number_private::minusEquals(*n, *rn);
}

void LValueHelper::multiplyEqualsNumber(QoreValue r, const char* desc) {
    SimpleRefHolder<QoreNumberNode> rn_holder;
    QoreNumberNode* rn;
    if (r.getType() == NT_NUMBER)
        rn = r.get<QoreNumberNode>();
    else
        rn_holder = (rn = new QoreNumberNode(r));

    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::multiplyEquals(*nn, *rn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n)
        qore_number_private::multiplyEquals(*n, *rn);
}

void LValueHelper::divideEqualsNumber(QoreValue r, const char* desc) {
    SimpleRefHolder<QoreNumberNode> rn_holder;
    QoreNumberNode* rn;
    if (r.getType() == NT_NUMBER)
        rn = r.get<QoreNumberNode>();
    else
        rn_holder = (rn = new QoreNumberNode(r));

    if (numberResultNeedsConversion()) {
        QoreNumberNode* nn = new QoreNumberNode(getValue());
        SimpleRefHolder<QoreNumberNode> n(nn);
        qore_number_private::divideEquals(*nn, *rn);
        storeNumberResult(n.release(), desc);
        return;
    }
    QoreNumberNode* n = ensureUniqueNumber(desc);
    if (n)
        qore_number_private::divideEquals(*n, *rn);
}

QoreValue LValueHelper::removeValue(bool for_del) {
    member_lvalue_modified = true;
    if (val)
        return val->removeValue(for_del);

    return qv->assignNothing();
}

QoreValue LValueHelper::remove(bool& static_assignment) {
    member_lvalue_modified = true;
    assert(!static_assignment);
    if (val)
        return val->remove(static_assignment);

    QoreValue rv = *qv;
    qv->clear();
    return rv;
}

LValueRemoveHelper::LValueRemoveHelper(const QoreValue& exp, ExceptionSink* n_xsink, bool fd) : xsink(n_xsink), for_del(fd) {
    try {
        doRemove(exp);
    } catch (...) {
        // the destructor does not run when the constructor is left with an exception (qore#7763)
        releaseRemoved();
        throw;
    }
}

LValueRemoveHelper::LValueRemoveHelper(LocalVar& var, ExceptionSink* n_xsink, bool fd) : xsink(n_xsink), for_del(fd) {
    try {
        var.remove(*this);
    } catch (...) {
        // the destructor does not run when the constructor is left with an exception (qore#7763)
        releaseRemoved();
        throw;
    }
}

LValueRemoveHelper::LValueRemoveHelper(const ReferenceNode& ref, ExceptionSink* n_xsink, bool fd) : xsink(n_xsink), for_del(fd) {
    try {
        doRemoveReference(ref);
    } catch (...) {
        releaseRemoved();
        throw;
    }
}

void LValueRemoveHelper::doRemoveReference(const ReferenceNode& ref) {
    RuntimeReferenceHelper rrh(ref, xsink);
    if (rrh) {
        doRemove(lvalue_ref::get(&ref)->vexp);
    }
}

namespace {
//! The selectors of a remove or delete expression with square brackets, evaluated before the lvalue is locked
/** The selectors are evaluated when the keys and indices of the path to the lvalue have been evaluated, and before its
    root is resolved and locked (LValueHelper's root hook), as the other execution modes and the expression as a value
    evaluate them, so that a selector can read the lvalue (qore#5696).  The selectors are evaluated in order up to the
    first that raises an exception, which is kept in an exception sink of its own and raised when the removal ends,
    before any exception raised since.  If an earlier selector of a list selected something, the lvalue is resolved
    and what the earlier selectors selected is removed first; otherwise the lvalue is not resolved and nothing is
    locked, as when the expression is evaluated as a value.  The values of the selectors are released at the end,
    after the lvalue's lock.
*/
class LValueRemoveSelectors {
public:
    //! the expressions of the selectors \a first and \a second (the bounds of a range), or of \a first only
    LValueRemoveSelectors(const QoreValue& first, const QoreValue* second, ExceptionSink* xsink)
            : first(&first), second(second), xsink(xsink) {
    }

    //! the expressions of a list of selectors
    LValueRemoveSelectors(const QoreParseListNode::nvec_t& list, ExceptionSink* xsink)
            : list(&list), xsink(xsink) {
    }

    // inlined in the removal functions, which hold one each: an out-of-line call costs every removal; the exception
    // of a selector is handled out of line (raiseSelectorException())
    QORE_INTERN_ALWAYS_INLINE ~LValueRemoveSelectors() {
        if (sel_xsink) {
            raiseSelectorException();
        }
        for (QoreValue& v : values) {
            v.discard(xsink);
        }
    }

    //! raises the exception of a selector before any exception raised since
    QORE_INTERN_NOINLINE void raiseSelectorException() {
        ExceptionSink since;
        since.assimilate(*xsink);
        xsink->assimilate(sel_xsink);
        xsink->assimilate(since);
    }

    //! the root hook of LValueHelper: evaluates the selectors
    /** @return -1 if a selector raised an exception and no earlier selector selected anything to remove, so that the
        lvalue is not resolved and locked, 0 if not
    */
    static int eval(void* arg) {
        return static_cast<LValueRemoveSelectors*>(arg)->evalIntern();
    }

    //! returns true if a selector raised an exception
    bool raised() const {
        return static_cast<bool>(sel_xsink);
    }

    //! the number of selectors evaluated without an exception
    size_t size() const {
        return values.size();
    }

    //! the value of the selector \a i
    const QoreValue& operator[](size_t i) const {
        assert(i < values.size());
        return values[i];
    }

private:
    const QoreValue* first = nullptr;
    const QoreValue* second = nullptr;
    const QoreParseListNode::nvec_t* list = nullptr;
    ExceptionSink* xsink;
    ExceptionSink sel_xsink;
    std::vector<QoreValue> values;

    int evalIntern() {
        if (list) {
            values.reserve(list->size());
            for (const QoreValue& selector : *list) {
                if (evalOne(selector)) {
                    // what the earlier selectors selected is removed before the exception is raised (qore#5675)
                    return values.empty() ? -1 : 0;
                }
            }
            return 0;
        }
        values.reserve(second ? 2 : 1);
        if (evalOne(*first) || (second && evalOne(*second))) {
            return -1;
        }
        return 0;
    }

    //! evaluates one selector; returns -1 if it raised an exception
    int evalOne(const QoreValue& selector) {
        ValueEvalOptimizedRefHolder rh(selector, &sel_xsink);
        if (sel_xsink) {
            return -1;
        }
        // the capacity was reserved, so that the value cannot be lost by an exception here
        assert(values.size() < values.capacity());
        values.push_back(rh.takeReferencedValue());
        return 0;
    }
};
}

QoreValue LValueRemoveHelper::removeValue() {
    assert(!*xsink);
    return rv.removeValue(for_del);
}

QoreValue LValueRemoveHelper::remove(bool& static_assignment) {
    assert(!*xsink);
    return rv.remove(static_assignment);
}

void LValueRemoveHelper::deleteLValue() {
    assert(!*xsink);
    assert(for_del);

    bool static_assignment = false;
    ValueOptionalRefHolder v(remove(static_assignment), true, xsink);
    if (!v) {
        assert(!static_assignment);
        return;
    }
    if (static_assignment)
        v.clearTemp();

    qore_type_t t = v->getType();
    if (t == NT_LIST && direct_list) {
        ListIterator i(v->get<QoreListNode>());
        while (i.next()) {
            QoreValue n = i.getValue();
            if (n.getType() == NT_OBJECT) {
                QoreObject* o = n.get<QoreObject>();
                if (o->isSystemObject()) {
                    xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot delete a system constant object (class '%s')", o->getClassName());
                    continue;
                }
                // refused for a shared object (qore#6843), then for one that the code's sandbox does not own
                // (qore#6842), in qore_operator_delete_object()
                qore_operator_delete_object(o, xsink);
            }
        }

        return;
    }
    if (t != NT_OBJECT)
        return;

    QoreObject* o = v->get<QoreObject>();
    if (o->isSystemObject()) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot delete a system constant object (class '%s')", o->getClassName());
        return;
    }
    // refused for a shared object (qore#6843), then for one that the code's sandbox does not own (qore#6842), in
    // qore_operator_delete_object()
    qore_operator_delete_object(o, xsink);
}

void LValueRemoveHelper::doRemove(QoreValue lvalue) {
    // NOTHING is an lvalue for check_lvalue(): there is nothing to remove, and the result is NOTHING (issue #6480)
    if (lvalue.isNothing()) {
        return;
    }
    qore_type_t t = lvalue.getType();
    if (t == NT_VARREF) {
        lvalue.get<VarRefNode>()->remove(*this);
        return;
    }

    if (t == NT_SELF_VARREF) {
        discard(rv.assignInitial(qore_object_private::takeMember(*(runtime_get_stack_object()), xsink, lvalue.get<SelfVarrefNode>()->str, false, for_del)), xsink);
        return;
    }

    if (t == NT_CLASS_VARREF) {
        AbstractQoreNode* node = lvalue.getInternalNode();
        if (StaticClassVarRefNode* static_var = qore_exact_node_cast<StaticClassVarRefNode>(node)) {
            static_var->remove(*this);
        } else {
            DeferredStaticClassMemberRefNode* deferred_static =
                qore_exact_node_cast<DeferredStaticClassMemberRefNode>(node);
            if (deferred_static) {
                deferred_static->remove(*this);
            } else {
                xsink->raiseException("REFERENCE-ERROR", "invalid static class variable reference node");
            }
        }
        return;
    }

    // the root of the lvalue of a background expression is the value that the thread took (issue #5723)
    if (t == BackgroundLValueRootNode::getNodeType()) {
        discard(rv.assignInitial(lvalue.get<const BackgroundLValueRootNode>()->getValue().refSelf()), xsink);
        return;
    }

    // could be any type if in a background expression
    if (t != NT_OPERATOR) {
        discard(rv.assignInitial(lvalue.refSelf()), xsink);
        return;
    }

    assert(t == NT_OPERATOR);

    {
        const QoreSquareBracketsOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(lvalue.getInternalNode());
        if (op) {
            doRemove(op);
            return;
        }
    }

    {
        const QoreSquareBracketsRangeOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsRangeOperatorNode>(lvalue.getInternalNode());
        if (op) {
            doRemove(op);
            return;
        }
    }

    assert(dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(lvalue.getInternalNode()));
    const QoreHashObjectDereferenceOperatorNode* op = lvalue.get<const QoreHashObjectDereferenceOperatorNode>();

    // the member name or names are evaluated after the keys of the path to the lvalue, from the root out, and
    // before its lock, as in the other execution modes (qore#5753, qore#5696)
    const QoreValue member_expr = op->getRight();
    LValueRemoveSelectors sel(member_expr, nullptr, xsink);

    // find variable ptr, exit if doesn't exist anyway
    LValueHelper lvh(op->getLeft(), xsink, true, &LValueRemoveSelectors::eval, &sel);
    if (!lvh || sel.raised())
        return;
    assert(sel.size() == 1);
    const QoreValue* member = &sel[0];
    lvh.startContainerRemoval();

    // a hash that the lvalue holds through a weak reference is changed itself (qore#7306)
    t = lvh.getType();
    QoreObject* o = nullptr;
    QoreHashNode* h = nullptr;
    if (t == NT_HASH || t == NT_WEAKREF_HASH) {
        h = lvh.getRemovalHash(t);
    } else if (t == NT_OBJECT) {
        o = lvh.getValue().get<QoreObject>();
    } else if (t == NT_WEAKREF) {
        // the object that the lvalue holds through a weak reference, whose member is removed, as in the IR
        // interpreter and the JIT (executeLVHashKeySliceRemove(), qore#7346)
        o = lvh.getValue().get<const WeakReferenceNode>()->get();
    }
    if (!o && !h)
        return;

    // remove a slice of the hash or object
    if (member->getType() == NT_LIST) {
        const QoreListNode* l = lvh.getOperandForRead<qore_list_private>(member->get<const QoreListNode>());

        if (o) {
            qore_object_private::takeMembers(*o, rv, lvh, l, for_del);
            lvh.removedValue(rv);
        } else {
            bool old_needs_scan = qore_hash_private::needsScan(*h);

            QoreHashNode* rvh = new QoreHashNode(autoTypeInfo);
            discard(rv.assignInitial(rvh), xsink);

            qore_hash_private* hp = qore_hash_private::get(*h);

            ConstListIterator li(l);
            while (li.next()) {
                QoreHashKeyHelper mem(li.getValue(), xsink);
                if (*xsink)
                    return;

                // issue #4122: do not write output for nonexistent keys
                if (!hp->findMember(mem.c_str())) {
                    continue;
                }

                // the member of the result is created before the value leaves the hash: memory that cannot be
                // allocated for it leaves the value in the hash (qore#7763)
                hash_assignment_priv ha(*rvh, mem.c_str());
                bool exists;
                QoreValue n = hp->takeKeyValueIntern(mem.c_str(), exists);
                assert(exists);
                // note that no exception can occur here
                ha.assignNative(n, xsink);
                assert(!*xsink);
            }
            // nothing is removed: a hash freed under a weak reference, which is empty, cannot be changed
            if (rvh->empty() && hp->checkRemovalValid(xsink)) {
                return;
            }

            if (old_needs_scan && !qore_hash_private::needsScan(*h))
                lvh.setRemovalDelta(-1, t == NT_WEAKREF_HASH);
            lvh.removedValue(rvh);
        }

        return;
    }

    QoreHashKeyHelper mem(*member, xsink);
    if (*xsink)
        return;

    QoreValue v{};
    if (o)
        v = qore_object_private::takeMember(*o, lvh, mem.c_str(), for_del);
    else {
        // the hash of a weak reference is shared with its owners (qore#7306)
        // NOTHING if the key does not exist, also with HASH-ERROR for a freed hash
        v = qore_hash_private::get(*h)->takeRemovedKey(mem.c_str(), xsink);
        if (needs_scan(v)) {
            if (!qore_hash_private::needsScan(*h))
                lvh.setRemovalDelta(-1, t == NT_WEAKREF_HASH);
        }
    }
    lvh.removedValue(v);

    discard(rv.assignInitial(v), xsink);
}

static void do_list_value(QoreListNode& v, QoreListNode& l, int64 ind, const QoreTypeInfo*& vtype, bool& vcommon,
        ind_set_t& iset, unsigned i, bool negative_offsets, bool is_range = false, bool broken_list_range = false) {
    QoreValue p{};
    bool push;
    if (negative_offsets && ind < 0) {
        ind += static_cast<int64>(l.size());
    }
    if (ind >= 0 && ind < (int64)l.size()) {
        iset.insert(ind);
        p = l.getReferencedEntry(ind);
        push = true;
    } else {
        push = !is_range || broken_list_range;
    }

    if (push) {
        // process common type
        if (!i) {
            vtype = p.getTypeInfo();
            vcommon = true;
        } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, p.getTypeInfo())) {
            vcommon = false;
        }

        v.push(p, nullptr);
    }
}

// at_start is set if the first character taken is the first character of the string (qore#8762)
static int do_string_value(QoreStringNode& v, QoreStringNode& str, int64 ind, ind_set_t& iset, size_t len,
        bool negative_offsets, bool& at_start, ExceptionSink* xsink) {
    if (negative_offsets && ind < 0) {
        ind += static_cast<int64>(len);
    }
    if (ind >= 0 && ind < (int64)len) {
        if (!v.size() && !ind) {
            at_start = true;
        }
        iset.insert(ind);
        // the character is found by a walk from the start of the string
        if (qore_check_element_limits(xsink, "remove operator")) {
            return -1;
        }
        int cp = str.getUnicodePoint(ind, xsink);
        if (*xsink)
            return -1;
        if (v.concatUnicode(cp, xsink))
            return -1;
    }
    return 0;
}

static void do_binary_value(BinaryNode& v, BinaryNode& bin, int64 ind, ind_set_t& iset, bool negative_offsets) {
    if (negative_offsets && ind < 0) {
        ind += static_cast<int64>(bin.size());
    }
    if (ind >= 0 && ind < (int64)bin.size()) {
        iset.insert(ind);
        bin.substr(v, ind, 1);
    }
}

void LValueRemoveHelper::doRemove(const QoreSquareBracketsOperatorNode* op) {
    if (op->getRight().getType() == NT_PARSE_LIST) {
        doRemove(op, op->getRight().get<const QoreParseListNode>());
        return;
    }

    // the bracket expression is evaluated after the path to the lvalue and before its lock (qore#5696)
    const QoreValue index_expr = op->getRight();
    LValueRemoveSelectors sel(index_expr, nullptr, xsink);

    // dereference any list elements removed outside the lock
    ReferenceHolder<QoreListNode> holder(xsink);

    LValueHelper lvh(op->getLeft(), xsink, true, &LValueRemoveSelectors::eval, &sel);
    if (!lvh || sel.raised())
        return;
    assert(sel.size() == 1);
    const QoreValue& rh = sel[0];

    int64 ind = 0;
    int64 original_ind = 0;
    const QoreListNode* rl = nullptr;
    bool negative_offsets = op->hasNegativeOffsets();
    if (rh.getType() == NT_LIST) {
        rl = lvh.getOperandForRead<qore_list_private>(rh.get<const QoreListNode>());
    } else {
        ind = rh.getAsBigInt();
        original_ind = ind;
    }
    lvh.startContainerRemoval();

    // a list that the lvalue holds through a weak reference is changed itself (qore#7306)
    const qore_type_t lt = lvh.getType();
    switch (lt) {
        case NT_LIST:
        case NT_WEAKREF_LIST: {
            QoreListNode* l = lvh.getRemovalList(lt);
            if (!l) {
                return;
            }
            ValueHolder v(xsink);
            if (!rl) {
                if (negative_offsets && ind < 0) {
                    ind += static_cast<int64>(l->size());
                }
                if (ind < 0) {
                    // a list freed under a weak reference, which is empty, cannot be changed, with any index
                    if (!qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                        raise_negative_list_or_buffer_index(op, original_ind, xsink);
                    }
                    return;
                }
                if (ind < (int64)l->size()) {
                    // an element of a list whose element type does not take NOTHING cannot be left without a value:
                    // the list is widened to list<*T> if the declared type of its lvalue allows it (qore#6435)
                    if (lvh.prepareListElementRemoval(*l, static_cast<size_t>(ind), for_del,
                            lt == NT_WEAKREF_LIST)) {
                        return;
                    }
                    v = qore_list_private::get(*l)->takeExists(ind);
                } else if (qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                    // nothing is removed: a list freed under a weak reference, which is empty, cannot be changed
                    return;
                }
            } else {
                direct_list = true;
                // calculate the runtime element type if possible
                const QoreTypeInfo* vtype = nullptr;
                // try to find a common value type, if any
                bool vcommon = false;
                // keep a set of offsets removed to remove them from the list in reverse order
                ind_set_t iset;
                ConstListIterator li(rl);
                v = new QoreListNode(autoTypeInfo);
                while (li.next()) {
                    do_list_value(*v->get<QoreListNode>(), *l, li.getValue().getAsBigInt(), vtype, vcommon, iset,
                        li.index(), negative_offsets);
                }
                // nothing is removed: a list freed under a weak reference, which is empty, cannot be changed
                if (iset.empty() && qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                    return;
                }

                // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
                if (!vtype || vtype == anyTypeInfo) {
                    vtype = autoTypeInfo;
                }
                qore_list_private::get(*v->get<QoreListNode>())->complexTypeInfo = qore_get_complex_list_type(vtype);

                // now collapse the list by rewriting it without the elements removed
                for (auto& i : iset) {
                    // each removal moves the elements that follow
                    if (qore_check_element_limits(xsink, "remove operator")) {
                        break;
                    }
                    QoreValue ve = qore_list_private::get(*l)->spliceSingle(i);
                    if (ve.isReferenceCounted()) {
                        if (!holder) {
                            holder = new QoreListNode(autoTypeInfo);
                        }
                        holder->push(ve, xsink);
                    }
                }
            }
            if (needs_scan(*v)) {
                if (!qore_list_private::needsScan(*l))
                    lvh.setRemovalDelta(-1, lt == NT_WEAKREF_LIST);
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }

        case NT_STRING: {
            SimpleRefHolder<QoreStringNode> v;
            if (!rl) {
                // a single character is only read: making the string unique would replace an enum value with a plain
                // string, which a string enum lvalue does not hold (qore#6195); the helper reads a short string held
                // inline and an enum value
                QoreStringNodeValueHelper str(lvh.getValue());
                // a string that is not valid in its encoding has no character count to resolve the index against
                // (qore#6595)
                int64 clen = qore_string_private::getCheckedLength(**str, for_del ? "<delete operator>"
                    : "<remove operator>", xsink);
                if (clen < 0) {
                    return;
                }
                size_t len = static_cast<size_t>(clen);
                if (negative_offsets && ind < 0) {
                    ind += static_cast<int64>(len);
                }
                if (ind < 0) {
                    raise_negative_list_or_buffer_index(op, original_ind, xsink);
                    return;
                }
                if (ind < (int64)len)
                    v = str->substr(ind, 1, xsink);
                else
                    v = new QoreStringNode(str->getEncoding());
            } else {
                // the characters are removed from the string in place, which leaves a plain string that a string
                // enum lvalue refuses (qore#6195)
                if (lvh.ensureUnique(for_del ? "<delete operator>" : "<remove operator>")) {
                    return;
                }
                QoreStringNode* str = lvh.getValue().get<QoreStringNode>();
                // a string that is not valid in its encoding has no character count to resolve the indexes against
                // (qore#6595)
                int64 clen = qore_string_private::getCheckedLength(*str, for_del ? "<delete operator>"
                    : "<remove operator>", xsink);
                if (clen < 0) {
                    return;
                }
                size_t len = static_cast<size_t>(clen);
                // the removed characters are written in the byte order of the string (qore#8762)
                v = new QoreStringNode(qore_string_private::get(*str)->getEffectiveEncoding());
                // keep a set of offsets removed to remove them from the list in reverse order
                ind_set_t iset;
                // set if the first character taken is the first character of the string (qore#8762)
                bool at_start = false;
                ConstListIterator li(rl);
                while (li.next()) {
                    if (do_string_value(**v, *str, li.getValue().getAsBigInt(), iset, len, negative_offsets,
                            at_start, xsink))
                        break;
                }
                // the removed characters are a part of the string, tagged before the string changes (qore#8762)
                qore_string_private::get(*str)->setTakenPartEncoding(*qore_string_private::get(*v), at_start);

                // now collapse the string by rewriting it without the characters removed
                // we need to ensure that any exception above does not affect this operation
                {
                    ExceptionSink xsink2;
                    for (auto& i : iset) {
                        str->splice(i, 1, &xsink2);
                        if (xsink2 || qore_check_element_limits(&xsink2, "remove operator")) {
                            break;
                        }
                    }
                    if (xsink2)
                        xsink->assimilate(xsink2);
                }
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }

        case NT_BINARY: {
            lvh.ensureUnique();
            BinaryNode* bin = lvh.getValue().get<BinaryNode>();
            SimpleRefHolder<BinaryNode> v(new BinaryNode);
            if (!rl) {
                if (negative_offsets && ind < 0) {
                    ind += static_cast<int64>(bin->size());
                }
                if (ind < 0) {
                    raise_negative_list_or_buffer_index(op, original_ind, xsink);
                    return;
                }
                if (ind < (int64)bin->size())
                    bin->substr(**v, ind, 1);
            }
            else {
                // keep a set of offsets removed to remove them from the list in reverse order
                ind_set_t iset;
                ConstListIterator li(rl);
                while (li.next()) {
                    do_binary_value(**v, *bin, li.getValue().getAsBigInt(), iset, negative_offsets);
                }
                // now collapse the binary object by rewriting it without the bytes removed
                for (auto& i : iset) {
                    if (qore_check_element_limits(xsink, "remove operator")) {
                        break;
                    }
                    bin->splice(i, 1);
                }
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }
    }

    bool static_assignment = false;
    QoreValue tmp = lvh.remove(static_assignment);
    if (static_assignment)
        tmp.ref();
    // rv stores a large int or a special float natively and returns the node that held it (qore#6094)
    discard(rv.assignAssumeInitial(tmp), xsink);
}

void LValueRemoveHelper::doRemove(const QoreSquareBracketsOperatorNode* op, const QoreParseListNode* pln) {
    // the selectors are evaluated after the path to the lvalue and before its lock, up to the first that raises an
    // exception, which is raised when what the earlier ones selected has been removed (qore#5696, qore#5675)
    LValueRemoveSelectors sel(pln->getValues(), xsink);
    // dereference any list elements removed outside the lock
    ReferenceHolder<QoreListNode> holder(xsink);
    bool negative_offsets = op->hasNegativeOffsets();
    const QoreParseListNode::nvec_t& vl = pln->getValues();

    LValueHelper lvh(op->getLeft(), xsink, true, &LValueRemoveSelectors::eval, &sel);
    if (!lvh)
        return;
    lvh.startContainerRemoval();

    // a list that the lvalue holds through a weak reference is changed itself (qore#7306)
    const qore_type_t lt = lvh.getType();
    switch (lt) {
        case NT_LIST:
        case NT_WEAKREF_LIST: {
            QoreListNode* l = lvh.getRemovalList(lt);
            if (!l) {
                return;
            }

            // calculate the runtime element type if possible
            const QoreTypeInfo* vtype = nullptr;
            // try to find a common value type, if any
            bool vcommon = false;
            ReferenceHolder<QoreListNode> v(new QoreListNode(autoTypeInfo), xsink);


            direct_list = true;
            // keep a set of offsets removed to remove them from the list in reverse order
            ind_set_t iset;
            for (unsigned i = 0; i < sel.size(); ++i) {
                const QoreValue* rh = &sel[i];
                bool is_range = (vl[i].getType() == NT_OPERATOR &&
                    dynamic_cast<const QoreRangeOperatorNode*>(vl[i].getInternalNode()));
                if (is_range) {
                    assert(rh->getType() == NT_LIST);
                    ConstListIterator li(rh->get<const QoreListNode>());
                    while (li.next()) {
                        do_list_value(**v, *l, li.getValue().getAsBigInt(), vtype, vcommon, iset, i + li.index(),
                            negative_offsets, true, op->getSemanticPolicy().brokenListRange());
                    }
                } else {
                    do_list_value(**v, *l, rh->getAsBigInt(), vtype, vcommon, iset, i, negative_offsets);
                }
            }
            // nothing is removed: a list freed under a weak reference, which is empty, cannot be changed
            if (iset.empty() && qore_list_private::get(*l)->checkRemovalValid(xsink)) {
                return;
            }

            // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
            if (vtype && vtype != anyTypeInfo) {
                qore_list_private::get(**v)->complexTypeInfo = qore_get_complex_list_type(vtype);
            }

            // now collapse the list by rewriting it without the elements removed
            for (auto& i : iset) {
                // each removal moves the elements that follow
                if (qore_check_element_limits(xsink, "remove operator")) {
                    break;
                }
                QoreValue ve = qore_list_private::get(*l)->spliceSingle(i);
                if (ve.isReferenceCounted()) {
                    if (!holder) {
                        holder = new QoreListNode(autoTypeInfo);
                    }
                    holder->push(ve, xsink);
                }
            }

            if (needs_scan(*v)) {
                if (!qore_list_private::needsScan(*l))
                    lvh.setRemovalDelta(-1, lt == NT_WEAKREF_LIST);
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }

        case NT_STRING: {
            // the characters are removed from the string in place, which leaves a plain string that a string enum
            // lvalue refuses (qore#6195)
            if (lvh.ensureUnique(for_del ? "<delete operator>" : "<remove operator>")) {
                return;
            }
            QoreStringNode* str = lvh.getValue().get<QoreStringNode>();
            // the removed characters are written in the byte order of the string (qore#8762)
            SimpleRefHolder<QoreStringNode> v(new QoreStringNode(qore_string_private::get(*str)
                ->getEffectiveEncoding()));
            // a string that is not valid in its encoding has no character count to resolve the indexes against
            // (qore#6595)
            int64 clen = qore_string_private::getCheckedLength(*str, for_del ? "<delete operator>"
                : "<remove operator>", xsink);
            if (clen < 0) {
                return;
            }
            size_t len = static_cast<size_t>(clen);


            // keep a set of offsets removed to remove them from the list in reverse order
            ind_set_t iset;
            // set if the first character taken is the first character of the string (qore#8762)
            bool at_start = false;
            for (unsigned i = 0; i < sel.size(); ++i) {
                const QoreValue* rh = &sel[i];
                bool is_range = (vl[i].getType() == NT_OPERATOR
                    && dynamic_cast<const QoreRangeOperatorNode*>(vl[i].getInternalNode()));
                if (is_range) {
                    assert(rh->getType() == NT_LIST);
                    ConstListIterator li(rh->get<const QoreListNode>());
                    while (li.next()) {
                        if (do_string_value(**v, *str, li.getValue().getAsBigInt(), iset, len, negative_offsets,
                                at_start, xsink))
                            break;
                    }
                    if (*xsink)
                        break;
                } else {
                    if (do_string_value(**v, *str, rh->getAsBigInt(), iset, len, negative_offsets, at_start, xsink))
                        break;
                }
            }
            // the removed characters are a part of the string, tagged before the string changes (qore#8762)
            qore_string_private::get(*str)->setTakenPartEncoding(*qore_string_private::get(*v), at_start);

            // now collapse the string by rewriting it without the characters removed
            // we need to ensure that any exception above does not affect this operation
            {
                ExceptionSink xsink2;
                for (auto& i : iset) {
                    str->splice(i, 1, &xsink2);
                    if (xsink2 || qore_check_element_limits(&xsink2, "remove operator")) {
                        break;
                    }
                }
                if (xsink2)
                    xsink->assimilate(xsink2);
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }

        case NT_BINARY: {
            lvh.ensureUnique();
            BinaryNode* bin = lvh.getValue().get<BinaryNode>();
            SimpleRefHolder<BinaryNode> v(new BinaryNode);


            // keep a set of offsets removed to remove them from the list in reverse order
            ind_set_t iset;
            for (unsigned i = 0; i < sel.size(); ++i) {
                const QoreValue* rh = &sel[i];
                bool is_range = (vl[i].getType() == NT_OPERATOR
                    && dynamic_cast<const QoreRangeOperatorNode*>(vl[i].getInternalNode()));
                if (is_range) {
                    assert(rh->getType() == NT_LIST);
                    ConstListIterator li(rh->get<const QoreListNode>());
                    while (li.next()) {
                        do_binary_value(**v, *bin, li.getValue().getAsBigInt(), iset, negative_offsets);
                    }
                }
                else
                    do_binary_value(**v, *bin, rh->getAsBigInt(), iset, negative_offsets);
            }

            // now collapse the binary object by rewriting it without the bytes removed
            for (auto& i : iset) {
                if (qore_check_element_limits(xsink, "remove operator")) {
                    break;
                }
                bin->splice(i, 1);
            }
            discard(rv.assignInitial(v.release()), xsink);
            lvh.removedValue(rv);
            return;
        }
    }

    // a list of selectors selects nothing from a value that is not a list, a string or a binary object: the selectors
    // have been evaluated, in order, and nothing is removed, as in the other execution modes and as the expression
    // as a value gives NOTHING (qore#5695); a single index still removes the value as a whole
}

void LValueRemoveHelper::doRemove(const QoreSquareBracketsRangeOperatorNode* op) {
    // the bounds of the range are evaluated after the path to the lvalue and before its lock (qore#5696)
    const QoreValue start_expr = op->get(1);
    const QoreValue stop_expr = op->get(2);
    LValueRemoveSelectors sel(start_expr, &stop_expr, xsink);

    // find variable ptr, exit if doesn't exist anyway
    LValueHelper lvh(op->get(0), xsink, true, &LValueRemoveSelectors::eval, &sel);
    if (!lvh || sel.raised())
        return;
    assert(sel.size() == 2);
    const QoreValue* start_index = &sel[0];
    const QoreValue* stop_index = &sel[1];
    lvh.startContainerRemoval();

    bool broken_list_range = op->getSemanticPolicy().brokenListRange();
    bool negative_offsets = runtime_check_parse_option(PO_NEGATIVE_OFFSETS);

    // a list that the lvalue holds through a weak reference is changed itself (qore#7306)
    const qore_type_t lt = lvh.getType();
    const qore_type_t t = LValueHelper::getRemovalType(lt);
    QoreListNode* weak_list = nullptr;
    if (lt == NT_WEAKREF_LIST) [[unlikely]] {
        weak_list = lvh.getRemovalList(lt);
        if (!weak_list) {
            return;
        }
    } else if (t == NT_LIST
        && qore_list_private::get(*lvh.getValue().get<QoreListNode>())->checkValid(xsink)) {
        // a copy of a list freed under a weak reference cannot be changed, also by an empty range (qore#7163)
        return;
    }

    int64 start, stop, seq_size;
    {
        QoreValue tmp = weak_list ? QoreValue(weak_list) : lvh.getValue();
        if (!op->getEffectiveRange(tmp, start, stop, seq_size, *start_index, *stop_index, broken_list_range,
                negative_offsets, xsink)) {
            if (!*xsink) {
                AbstractQoreNode* v;
                switch (t) {
                    case NT_LIST: {
                        if (broken_list_range) {
                            uint64_t diff = (stop >= start)
                                ? (static_cast<uint64_t>(stop) - static_cast<uint64_t>(start))
                                : (static_cast<uint64_t>(start) - static_cast<uint64_t>(stop));
                            if (diff >= qore_list_private::MaxListEntries) {
                                qore_throw_bad_alloc();
                            }
                            ReferenceHolder<QoreListNode> nl(new QoreListNode(autoTypeInfo), xsink);
                            qore_list_private::get(**nl)->resize(static_cast<size_t>(diff) + 1);
                            v = nl.release();
                        } else {
                            v = new QoreListNode(autoTypeInfo);
                        }
                        break;
                    }
                    case NT_STRING:
                        v = new QoreStringNode;
                        break;
                    case NT_BINARY:
                        v = new BinaryNode;
                        break;
                    default:
                        v = nullptr;
                        break;
                }
                discard(rv.assignInitial(v), xsink);
                lvh.removedValue(rv);
            }
            return;
        }
    }

    bool reverse;
    if (stop < start) {
        reverse = true;
        int64 t = stop;
        stop = start;
        start = t;
    } else
        reverse = false;

    direct_list = true;

    ReferenceHolder<> v(xsink);
    switch (t) {
        case NT_LIST: {
            QoreListNode* l = weak_list ? weak_list : lvh.getRemovalList(lt);
            // a copy of a list freed under a weak reference, whose range %broken-list-range can resolve (qore#7163)
            if (!l) {
                return;
            }
            assert(weak_list || l->reference_count() == 1 || qore_list_private::get(*l)->weakChangeAllowed());
            assert(start >= 0 && stop >= start);
            size_t orig_size = l->size();
            // the list of a weak reference is shared with its owners
            size_t diff = static_cast<size_t>(stop) - static_cast<size_t>(start);
            size_t count = (diff == std::numeric_limits<size_t>::max())
                ? std::numeric_limits<size_t>::max()
                : (diff + 1);
            size_t pad = 0;
            if (stop >= static_cast<int64>(orig_size)) {
                size_t extra_diff = static_cast<size_t>(stop) - orig_size;
                if (extra_diff >= qore_list_private::MaxListEntries) {
                    qore_throw_bad_alloc();
                }
                pad = extra_diff + 1;
            }
            if (qore_sb_check_large_alloc(qore_sb_mul(pad, sizeof(QoreValue)), xsink, "list range")) {
                return;
            }
            // reserve the actual result storage before mutating the list and reverse in place (qore#9538)
            ReferenceHolder<QoreListNode> nl(
                qore_list_private::get(*l)->extractRange(static_cast<size_t>(start), count, pad, reverse),
                xsink);
            if (*xsink) {
                return;
            }
            v = nl.release();
            break;
        }
        case NT_STRING: {
            // the range is extracted from the string in place, which leaves a plain string that a string enum lvalue
            // refuses (qore#6195)
            if (lvh.ensureUnique(for_del ? "<delete operator>" : "<remove operator>")) {
                return;
            }
            QoreStringNode* str = lvh.getValue().get<QoreStringNode>();
            QoreStringNode* ns = str->extract(start, stop - start + 1, xsink);
            v = ns;
            if (*xsink)
                return;
            if (reverse) {
                ns = ns->reverse();
                v = ns;
            }
            break;
        }
        case NT_BINARY: {
            lvh.ensureUnique();
            BinaryNode* bin = lvh.getValue().get<BinaryNode>();
            SimpleRefHolder<BinaryNode> nb(new BinaryNode);
            bin->splice(start, stop - start + 1, nullptr, 0, *nb);
            if (*xsink)
                return;
            // NOTE: it would be more efficient to swap the bytes in place
            if (reverse) {
                SimpleRefHolder<BinaryNode> rb(new BinaryNode);
                for (size_t i = 0; i < nb->size(); ++i) {
                    rb->append(((char*)nb->getPtr()) + nb->size() - i - 1, 1);
                }
                v = rb.release();
            } else {
                v = nb.release();
            }
            break;
        }

        default:
            return;
    }

    discard(rv.assignInitial(v.release()), xsink);

    lvh.removedValue(rv);
}

bool LocalVarValue::TypeSubstitutionCache::matches(const QoreTypeInfo* typeInfo, const QoreTypeInfo* refTypeInfo,
        const QoreTypeInfo* receiverTypeInfo, const QoreTypeParamInstantiation* typeParamInst) const {
    if (inputTypeInfo != typeInfo || inputRefTypeInfo != refTypeInfo || this->receiverTypeInfo != receiverTypeInfo) {
        return false;
    }

    const UserSignature* owner = nullptr;
    const type_vec_t* args = nullptr;
    if (typeParamInst && !typeParamInst->empty()) {
        owner = typeParamInst->owner;
        args = &typeParamInst->type_args;
    }

    if (typeParamOwner != owner) {
        return false;
    }

    if (!args) {
        return typeParamArgs.empty();
    }

    if (typeParamArgs.size() != args->size()) {
        return false;
    }

    for (size_t i = 0, e = typeParamArgs.size(); i < e; ++i) {
        if (typeParamArgs[i] != (*args)[i]) {
            return false;
        }
    }

    return true;
}

void LocalVarValue::TypeSubstitutionCache::set(const QoreTypeInfo* typeInfo, const QoreTypeInfo* refTypeInfo,
        const QoreTypeInfo* receiverTypeInfo, const QoreTypeParamInstantiation* typeParamInst,
        const QoreTypeInfo* resolvedTypeInfo, const QoreTypeInfo* resolvedRefTypeInfo) {
    inputTypeInfo = typeInfo;
    inputRefTypeInfo = refTypeInfo;
    this->receiverTypeInfo = receiverTypeInfo;
    typeParamOwner = nullptr;
    typeParamArgs.clear();

    if (typeParamInst && !typeParamInst->empty()) {
        typeParamOwner = typeParamInst->owner;
        typeParamArgs = typeParamInst->type_args;
    }

    this->resolvedTypeInfo = resolvedTypeInfo;
    this->resolvedRefTypeInfo = resolvedRefTypeInfo;
}

int LocalVar::checkThreadLocalDataOwner(ExceptionSink* xsink) const {
    const ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    QoreProgram* pgm = getProgram();
    // a variable can be created only in the thread-local data of the current Program
    if (tlpd && tlpd->pgm == pgm) {
        return 0;
    }
    xsink->raiseException("PROGRAM-THREAD-LOCAL-ERROR", "local variable '%s' is not available in the thread-local "
        "data of Program " QLLD, name.c_str(), pgm ? static_cast<int64>(pgm->getProgramId()) : -1LL);
    return -1;
}

//! Only generic storage needs to retain a runtime-selected declaration; ordinary storage has no extra state.
class GenericClosureVarValue : private QoreExternalTypeDeclRefs, public ClosureVarValue {
public:
    DLLLOCAL GenericClosureVarValue(const char* id, const QoreTypeInfo* ti, QoreValue& nval, bool assign,
            bool read_only) : QoreExternalTypeDeclRefs(ti), ClosureVarValue(id, ti, nval, assign, read_only) {
    }
};

ClosureVarValue* LocalVar::createGenericClosureValue(const QoreTypeInfo* ti, QoreValue& nval, bool assign) const {
    // The initializer stays the caller's if substitution or declaration retention throws: the caller releases it
    // then (thread_instantiate_closure_var(), qore#8324).
    // A type that is refused here for lack of stack stays with this variable until its last holder releases it.  A new
    // value raises TYPE-LIMIT-ERROR.  The value that it holds can be read, changed in place (++, +=, push, an element)
    // and deleted; an operation that puts a new value in its place, such as s///, raises too, also when the result
    // would be right.
    ti = qore_substitute_type_params_if_needed(ti);
#ifdef DEBUG
    if (qore_dbg_take_refused_captured_type()) {
        ti = qore_get_type_beyond_stack();
    }
#endif
    // Declaration references are acquired before the base constructor takes ownership of nval.
    return new GenericClosureVarValue(name.c_str(), ti, nval, assign, read_only);
}

void LocalVarValue::resolveLValueTypeInfo(const QoreTypeInfo*& typeInfo, const QoreTypeInfo*& refTypeInfo,
        bool typeInfoNeedsSubstitution, bool refTypeInfoNeedsSubstitution) const {
    const QoreTypeInfo* receiverTypeInfo = qore_get_current_receiver_type_info();
    const QoreTypeParamInstantiation* typeParamInst = runtime_get_type_param_instantiation();

    if (type_substitution_cache
            && type_substitution_cache->matches(typeInfo, refTypeInfo, receiverTypeInfo, typeParamInst)) {
        typeInfo = type_substitution_cache->resolvedTypeInfo;
        refTypeInfo = type_substitution_cache->resolvedRefTypeInfo;
        return;
    }

    const QoreTypeInfo* resolvedTypeInfo = typeInfoNeedsSubstitution
        ? qore_substitute_type_params(typeInfo, receiverTypeInfo, typeParamInst)
        : typeInfo;
    const QoreTypeInfo* resolvedRefTypeInfo = refTypeInfoNeedsSubstitution
        ? qore_substitute_type_params(refTypeInfo, receiverTypeInfo, typeParamInst)
        : refTypeInfo;

    // a type that could not be made is looked up again
    if (!QoreTypeInfo::isRefused(resolvedTypeInfo) && !QoreTypeInfo::isRefused(resolvedRefTypeInfo)) {
        if (!type_substitution_cache) {
            type_substitution_cache.reset(new TypeSubstitutionCache);
        }
        type_substitution_cache->set(typeInfo, refTypeInfo, receiverTypeInfo, typeParamInst, resolvedTypeInfo,
            resolvedRefTypeInfo);
    }

    typeInfo = resolvedTypeInfo;
    refTypeInfo = resolvedRefTypeInfo;
}

namespace {
//! Removes a reference from the thread's references being resolved (see qore_reference_fast_resolution_enter())
class ReferenceFastResolutionHelper {
public:
    ReferenceFastResolutionHelper(const lvalue_ref* r) : r(r) {
    }

    ~ReferenceFastResolutionHelper() {
        thread_ref_remove(r);
    }

    ReferenceFastResolutionHelper(const ReferenceFastResolutionHelper&) = delete;
    ReferenceFastResolutionHelper& operator=(const ReferenceFastResolutionHelper&) = delete;

private:
    const lvalue_ref* r;
};

//! Reads a closure-bound variable that a reference refers to without the context of the reference (qore#7268)
/** The read of the variable's value itself is the read that RuntimeReferenceHelper makes in the context of the
    reference with VarRefNode::evalImpl() and ClosureVarValue::eval(), whose parts are each the same or do nothing here:
    - the Program of the reference is the one that the thread runs, as RuntimeReferenceHelperBase finds it before it
      enters it (qore_reference_fast_resolution_enter()), so that entering it does nothing; otherwise the read is not
      made here
    - the stack check and the detection of a circular reference are made, in the same order, by
      qore_reference_fast_resolution_enter(), which adds the reference to the thread's references being resolved
      while the variable is read
    - the object context of the reference (ObjectSubstitutionHelper) is not set: the read takes a reference to the
      value under the variable's read lock, which runs no code and reads no context; a variable that holds a
      reference, whose resolution runs in the object context, or a weak reference, is not read here
    - the temp scope of the statement is not suspended: the read is not held in it (QoreStatementTempScope::holdRead(),
      which VarRefNode::evalImpl() calls, does nothing while it is suspended)

    @param lr the reference
    @param cvv the variable, the lvalue of the reference
    @param needs_deref set to true if the variable was read
    @param read set to true if the variable was read or an exception was raised; false if the reference must be read
    with RuntimeReferenceHelper (nothing was changed then)
    @param xsink for the exception of the stack check

    @return the value of the variable, referenced, if it was read
*/
QoreValue reference_fast_read(const lvalue_ref& lr, const ClosureVarValue& cvv, bool& needs_deref, bool& read,
        ExceptionSink* xsink) {
    int rc = qore_reference_fast_resolution_enter(lr.pgm, &lr, xsink);
    if (rc <= 0) {
        read = rc < 0;
        return QoreValue();
    }
    ReferenceFastResolutionHelper rfrh(&lr);
    // the type of the value is read under the lock, as another thread can assign the variable
    QoreSafeVarRWReadLocker sl(cvv.rml, !cvv.frameExclusive());
    switch (cvv.val.getType()) {
        case NT_REFERENCE:
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            read = false;
            return QoreValue();
        default:
            break;
    }
    read = true;
    needs_deref = true;
    // as ClosureVarValue::eval()
    return cvv.val.getReferencedValue();
}

//! Reads a global variable that a reference refers to without the context of the reference (qore#8263)
/** The read is the one that RuntimeReferenceHelper makes in the context of the reference with VarRefNode::evalImpl()
    and Var::eval(), with the same reasoning as reference_fast_read() for a closure-bound variable: the Program of
    the reference is the one that the thread runs, the stack check and the circular-reference detection are made in
    the same order, and the read runs no code and reads no context.  The variable is read here only if:
    - the VarRefNode is not a declaration (VarRefNode::isGlobalDecl()): a declaration can also assign the variable
      when it is evaluated, as the constructor call of a VarRefNewObjectNode does (\our Foo x())
    - its evaluation has no effect (ParseNode::has_effect()): a node whose evaluation runs code before it reads the
      variable is evaluated, e.g. the AOTGlobalVarRefInitNode that a qcc executable has for such a declaration
      (qore#8291), which is not a declaration
    - the variable is neither imported nor thread_local (Var::referenceFastReadable()); Var::eval() of such a variable
      does not depend on the Program that the thread runs
    - the variable holds neither a reference nor a weak reference (Var::referenceFastRead())
    so that Var::eval() would read the same value under the same lock.

    Not inlined, so that the checks of a global do not change the code of the fast read of a closure-bound variable
    in qore_local_reference_eval().

    @param lr the reference
    @param v the lvalue of the reference, a VarRefNode of a global variable (VT_GLOBAL)
    @param needs_deref set to true if the variable was read
    @param read set to true if the variable was read or an exception was raised; false if the reference must be read
    with RuntimeReferenceHelper (nothing was changed then)
    @param xsink for the exception of the stack check

    @return the value of the variable, referenced, if it was read
*/
QORE_INTERN_NOINLINE QoreValue reference_fast_read_global(const lvalue_ref& lr, const VarRefNode& v,
        bool& needs_deref, bool& read, ExceptionSink* xsink) {
    assert(v.getType() == VT_GLOBAL);
    if (v.isGlobalDecl() || v.has_effect()) {
        read = false;
        return QoreValue();
    }
    int rc = qore_reference_fast_resolution_enter(lr.pgm, &lr, xsink);
    if (rc <= 0) {
        read = rc < 0;
        return QoreValue();
    }
    ReferenceFastResolutionHelper rfrh(&lr);
    // the variable is read only now: it is freed with its Program, and the reference's Program is the current one
    // only once the reference was entered (the read of a reference to a global of a deleted Program read the freed
    // variable before it raised PROGRAM-ERROR)
    const Var* var = v.ref.var;
    if (!var->referenceFastReadable()) {
        read = false;
        return QoreValue();
    }
    QoreValue rv;
    read = var->referenceFastRead(rv);
    if (read) {
        needs_deref = true;
    }
    return rv;
}

//! Returns the value read through a reference as qore_local_reference_eval() returns it
/** inlined in each of its callers, as when qore_local_reference_eval() had only one fast read (qore#8263)
*/
QORE_INTERN_ALWAYS_INLINE QoreValue reference_read_result(QoreValue rv, bool& needs_deref,
        ExceptionSink* xsink) {
    if (rv.needsEval()) {
        bool ref_needs_deref = needs_deref;
        bool eval_needs_deref = true;
        QoreValue resolved = rv.eval(eval_needs_deref, xsink);
        if (ref_needs_deref) {
            rv.discard(xsink);
        }
        needs_deref = eval_needs_deref;
        return *xsink ? QoreValue() : resolved;
    }
    return rv;
}

//! Returns the value of a fast read through a reference (reference_fast_read(), reference_fast_read_global())
/** inlined in each of its callers, so that the fast read of a closure-bound variable is not changed by the second
    fast read (qore#8263)
*/
QORE_INTERN_ALWAYS_INLINE QoreValue reference_fast_read_result(QoreValue rv, bool& needs_deref,
        ExceptionSink* xsink) {
    // an exception raised before the read (one being propagated while a destructor runs) gives no value, as with
    // RuntimeReferenceHelper in qore_local_reference_eval()
    if (*xsink) {
        if (needs_deref) {
            rv.discard(xsink);
        }
        return QoreValue();
    }
    return reference_read_result(rv, needs_deref, xsink);
}
}

// documented in LocalVar.h
QoreValue qore_read_access_base(const QoreValue& ref, ExceptionSink* xsink) {
    assert(ref.getType() == NT_REFERENCE);
    ReferenceNode* r = const_cast<ReferenceNode*>(ref.get<const ReferenceNode>());
    r->ref();
    ReferenceHolder<ReferenceNode> holder(r, xsink);
    bool needs_deref = true;
    QoreValue rv = qore_local_reference_eval(*r, needs_deref, xsink);
    if (!needs_deref && rv.needsRef()) {
        rv = rv.refSelf();
    }
    return rv;
}

//! Reads the lvalue that a reference refers to (see qore_local_reference_eval())
static QoreValue local_reference_read(const ReferenceNode& ref, bool& needs_deref, ExceptionSink* xsink) {
    lvalue_ref* lr = lvalue_ref::get(&ref);
    // a reference to a closure-bound variable itself has the variable as its lvalue (ClosureVarValue::getReference()),
    // which is read without the context of the reference if that changes nothing (qore#7268)
    // a reference to a global variable of the current Program that is not imported is read the same way, unless its
    // lvalue is a declaration or a node whose evaluation has an effect (reference_fast_read_global(); qore#8263,
    // qore#8291)
    if (lr->vexp.getType() == NT_VARREF) {
        const VarRefNode* v = lr->vexp.get<const VarRefNode>();
        if (v->getType() == VT_IMMEDIATE) {
            assert(v->ref.cvv);
            bool read;
            QoreValue rv = reference_fast_read(*lr, *v->ref.cvv, needs_deref, read, xsink);
            if (read) {
                return reference_fast_read_result(rv, needs_deref, xsink);
            }
        } else if (v->getType() == VT_GLOBAL) {
            bool read;
            QoreValue rv = reference_fast_read_global(*lr, *v, needs_deref, read, xsink);
            if (read) {
                return reference_fast_read_result(rv, needs_deref, xsink);
            }
        }
    }

    LocalRefHelper<LocalVarValue> helper(nullptr, const_cast<ReferenceNode&>(ref), xsink);
    if (!helper) {
        return QoreValue();
    }

    ValueEvalOptimizedRefHolder erh(lr->vexp, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return reference_read_result(erh.takeValue(needs_deref), needs_deref, xsink);
}

QoreValue qore_local_reference_eval(const ReferenceNode& ref, bool& needs_deref, ExceptionSink* xsink) {
    QoreValue rv = local_reference_read(ref, needs_deref, xsink);
    // an object that the referenced variable gives through a weak reference is borrowed, and other code can assign
    // that variable during the statement - through the reference, or through a closure - and so release the weak
    // reference while an earlier part of the statement still uses the object: the statement holds a weak reference of
    // its own to the object (qore#8997; see VarRefNode::evalImpl()).  The read above resolves the reference with the
    // temp scope of the statement suspended (RuntimeReferenceHelper), so the hold is made here, after it.  Only a
    // read through a reference pays for the test
    if (!needs_deref) {
        if (QoreObject* obj = qore_peek_weak_object_borrow(rv)) [[unlikely]] {
            if (!*xsink) {
                QoreStatementTempScope::holdWeakRead(&ref, obj, xsink);
            }
        }
    }
    return rv;
}

int LocalVarValue::getLValue(LValueHelper& lvh, bool for_remove, const QoreTypeInfo* typeInfo,
        const QoreTypeInfo* refTypeInfo) const {
    // a pre-instantiated local that the compiled tiers cleared at the end of its block (del()) stays on the stack
    // marked as cleared, which reflection leaves out; the variable is assigned or changed again only when its block
    // runs again, so it is active again, as the AST interpreter's instantiation of the variable makes it (qore#7640)
    if (block_cleared) {
        const_cast<LocalVarValue*>(this)->block_cleared = false;
    }
    //printd(5, "LocalVarValue::getLValue() this: %p type: '%s' %d assigned: %d ti: '%s' rti: '%s' (%p)\n", this,
    //    val.getTypeName(), val.getType(), val.assigned, QoreTypeInfo::getName(typeInfo),
    //    QoreTypeInfo::getName(refTypeInfo), refTypeInfo);
    if (val.getType() == NT_REFERENCE) {
        ReferenceNode* ref = reinterpret_cast<ReferenceNode*>(val.v.n);
        LocalRefHelper<LocalVarValue> helper(this, *ref, lvh.vl.xsink);
        if (!helper || lvh.doEnteredReferenceLValue(ref, for_remove)) {
            return -1;
        }
        // the helper's entry into the reference's Program is kept until the lvalue has been used: the helper leaves
        // it when it is destroyed, before the caller assigns the lvalue
        lvh.adoptReferenceProgram(helper.takeProgramEntry());
        lvh.noteLocalReference();
        // the declared type of a typed reference (reference<list<int>>) decides delete and remove of an element of the
        // list it names as well (qore#6435)
        if (for_remove && QoreTypeInfo::hasType(refTypeInfo)) {
            lvh.noteReferenceType(refTypeInfo);
        }
        // Preserve no-narrow marker types; broad references must keep the resolved lvalue type.
        if (val.assigned && is_no_narrow_container_type(refTypeInfo)) {
            lvh.setTypeInfo(refTypeInfo);
        }
        return 0;
    }

    // note: type info is not stored at runtime for local variables
    lvh.setValue((QoreLValueGeneric&)val, val.assigned && refTypeInfo ? refTypeInfo : typeInfo);
    // a local variable, which an assignment can move a weakly designated container into (qore#7342)
    lvh.setLocalVariableLValue();
    return 0;
}

void LocalVarValue::remove(LValueRemoveHelper& lvrh, const QoreTypeInfo* typeInfo) {
    if (val.getType() == NT_REFERENCE) {
        // the lvalue is removed in the reference's context, as the reference's other uses resolve it: a reference to a
        // member of self removed the member of the current stack object, which a function has none of (qore#8094)
        lvrh.doRemoveReference(*reinterpret_cast<ReferenceNode*>(val.v.n));
        return;
    }

    lvrh.doRemove((QoreLValueGeneric&)val, typeInfo);
}

const void* ClosureVarValue::getLValueId() const {
    QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
    if (val.getType() == NT_REFERENCE) {
        ReferenceNode* ref = reinterpret_cast<ReferenceNode*>(val.v.n);
        return lvalue_ref::get(ref)->lvalue_id;
    }
    return this;
}

void ClosureVarValue::revokeFrameReference(ExceptionSink* xsink) {
    QoreObject* obj;
    {
        QoreSafeVarRWWriteLocker sl(rml);
        obj = val.revokeRealReference();
    }
    if (obj) {
        // after the variable's lock is released; see QoreLValue::revokeRealReference()
        qore_object_private::get(*obj)->unsetRealReference();
#ifdef DEBUG
        // tests hold the thread here; see qore_dbg_closure_var_release_hook
        if (qore_dbg_closure_var_release_hook_t hook = qore_dbg_closure_var_release_hook.load()) {
            hook(dbg_name.c_str());
        }
#endif
        obj->deref(xsink);
    }
}

int ClosureVarValue::getLValue(LValueHelper& lvh, bool for_remove, bool initial_assignment) const {
    if (read_only && !initial_assignment) {
        lvh.vl.xsink->raiseException("RUNTIME-READONLY-VIOLATION",
            "cannot modify read-only closure variable '%s'", id);
        return -1;
    }

    // a variable that only its frame can use is changed like a plain local variable: without the lock, and with
    // no recursive-reference scan, since nothing refers to it that a cycle could run through
    bool exclusive = frameExclusive();
    QoreSafeVarRWWriteLocker sl(rml, !exclusive);
    if (!exclusive && QoreTypeInfo::needsScan(typeInfo)) {
        lvh.setClosure(const_cast<ClosureVarValue*>(this));
    }
    if (val.getType() == NT_REFERENCE) {
        // issue #5413: prevent a crash due to stack exhaustion
        if (check_stack(lvh.vl.xsink)) {
            return -1;
        }
        ReferenceHolder<ReferenceNode> ref(reinterpret_cast<ReferenceNode*>(val.v.n->refSelf()), lvh.vl.xsink);
        const QoreTypeInfo* effectiveRefTypeInfo = val.assigned && is_no_narrow_container_type(refTypeInfo)
            ? refTypeInfo.get() : nullptr;
        sl.release();
        LocalRefHelper<ClosureVarValue> helper(this, **ref, lvh.vl.xsink);
        if (!helper || lvh.doEnteredReferenceLValue(*ref, for_remove)) {
            return -1;
        }
        // see LocalVarValue::getLValue()
        lvh.adoptReferenceProgram(helper.takeProgramEntry());
        if (for_remove && QoreTypeInfo::hasType(refTypeInfo)) {
            lvh.noteReferenceType(refTypeInfo);
        }
        // Preserve no-narrow marker types; broad references must keep the resolved lvalue type.
        if (effectiveRefTypeInfo) {
            lvh.setTypeInfo(effectiveRefTypeInfo);
        }
        return 0;
    }

    if (!exclusive) {
        lvh.set(rml);
        sl.stay_locked();
    }
    const QoreTypeInfo* vti = val.assigned && refTypeInfo ? refTypeInfo : typeInfo;
    // a variable that a closure registered process-wide captured: the write is checked by the rule of the registered
    // objects (qore#7937).  The flag is read with the lock held (a registered variable is never frame-exclusive, so
    // the lock is held), after the registration set it before it read the value
    if (registered.load(std::memory_order_acquire)) [[unlikely]] {
        // a path of the registered graph, whatever the rule of the write: the pinned containers that the write leaves
        // and the container that the source of a weak assignment designates are marked as part of the graph
        // (qore#8936)
        lvh.noteRegisteredPath();
        int rc = lvh.setRegisteredCellWrite(const_cast<ClosureVarValue*>(this), (QoreLValueGeneric&)val, vti);
        if (rc < 0) {
            return -1;
        }
        if (!rc) {
            return 0;
        }
    }
    lvh.setValue((QoreLValueGeneric&)val, vti);
    return 0;
}

void ClosureVarValue::remove(LValueRemoveHelper& lvrh) {
    if (read_only) {
        lvrh.getExceptionSink()->raiseException("RUNTIME-READONLY-VIOLATION",
            "cannot remove read-only closure variable '%s'", id);
        return;
    }

    QoreSafeVarRWWriteLocker sl(rml, !frameExclusive());
    if (val.getType() == NT_REFERENCE) {
        ReferenceHolder<ReferenceNode> ref(reinterpret_cast<ReferenceNode*>(val.v.n->refSelf()), lvrh.getExceptionSink());
        sl.release();
        // in the reference's context, as for a local variable (qore#8094)
        lvrh.doRemoveReference(**ref);
        return;
    }

    // a variable that a closure registered process-wide captured: a removal of what it holds is a write of NOTHING
    // (qore#7937).  Code that no sandbox governs drops nothing that it could not drop before; code under an isolation
    // domain changes no registered variable; trusted (governed) code removes plain data only.  The flag is read with
    // the lock held, as in getLValue()
    if (registered.load(std::memory_order_acquire)) [[unlikely]] {
        // a natively stored scalar can be returned in a new node, which is released (qore#9804); a node that the
        // variable holds is only borrowed: releasing a reference to an object can wait for locks of other threads
        ValueHolder scalar(val.type == QV_Node ? QoreValue() : val.getReferencedValue(), lvrh.getExceptionSink());
        if (!qore_registered_cell_removal_allowed(id, val.type == QV_Node ? val.getValue() : *scalar,
                lvrh.getExceptionSink())) {
            return;
        }
    }
    lvrh.doRemove((QoreLValueGeneric&)val, typeInfo);
}

void ClosureVarValue::ref() const {
    // no lock: the count is atomic, and the reference being copied keeps the variable alive
    references.fetch_add(1, std::memory_order_relaxed);
}

#ifdef DEBUG
std::atomic<ClosureVarValue::dbg_after_rescan_t> ClosureVarValue::dbg_after_rescan{nullptr};
std::atomic<qore_dbg_closure_var_decide_hook_t> qore_dbg_closure_var_decide_hook{nullptr};
std::atomic<qore_dbg_closure_var_release_hook_t> qore_dbg_closure_var_release_hook{nullptr};
std::atomic<qore_dbg_reference_lvalue_hook_t> qore_dbg_reference_lvalue_hook{nullptr};
std::atomic<qore_dbg_weak_source_copy_hook_t> qore_dbg_weak_source_copy_hook{nullptr};
std::atomic<qore_dbg_weak_source_copy_hook_t> qore_dbg_locked_change_hook{nullptr};
std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collect_hook{nullptr};
std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collect_decided_hook{nullptr};
std::atomic<qore_dbg_closure_var_collect_hook_t> qore_dbg_closure_var_collected_hook{nullptr};
#endif

void ClosureVarValue::deref(ExceptionSink* xsink, bool real) {
    // NOTE: do not access val here without holding rml; val may be modified concurrently
    // by another thread that holds a reference to this ClosureVarValue
    printd(QORE_DEBUG_OBJ_REFS, "ClosureVarValue::deref() this: %p refs: %d -> %d rcount: %d rset: %p real: %d\n",
        this, references.load(), references.load() - 1, rcount, rset.load(std::memory_order_relaxed), real);

    // Fast path: a captured variable in no recursive set has nothing for this dereference to decide, so the
    // reference is released with one atomic operation and no lock; see RObject::tryFastDeref().  A variable shared
    // between closures is dereferenced whenever one of them goes out of scope.  The frame's real reference is never
    // released here, as it is the last real reference.
    int fast = tryFastDeref(real);
    if (__builtin_expect(fast > 0, 1)) {
        return;
    }

    derefSlow(xsink, real, fast);
}

void ClosureVarValue::derefSlow(ExceptionSink* xsink, bool real, int fast) {
    if (qore_weak_lock_depth && qore_weak_defer_release(this, true, real, fast)) [[unlikely]] {
        return;
    }
    // Keep the variable ALLOCATED for the duration of the call, as qore_object_private::customDeref() does for an
    // object, and drain the DGC OOM retry list afterwards if an earlier dereference queued entries on it
    // (qore#9057, qore#9629).  This dereference has already released its own reference, and a scan started here holds
    // references on the graph it walks and releases them when it ends (RSetHelper::releaseHeld(), called from
    // ~RSetHelper inside the loop below).  When another thread has meanwhile released the variable's other references
    // - a closure that captured it and ran on a handler thread, for example - releasing them dereferences this very
    // variable on this thread: its last reference goes away, it is deleted, its last weak reference goes away, and its
    // memory is freed while this frame still uses its lock.  RObject::derefDone() does not wait for a dereference that
    // this thread owns (it would wait for itself), so nothing else stops that.  A weak reference does not keep the
    // variable alive, only allocated, so this changes nothing about when its value is released.
    RObjectDerefGuard deref_guard(static_cast<RObject*>(this), xsink);

    RSetDerefHelper cycle_cleanup(xsink);
    int ref_copy;
    bool do_del = false;
    {
        // if the fast path released the last reference, the helper only registers this dereference in progress
        robject_dereference_helper qodh(this, real, !fast);
        ref_copy = qodh.getRefs();

        if (!ref_copy) {
            do_del = true;
        }
        // The loop below takes the rsection EXCLUSIVELY, so it is only entered for a variable in a recursive set, or
        // for the dereference that releases the frame's real reference when a scan was deferred while the frame held
        // the variable: a variable in no set with no deferred scan has nothing to decide (rcount is zero whenever
        // rset is null, see RObject::rset, and ref_copy is non-zero here).  The fast path above already declined
        // for this dereference, but a set can have been released since.  See design/dgc.md, "A dereference that
        // has nothing to decide takes no lock", and design/closure-bound-locals.md.
        else if (rset.load(std::memory_order_acquire) || qodh.hasDeferredScan()) {
#ifdef DEBUG
            // this dereference has taken its count and has a decision to make; tests hold it here, so that another
            // thread decides first
            if (qore_dbg_closure_var_decide_hook_t hook = qore_dbg_closure_var_decide_hook.load()) {
                hook(dbg_name.c_str());
            }
#endif
            // set once this dereference has rescanned; see RSet::keepNeedsRescan()
            bool rescanned = false;
            // the count with which the collection was decided, and the releases of the locking path read with it
            // (RSet::canDelete(), abandonCollectionIfReferenced())
            int decided_refs = 0;
            unsigned decided_releases = 0;
            bool collecting = false;
            // a dereference that abandons a collection decides again: see below
        decide_again:
            while (true) {
                {
                    QoreRSectionLocker al(rml);
                    // an rsection held by a thread that does not exist in this child of fork() is never released,
                    // and the variable's graph is not collectable in this process: nothing is decided (qore#8345)
                    if (!al.hasRSection()) {
                        return;
                    }
#ifdef DEBUG
                    q_inc_deref_rsection_count();
#endif

                    RSet* rs = rset.load(std::memory_order_relaxed);
                    if (!qodh.deferredScan()) {
                        if (!rs) {
                            // a variable in no recursive set has no recursive references either
                            assert(!rcount);
                            break;
                        }
                        int rc = rs->canDelete(ref_copy, rcount, rescanned, *this, cycle_cleanup, &decided_refs,
                            &decided_releases);
                        if (rc == 1) {
                            // another dereference can have decided to collect the variable as well; only the one
                            // that claims the collection deletes it (RObject::claimCollection())
                            if (claimCollection()) {
                                printd(QORE_DEBUG_OBJ_REFS, "ClosureVarValue::deref() this: %p found recursive "
                                    "reference; deleting value\n", this);
                                // the collection is decided while the variable is in a committed set: its releases
                                // are made in the locking path from now on, until the value is released or the
                                // collection is abandoned (qore#7546)
                                {
                                    AutoLocker al(rlck);
                                    collect_pending.fetch_add(1, std::memory_order_relaxed);
                                }
                                collecting = true;
                                do_del = true;
                            }
                            break;
                        }
                        if (!rc) {
                            break;
                        }
                        assert(rc == -1);
                    }
                }
                if (!qodh.doScan()) {
                    return;
                }
                // need to recalculate references: a scan deferred while the frame held the variable is made here,
                // after which the loop decides collection with the set it found
                RSetHelper rsh(*this, xsink);
                // a scan that collided with a lock held by a thread that does not exist in this child of fork()
                // committed nothing, and the graph is not collectable in this process: deciding again would scan
                // again (qore#8345)
                if (rsh.failed()) {
                    return;
                }
                // the scan was deferred: the variable has a real reference again, taken since this dereference took
                // its count.  The release of the last real reference makes the deferred scan and decides then;
                // deciding again here would find the set as invalid as before and defer the scan again, for as long
                // as the real reference is held (see qore_object_private::customDeref())
                if (rsh.deferred()) {
                    return;
                }
                // a scan another thread made instead can predate an edge the set is marked for
                if (!rsh.skipped()) {
                    rescanned = true;
                }
#ifdef DEBUG
                {
                    ClosureVarValue::dbg_after_rescan_t hook = dbg_after_rescan.load();
                    if (hook) {
                        hook(this, xsink);
                    }
                }
#endif
            }
            if (collecting) {
#ifdef DEBUG
                // the collection is decided and claimed; tests hold this thread here, so that another thread takes a
                // reference to the variable meanwhile
                if (qore_dbg_closure_var_collect_hook_t hook = qore_dbg_closure_var_collect_decided_hook.load()) {
                    hook(dbg_name.c_str());
                }
#endif
                // a reference taken since the decision (a call of a closure that captured the variable, made through
                // a weak reference to an object of the set) keeps the value: the collection is abandoned, and the
                // later releases decide again (qore#7546); so does a reference taken since to another member or a
                // node of the set (an object of the set or a closure that captured the variable, read through a weak
                // reference), which the members' and nodes' counts recorded at the decision show (qore#7556).  Lock
                // order: the variable's rml, then the rlck of each member in turn, then the variable's rlck
                bool abandoned;
                {
                    QoreAutoVarRWWriteLocker al(rml);
                    abandoned = abandonCollectionIfReferenced(decided_refs, decided_releases,
                        cycle_cleanup.referencedSinceDecision());
                    if (!abandoned) {
                        // the value is taken in the same critical section, and released when the deletion is made
                        takeCollectedValue();
                    }
                }
                // the record's weak references are released with no lock held
                cycle_cleanup.releaseDecision();
#ifdef DEBUG
                if (!abandoned) {
                    if (qore_dbg_closure_var_collect_hook_t hook = qore_dbg_closure_var_collect_hook.load()) {
                        hook(dbg_name.c_str());
                    }
                    // the value has been taken and is not released yet; tests hold this thread here, so that another
                    // thread reads a closure that captured the variable meanwhile
                    if (qore_dbg_closure_var_collect_hook_t hook = qore_dbg_closure_var_collected_hook.load()) {
                        hook(dbg_name.c_str());
                    }
                }
#endif
                if (abandoned) {
                    printd(QORE_DEBUG_OBJ_REFS, "ClosureVarValue::deref() this: %p referenced since the collection "
                        "was decided; abandoned\n", this);
                    do_del = false;
                    collecting = false;
                    qodh.abandonDelete();
                    // this dereference decides again, with the count as it is now: the reference taken since can
                    // have been released already, and its release, which found the collection claimed by this
                    // dereference, decided nothing; a reference still held makes the decision fail, and its release
                    // decides then.  The other members of a set with nodes are still retained by this dereference
                    // (cycle_cleanup), so a decision made while they are fails at them; their releases at the end of
                    // this dereference decide then, and the one that finds a node held from outside the set watches
                    // it (RSet::canDelete(), qore#7556)
                    goto decide_again;
                }
            }
            if (do_del) {
                qodh.willDelete();
            }
        }
    }

    if (do_del) {
        // first invalidate any rset; the deletion of a variable in a valid recursive set rechecks the set's other
        // members, in a function of its own, so that the deletion of any other variable runs the instructions that it
        // ran before (qore#9077)
        if (!removeInvalidateRSetIfNotValid()) [[unlikely]] {
            deleteInValidSet(xsink, ref_copy, cycle_cleanup);
            return;
        }
        // the deletion releases a weak reference that keeps the variable allocated until it is made, as it can be
        // deferred: when this was the last reference, the initial weak reference, after whose release the variable
        // is deleted when no other weak reference remains (one held by an LValueHelper or by the watch of a
        // recursive set, for example), as for objects; otherwise, for a variable collected with its recursive set,
        // a weak reference taken here
        if (ref_copy) {
            tRef();
        } else {
            printd(QORE_DEBUG_OBJ_REFS, "ClosureVarValue::deref() this: %p deleting\n", this);
        }
        // now delete the value which should cause the entire chain to be destroyed
        deleteOrDefer(xsink, cycle_cleanup);
    }
}

void ClosureVarValue::deleteInValidSet(ExceptionSink* xsink, int ref_copy, RSetDerefHelper& cycle_cleanup) {
    // the other members of the set are rechecked once the value is released (see RSetOrphans); the set can have been
    // invalidated by another thread since removeInvalidateRSetIfNotValid() found it valid, in which case nothing is
    // kept
    RSetOrphans orphans;
    removeInvalidateRSet(orphans);
    // as in deref()
    if (ref_copy) {
        tRef();
    } else {
        printd(QORE_DEBUG_OBJ_REFS, "ClosureVarValue::deleteInValidSet() this: %p deleting\n", this);
    }
    deleteOrDefer(xsink, cycle_cleanup);
    // a member held through the value has a reference from outside the remaining set while the value is not
    // released, as when the deletion is deferred to an enclosing deletion loop, and is not rechecked here: the
    // release of the value dereferences it, or it is rescanned by its next dereference, as without a recheck
    orphans.recheck(xsink);
}

bool ClosureVarValue::scanMembers(RSetHelper& rsh) {
    //printd(5, "ClosureVarValue::scanMembers() scanning %p %s\n", val.getInternalNode(), get_type_name(val.getInternalNode()));
    return scanCheck(rsh, val.getInternalNode());
}

AbstractQoreNode* ClosureVarValue::getReference(const QoreProgramLocation* loc, const char* name, const void*& lvalue_id) {
    //printd(5, "ClosureVarValue::getReference() this: %p '%s' type: '%s' assigned: %d ti: '%s' rti: '%s'\n", this, name, val.getTypeName(), val.assigned, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(refTypeInfo));
    {
        QoreSafeVarRWWriteLocker sl(rml, !frameExclusive());
        if (val.getType() == NT_REFERENCE) {
            ReferenceNode* ref = reinterpret_cast<ReferenceNode*>(val.v.n);
            lvalue_id = lvalue_ref::get(ref)->lvalue_id;
        } else {
            // creating a reference to an unassigned reference assigns the reference
            if (refTypeInfo) {
                typeInfo = refTypeInfo;
            }
            lvalue_id = this;
        }
    }

    //printd(5, "ClosureVarValue::getReference() this: %p '%s' closure lvalue_id: %p\n", this, name, lvalue_id);
    return new VarRefImmediateNode(loc, strdup(name), this, typeInfo);
}

// LocalVar type narrowing methods

bool LocalVar::isAutoTypeInfo(const QoreTypeInfo* ti) {
    // Check for plain auto types
    if (ti == autoTypeInfo || ti == autoNoNarrowTypeInfo) {
        return true;
    }
    // Check for container auto types (but NOT pure auto - it's meant to hold any type)
    // Note: softlist<auto> is excluded because it accepts scalar values that get
    // automatically converted to lists, making straightforward type narrowing incorrect
    if (ti == autoHashTypeInfo || ti == autoHashOrNothingTypeInfo
        || ti == autoListTypeInfo || ti == autoListOrNothingTypeInfo
        || ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo
        || ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo) {
        return true;
    }
    // Check for complex types with auto element type (hash only, not list)
    // List types are excluded because softlist accepts scalars
    const QoreTypeInfo* elementType = QoreTypeInfo::getComplexHashValueType(ti);
    if (elementType == autoTypeInfo || elementType == autoNoNarrowTypeInfo) {
        return true;
    }
    return false;
}

bool LocalVar::isNoNarrowMarkerType(const QoreTypeInfo* ti, const QoreTypeInfo*& base_ti) {
    if (ti == autoNoNarrowTypeInfo) {
        base_ti = autoTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowHashTypeInfo) {
        base_ti = autoHashTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowHashOrNothingTypeInfo) {
        base_ti = autoHashOrNothingTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowListTypeInfo) {
        base_ti = autoListTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowListOrNothingTypeInfo) {
        base_ti = autoListOrNothingTypeInfo;
        return true;
    }
    base_ti = ti;
    return false;
}

const QoreTypeInfo* LocalVar::getTypeInfoForLValue() const {
    // Return the NoNarrow version of the type so LValueHelper::assign() can properly strip types
    return no_narrowing ? get_no_narrow_lvalue_type(typeInfo) : typeInfo;
}

void LocalVar::parseSetNarrowedType(const QoreTypeInfo* ti, const QoreProgramLocation* loc) {
    if (!is_auto_type || no_narrowing || is_top_level || closure_use) {
        return;
    }

    // the type is kept for the code that follows, which can change the value without narrowing it again (a compound
    // assignment such as += does not): a date has no subtype at run time (issue #5722)
    ti = QoreTypeInfo::getRuntimeValueType(ti);

    // Handle assignment of untyped values by resetting narrowing
    if (!QoreTypeInfo::hasType(ti)) {
        narrowedTypeInfo = nullptr;
        narrowedLoc = nullptr;
        QORE_DEBUG_NARROW_RESET(name.c_str(), "untyped assignment");
        return;
    }
    // For NOTHING/NULL assignments, set narrowed type to nothingTypeInfo so branch
    // merging can produce proper nullable types (e.g., int | nothing = *int)
    if (ti == nothingTypeInfo || ti == nullTypeInfo) {
        narrowedTypeInfo = nothingTypeInfo;
        narrowedLoc = loc;
        return;
    }
    // A direct assignment replaces the previous narrowed type.  If the new
    // value is only known as auto, keeping a previous concrete type is stale.
    if (ti == autoTypeInfo || ti == autoNoNarrowTypeInfo) {
        narrowedTypeInfo = nullptr;
        narrowedLoc = nullptr;
        QORE_DEBUG_NARROW_RESET(name.c_str(), "auto assignment");
        return;
    }
    narrowedTypeInfo = ti;
    narrowedLoc = loc;
    QORE_DEBUG_NARROW_SET(name.c_str(), typeInfo, ti);
}

void LocalVar::parseMergeNarrowedType(const QoreTypeInfo* ti) {
    // a date has no subtype at run time (issue #5722; see LocalVar::parseSetNarrowedType())
    ti = QoreTypeInfo::getRuntimeValueType(ti);
    if (!is_auto_type || no_narrowing || is_top_level || closure_use) {
        return;
    }
    // Don't merge if the new type is unspecified
    if (!QoreTypeInfo::hasType(ti)) {
        return;
    }
    if (!narrowedTypeInfo) {
        narrowedTypeInfo = ti;
        return;
    }
    // Use matchCommonType to find union type
    // Note: matchCommonType modifies the first argument in place
    const QoreTypeInfo* common = narrowedTypeInfo;
    if (!QoreTypeInfo::matchCommonType(common, ti)) {
        // Types are incompatible, fall back to auto
        narrowedTypeInfo = nullptr;
    } else {
        narrowedTypeInfo = common;
    }
}

// Var (global variable) narrowed type methods

bool Var::isAutoTypeInfo(const QoreTypeInfo* ti) {
    // Check for plain auto types
    if (ti == autoTypeInfo || ti == autoNoNarrowTypeInfo) {
        return true;
    }
    // Check for container auto types (but NOT pure auto - it's meant to hold any type)
    // Note: softlist<auto> is excluded because it accepts scalar values that get
    // automatically converted to lists, making straightforward type narrowing incorrect
    if (ti == autoHashTypeInfo || ti == autoHashOrNothingTypeInfo
        || ti == autoListTypeInfo || ti == autoListOrNothingTypeInfo
        || ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo
        || ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo) {
        return true;
    }
    // Check for complex types with auto element type (hash only, not list)
    // List types are excluded because softlist accepts scalars
    const QoreTypeInfo* elementType = QoreTypeInfo::getComplexHashValueType(ti);
    if (elementType == autoTypeInfo || elementType == autoNoNarrowTypeInfo) {
        return true;
    }
    return false;
}

bool Var::isNoNarrowMarkerType(const QoreTypeInfo* ti, const QoreTypeInfo*& base_ti) {
    if (ti == autoNoNarrowTypeInfo) {
        base_ti = autoTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowHashTypeInfo) {
        base_ti = autoHashTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowHashOrNothingTypeInfo) {
        base_ti = autoHashOrNothingTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowListTypeInfo) {
        base_ti = autoListTypeInfo;
        return true;
    }
    if (ti == autoNoNarrowListOrNothingTypeInfo) {
        base_ti = autoListOrNothingTypeInfo;
        return true;
    }
    base_ti = ti;
    return false;
}

