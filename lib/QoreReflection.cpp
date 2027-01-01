/* -*- indent-tabs-mode: nil -*- */
/*
    QoreReflection.cpp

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

#include "qore/intern/LexicalReflection.h"
#include "qore/Qore.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/Function.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/QoreSandboxManager.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreStatementTemps.h"

#include <algorithm>

const char* get_access_string(ClassAccess access) {
    switch (access) {
        case Public: return "public";
        case Private: return "private";
        case Internal: return "private:internal";
        default: break;
    }
    assert(false);
    return nullptr;
}

const char* qore_type_get_name(const QoreTypeInfo* ti) {
    return QoreTypeInfo::getName(ti);
}

const char* qore_type_get_path(const QoreTypeInfo* ti) {
    return QoreTypeInfo::getPath(ti);
}

bool qore_type_equal(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    return QoreTypeInfo::equal(ti1, ti2);
}

bool qore_type_is_input_output_compatible(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    return QoreTypeInfo::runtimeTypeMatch(ti1, ti2) > 0;
}

bool qore_type_is_output_compatible(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    return QoreTypeInfo::isOutputCompatible(ti1, ti2);
}

bool qore_type_is_assignable_from(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    return QoreTypeInfo::parseAccepts(ti1, ti2);
}

QoreValue qore_type_assign_value(const QoreTypeInfo* t, const QoreValue value, ExceptionSink* xsink) {
    ValueHolder rv(value.refSelf(), xsink);
    QoreTypeInfo::acceptAssignmentNative(t, "<type assignment>", *rv, xsink, nullptr);
    return *xsink ? QoreValue() : rv.release();
}

qore_type_t qore_type_get_base_type(const QoreTypeInfo* t) {
    return QoreTypeInfo::getBaseType(t);
}

QoreHashNode* qore_type_get_accept_types(const QoreTypeInfo* t) {
    return QoreTypeInfo::getAcceptTypes(t);
}

QoreHashNode* qore_type_get_accept_types(const QoreTypeInfo* t, bool simple) {
    return QoreTypeInfo::getAcceptTypes(t, simple);
}

QoreHashNode* qore_type_get_return_types(const QoreTypeInfo* t) {
    return QoreTypeInfo::getReturnTypes(t);
}

QoreHashNode* qore_type_get_return_types(const QoreTypeInfo* t, bool simple) {
    return QoreTypeInfo::getReturnTypes(t, simple);
}

bool qore_type_is_assignable_from(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2, bool& may_not_match) {
    if (may_not_match) {
        may_not_match = false;
    }
    return QoreTypeInfo::parseAccepts(ti1, ti2, may_not_match);
}

int qore_type_is_assignable_from(const QoreTypeInfo* t, QoreValue value) {
    // an assignment folds the elements of a container that it can convert
    return QoreTypeInfo::runtimeAcceptsValue(t, value, qore_get_native_semantic_policy(), true);
}

bool qore_type_can_convert_to_scalar(const QoreTypeInfo* ti) {
    return QoreTypeInfo::canConvertToScalar(ti);
}

bool qore_type_has_default_value(const QoreTypeInfo* ti) {
    return QoreTypeInfo::hasDefaultValue(ti);
}

QoreValue qore_type_get_default_value(const QoreTypeInfo* ti) {
    return QoreTypeInfo::getDefaultQoreValue(ti);
}

bool qore_type_is_typed_code(const QoreTypeInfo* ti) {
    return QoreTypeInfo::getComplexCodeType(ti) != nullptr;
}

const QoreTypeInfo* qore_type_get_code_return_type(const QoreTypeInfo* ti) {
    const QoreComplexCodeTypeInfo* code_type = QoreTypeInfo::getComplexCodeType(ti);
    return code_type ? code_type->getReturnType() : nullptr;
}

bool qore_type_get_code_param_types(const QoreTypeInfo* ti, type_vec_t& params) {
    const QoreComplexCodeTypeInfo* code_type = QoreTypeInfo::getComplexCodeType(ti);
    if (!code_type) {
        return false;
    }
    // a copy: the types can be orphaned (issue #6419)
    params = code_type->getParamTypes().toVector();
    return true;
}

const type_vec_t* qore_type_get_code_param_types(const QoreTypeInfo* ti) {
    const QoreComplexCodeTypeInfo* code_type = QoreTypeInfo::getComplexCodeType(ti);
    // a copy kept with the type, whose elements are orphaned with the type's own (issue #6936)
    return code_type ? code_type->getLegacyParamTypes() : nullptr;
}

bool qore_type_code_has_varargs(const QoreTypeInfo* ti) {
    const QoreComplexCodeTypeInfo* code_type = QoreTypeInfo::getComplexCodeType(ti);
    return code_type && code_type->hasVarArgs();
}

bool qore_type_is_parameterized(const QoreTypeInfo* ti) {
    if (QoreTypeInfo::getParameterizedClassType(ti)) {
        return true;
    }
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(ti);
    return hd && typed_hash_decl_private::get(*hd)->isParameterizedHashDecl();
}

bool qore_type_get_type_arguments(const QoreTypeInfo* ti, type_vec_t& args) {
    const QoreParameterizedClassTypeInfo* parameterized_type = QoreTypeInfo::getParameterizedClassType(ti);
    if (parameterized_type) {
        // a copy: the types can be orphaned (issue #6419)
        args = parameterized_type->getTypeArgs().toVector();
        return true;
    }
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(ti);
    if (hd && typed_hash_decl_private::get(*hd)->isParameterizedHashDecl()) {
        args = typed_hash_decl_private::get(*hd)->getTypeArgs();
        return true;
    }
    return false;
}

const type_vec_t* qore_type_get_type_arguments(const QoreTypeInfo* ti) {
    const QoreParameterizedClassTypeInfo* parameterized_type = QoreTypeInfo::getParameterizedClassType(ti);
    if (parameterized_type) {
        // a copy kept with the type, whose elements are orphaned with the type's own (issue #6936)
        return parameterized_type->getLegacyTypeArgs();
    }
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(ti);
    if (hd && typed_hash_decl_private::get(*hd)->isParameterizedHashDecl()) {
        // the hashdecl's own vector, as before
        return &typed_hash_decl_private::get(*hd)->getTypeArgs();
    }
    return nullptr;
}

bool qore_type_is_type_parameter(const QoreTypeInfo* ti) {
    return qore_get_type_parameter_type_info(ti) != nullptr;
}

const QoreClass* qore_type_get_type_parameter_owner_class(const QoreTypeInfo* ti) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi ? tpi->getOwnerClass() : nullptr;
}

const TypedHashDecl* qore_type_get_type_parameter_owner_hashdecl(const QoreTypeInfo* ti) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi ? tpi->getOwnerHashDecl() : nullptr;
}

size_t qore_type_get_type_parameter_index(const QoreTypeInfo* ti) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi ? tpi->getIndex() : static_cast<size_t>(-1);
}

const char* qore_type_get_type_parameter_name(const QoreTypeInfo* ti) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi ? tpi->getParameterName().c_str() : nullptr;
}

bool qore_type_parameter_accepts_nothing(const QoreTypeInfo* ti) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi ? tpi->isOrNothing() : false;
}

bool qore_type_is_union(const QoreTypeInfo* ti) {
    return QoreTypeInfo::getUnionType(ti) != nullptr;
}

type_vec_t* qore_type_get_union_member_types(const QoreTypeInfo* ti) {
    const QoreUnionTypeInfo* union_type = QoreTypeInfo::getUnionType(ti);
    if (!union_type) {
        return nullptr;
    }
    return new type_vec_t(union_type->getMemberTypes());
}

const QoreClass* QoreExternalVariant::getClass() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getClass();
}

const char* QoreExternalVariant::getSignatureText() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getSignature()->getSignatureText();
}

int64 QoreExternalVariant::getCodeFlags() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getFlags();
}

const QoreStringNode* QoreExternalVariant::getDeprecationMessage() const {
    const UserVariantBase* uvb = reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getUserVariantBase();
    return uvb ? uvb->getDeprecationMessage() : nullptr;
}

bool QoreExternalVariant::isModulePublic() const {
    const QoreClass* cls = getClass();
    return cls
        ? cls->isModulePublic()
        : reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->isModulePublic();
}

bool QoreExternalVariant::isSynchronized() const {
    const UserVariantBase* uvb = reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getUserVariantBase();
    return uvb && uvb->isSynchronized();
}

bool QoreExternalVariant::isBuiltin() const {
    return !reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->isUser();
}

bool QoreExternalVariant::isNamedCallable() const {
    const AbstractQoreFunctionVariant* v = reinterpret_cast<const AbstractQoreFunctionVariant*>(this);
    return v->isNamedCallable() && (!v->hasVarargs() || v->numParams());
}

bool QoreExternalVariant::hasBody() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->hasBody();
}

int64 QoreExternalVariant::getDomain() const {
    int64 rc = reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getFunctionality();
    const QoreClass* cls = getClass();
    if (cls) {
        rc |= cls->getDomain();
    }

    return rc;
}

unsigned QoreExternalVariant::numParams() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->numParams();
}

const QoreTypeInfo* QoreExternalVariant::getReturnTypeInfo() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getReturnTypeInfo();
}

const type_vec_t& QoreExternalVariant::getParamTypeList() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getSignature()->getTypeList();
}

const arg_vec_t& QoreExternalVariant::getDefaultArgList() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getSignature()->getDefaultArgList();
}

const name_vec_t& QoreExternalVariant::getParamNames() const {
    return reinterpret_cast<const AbstractQoreFunctionVariant*>(this)->getSignature()->getParamNames();
}

const QoreExternalProgramLocation* QoreExternalVariant::getSourceLocation() const {
    const AbstractQoreFunctionVariant* v = reinterpret_cast<const AbstractQoreFunctionVariant*>(this);
    const UserVariantBase* uvb = v->getUserVariantBase();
    if (uvb) {
        return reinterpret_cast<const QoreExternalProgramLocation*>(
            uvb->getUserSignature()->getParseLocation());
    }
    // Builtin variant — prefer the per-variant .qpp source location
    // pushed by QoreBuiltinSrcLocHelper during registration.  Falls
    // back to the `<builtin>,-1,-1` sentinel when no location was
    // registered (hand-written addBuiltinVariant callers that don't
    // wrap the call in the helper).
    if (const QoreProgramLocation* bloc = v->getBuiltinSourceLocation()) {
        return reinterpret_cast<const QoreExternalProgramLocation*>(bloc);
    }
    return reinterpret_cast<const QoreExternalProgramLocation*>(&loc_builtin);
}

const QoreMethod* QoreExternalMethodVariant::getMethod() const {
    return reinterpret_cast<const MethodVariantBase*>(this)->method();
}

bool QoreExternalMethodVariant::isAbstract() const {
    return reinterpret_cast<const MethodVariantBase*>(this)->isAbstract();
}

bool QoreExternalMethodVariant::isFinal() const {
    return reinterpret_cast<const MethodVariantBase*>(this)->isFinal();
}

bool QoreExternalMethodVariant::isStatic() const {
    return getMethod()->isStatic();
}

bool QoreExternalMethodVariant::isConstMethod() const {
    return reinterpret_cast<const MethodVariantBase*>(this)->isConstMethod();
}

ClassAccess QoreExternalMethodVariant::getAccess() const {
    return reinterpret_cast<const MethodVariantBase*>(this)->getAccess();
}

const char* QoreExternalMethodVariant::getAccessString() const {
    return get_access_string(getAccess());
}

const QoreTypeInfo* QoreExternalMemberBase::getTypeInfo() const {
    return reinterpret_cast<const QoreMemberInfoBase*>(this)->getTypeInfo();
}

const QoreTypeInfo* QoreExternalMemberBase::getTypeInfo(const QoreClass& cls, const QoreTypeInfo* receiver) const {
    // Use only the reflected receiver, never the caller's type arguments (qore#9271).
    return qore_substitute_type_params_if_needed(getTypeInfo(), receiver ? receiver : cls.getTypeInfo(), nullptr);
}

//! raises the exception for the default value of a member whose initialization expression needs an object (qore#8987)
/** @param cls the class whose member list has \a mi, if known
*/
static int qore_raise_member_default_needs_object(const QoreMemberInfoBase* mi, const qore_class_private* cls,
        ExceptionSink* xsink) {
    const char* mname = nullptr;
    if (cls) {
        for (auto& i : cls->members.getList()) {
            if (i.second == mi) {
                mname = i.first;
                break;
            }
        }
    }
    QoreStringNode* desc = new QoreStringNode("the initialization expression of member ");
    if (mname) {
        desc->sprintf("'%s::%s' ", cls->name.c_str(), mname);
    }
    if (mi->loc && mi->loc->getFile()) {
        desc->sprintf("declared at %s:%d ", mi->loc->getFile(), mi->loc->start_line);
    }
    desc->concat("needs an object of the class: it refers to self, to a member or a method of the object, or starts "
        "a background expression in the object's context, so it cannot be evaluated without an object");
    xsink->raiseException("MEMBER-INITIALIZER-ERROR", desc);
    return -1;
}

//! keeps the source Program of the class \a cls with \a keep and enters it with \a entry for the evaluation of a
//! member's default value: the initializer is code of the class's Program, as when an object of the class is created
//! (qore#9153)
/** @return 0 for OK, -1 if an exception was raised (the Program has been deleted)
*/
static int qore_enter_member_default_program(const qore_class_private& cls, QoreDeclaringProgramHelper& keep,
        QoreMemberInitProgramHolder& entry, ExceptionSink* xsink) {
    if (cls.enterSourceProgramForInit(keep, xsink)) {
        return -1;
    }
    return cls.enterProgramForMemberInit(entry, xsink);
}

//! evaluates the initialization expression of a member for its default value without an object (qore#8987)
/** The caller's object, such as a reflection object, is not an object of the class: the expression is evaluated with
    no object, in the context of the class that declares the member (nullptr for a hashdecl member).  A caller's
    closure needs no detaching: closure variables are found by their declaration, and the expression can use only its
    own local variables and the top-level ones, which a caller's closure holds only as the same variables
*/
static QoreValue qore_eval_member_default(const QoreMemberInfoBase* mi, const qore_class_private* cls_ctx,
        ExceptionSink* xsink) {
    assert(mi->initIsCode());
    // a call of user code: the expression can ask for its own value more than once without any other call
    if (check_user_call(xsink)) {
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, cls_ctx);
    // the expression is evaluated as a statement of its own, as when an object is created (see
    // qore_class_private::initMember())
    ++q_user_code_runs;
    QoreScopedEvalHolder val(mi->exp, true, xsink);
    return *xsink ? QoreValue() : val.takeReferencedValue();
}

QoreValue QoreExternalMemberBase::getDefaultValue(ExceptionSink* xsink) const {
    const QoreMemberInfoBase* mi = reinterpret_cast<const QoreMemberInfoBase*>(this);
    if (!mi->initIsCode()) {
        return mi->exp.refSelf();
    }
    if (mi->initNeedsObject()) {
        qore_raise_member_default_needs_object(mi, mi->getDeclaringClass(), xsink);
        return QoreValue();
    }
    const qore_class_private* decl_cls = mi->getDeclaringClass();
    // the initializer is code of the Program of the class that declares it (see qore_enter_member_default_program())
    QoreDeclaringProgramHelper src_pgm_helper;
    QoreMemberInitProgramHolder entry;
    if (decl_cls && qore_enter_member_default_program(*decl_cls, src_pgm_helper, entry, xsink)) {
        return QoreValue();
    }
    return qore_eval_member_default(mi, decl_cls, xsink);
}

QoreValue QoreExternalMemberBase::getDefaultValue(const QoreClass& cls, ExceptionSink* xsink) const {
    return getDefaultValue(cls, nullptr, nullptr, xsink);
}

QoreValue QoreExternalMemberBase::getDefaultValue(const QoreClass& cls, const QoreTypeInfo* receiver, const char* name,
        ExceptionSink* xsink) const {
    const QoreMemberInfoBase* mi = reinterpret_cast<const QoreMemberInfoBase*>(this);
    const qore_class_private* decl = mi->getDeclaringClass();
    bool generic = decl && decl->hasTypeParams() && !mi->exp.isNothing();
    if (!generic && !mi->initIsCode()) {
        return mi->exp.refSelf();
    }
    const qore_class_private* qc = qore_class_private::get(cls);
    if (mi->initNeedsObject()) {
        qore_raise_member_default_needs_object(mi, qc, xsink);
        return QoreValue();
    }
    // the initializer of a normal member is code of the class that declares it, which is a parent class for a member
    // that the class inherits; that of a static variable is code of the class
    const qore_class_private* eval_cls = mi->getDeclaringClass();
    if (!eval_cls) {
        eval_cls = qc;
    }
    // the initializer is code of the class's source Program (see qore_enter_member_default_program())
    QoreDeclaringProgramHelper src_pgm_helper;
    QoreMemberInitProgramHolder entry;
    if (qore_enter_member_default_program(*eval_cls, src_pgm_helper, entry, xsink)) {
        return QoreValue();
    }
    if (!generic) {
        return qore_eval_member_default(mi, eval_cls, xsink);
    }
    // The expression uses the declaring class for access and the reflected class for type arguments.
    // As in initMember(), apply the specialized input filter even to a constant initializer (qore#9271).
    if (!receiver) {
        receiver = cls.getTypeInfo();
    }
    // a call of user code, as in qore_eval_member_default()
    if (check_user_call(xsink)) {
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, eval_cls);
    QoreRtReceiverTypeInfoGuard guard(receiver);
    ++q_user_code_runs;
    QoreScopedEvalHolder val(mi->exp, true, xsink);
    if (*xsink) {
        return QoreValue();
    }
    const QoreTypeInfo* target = mi->getTypeInfo();
    if (qore_type_contains_type_parameter(target)) {
        const QoreTypeInfo* concrete = getTypeInfo(cls, receiver);
        if (!qore_type_contains_type_parameter(concrete)) {
            val.ensureReferencedValue();
            QoreTypeInfo::acceptInputMember(concrete, name ? name : "<member>", *val, xsink,
                mi->getInitializerPolicy());
        }
    }
    return *xsink ? QoreValue() : val.takeReferencedValue();
}

QoreValue QoreExternalMemberBase::getDefaultValue(const TypedHashDecl& hd, ExceptionSink* xsink) const {
    const QoreMemberInfoBase* mi = reinterpret_cast<const QoreMemberInfoBase*>(this);
    if (!mi->initIsCode()) {
        return mi->exp.refSelf();
    }
    // the initializer is code of the Program that declared the hashdecl, which is kept (QoreDeclaringProgramHelper)
    // and entered as a call of its code (qore#9153)
    const typed_hash_decl_private* hdp = typed_hash_decl_private::get(hd);
    QoreDeclaringProgramHelper src_pgm_helper;
    if (hdp->enterSourceProgram(src_pgm_helper, xsink)) {
        return QoreValue();
    }
    QoreMemberInitProgramHolder entry;
    if (QoreProgram* pgm = hdp->getSourceProgram(); pgm && qore_enter_program_for_member_init(entry, pgm, xsink)) {
        return QoreValue();
    }
    // a hashdecl member's initializer has no object and runs in no class context
    return qore_eval_member_default(mi, nullptr, xsink);
}

const QoreExternalProgramLocation* QoreExternalMemberBase::getSourceLocation() const {
    const QoreProgramLocation* loc = reinterpret_cast<const QoreMemberInfoBase*>(this)->loc;
    return reinterpret_cast<const QoreExternalProgramLocation*>(loc ? loc : &loc_builtin);
}

ClassAccess QoreExternalMemberVarBase::getAccess() const {
    return reinterpret_cast<const QoreMemberInfoBaseAccess*>(this)->getAccess();
}

const char* QoreExternalMemberVarBase::getAccessString() const {
    return get_access_string(getAccess());
}

QoreValue QoreExternalStaticMember::getValue() const {
    ExceptionSink xsink;
    QoreValue rv = qore_reflection_static_member_value(*this, &xsink);
    // this API cannot report an exception; a failed initializer yields no value, as a failed read does
    xsink.clear();
    return rv;
}

QoreValue qore_reflection_static_member_value(const QoreExternalStaticMember& member, ExceptionSink* xsink) {
    QoreVarInfo* vi = const_cast<QoreVarInfo*>(reinterpret_cast<const QoreVarInfo*>(&member));
    // this can be the first access to the variable, which runs its initializer
    return vi->initForRead(xsink) ? QoreValue() : vi->getRuntimeReferencedValue();
}

int QoreExternalStaticMember::setValue(const QoreValue val, const QoreProgram* writer, ExceptionSink* xsink) const {
    // decided on the Program of the code that asks for the write: the write itself can run in the Program that
    // defines the class, whose code may change its state (qore#5664)
    if (reinterpret_cast<const QoreVarInfo*>(this)->checkTrustedModuleWriter(writer, xsink)) {
        return -1;
    }
    // the value is stored in the Program that defines the class, which was entered: a registered handle refuses the
    // code of a sandbox, which makes the call itself or through the handle, which is then the writer (qore#9790)
    QoreProgram* owner = getProgram();
    if (owner && qore_program_check_governed_store_value(owner, writer, val, "set a static class member of", xsink)) {
        return -1;
    }
    return setValue(val, xsink);
}

int QoreExternalStaticMember::setValue(const QoreValue val, ExceptionSink* xsink) const {
    // a store whose check records reference elements is made again after they have been bound with no lvalue lock
    // held (qore#7391)
    QoreVarInfo* vi = const_cast<QoreVarInfo*>(reinterpret_cast<const QoreVarInfo*>(this));
    qore_store_with_bind_retry_lazy(xsink, false, [&]() -> QoreValue { return val.refSelf(); },
        [vi](LValueHelper& lvh) -> int {
            return vi->getLValue(lvh);
        },
        [](LValueHelper& lvh, QoreValue v) -> int {
            return lvh.assign(v, "<set static class member value>");
        });
    return *xsink ? -1 : 0;
}

bool QoreExternalNormalMember::isTransient() const {
    return reinterpret_cast<const QoreMemberInfo*>(this)->getTransient();
}

QoreHashNode* QoreExternalProgramLocation::getHash() const {
    return get_source_location(reinterpret_cast<const QoreProgramLocation*>(this));
}

const char* QoreExternalConstant::getName() const {
    return reinterpret_cast<const ConstantEntry*>(this)->name.c_str();
}

const char* QoreExternalConstant::getModuleName() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getModuleName();
}

bool QoreExternalConstant::isModulePublic() const {
    return reinterpret_cast<const ConstantEntry*>(this)->pub;
}

bool QoreExternalConstant::isBuiltin() const {
    return reinterpret_cast<const ConstantEntry*>(this)->builtin;
}

const QoreTypeInfo* QoreExternalConstant::getTypeInfo() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getParseTypeInfo();
}

int64 QoreExternalConstant::getDomain() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getDomain();
}

QoreValue QoreExternalConstant::getReferencedValue() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getReferencedValue();
}

const QoreValue QoreExternalConstant::getValue() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getValue();
}

const QoreExternalProgramLocation* QoreExternalConstant::getSourceLocation() const {
    const QoreProgramLocation* loc = reinterpret_cast<const ConstantEntry*>(this)->loc;
    return reinterpret_cast<const QoreExternalProgramLocation*>(loc ? loc : &loc_builtin);
}

ClassAccess QoreExternalConstant::getAccess() const {
    return reinterpret_cast<const ConstantEntry*>(this)->getAccess();
}

const char* QoreExternalFunction::getName() const {
    return reinterpret_cast<const QoreFunction*>(this)->getName();
}

const char* QoreExternalFunction::getModuleName() const {
    return reinterpret_cast<const QoreFunction*>(this)->getModuleName();
}

const QoreClass* QoreExternalFunction::getClass() const {
    return reinterpret_cast<const QoreFunction*>(this)->getClass();
}

bool QoreExternalFunction::isModulePublic() const {
    return reinterpret_cast<const QoreFunction*>(this)->hasPublic();
}

const QoreExternalVariant* QoreExternalFunction::findVariant(const type_vec_t& type_vec, ExceptionSink* xsink) const {
    const QoreClass* cls = getClass();
    const qore_class_private* qc = cls ? qore_class_private::get(*cls) : nullptr;
    return reinterpret_cast<const QoreExternalVariant*>(
        reinterpret_cast<const QoreFunction*>(this)->runtimeFindVariant(xsink, type_vec, qc)
    );
}

const QoreExternalVariant* QoreExternalFunction::findVariant(const type_vec_t& type_vec, const QoreProgram* pgm,
        const QoreReflectionCaller& caller, ExceptionSink* xsink) const {
    assert(!getClass());
    // a caller that the export boundary applies to finds only the variants that an importer of the module sees
    unsigned filter = caller.appliesModuleExports(pgm) ? QRFV_EXPORTED_ONLY : 0;
    return reinterpret_cast<const QoreExternalVariant*>(
        reinterpret_cast<const QoreFunction*>(this)->runtimeFindVariant(xsink, type_vec, nullptr, nullptr, nullptr,
            nullptr, filter)
    );
}

bool QoreExternalFunction::isBuiltin() const {
    return reinterpret_cast<const QoreFunction*>(this)->hasBuiltin();
}

bool QoreExternalFunction::isInjected() const {
    return reinterpret_cast<const QoreFunction*>(this)->injected();
}

unsigned QoreExternalFunction::numVariants() const {
    return reinterpret_cast<const QoreFunction*>(this)->numVariants();
}

static int qore_check_external_function_call(const QoreFunction* f, const QoreExternalVariant* variant,
        ExceptionSink* xsink) {
    if (dynamic_cast<const MethodFunctionBase*>(f)) {
        xsink->raiseException("METHOD-ERROR",
            "method '%s()' cannot be called via QoreExternalFunction::evalFunction()", f->getName());
        return -1;
    }
    if (variant) {
        const AbstractQoreFunctionVariant* v = reinterpret_cast<const AbstractQoreFunctionVariant*>(variant);
        if (dynamic_cast<const MethodVariantBase*>(v) || !f->hasVariant(v)) {
            xsink->raiseException("METHOD-ERROR",
                "variant does not belong to function '%s()'", f->getName());
            return -1;
        }
    }
    return 0;
}

QoreValue QoreExternalFunction::evalFunction(const QoreExternalVariant* variant, const QoreListNode* args,
        QoreProgram* pgm, ExceptionSink* xsink) const {
    if (qore_check_external_function_call(reinterpret_cast<const QoreFunction*>(this), variant, xsink)) {
        return QoreValue();
    }
    // a variant fixed by the caller is decided as one that the call selects for the arguments (qore#8086): the call
    // runs in the Program of the function (its defining Program for a user variant, else pgm), and is made from pgm if
    // it enters pgm first, otherwise from the calling code (see QoreCallProgramEntryHelper)
    if (variant) {
        const QoreFunction* f = reinterpret_cast<const QoreFunction*>(this);
        const AbstractQoreFunctionVariant* v = reinterpret_cast<const AbstractQoreFunctionVariant*>(variant);
        if (v->getFunctionality()) {
            QoreSourceProgramHolder exec_pgm_holder(xsink);
            QoreProgram* exec_pgm = qore_get_function_pgm_context(f, v, exec_pgm_holder, pgm);
            if (*xsink) {
                return QoreValue();
            }
            QoreProgram* cur_pgm = ::getProgram();
            QoreProgram* caller_pgm = (pgm && exec_pgm && pgm != exec_pgm && pgm != cur_pgm) ? pgm : cur_pgm;
            QoreParseOptions caller_po = runtime_get_effective_parse_options_for(caller_pgm);
            QoreParseOptions ppo = exec_pgm
                ? qore_get_entered_call_parse_options(exec_pgm, caller_pgm)
                : runtime_get_parse_options();
            if (qore_check_fixed_call_variant_domains(f, v, ppo, caller_po, caller_pgm,
                    exec_pgm ? exec_pgm : caller_pgm, xsink)) {
                return QoreValue();
            }
        }
    }
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, nullptr,
            getName(), xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return reinterpret_cast<const QoreFunction*>(this)->evalFunction(
        reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, pgm, rc, xsink
    );
}

int64 qore_reflection_denied_domains(const QoreReflectionCaller& caller, int64 dom, const QoreProgram* target) {
    int64 denied = 0;
    for (int i = 0; i < 64; ++i) {
        int64 bit = static_cast<int64>(1ULL << i);
        if ((dom & bit) && !caller.allowsDomain(bit, target)) {
            denied |= bit;
        }
    }
    return denied;
}

QoreValue QoreExternalFunction::evalFunction(const QoreExternalVariant* variant, const QoreListNode* args,
        QoreProgram* pgm, const QoreReflectionCaller& caller, ExceptionSink* xsink) const {
    return evalFunction(variant, args, pgm, nullptr, caller, xsink);
}

template <bool Lexical>
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_reflection_function_impl(LexicalSemanticPolicy policy, const QoreExternalFunction& external,
        const QoreExternalVariant* variant, const QoreListNode* args, QoreProgram* pgm, const QoreNamespace* ns,
        const QoreReflectionCaller& caller, ExceptionSink* xsink) {
    const QoreFunction* f = reinterpret_cast<const QoreFunction*>(&external);
    if (qore_check_external_function_call(f, variant, xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    // a function that a user module does not export, or that is in a namespace that it does not export, cannot be
    // called by a caller its write/call export boundary applies to (qore#7938)
    if (caller.checkModuleExport(caller.canSeeDeclarationForWrite(pgm, ns,
            external.isModulePublic() || external.isBuiltin()),
            "function", external.getName(), xsink)) {
        return QoreValue();
    }
    // nor can a variant that the module does not export (a function can have public and private variants)
    bool limited = caller.appliesWriteModuleExports(pgm);
    if (variant && limited && caller.checkModuleExport(caller.canSeeVariantForWrite(pgm, variant), "function variant",
            external.getName(), xsink)) {
        return QoreValue();
    }
    // the call is deferred as a cross-Program call is (args evaluated in the caller's context, body under the
    // Program's own options); the override forces the caller's restrictions on the domain check and the body
    QoreReflectionCallCheckHelper call_check(caller, pgm);
    // the variant is selected for the arguments among the visible variants, as in a call from an importer of the
    // module: selecting among all variants could select a private one where an importer selects a public one
    if (!variant && limited) {
        if constexpr (Lexical) {
            variant = reinterpret_cast<const QoreExternalVariant*>(f->runtimeFindVariant(xsink, args,
                QRFV_EXPORTED_ONLY, nullptr, nullptr, nullptr, nullptr, nullptr, policy));
        } else {
            variant = reinterpret_cast<const QoreExternalVariant*>(f->runtimeFindVariant(xsink, args,
                QRFV_EXPORTED_ONLY, nullptr));
        }
        if (!variant) {
            assert(*xsink);
            return QoreValue();
        }
    }
    // Check the fixed variant's domain, or the domains common to all variants before dynamic resolution.
    // Keep domain errors ahead of the Program-access error for a builtin that the caller already cannot use.
    bool caller_refused = false;
    int64 dom = variant ? variant->getDomain() : external.getDomain();
    // a fixed variant of an uncontrolled API is refused for the restriction classes that its runtime does not enforce,
    // as in a call (the evaluation does not check it again; a variant resolved at run time is checked when it is
    // resolved, qore#7832): by the caller's options, and by the target Program as the builtins check the code of a
    // Program (a library module's Program trusted with uncontrolled APIs does not refuse its own classes)
    const int64 implied = variant ? qore_variant_uncontrolled_api_refused_classes(*variant) : 0;
    bool allowed = caller.allowsDomain(dom, pgm, &caller_refused);
    if (allowed && implied) {
        if (!caller.allowsDomain(implied, nullptr)) {
            allowed = false;
            caller_refused = true;
        } else if (pgm && qore_program_refuses_uncontrolled_apis(pgm,
                QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~implied)) {
            allowed = false;
            caller_refused = false;
        }
    }
    dom |= implied;
    if (!allowed) {
        const int64 denied = qore_reflection_denied_domains(caller, dom, pgm);
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "%s do not allow access to function '%s(%s)'; "
            "functional domain: %s%s", caller_refused ? "parse options" : "the parse options of the Program it was "
            "found in", external.getName(), variant ? variant->getSignatureText() : "...",
            qore_describe_source_domains(denied).c_str(),
            qore_uncontrolled_api_denial_note(variant ? denied & ~variant->getDomain() : 0).c_str());
        return QoreValue();
    }
    // Builtins can enter user code or construct Programs as well (for example create_object()), so every call
    // needs full access to the context in which it will execute, even if the variant itself has no user body.
    if (caller.checkProgramAccess(pgm, "execute code in", QoreReflectionCaller::Access::Write, xsink)) {
        return QoreValue();
    }
    // a caller that the boundary applies to can be given a public variant whose arguments only another variant
    // accepts: the variant is then selected among the public variants as well
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, nullptr,
            external.getName(), xsink)) {
        return QoreValue();
    }
    if constexpr (Lexical) {
        return f->evalFunction(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, pgm, rc, xsink,
            nullptr, QCEF_DEFER_DOMAIN_PO | (limited ? QRFV_EXPORTED_ONLY : 0), policy);
    } else {
        return f->evalFunction(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args, pgm, rc, xsink,
            nullptr, QCEF_DEFER_DOMAIN_PO | (limited ? QRFV_EXPORTED_ONLY : 0));
    }
}

QoreValue QoreExternalFunction::evalFunction(const QoreExternalVariant* variant, const QoreListNode* args,
        QoreProgram* pgm, const QoreNamespace* ns, const QoreReflectionCaller& caller, ExceptionSink* xsink) const {
    return qore_reflection_function_impl<false>({}, *this, variant, args, pgm, ns, caller, xsink);
}

QoreValue qore_lexical_reflection_function(LexicalSemanticPolicy policy, const QoreExternalFunction& external,
        const QoreExternalVariant* variant, const QoreListNode* args, QoreProgram* pgm, const QoreNamespace* ns,
        const QoreReflectionCaller& caller, ExceptionSink* xsink) {
    return qore_reflection_function_impl<true>(policy, external, variant, args, pgm, ns, caller, xsink);
}


const QoreExternalVariant* QoreExternalFunction::getFirstVariant() const {
    return reinterpret_cast<const QoreExternalVariant*>(reinterpret_cast<const QoreFunction*>(this)->first());
}

static QoreParseOptions get_reflection_parse_options(const QoreFunction& f) {
    if (const UserVariantBase* uvb = f.getProgramVariant()) {
        if (uvb->pgm) {
            return uvb->pgm->getParseOptions();
        }
    }
    if (is_valid_qore_thread()) {
        if (QoreProgram* pgm = getProgram()) {
            return pgm->getParseOptions();
        }
    }
    return QoreParseOptions();
}

int64 QoreExternalFunction::getDomain() const {
    const QoreFunction* f = reinterpret_cast<const QoreFunction*>(this);
    return f->getUniqueFunctionality(get_reflection_parse_options(*f));
}

int64 QoreExternalFunction::getCodeFlags() const {
    const QoreFunction* f = reinterpret_cast<const QoreFunction*>(this);
    return f->getUniqueFlags(get_reflection_parse_options(*f));
}

int64 QoreExternalFunction::getCodeFlags(const QoreProgram* pgm, const QoreReflectionCaller& caller) const {
    const QoreFunction* f = reinterpret_cast<const QoreFunction*>(this);
    unsigned filter = (!f->getClass() && caller.appliesModuleExports(pgm)) ? QRFV_EXPORTED_ONLY : 0;
    return f->getUniqueFlags(pgm ? pgm->getParseOptions() : get_reflection_parse_options(*f), filter);
}

class qore_external_function_iterator_private {
public:
    DLLLOCAL qore_external_function_iterator_private(const QoreExternalFunction& func)
            : f(reinterpret_cast<const QoreFunction&>(func)) {
        i = f.vlist.end();
    }

    DLLLOCAL bool next() {
        if (i == f.vlist.end()) {
            i = f.vlist.begin();
        } else {
            ++i;
        }

        return i != f.vlist.end();
    }

    DLLLOCAL const AbstractQoreFunctionVariant* getVariant() const {
        return *i;
    }

private:
    const QoreFunction& f;
    VList::const_iterator i;
};

QoreExternalFunctionIterator::QoreExternalFunctionIterator(const QoreExternalFunction& f)
        : priv(new qore_external_function_iterator_private(f)) {
}

QoreExternalFunctionIterator::~QoreExternalFunctionIterator() {
    delete priv;
}

bool QoreExternalFunctionIterator::next() {
    return priv->next();
}

const QoreExternalVariant* QoreExternalFunctionIterator::getVariant() {
    return reinterpret_cast<const QoreExternalVariant*>(priv->getVariant());
}

const QoreMethod* QoreExternalMethodFunction::getMethod() const {
    const QoreClass* cls = getClass();
    assert(cls);
    const qore_class_private* qc = qore_class_private::get(*cls);
    const char* name = getName();
    const QoreMethod* rv = isStatic()
        ? qc->parseFindLocalStaticMethod(name)
        : qc->parseFindLocalMethod(name);
    assert(rv);
    return rv;
}

bool QoreExternalMethodFunction::isStatic() const {
    return reinterpret_cast<const MethodFunctionBase*>(this)->isStatic();
}

//! Enters the Program of a method call through the C++ API, unless the method call enters a Program itself
/** If the method call enters a Program of its own (the source Program of the class, or the Program of its namespace;
    see qore_method_call_has_pgm_context()) and the calling code runs in another Program than \a pgm, \a pgm is not
    entered: the method call is made from the calling code, as a direct call of the method is, and is decided against
    the options of the Program that it enters and, for a builtin method, those of the calling code.  If \a pgm were
    entered here, the calling code would be taken to be code of \a pgm, and the method call would make no switch to
    the options of a Program that owns the class through its namespace if that is \a pgm
    (qore_get_method_pgm_context() switches only into a Program other than the current one).  A variant fixed by the
    caller is checked by the call (QoreObject::evalMethodVariant(), QoreObject::evalStaticMethodVariant()).

    @return 0 if the call can be made, -1 if not (exception raised)
*/
static int qore_external_method_call_enter(ProgramThreadCountContextHelper& tch, const QoreClass& cls,
        QoreProgram* pgm, ExceptionSink* xsink) {
    if (pgm && pgm != ::getProgram() && qore_method_call_has_pgm_context(cls)) {
        return 0;
    }
    tch.set(xsink, pgm, true);
    return *xsink ? -1 : 0;
}

QoreValue QoreExternalMethodFunction::evalNormalMethod(QoreObject* obj, const QoreExternalMethodVariant* variant,
        const QoreListNode* args, QoreProgram* pgm, ExceptionSink* xsink) const {
    const QoreMethod* m = getMethod();
    ProgramThreadCountContextHelper tch;
    if (qore_external_method_call_enter(tch, *m->getClass(), pgm, xsink)) {
        return QoreValue();
    }

    if (variant) {
        return obj->evalMethodVariant(*m, variant, args, xsink);
    } else {
        return obj->evalMethod(*m, args, xsink);
    }
}

QoreValue QoreExternalMethodFunction::evalStaticMethod(const QoreExternalMethodVariant* variant,
        const QoreListNode* args, QoreProgram* pgm, ExceptionSink* xsink) const {
    const QoreMethod* m = getMethod();
    ProgramThreadCountContextHelper tch;
    if (qore_external_method_call_enter(tch, *m->getClass(), pgm, xsink)) {
        return QoreValue();
    }

    if (variant) {
        return QoreObject::evalStaticMethodVariant(*m, m->getClass(), variant, args, xsink);
    } else {
        return QoreObject::evalStaticMethod(*m, args, xsink);
    }
}

const char* QoreExternalGlobalVar::getName() const {
    return reinterpret_cast<const Var*>(this)->getName();
}

bool QoreExternalGlobalVar::isModulePublic() const {
    return reinterpret_cast<const Var*>(this)->isPublic();
}

bool QoreExternalGlobalVar::isBuiltin() const {
    return reinterpret_cast<const Var*>(this)->isBuiltin();
}

const QoreTypeInfo* QoreExternalGlobalVar::getTypeInfo() const {
    return reinterpret_cast<const Var*>(this)->getTypeInfo();
}

QoreValue QoreExternalGlobalVar::getReferencedValue() const {
    return reinterpret_cast<const Var*>(this)->eval();
}

const QoreExternalProgramLocation* QoreExternalGlobalVar::getSourceLocation() const {
    return reinterpret_cast<const QoreExternalProgramLocation*>(reinterpret_cast<const Var*>(this)->getParseLocation());
}

int QoreExternalGlobalVar::setValue(const QoreValue val, const QoreProgram* writer, const QoreProgram* owner,
        ExceptionSink* xsink) const {
    // decided on the Program of the code that asks for the write: the write itself can run in the Program that
    // holds the variable (qore#5664)
    if (reinterpret_cast<const Var*>(this)->checkModuleStateWriter(writer, owner, xsink)) {
        return -1;
    }
    // as for a static class member (qore#9790)
    if (owner && qore_program_check_governed_store_value(const_cast<QoreProgram*>(owner), writer, val,
            "set a global variable of", xsink)) {
        return -1;
    }
    return setValue(val, xsink);
}

int QoreExternalGlobalVar::setValue(const QoreValue val, ExceptionSink* xsink) const {
    // a store whose check records reference elements is made again after they have been bound with no lvalue lock
    // held (qore#7391)
    Var* var = const_cast<Var*>(reinterpret_cast<const Var*>(this));
    qore_store_with_bind_retry_lazy(xsink, false, [&]() -> QoreValue { return val.refSelf(); },
        [var](LValueHelper& lvh) -> int {
            return var->getLValue(lvh, false);
        },
        [](LValueHelper& lvh, QoreValue v) -> int {
            return lvh.assign(v, "<value arugment to GlobalVar::setValue()>");
        });
    return *xsink ? -1 : 0;
}

std::string qore_describe_functional_domains(int64 domain) {
    return qore_describe_source_domains(domain);
}

bool qore_parse_options_allow_domain(const QoreParseOptions& po, int64 domain) {
    // as at parse time (qore_program_private::parseAddDomain()): a restricting domain must not be set in the parse
    // options, and a domain the code has to allow explicitly (e.g. DEBUGGER) must be set
    QoreParseOptions dom(domain);
    QoreParseOptions allow = dom & QoreParseOptions::POSITIVE_OPTIONS;
    return !(dom & ~QoreParseOptions::POSITIVE_OPTIONS & po) && ((allow & po) == allow);
}

int qore_class_check_deleted_owner(const QoreClass& cls, int64 domain, ExceptionSink* xsink) {
    if (!domain) {
        return 0;
    }
    const qore_class_private* qc = qore_class_private::get(cls);
    // as qore_class_private::getMethodForEval(): no source Program, not released by one, and the namespace that
    // declared the class destroyed with the namespace tree of the Program that owned it
    if (!qc->ownerDeleted()) {
        return 0;
    }
    xsink->raiseException("PROGRAM-ERROR", "cannot call code of class '%s'; the Program object that owns the class "
        "has already been deleted and therefore cannot be accessed at runtime", qc->name.c_str());
    return -1;
}

const QoreNamespace* qore_program_find_namespace(const QoreProgram& pgm, const QoreNamespace& ns) {
#ifdef DEBUG
    // the namespace is walked next (qore#8591)
    qore_decl_path_test_hook(ns.getName(), 12);
#endif
    const RootQoreNamespace* root = pgm.getRootNS();
    // a namespace in the Program's tree is its own
    const QoreNamespace* top = &ns;
    while (const QoreNamespace* parent = top->getParent()) {
        top = parent;
    }
    if (top == root) {
        return &ns;
    }
    // otherwise the namespace with the same path in the Program's tree, if any: the namespace that a module created
    // and that the builtin classes of its copies in Programs refer to has the path of the location of the copies
    // once one is added to a Program; another namespace without a parent is the root namespace of another Program
    const qore_ns_private* nsp = qore_ns_private::get(ns);
    if (!ns.getParent() && (nsp->root || !nsp->hasLocation())) {
        return root;
    }
    QoreString path(ns.getPath());
    return pgm.findNamespace(path);
}

//! looks up the namespace \a n of a declaration, entered with \a ns_entry, in \a pgm (see
//! qore_program_find_decl_namespace())
/** The read lock of the runtime namespace of the root namespace of \a n is taken first, unless \a ns_entry holds it
    already (a namespace of another Program), as the class callers in QoreClass.cpp do
    (QoreNamespaceEntry::lockRootOf()): a namespace of the current Program is otherwise not fenced against a runtime
    merge into that Program (a module loaded or declarations imported at run time, under RuntimeNamespaceMergeLocker),
    which adds namespaces and declarations to the containers that the walk reads; a merge keeps the namespaces that it
    merges into and deletes none of them
*/
static const QoreNamespace* find_decl_namespace(const QoreProgram& pgm, QoreNamespaceEntry& ns_entry,
        const qore_ns_private* n, std::string& missing_path) {
    if (!n) {
        return nullptr;
    }
    ns_entry.lockRootOf(n);
    const QoreNamespace* rv = qore_program_find_namespace(pgm, *n->ns);
    if (!rv) {
        missing_path = n->ns->getPath(true);
    }
    return rv;
}

const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const QoreClass& cls,
        std::string& missing_path) {
    // the namespace that declared the class is walked while it cannot be destroyed: it can belong to another Program
    // (qore#8591)
    QoreNamespaceEntry ns_entry;
    const qore_ns_private* n = qore_class_private::get(cls)->enterNamespace(ns_entry, &pgm);
    return find_decl_namespace(pgm, ns_entry, n, missing_path);
}

const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const TypedHashDecl& th,
        std::string& missing_path) {
    // as for a class
    QoreNamespaceEntry ns_entry;
    const qore_ns_private* n = typed_hash_decl_private::get(th)->enterNamespace(ns_entry);
    return find_decl_namespace(pgm, ns_entry, n, missing_path);
}

const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const QoreEnumDecl& ed,
        std::string& missing_path) {
    // as for a class
    QoreNamespaceEntry ns_entry;
    const qore_ns_private* n = qore_enum_decl_private::get(ed)->enterNamespace(ns_entry);
    return find_decl_namespace(pgm, ns_entry, n, missing_path);
}

// the functional domains that a Program restricts, and the ones it must allow explicitly
static const QoreParseOptions qore_restricting_domains(QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS);
static const QoreParseOptions qore_positive_domains(QoreParseOptions(QDOM_ALL) & QoreParseOptions::POSITIVE_OPTIONS);

QoreReflectionCaller::QoreReflectionCaller() : pgm(::getProgram()),
        sm(qore_find_thread_sandbox_manager_ref()), caller_class(runtime_get_caller_class()) {
    if (!pgm) {
        pgm = rc_get_current_ref().getProgram();
    }
    // the restrictions that were added to the Program after the running code was parsed, as the language's own checks
    // read them (qore#9366)
    po = runtime_get_parse_options_current(pgm);
    pgm_id = pgm ? pgm->getProgramId() : 0;
    // module Programs carry the in-module domain, which restricts nothing that the caller asks for here
    QoreParseOptions restricting = po & (qore_restricting_domains & ~QoreParseOptions(QDOM_IN_MODULE));
    // restricted code (rule B of qore#7635): also through a policy barrier, which masks the sandbox's filesystem
    // and network policy, not the sandbox; code that a trusted (governed) sandbox governs may read every member, as
    // other trusted code may (qore#7737); code restricted only by parse options without a sandbox is not subject to
    // member access or module-export restrictions for reads and navigation (qore#7938), while writes, calls and object
    // creation keep the base condition (any restricting functional domain or restricted sandbox); fails closed
    member_access = qore_caller_is_restricted();
    write_member_access = restricting ? true : member_access;
}

QoreReflectionCaller::~QoreReflectionCaller() {
    if (sm) {
        sm->deref(nullptr);
    }
}

QoreProgram* QoreReflectionCaller::getProgram() const {
    return pgm;
}

QoreParseOptions QoreReflectionCaller::getParseOptions() const {
    return po;
}

bool QoreReflectionCaller::allowsDomain(int64 domain, const QoreProgram* target, bool* caller_refused) const {
    // a library module's own code may use the domains that its module declares, also while it runs with the
    // restrictions of a sandboxed caller, as it may in the language (qore#8643); decided when the check is made, from
    // the state of the thread, as the caller's options do not record whose code they are; a reflection API that has
    // entered another Program by then no longer runs with the module's override, so that the relief does not apply
    // (it fails closed); the options themselves are not relieved: they also decide the caller's access to other
    // Programs (checkProgramAccess())
    if (!qore_parse_options_allow_domain(qore_relieve_running_module_code_declared_domains(po, qore_get_thread_data(),
            pgm), domain)) {
        if (caller_refused) {
            *caller_refused = true;
        }
        return false;
    }
    if (target && !qore_parse_options_allow_domain(target->getParseOptions(), domain)) {
        if (caller_refused) {
            *caller_refused = false;
        }
        return false;
    }
    return true;
}

bool QoreReflectionCaller::allowsClassDomain(int64 domain, const QoreClass* cls, const QoreProgram* target,
        bool* caller_refused, ExceptionSink* xsink) const {
    assert(xsink);
    if (!allowsDomain(domain, target, caller_refused)) {
        return false;
    }
    if (!cls || !domain) {
        return true;
    }
    // the Program that owns the class, as for a call of its code (see qore_class_private::ownedByProgram() and
    // qore_get_method_pgm_context()): the source Program, held for the check, or else the Program of the namespace
    // of a class that is not the copy of a class of another namespace, unless the source Program has released it
    const qore_class_private* qc = qore_class_private::get(*cls);
    QoreSourceProgramHolder holder(qc, xsink);
    const QoreProgram* owner = holder.get();
    // the source Program is being deleted: its options cannot be read and the code of the class cannot run, so the
    // check fails closed
    if (!owner && holder.sourceDeleted()) {
        if (caller_refused) {
            *caller_refused = false;
        }
        return false;
    }
    // the Program that owned the class through its namespace has been deleted: the check fails closed as well
    if (!owner && qore_class_check_deleted_owner(*cls, domain, xsink)) {
        if (caller_refused) {
            *caller_refused = false;
        }
        return false;
    }
    if (!owner && !qc->ns_copy && !qc->released_spgm_id.load() && qc->hasNamespace()) {
        // the Program that owns the namespace, which the holder references unless it is the current one: the namespace
        // is not dereferenced, as that Program can destroy it in another thread (qore#8155)
        if (!holder.setNamespaceProgram(qc)) {
            // that Program has been deleted: the check fails closed, as above
            if (caller_refused) {
                *caller_refused = false;
            }
            return false;
        }
        owner = holder.get();
    }
    if (!owner || owner == target || qore_parse_options_allow_domain(owner->getParseOptions(), domain)) {
        return true;
    }
    if (caller_refused) {
        *caller_refused = false;
    }
    return false;
}

void QoreReflectionCaller::getCallRestrictionOverride(QoreParseOptions& mask, QoreParseOptions& value) const {
    // the restricting domains the caller sets (force them restricted) and the explicitly-allowed domains the caller
    // lacks (force them unallowed)
    QoreParseOptions restrict_bits = po & qore_restricting_domains;
    QoreParseOptions missing_positive = qore_positive_domains & ~po;
    mask = restrict_bits | missing_positive;
    value = restrict_bits;
}

int QoreReflectionCaller::checkProgramAccess(const QoreProgram* target, const char* what,
        ExceptionSink* xsink) const {
    return checkProgramAccess(target, what, Access::Value, xsink);
}

int QoreReflectionCaller::checkProgramAccess(const QoreProgram* target, const char* what, Access access,
        ExceptionSink* xsink) const {
    return checkProgramAccess(target, what, access, xsink, nullptr);
}

int QoreReflectionCaller::checkClassCallAccess(const QoreClass* cls, const QoreProgram* target,
        ExceptionSink* xsink) const {
    return checkProgramAccess(target, "execute code in", Access::Write, xsink, cls);
}

int QoreReflectionCaller::checkProgramAccess(const QoreProgram* target, const char* what, Access access,
        ExceptionSink* xsink, const QoreClass* cls) const {
    assert(xsink);
    if (!target || target == pgm) {
        return 0;
    }
    // Cross-Program navigation and read access restrictions (Access::Structural, Access::Value) apply only to code
    // that a sandbox governs (qore#7938); writes, calls, object creation (Access::Write) and member-default /
    // typed-hash initializer evaluation (Access::MemberDefault) keep the base condition and apply to
    // parse-option-restricted code without a sandbox too.  Functional domain checks (allowsDomain(),
    // allowsClassDomain(), getCallRestrictionOverride()) always apply to parse-option-restricted code as well.
    // Checking !member_access alongside !sm keeps restricted callers checked when no manager is resolved
    // (for example, a Program marked sandboxed without a manager via qore_program_restricted_state(), a policy
    // barrier, or OOM during manager lookup)
    if ((access == Access::Structural || access == Access::Value) && !sm && !member_access) {
        return 0;
    }
    // a Program that created the target (directly or through Programs it created) controls it
    if (pgm_id && qore_program_private::programCreatedBy(*target, pgm_id)) {
        return 0;
    }
    // Declaration inspection cannot exercise the target's explicitly-allowed capabilities. Value access and code
    // execution must compare them. Only member defaults retain the general trusted-module exception: DataProvider
    // needs their values, and module Programs do not inherit every loader's injection/debugger options.
    QoreParseOptions tpo = target->getParseOptions();
    QoreParseOptions compared = qore_restricting_domains & ~QoreParseOptions(QDOM_IN_MODULE);
    bool default_module = access == Access::MemberDefault && pgm
        && pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE));
    // the restrictions that the calling module code has only because the sandboxed caller that it runs for has them
    // do not make it less privileged than the Program of a module: the code of a module that it calls also runs with
    // them, as the boundary of the call into the module composes them (qore_set_module_call_runtime_po_override(), as
    // for a direct call or one with a call method of the Program object, qore#8670); they are the module call's while
    // the caller's own module code runs, and none otherwise, so that the comparison fails closed
    QoreParseOptions caller_po = po;
    if (tpo.hasAny(QoreParseOptions(PO_IN_MODULE)) && pgm) {
        ThreadData* td = qore_get_thread_data();
        if (td && runtime_get_module_call_program(td) == pgm) {
            caller_po &= ~runtime_get_module_call_caller_restrictions(td);
        }
    }
    bool privileged = !((caller_po & compared) & ~tpo)
        && (access == Access::Structural || default_module || !((tpo & qore_positive_domains) & ~po));
    // code restricted from embedded logic may inspect the declarations of another Program, but not reach its code or
    // data, whatever the options of that Program: only those of a module's Program and of a Program that it created
    // (above), and, for library code, those of its caller (below) (qore#9125)
    bool embedded_logic_refused = false;
    if (privileged && access != Access::Structural && po.hasAny(QoreParseOptions(PO_NO_EMBEDDED_LOGIC))
            && !tpo.hasAny(QoreParseOptions(PO_IN_MODULE))) {
        privileged = false;
        embedded_logic_refused = true;
    }
    // the library caller fallback compares all of the restrictions of the code, as it did before (caller_po is only for
    // the comparison with the module's Program above)
    if (!privileged && !((po & compared) & ~tpo) && pgm
            && pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
        // A library can reflect back into its active caller (for example, to construct an application subclass).
        // A class call can also use an exact public module-class import in the first application caller.
        // This does not confer general access to the class's Program or cross an intervening application.
        privileged = qore_reflection_has_module_caller(pgm, target, xsink, cls);
        if (*xsink) {
            return -1;
        }
    }
    if (privileged && sm) {
        // the target's own manager: the sandbox that a Program keeps of the code that created it gives that code no
        // privileges in it (a helper Program that trusted code created for a sandboxed caller stays trusted code's)
        QoreSandboxManager* target_sm = qore_program_private::get(*const_cast<QoreProgram*>(target))
            ->getOwnSandboxManagerRef();
        // A user module Program has no manager of its own: sandbox resolution walks out of it to the code that
        // calls it, so code that runs there for this caller is governed by the caller's manager, as it is when the
        // caller calls the module directly.  Any other Program must have the governing manager as its own.
        if (target_sm) {
            privileged = target_sm == sm;
            target_sm->deref(nullptr);
        } else if (tpo.hasAny(QoreParseOptions(PO_IN_MODULE))) {
            // a module Program that keeps the sandbox of the code that loaded it instead of a manager of its own (a
            // module loaded into a Program that trusted code created in a system-policy capability, qore#6311) gives
            // privileges only to code governed by that same sandbox: another tenant's code is refused, as by a
            // module Program whose own manager is the loading code's
            QoreSandboxManager* creator;
            QoreSandboxManager* creator_policy;
            qore_program_private::get(*const_cast<QoreProgram*>(target))->getCreatorSandboxRefs(creator,
                creator_policy);
            // compared by its members: a composite is a new object at each resolution of the same sandboxes
            privileged = !creator || QoreSandboxComposition::same(creator, sm);
            if (creator) {
                creator->deref(nullptr);
            }
            if (creator_policy) {
                creator_policy->deref(nullptr);
            }
        } else {
            privileged = false;
        }
    }
    if (privileged) {
        return 0;
    }
    if (embedded_logic_refused) {
        xsink->raiseException("REFLECTION-ACCESS-ERROR", "code in Program " QLLD " cannot %s Program " QLLD ": it is "
            "restricted from the EMBEDDED_LOGIC functional domain (PO_NO_EMBEDDED_LOGIC), which allows it only to "
            "inspect the declarations of another Program", (int64)pgm_id, what, (int64)target->getProgramId());
        return -1;
    }
    xsink->raiseException("REFLECTION-ACCESS-ERROR", "code in Program " QLLD " cannot %s Program " QLLD ": it is not "
        "that Program, did not create it, and has fewer privileges than it", (int64)pgm_id, what,
        (int64)target->getProgramId());
    return -1;
}

const QoreProgram* QoreReflectionCaller::getModuleCallerProgram(ExceptionSink* xsink) const {
    return qore_reflection_get_module_application_program(pgm, xsink);
}

bool QoreReflectionCaller::appliesMemberAccess() const {
    return member_access;
}

bool QoreReflectionCaller::appliesWriteMemberAccess() const {
    return write_member_access;
}

int QoreReflectionCaller::checkClassElementAccess(const QoreClass* cls, ClassAccess access, const char* kind,
        const char* name, ExceptionSink* xsink) const {
    return checkClassElementAccessImpl(cls, access, kind, name, member_access, xsink);
}

int QoreReflectionCaller::checkClassElementWriteAccess(const QoreClass* cls, ClassAccess access, const char* kind,
        const char* name, ExceptionSink* xsink) const {
    return checkClassElementAccessImpl(cls, access, kind, name, write_member_access, xsink);
}

int QoreReflectionCaller::checkClassElementAccessImpl(const QoreClass* cls, ClassAccess access, const char* kind,
        const char* name, bool enforce, ExceptionSink* xsink) const {
    assert(xsink);
    if (access == Public || !enforce || !cls) {
        return 0;
    }
    const qore_class_private* qc = qore_class_private::get(*cls);
    // the rules of the language (see qore_class_private::runtimeGetMemberInfo() and
    // runtimeCheckPrivateClassAccess()): private:internal only from the declaring class, private from its hierarchy
    bool allowed;
    switch (access) {
        case Internal:
            allowed = caller_class == qc;
            break;
        case Private:
            // a class that sandboxed code declared cannot use the private declarations of a class that trusted code
            // declared (qore#6843)
            allowed = qc->runtimeCheckPrivateClassAccess(caller_class)
                && !qore_class_private::sandboxDeniesPrivateAccess(qc, caller_class);
            break;
        default:
            allowed = false;
            break;
    }
    if (allowed) {
        return 0;
    }
    const char* who = member_access ? "code that a sandbox governs"
        : "code whose functional domains are restricted";
    if (caller_class) {
        xsink->raiseException("REFLECTION-ACCESS-ERROR", "%s '%s::%s' is %s and cannot be used from class '%s' by %s",
            kind, cls->getName(), name, privpub(access), caller_class->name.c_str(), who);
    } else {
        xsink->raiseException("REFLECTION-ACCESS-ERROR", "%s '%s::%s' is %s and cannot be used outside a class by %s",
            kind, cls->getName(), name, privpub(access), who);
    }
    return -1;
}

bool QoreReflectionCaller::canUseObjectElementClass(const QoreObject& obj, const QoreClass& cls) const {
    return canUseObjectElementClassImpl(obj, cls, member_access);
}

bool QoreReflectionCaller::canUseObjectElementClassForWrite(const QoreObject& obj, const QoreClass& cls) const {
    return canUseObjectElementClassImpl(obj, cls, write_member_access);
}

bool QoreReflectionCaller::canUseObjectElementClassImpl(const QoreObject& obj, const QoreClass& cls,
        bool enforce) const {
    if (!obj.isValid()) {
        return false;
    }
    const qore_class_private* oc = qore_class_private::get(*obj.getClass());
    const qore_class_private* decl = qore_class_private::get(cls);
    // a class reached without a private:internal edge below the object's class, by identity for a caller that the
    // language's rules govern: a class with only the name and signature of a class of the object's hierarchy is
    // another class (qore#7036)
    {
        ClassAccess access = Public;
        if (oc->getAccessClass(*decl, access)) {
            // a class that the object's class inherits privately (private, not private:internal), directly or through
            // a class that it inherits: for a caller that the language's rules govern, only from a class context in
            // the object's hierarchy, as the language refuses its methods and members outside it
            // (BASE-CLASS-IS-PRIVATE; qore#6613); other callers may use every class of the hierarchy
            if (access == Public || !enforce) {
                return true;
            }
            if (!oc->runtimeCheckPrivateClassAccess(caller_class)) {
                return false;
            }
            // nor from the class context of a class that sandboxed code declared, when the object's class reaches the
            // class only through the private inheritance of a class that trusted code declared: the language refuses
            // the methods (qore_class_private::getMethodForEval(), parseCheckSandboxMethodAccess()) and members
            // (sandboxDeniesPrivateAccess()) of such a class to that code; its own private inheritance of a trusted
            // class is not affected (qore#6613, qore#6843)
            return !(caller_class->sandbox_ctx && oc->sandboxPathAccess(*decl, false) == 1);
        }
    }
    if (!enforce) {
        // a caller that may use every element of a class may use every class of the object's hierarchy, by identity
        ClassAccess access = Public;
        return oc->inAccessHierarchy(*decl, access);
    }
    // the language's rules: the class context is in the object's hierarchy, and is the class or reaches it, also
    // through a class that it inherits with private:internal itself
    if (!caller_class) {
        return false;
    }
    // the classes by identity, never by name and signature (qore#7036)
    ClassAccess access;
    return oc->getAccessClass(*caller_class, access)
        && (caller_class == decl || caller_class->getAccessClass(*decl, access));
}

bool QoreReflectionCaller::appliesModuleExports(const QoreProgram* target) const {
    return appliesModuleExportsImpl(target, member_access);
}

bool QoreReflectionCaller::appliesWriteModuleExports(const QoreProgram* target) const {
    return appliesModuleExportsImpl(target, write_member_access);
}

bool QoreReflectionCaller::appliesModuleExportsImpl(const QoreProgram* target, bool enforce) const {
    if (!enforce || !target || target == pgm) {
        return false;
    }
    // only a user module has an export boundary; user code cannot set PO_IN_MODULE
    if (!target->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
        return false;
    }
    // a Program that the caller created is under its control
    return !(pgm_id && qore_program_private::programCreatedBy(*target, pgm_id));
}

//! Returns true if a module exports the namespace \a ns and the namespaces that contain it
/** As when the module is imported (qore_ns_private::copyMergeCommittedNamespace()): a namespace that the module
    declares without "public" is not exported, nor is anything in it; a namespace that the module imported was
    exported by the module that declares it.  The caller keeps the namespace tree from being destroyed.
*/
static bool qore_reflection_ns_exported(const QoreNamespace& ns) {
    for (const QoreNamespace* i = &ns; i; i = i->getParent()) {
        const qore_ns_private* p = qore_ns_private::get(*i);
        if (!p->root && !p->builtin && !p->pub && !p->imported) {
            return false;
        }
    }
    return true;
}

bool QoreReflectionCaller::canSeeNamespace(const QoreProgram* target, const QoreNamespace* ns) const {
    if (!ns || !appliesModuleExports(target)) {
        return true;
    }
    return qore_reflection_ns_exported(*ns);
}

bool QoreReflectionCaller::canSeeNamespaceForWrite(const QoreProgram* target, const QoreNamespace* ns) const {
    if (!ns || !appliesWriteModuleExports(target)) {
        return true;
    }
    return qore_reflection_ns_exported(*ns);
}

bool QoreReflectionCaller::canSeeDeclaration(const QoreProgram* target, const QoreNamespace* ns,
        bool exported) const {
    if (!appliesModuleExports(target)) {
        return true;
    }
    return exported && canSeeNamespace(target, ns);
}

bool QoreReflectionCaller::canSeeDeclarationForWrite(const QoreProgram* target, const QoreNamespace* ns,
        bool exported) const {
    if (!appliesWriteModuleExports(target)) {
        return true;
    }
    return exported && canSeeNamespaceForWrite(target, ns);
}

bool QoreReflectionCaller::canSeeVariant(const QoreProgram* target, const QoreExternalVariant* v) const {
    assert(v);
    if (!appliesModuleExports(target)) {
        return true;
    }
    return !QoreFunction::skipFilteredVariant(QRFV_EXPORTED_ONLY,
        reinterpret_cast<const AbstractQoreFunctionVariant*>(v));
}

bool QoreReflectionCaller::canSeeVariantForWrite(const QoreProgram* target, const QoreExternalVariant* v) const {
    assert(v);
    if (!appliesWriteModuleExports(target)) {
        return true;
    }
    return !QoreFunction::skipFilteredVariant(QRFV_EXPORTED_ONLY,
        reinterpret_cast<const AbstractQoreFunctionVariant*>(v));
}

bool QoreReflectionCaller::canSeeClass(const QoreProgram* target, const QoreClass* cls) const {
    return canSeeClassImpl(target, cls, member_access);
}

bool QoreReflectionCaller::canSeeClassForWrite(const QoreProgram* target, const QoreClass* cls) const {
    return canSeeClassImpl(target, cls, write_member_access);
}

bool QoreReflectionCaller::canSeeClassImpl(const QoreProgram* target, const QoreClass* cls, bool enforce) const {
    if (!cls || cls->isSystem()) {
        return true;
    }
    const qore_class_private* priv = qore_class_private::get(*cls);
    // an imported class shares its declaration with the original: the Program and namespace that declare it, and
    // its public flag; the source Program, which another thread can delete, is read under the lock of the class,
    // under which it is cleared before it can be freed (as in qore_class_code_restricts_lent_domain()): its options
    // and creators are read without a lock, so the boundary of a source Program that is being deleted is decided as
    // for a live one (qore#8591); for sandboxed code, a class that another Program has released keeps the boundary of
    // the module that it was declared in (qore#9252), as its exported state and that of its namespace are kept with
    // it; otherwise a released source Program, or none, leaves it to the target
    const bool sandboxed = enforce && qore_caller_is_sandboxed();
    bool applies;
    {
        std::lock_guard<std::mutex> al(priv->dataLock());
        const QoreProgram* src = priv->spgm.load(std::memory_order_acquire);
        applies = appliesModuleExportsImpl(src ? src : target, enforce);
        if (!applies && !src && sandboxed) {
            const qore_program_id_t released_id = priv->released_spgm_id.load();
            // nor does it apply to the Programs that created the Program, as for a live one
            applies = released_id && released_id != pgm_id && priv->released_in_module.load()
                && std::find(priv->released_creators.begin(), priv->released_creators.end(), pgm_id)
                    == priv->released_creators.end();
        }
    }
    if (!applies) {
        return true;
    }
    if (!cls->isModulePublic()) {
        return false;
    }
    // the namespace that declares the class is walked while the Program that owns it cannot destroy it, as for the
    // other reflection lookups of the namespace of a declaration (qore_program_find_decl_namespace(), qore#8591)
    QoreNamespaceEntry ns_entry;
    if (const qore_ns_private* n = priv->enterNamespace(ns_entry)) {
        return qore_reflection_ns_exported(*n->ns);
    }
    // if the declaring namespace has been cleared, use its stored export visibility (qore#8784);
    // a namespace that is still set but could not be entered hides the class (fails closed)
    return !priv->hasNamespace() && priv->isNamespaceVisible();
}

int QoreReflectionCaller::checkModuleExport(bool visible, const char* kind, const char* name,
        ExceptionSink* xsink) const {
    assert(xsink);
    if (visible) {
        return 0;
    }
    xsink->raiseException("REFLECTION-ACCESS-ERROR", "%s '%s' is not exported by the module that declares it and "
        "cannot be used through reflection by code that a sandbox governs or whose functional domains are "
        "restricted", kind, name);
    return -1;
}

namespace {
//! the state of a QoreReflectionCallCheckHelper
struct QoreReflectionCallCheckPriv {
    //! the caller's restrictions, as a runtime override; restores the thread's runtime parse options as well
    RuntimeParseOptionsOverrideHelper override;
    //! the parse options of the thread's RuntimeConfig to restore, if restore_rc is set
    QoreParseOptions old_rc_po;
    bool restore_rc = false;
    //! saved reflection creator context for object ownership on reflection construction (qore#8630)
    const QoreObject* old_refl_self = nullptr;
    const QoreObject* old_creator_obj = nullptr;
    const QoreProgram* old_creator_pgm = nullptr;
    bool restore_creator = false;

    //! keeps the thread's runtime parse options (no override)
    QoreReflectionCallCheckPriv() = default;

    //! sets the caller's restrictions as the override
    QoreReflectionCallCheckPriv(const QoreParseOptions& mask, const QoreParseOptions& value,
            const QoreProgram* caller_pgm) {
        // keeps the state of a sandboxed caller, so that the module code that the call runs inherits its restrictions
        // as it does in a direct call, but not the module call state, which would give the module's own options and
        // its declared domains to code that is not the module's (qore#8670)
        override.setReflectionCall(mask, value, caller_pgm);
    }

    void setReflectionCreator(const QoreProgram* creator_pgm) {
        qore_set_reflection_creator_context(runtime_get_stack_object(), runtime_get_caller_object(), creator_pgm,
            old_refl_self, old_creator_obj, old_creator_pgm);
        restore_creator = true;
    }
};

//! returns true if \a caller is the code of the module whose call override is in effect, while it runs with a
//! sandboxed caller's restrictions, and \a target is the Program of that module
/** The override of the module call already applies the caller's restrictions, and its module Program lifts the
    domains that the module declares for the module's own code (qore_relieve_running_module_code_declared_domains());
    a reflection call of the module's own Program keeps it, as the same call made directly or with call_function()
    does (qore#8656).  A call into any other Program, or one that the caller's own code makes, does not.
*/
bool qore_reflection_call_keeps_module_override(const QoreReflectionCaller& caller, const QoreProgram* target) {
    const QoreProgram* module_pgm = runtime_get_module_call_program(qore_get_thread_data());
    return module_pgm && target == module_pgm && caller.getProgram() == module_pgm && ::getProgram() == module_pgm;
}

//! returns true if a call of a method of \a cls through a reflection object of \a target, which the reflection API
//! has entered, does not switch to the options of \a target, which owns the class and so runs its code
/** The class is owned by \a target through its namespace, without a source Program: a method call switches to the
    Program of the class only if it is not the current Program (see qore_get_method_pgm_context()), which \a target
    is then.  A class with a source Program is called in it, which switches to its options.
*/
bool qore_reflection_call_stays_in_owner(const QoreClass* cls, const QoreProgram* target) {
    if (!cls || !target) {
        return false;
    }
    const qore_class_private* qc = qore_class_private::get(*cls);
    return !qc->spgm.load() && qc->ownedByProgramForCall(target);
}
}

QoreReflectionCallCheckHelper::QoreReflectionCallCheckHelper(const QoreReflectionCaller& caller,
        const QoreProgram* target) : QoreReflectionCallCheckHelper(caller, target, nullptr) {
}

QoreReflectionCallCheckHelper::QoreReflectionCallCheckHelper(const QoreReflectionCaller& caller,
        const QoreProgram* target, const QoreClass* cls) {
    // module code that runs with a sandboxed caller's restrictions and calls code of its own Program keeps the
    // override of the module call, which applies those restrictions already and lifts the module's declared domains
    // for its own code (qore#8656); replacing it would drop the module's Program and with it the relief
    if (qore_reflection_call_keeps_module_override(caller, target)) {
        std::unique_ptr<QoreReflectionCallCheckPriv> p(new QoreReflectionCallCheckPriv);
        if (cls) {
            p->setReflectionCreator(caller.getProgram());
        }
        priv = p.release();
        return;
    }
    // force the caller's restrictions as a runtime override: apply_runtime_po_override re-applies it after the
    // Program-context switch a method call makes, so the domain check and the call body see the caller's
    // restrictions on top of the target Program's options
    QoreParseOptions mask, value;
    caller.getCallRestrictionOverride(mask, value);
    std::unique_ptr<QoreReflectionCallCheckPriv> p(
        new QoreReflectionCallCheckPriv(mask, value, caller.getProgram()));
    if (cls) {
        p->setReflectionCreator(caller.getProgram());
    }
    // the reflection API has entered the target Program already, so a call of a method of a class that the target
    // Program owns without a source Program makes no switch to its options, and a variant selected at run time would
    // be decided against the caller's options only: the options are switched to those of the target Program here, as
    // a direct call of the method from another Program switches them (CodeEvaluationHelper::initImpl()), with the
    // caller's restrictions applied by the override.  A call from code of the target Program itself keeps the options
    // in effect for it, as a direct call there does.
    if (target != caller.getProgram() && qore_reflection_call_stays_in_owner(cls, target)) {
        QoreParseOptions tpo = qore_program_private::getParseOptions(*target);
        RuntimeConfig& rc = rc_get_current_ref();
        p->old_rc_po = rc.getParseOptions();
        rc.setParseOptions(tpo);
        p->restore_rc = true;
        // the thread's options are restored with the override (RuntimeParseOptionsOverrideHelper restores its state)
        const AbstractStatement* old_stmt;
        const QoreProgramLocation* old_loc;
        QoreParseOptions old_po;
        swap_runtime_parse_options(tpo, old_stmt, old_loc, old_po);
    }
    priv = p.release();
}

QoreReflectionCallCheckHelper::~QoreReflectionCallCheckHelper() {
    QoreReflectionCallCheckPriv* p = static_cast<QoreReflectionCallCheckPriv*>(priv);
    if (p->restore_creator) {
        qore_restore_reflection_creator_context(p->old_refl_self, p->old_creator_obj, p->old_creator_pgm);
    }
    if (p->restore_rc) {
        rc_get_current_ref().setParseOptions(p->old_rc_po);
    }
    delete p;
}
