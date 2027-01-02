/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    CallReferenceNode.h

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

#ifndef _QORE_INTERN_FUNCTIONREFERENCENODE_H

#define _QORE_INTERN_FUNCTIONREFERENCENODE_H

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <vector>

class QoreParseTypeInfo;
struct QoreTypeParamInstantiation;

class LocalFunctionCallReferenceNode;
class FunctionCallReferenceNode;
class FunctionEntry;
class QoreHashCallRefHelper;

//! marks a call reference that a Program object gives (Program::getCallReference()) so that its calls record the
//! call into the Program as the Program object's methods that run its code do (QoreLentProgramInfoHelper,
//! qore#7678); does nothing for any other value
DLLLOCAL void qore_call_reference_set_lent_program(QoreValue v);

// QoreCarriedLentCall, which the references below hold, is defined in qore/intern/qore_thread_intern.h, which
// qore/intern/QoreLibIntern.h includes before this header
class QoreCarriedLentCall;

//! makes a call reference that a builtin made by name carry the record of a lent Program call (qore#8690)
/** @return 0 if the reference carries the record, or -1 with an exception raised if it cannot carry one (a
    reference to a method of an object): the caller must then not give the reference (fails closed)
*/
DLLLOCAL int qore_call_reference_carry_lent_call(QoreValue v, const QoreCarriedLentCall& rec,
        ExceptionSink* xsink);
class RuntimeConfig;
class ThreadData;
class AbstractQoreFunctionVariant;
class UserVariantBase;

struct CallReferenceNodeLocation {
    const QoreProgramLocation* loc;

    DLLLOCAL CallReferenceNodeLocation(const QoreProgramLocation* loc) : loc(loc) {
    }
};

class AbstractCallReferenceNodeIntern : public AbstractCallReferenceNode, public CallReferenceNodeLocation {
public:
    DLLLOCAL AbstractCallReferenceNodeIntern(const QoreProgramLocation* loc, bool n_needs_eval) :
        AbstractCallReferenceNode(n_needs_eval), CallReferenceNodeLocation(loc) {
    }
};

//! calls a call reference or closure value with named arguments bound by parameter name at run time (M4 phase 3)
/** a value that cannot bind names (a call reference implemented outside of the library) raises
    NAMED-CALL-NOT-SUPPORTED

    @param args the arguments in source order, not evaluated
    @param arg_names the name of each argument ("" for a positional argument)
    @param policy the semantic policy of a legacy AST call (default for any other call)
*/
DLLLOCAL QoreValue qore_call_ref_invoke_named(const ResolvedCallReferenceNode* r, const QoreListNode* args,
        const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink);

class QoreListNodeEvalOptionalRefHolder;

//! ends the step of a call of a sandbox capability that converts the arguments, for code that takes them as they are
//! (qore#9731; see QoreCallArgumentRecord)
DLLLOCAL void qore_note_untyped_call_arguments();

//! calls code with the policies of the callers' sandboxes masked (SandboxManager::callWithSystemPolicy())
/** the arguments are converted to the types of the parameters under the policies of the callers (qore#9731)

    @param call the code to call
    @param args the evaluated arguments, or nullptr
*/
DLLLOCAL QoreValue qore_call_with_system_policy(const ResolvedCallReferenceNode* call, const QoreListNode* args,
        ExceptionSink* xsink);

class ResolvedCallReferenceNodeIntern : public ResolvedCallReferenceNode, public CallReferenceNodeLocation {
public:
    QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override = 0;

    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return dispatchValue(args, xsink);
    }

    //! a reference that does not override this method runs its own code with the arguments as they are
    QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override {
        // the conversion step of a call of a sandbox capability has nothing to convert (qore#9731)
        if (policy.convertsArgsOnly()) {
            qore_note_untyped_call_arguments();
            return QoreValue();
        }
        return dispatchValue(args, xsink);
    }

    //! calls the code with arguments in source order with the names in \a arg_names ("" for a positional
    //! argument), which are bound by parameter name when the call is made (M4 phase 3)
    /** a call through the reference binds the names as a named call of the referenced function or method does; the
        base implementation raises NAMED-CALL-NOT-SUPPORTED

        @param policy the semantic policy of a legacy AST call (default for any other call)
    */
    DLLLOCAL virtual QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;

    DLLLOCAL ResolvedCallReferenceNodeIntern(const QoreProgramLocation* loc, bool n_needs_eval = false) :
        ResolvedCallReferenceNode(n_needs_eval), CallReferenceNodeLocation(loc) {
    }

    DLLLOCAL virtual ~ResolvedCallReferenceNodeIntern() override;

    //! returns the Program that created this call reference, or nullptr if none (qore#9709)
    DLLLOCAL QoreProgram* getCreatorProgram() const {
        return creator_pgm;
    }

    //! calls the code with a temporary argument list that the caller owns
    /** A reference whose call can take the values of the list over for its parameters, as the AST interpreter's call
        moves its evaluated arguments into the parameters (issue #5882), does so; the others call execValue()
    */
    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
        return execValue(args, xsink);
    }

    //! returns the effective parse options of the context that created the reference value, or nullptr for a
    //! reference that its own code calls in place (a reference in the parse tree)
    /** a call through the reference runs with the permissions of the context that created it: the functional domains
        declared on a user function or method in Qore source are checked against these options
    */
    DLLLOCAL const QoreCallRefCreatorOptions* getCreatorParseOptions() const {
        return has_creator_po ? &creator : nullptr;
    }

    //! returns the effective parse options of the code that created the reference if it is the code of a Program that
    //! is not a module's, or nullptr (qore#7056)
    /** Such code has no relief of the domains that a module declares (see QoreCallRefCreatorOptions)
    */
    DLLLOCAL const QoreParseOptions* getNonModuleCreatorParseOptions() const {
        assert(!has_creator_po || !creator_non_module || creator.po == creator.class_po);
        return has_creator_po && creator_non_module ? &creator.po : nullptr;
    }

    //! returns true if the code that created the reference is the code of a library module (qore#9172)
    /** A method that library code calls through a reference that other code created is not called by library code
        (see qore_builtin_caller_is_library_code())
    */
    DLLLOCAL bool creatorIsLibraryCode() const {
        return creator_library;
    }

    //! returns the Program whose code a call of the reference runs, or nullptr for builtin code (qore#6520)
    /** Called by captureCreatorParseOptions() in the constructor of the run-time reference classes, which give their
        target without the generic lookup (qore_call_reference_code_program())
    */
    DLLLOCAL virtual const QoreProgram* getOriginCodeProgram() const;

    //! Returns the receiver type info for substituting generic class type parameters in the referenced method's
    //! signature, or nullptr if the reference has no bound generic receiver (qore#10210)
    DLLLOCAL virtual const QoreTypeInfo* getCallReceiverTypeInfo() const {
        return nullptr;
    }

    //! returns the class context that a call of the reference selects the variants of a method with (qore#10210)
    /** @return qore_no_class_ctx() if the reference was created with no class context, or nullptr if the reference
        records none: a call then has the class context of the code that makes it
    */
    DLLLOCAL virtual const qore_class_private* getCallClassContext() const {
        return nullptr;
    }

    //! returns the explicit type arguments of the reference (\f<T>()), or nullptr
    DLLLOCAL virtual const QoreTypeParamInstantiation* getExplicitTypeParamInstantiation() const {
        return nullptr;
    }

    //! returns true if a call of the reference made now by the code of \a pgm, the thread's current Program, runs
    //! with nothing from the context that created the reference (qore#5578)
    /** That is: the reference records no creator context (a reference that its own code calls in place), or the
        context that the code running now would record as the creator's (captureCreatorParseOptions()) is the one
        recorded: the same effective parse options, the same kind of Program (a module's or not), and no sandbox
        provenance or origin restrictions recorded for the reference (qore_get_call_reference_provenance()).  A call
        path that does not apply the creator context (QoreCallReferenceCallHelper, QoreSandboxProvenanceHelper) may
        only be taken then.
    */
    DLLLOCAL bool creatorContextIsCurrent(const QoreProgram* pgm) const;

    //! creatorContextIsCurrent() with the current thread's data (qore_get_thread_data())
    DLLLOCAL bool creatorContextIsCurrent(ThreadData* td, const QoreProgram* pgm) const;

    //! creatorContextIsCurrent() for a caller that applies the record of a lent Program call that the reference
    //! carries itself (see carriesLentCall()), or will apply it before the call (qore#8690)
    DLLLOCAL bool creatorContextIsCurrentCarriedApplied(ThreadData* td, const QoreProgram* pgm) const;

    //! refuses the call of a reference that code that may not control threads created, if the expression of the
    //! background operator makes it itself, as the call of a function reference does (qore#7087)
    /** @return -1 with an exception raised in \a xsink if the call is refused, otherwise 0
    */
    DLLLOCAL int checkBackgroundCreator(ExceptionSink* xsink) const;

    //! returns true if the reference carries the record of a lent Program call, which each of its calls is made as
    //! part of (QoreCarriedLentCall, qore#8690): no call path may skip that
    DLLLOCAL bool carriesLentCall() const {
        return context_check == CCC_CARRIED;
    }

    //! returns true if the reference was created on a thread whose chain origin was not clean (qore#8257)
    /** Set when the reference is created and never changed; see qore_capture_call_reference_origin()
    */
    DLLLOCAL bool attestUncleanOrigin() const {
        return attest_unclean_origin;
    }

protected:
    //! records the effective parse options and creating Program of the context creating the reference value
    /** @param caller_holds_creator_pgm true if the subclass already keeps the creating Program alive (via depRef()
        or an object's tRef()) for the full lifetime of this node, avoiding a duplicate depRef()/depDeref() (qore#9709)
    */
    DLLLOCAL void captureCreatorParseOptions(bool caller_holds_creator_pgm = false);

    //! records what a builtin method that a call of the reference runs creates the objects that it returns for
    //! (QoreCallRefCreatorOptions::creator_pgm, \c creator_self), as a closure holds it (qore#9565)
    /** Called last in the constructor of a reference to a method of an object, after captureCreatorParseOptions();
        cannot fail

        @param pgm the Program that creates the reference, or nullptr: nothing is recorded then
        @param self the object of the Qore code that creates the reference, or nullptr if it has none; never the object
        of a builtin method that makes the reference for that code
        @param bound the object that the reference is bound to, which the reference holds with a weak reference already:
        no other is taken for the same object or for its Program, which the object holds
    */
    DLLLOCAL void captureCreatorView(QoreProgram* pgm, QoreObject* self, const QoreObject* bound);

    //! releases what captureCreatorView() recorded; called with the same \a bound before that object is released
    DLLLOCAL void releaseCreatorView(const QoreObject* bound);

    //! marks the reference as one that carries the record of a lent Program call (see carriesLentCall())
    DLLLOCAL void setCarriesLentCall() {
        context_check = CCC_CARRIED;
    }

private:
    //! the values of \c context_check
    enum : unsigned char {
        //! the code of a module's Program created the reference (see \c creator_non_module)
        CCC_MODULE_CREATOR = 0,
        //! the code of a Program that is not a module's created the reference (see \c creator_non_module)
        CCC_NON_MODULE_CREATOR = 1,
        //! the reference records no creator context and carries no record of a lent Program call
        CCC_NONE = 2,
        //! the reference carries the record of a lent Program call (see carriesLentCall()), whatever its creator
        CCC_CARRIED = 3,
    };

    QoreCallRefCreatorOptions creator;
    //! the Program whose code created this reference, or nullptr for parse-tree / C++ references (qore#9709)
    QoreProgram* creator_pgm = nullptr;
    bool has_creator_po = false;
    //! true if this base class owns a depRef() on creator_pgm (qore#9709)
    bool owns_creator_pgm_depref = false;
    //! true if the code that created the reference is the code of a Program that is not a module's, whose options
    //! are \c creator (see qore_callable_origin_restrictions_po(), qore#7056)
    bool creator_non_module = false;
    //! true if the code that created the reference is the code of a library module (see creatorIsLibraryCode())
    bool creator_library = false;
    //! true if the reference was created on a thread whose chain origin was not clean (qore#8257); see
    //! qore_capture_call_reference_origin()
    bool attest_unclean_origin = false;

    //! what creatorContextIsCurrent() checks, one of the CCC_* values: the kind of the creator's Program, whose value
    //! is that of \c creator_non_module, so that the common call tests one byte (qore#8690)
    unsigned char context_check = CCC_NONE;

    //! the part of creatorContextIsCurrent() for a reference that carries the record of a lent Program call
    /** @param applied true if the caller applies the record itself
    */
    DLLLOCAL bool creatorContextIsCurrentCarried(ThreadData* td, const QoreProgram* pgm, bool applied) const;

    //! the part of creatorContextIsCurrent() after the kind of the creator's Program matched that of \a pgm: the
    //! library code relation (qore#9172), the creator's options and the decision on its code (qore#9013)
    DLLLOCAL bool creatorOptionsAreCurrent(ThreadData* td, const QoreProgram* pgm) const;

    //! creatorContextIsCurrent() after the provenance check
    template <bool carried_applied>
    DLLLOCAL bool creatorContextIsCurrentIntern(ThreadData* td, const QoreProgram* pgm) const;
};

class AbstractUnresolvedCallReferenceNode : public AbstractCallReferenceNodeIntern {
public:
    DLLLOCAL AbstractUnresolvedCallReferenceNode(const QoreProgramLocation* loc, bool n_needs_eval) : AbstractCallReferenceNodeIntern(loc, n_needs_eval) {
    }
};

//! resolves the parsed explicit type arguments of a call reference (\\f<T>()) to types, taking over the parse types
/** @return 0 on success, -1 if a type cannot be resolved (a parse error was raised)
*/
DLLLOCAL int qore_resolve_call_reference_type_args(std::vector<QoreParseTypeInfo*>& parse_type_args,
    const QoreProgramLocation* loc, std::vector<const QoreTypeInfo*>& type_args);

//! an unresolved call reference, only present temporarily in the parse tree
class UnresolvedProgramCallReferenceNode : public AbstractUnresolvedCallReferenceNode {
public:
    char* str;
    //! the explicit type arguments of \f<T>(), as parsed; they belong to the resolved reference (see
    //! LocalFunctionCallReferenceNode::setExplicitTypeArgs())
    std::vector<QoreParseTypeInfo*> explicit_parse_type_args;

    DLLLOCAL UnresolvedProgramCallReferenceNode(const QoreProgramLocation* loc, char* n_str);

    DLLLOCAL virtual ~UnresolvedProgramCallReferenceNode();

    //! releases one reference; the node is deleted with the last one
    using AbstractQoreNode::deref;
    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    DLLLOCAL virtual int parseInit(QoreValue& val, QoreParseContext& parse_context);
};

//! Raises a parse error for a use of the current object in an expression that is evaluated without one
/** The value of a switch case is evaluated without an object, also in a method (PF_CONST_EXPRESSION).

    @param loc the location of the use
    @param parse_context the context of the expression
    @param what the use, ex: \c "call"
    @param name the name of the method

    @return 0 for OK, -1 if the error was raised
*/
DLLLOCAL int qore_parse_check_self_method_use(const QoreProgramLocation* loc, const QoreParseContext& parse_context,
        const char* what, const char* name);

class UnresolvedCallReferenceNode : public UnresolvedProgramCallReferenceNode {
public:
    DLLLOCAL UnresolvedCallReferenceNode(const QoreProgramLocation* loc, char* n_str) : UnresolvedProgramCallReferenceNode(loc, n_str) {
    }

    DLLLOCAL virtual int parseInit(QoreValue& val, QoreParseContext& parse_context);
};

//! a call reference to a static user method
class LocalStaticMethodCallReferenceNode : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL const QoreProgram* getOriginCodeProgram() const override;

    /** @param n_scope_cls the class that the reference names (\\H::m()), if not the class of the method; a
        reference to a static method of a generic class through a class that inherits a specialization of it calls
        the method with the type arguments of the specialization (qore#6285)
    */
    DLLLOCAL LocalStaticMethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method,
            const QoreClass* n_scope_cls = nullptr);

    DLLLOCAL virtual ~LocalStaticMethodCallReferenceNode() {
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return LocalStaticMethodCallReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override;

    DLLLOCAL const QoreMethod* getMethod() const {
        return method;
    }

    //! Returns the class that the reference names, which a compiled reference records in place of the method's
    DLLLOCAL const QoreClass* getScopeClass() const {
        return scope_cls ? scope_cls : (method ? method->getClass() : nullptr);
    }

    //! Returns the receiver of the calls of a static method of a generic class that the reference has, or nullptr
    DLLLOCAL const QoreTypeInfo* getReceiverTypeInfo() const {
        return receiver_type_info;
    }

    DLLLOCAL const QoreTypeInfo* getCallReceiverTypeInfo() const override {
        return receiver_type_info;
    }

    //! returns a new reference to a static method, or nullptr with an exception raised if the receiver type is refused
    /** @param loc the location of the reference
        @param m the method
        @param pgm the Program that calls through the reference run in
        @param class_ctx the class of the code that creates the reference
        @param receiver_type_info the type that binds the type parameters of the method's class, or nullptr
        @param xsink for the exception
    */
    DLLLOCAL static ResolvedCallReferenceNode* newReference(const QoreProgramLocation* loc, const QoreMethod& m,
            QoreProgram* pgm, const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
            ExceptionSink* xsink);

    //! Returns the receiver of the calls through a reference to the static method \a m created at run time
    /** For a method of a generic class, it is the specialization that \a scope_cls (the class that the reference
        names) inherits, if any, otherwise, in the code of a class that is or inherits the method's class
        (\a code_class), the receiver of its running instantiation if it binds the type parameters of the method's
        class (\\G::m() in G<T>); if there is none, a call through the reference binds them to the types of its
        arguments, as a call G::m(...) does (see getCallReceiverTypeInfo(); qore#6285); for a method of a class
        without type parameters that has variants of a generic class, the class (see
        qore_class_private::getInheritedStaticCallReceiverTypeInfo(); qore#6448)
    */
    DLLLOCAL static const QoreTypeInfo* getRuntimeReceiverTypeInfo(const QoreMethod& m, const QoreClass* scope_cls,
            const qore_class_private* code_class);

    //! Returns the receiver of a call of the static method \a m with the arguments \a args
    /** \a receiver_type_info, or else for a method of a generic class the receiver that binds the type parameters of
        the class to the types of the arguments, if any (qore#6285), and for a method of a class without type
        parameters that has variants of a generic class, the class (qore#6448)
    */
    DLLLOCAL static const QoreTypeInfo* getCallReceiverTypeInfo(const QoreMethod& m,
            const QoreTypeInfo* receiver_type_info, const QoreListNode* args, ExceptionSink* xsink);

    //! as getCallReceiverTypeInfo(), for arguments that can need evaluation
    /** If the receiver is inferred from the arguments, unevaluated arguments are evaluated into \a eval_args first,
        and \a args is set to the evaluated list, which the call takes then: the inference needs their values
    */
    DLLLOCAL static const QoreTypeInfo* getCallReceiverTypeInfo(const QoreMethod& m,
            const QoreTypeInfo* receiver_type_info, const QoreListNode*& args,
            QoreListNodeEvalOptionalRefHolder& eval_args, ExceptionSink* xsink);

protected:
    const QoreMethod* method;
    //! the class that the reference names, if not the class of the method
    const QoreClass* scope_cls = nullptr;
    //! the receiver of the calls of a static method of a generic class that the reference has from its class
    const QoreTypeInfo* receiver_type_info = nullptr;

    // constructor for subclasses
    DLLLOCAL LocalStaticMethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method,
            bool n_needs_eval) : ResolvedCallReferenceNodeIntern(loc, n_needs_eval), method(n_method) {
    }

    DLLLOCAL virtual QoreValue evalImpl(bool &needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool &needs_deref, ExceptionSink* xsink) const override;
};

class StaticMethodCallReferenceNode final : public LocalStaticMethodCallReferenceNode {
protected:
    QoreProgram* pgm;
    const qore_class_private* class_ctx;
    //! the classes that a call of the reference reads, referenced as long as the reference exists (qore#6622)
    /** the class of the method, the class context of the code that created the reference, and the class that the
        receiver of the calls belongs to: the Program is held with a weak reference only, and the classes that it
        imported (its copies of them) are released when the Program is deleted, while a call of the reference reads
        the method and the classes before it finds that the Program has been deleted
    */
    const qore_class_private* held_classes[3] = {};
    //! keeps the declarations of the type arguments of a generic receiver, which can belong to another Program
    QoreTypeDeclRefs receiver_type_decls;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

public:
    DLLLOCAL const qore_class_private* getCallClassContext() const override {
        return class_ctx;
    }

    /** @param n_receiver_type_info the receiver of the calls of a static method of a generic class (see
        LocalStaticMethodCallReferenceNode::getRuntimeReceiverTypeInfo())
    */
    DLLLOCAL StaticMethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method,
            QoreProgram* n_pgm, const qore_class_private* n_class_ctx,
            const QoreTypeInfo* n_receiver_type_info = nullptr);

    DLLLOCAL ~StaticMethodCallReferenceNode() {
        assert(!pgm);
    }

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode *args, ExceptionSink *xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    //! marks the reference as one that a Program object gave (see FunctionCallReferenceNode::setLentProgram())
    //! returns true if a Program object gave the reference: its calls are lent calls (qore#7693)
    DLLLOCAL bool isLentProgram() const {
        return lent_program;
    }

    DLLLOCAL void setLentProgram() {
        lent_program = true;
        lent_dispatch = true;
    }

    //! makes each call of the reference a part of the lent Program call whose record \a rec is (qore#8690)
    DLLLOCAL void carryLentCall(const QoreCarriedLentCall& rec) {
        assert(rec);
        carried_lent.assign(rec);
        setCarriesLentCall();
        lent_dispatch = true;
    }

    //! returns the record of the lent Program call that the reference carries, if any (see carryLentCall())
    DLLLOCAL const QoreCarriedLentCall& getCarriedLentCall() const {
        return carried_lent;
    }

private:
    //! true if a Program object gave the reference (Program::getCallReference(), qore#7678)
    bool lent_program = false;
    //! true if the reference's dispatch records a lent Program call: \c lent_program, or a carried record (one test in
    //! the dispatch of the other references)
    bool lent_dispatch = false;
    //! the record of the lent Program call that the reference carries, if any (see carryLentCall())
    QoreCarriedLentCall carried_lent;

    //! the bodies of the dispatchers and their variants for a reference that a Program object gave (qore#7678)
    DLLLOCAL QoreValue dispatchValueImpl(const QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue execValueTmpArgsImpl(QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchNamedImpl(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchLexicalValueImpl(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const;
    DLLLOCAL QoreValue dispatchValueLent(const QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue execValueTmpArgsLent(QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchNamedLent(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchLexicalValueLent(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const;
};

//! a call reference to a static user method resolved after AOT source linking
class DeferredStaticMethodCallReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL DeferredStaticMethodCallReferenceNode(const QoreProgramLocation* loc, const char* n_class_path,
            const char* n_method_name);

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return DeferredStaticMethodCallReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return nullptr;
    }

    DLLLOCAL const std::string& getClassPath() const {
        return class_path;
    }

    DLLLOCAL const std::string& getMethodName() const {
        return method_name;
    }

protected:
    std::string class_path;
    std::string method_name;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

private:
    DLLLOCAL ResolvedCallReferenceNode* resolve(RuntimeConfig& rc, ExceptionSink* xsink) const;
};

//! a call reference to a user function resolved after AOT source linking
class DeferredFunctionCallReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL DeferredFunctionCallReferenceNode(const QoreProgramLocation* loc, const char* n_function_name);

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return DeferredFunctionCallReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return nullptr;
    }

    DLLLOCAL const std::string& getFunctionName() const {
        return function_name;
    }

protected:
    std::string function_name;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override;

private:
    DLLLOCAL FunctionCallReferenceNode* resolve(RuntimeConfig& rc, ExceptionSink* xsink) const;
};

//! a call reference to a static user method
class LocalMethodCallReferenceNode : public LocalStaticMethodCallReferenceNode {
protected:
    DLLLOCAL virtual QoreValue evalImpl(bool &needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool &needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL LocalMethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method, bool n_needs_eval) : LocalStaticMethodCallReferenceNode(loc, n_method, n_needs_eval) {
        //printd(5, "LocalMethodCallReferenceNode::LocalStaticMethodCallReferenceNode() this: %p %s::%s() pgm: %p\n", this, method->getClass()->getName(), method->getName(), pgm);
    }

public:
    DLLLOCAL LocalMethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method) : LocalStaticMethodCallReferenceNode(loc, n_method) {
        //printd(5, "LocalMethodCallReferenceNode::LocalStaticMethodCallReferenceNode() this: %p %s::%s() pgm: %p\n", this, method->getClass()->getName(), method->getName(), pgm);
    }

    DLLLOCAL virtual ~LocalMethodCallReferenceNode() {
    }

    //! binds the method of a reference to the method \a mname of the class \a qc deferred when it was parsed once the
    //! abstract methods are resolved (qore#7411)
    DLLLOCAL int parseDeferredMethodBind(QoreParseContext& parse_context, const QoreClass* qc, const char* mname);

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return LocalMethodCallReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;
};

class MethodCallReferenceNode final : public LocalMethodCallReferenceNode {
protected:
    QoreObject* obj;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

public:
    DLLLOCAL MethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method, QoreProgram* n_pgm);

    //! returns the object that the method is called on, if any
    DLLLOCAL const QoreObject* getObject() const {
        return obj;
    }

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;
};

//! a call reference to a user function from within the same QoreProgram object
class LocalFunctionCallReferenceNode : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL const QoreProgram* getOriginCodeProgram() const override;

    DLLLOCAL LocalFunctionCallReferenceNode(const QoreProgramLocation* loc, const QoreFunction* n_uf);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return LocalFunctionCallReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return const_cast<QoreFunction*>(uf);
    }

    //! sets the explicit type arguments of the reference (\f<T>()), which instantiate the function when it is called
    DLLLOCAL void setExplicitTypeArgs(std::vector<const QoreTypeInfo*>&& type_args);

    //! binds a type parameter of the code that creates the reference, in the explicit type arguments, to the instantiation that is running
    /** @return 0 for OK, -1 with an exception raised if a type argument is refused
    */
    DLLLOCAL int bindExplicitTypeArgs(ExceptionSink* xsink);

    //! returns the explicit type-parameter instantiation of the reference, or nullptr
    DLLLOCAL const QoreTypeParamInstantiation* getExplicitTypeParamInstantiation() const override {
        return explicit_inst.get();
    }

    //! sets the function entry that the parser resolved the reference to
    /** The entry says which namespace the function is in, which the function does not: an AOT image names the
        function by the path of its namespace, so that a function of the root namespace is not taken for the builtin
        of the same name, nor a function of another namespace for the function of the same name in the root namespace
    */
    DLLLOCAL void setFunctionEntry(const FunctionEntry* n_fe) {
        fe = n_fe;
    }

    //! returns the function entry that the parser resolved the reference to, or nullptr
    DLLLOCAL const FunctionEntry* getFunctionEntry() const {
        return fe;
    }

    //! what the runtime's call through the reference without the generic call path needs of the function (qore#5578)
    /** Taken by the first such call (takeFastCallInfo()) and kept with the reference.  The facts hold for the single
        variant that the function had then: a call checks that it still has only that variant, as a later parse
        commit can add an overload, which only adds to the variants of a committed function (so a variant once
        replaced is never the single variant again).
    */
    struct FastCallInfo {
        //! the single variant of the function
        const AbstractQoreFunctionVariant* variant = nullptr;
        //! the variant as a user variant
        const UserVariantBase* uvb = nullptr;
        //! the number of parameters of the variant
        unsigned num_params = 0;
    };

    //! the states of the facts of a fast call (fast_call_state)
    enum FastCallState : uint8_t {
        //! not taken yet
        FCS_UNKNOWN = 0,
        //! a thread is taking them; the others make their calls through the generic call path meanwhile
        FCS_TAKING = 1,
        //! taken: the reference can be called without the generic call path, if the checks made for each call allow
        FCS_ELIGIBLE = 2,
        //! taken: the reference is always called through the generic call path
        FCS_NOT_ELIGIBLE = 3,
    };

    //! returns the state of the facts of a fast call; if FCS_ELIGIBLE, getFastCallInfo() returns them
    /** An acquire load, which pairs with the release store that publishes the facts (takeFastCallInfo()): a
        reference is shared by threads, any of which can make the first call
    */
    DLLLOCAL FastCallState getFastCallState() const {
        return static_cast<FastCallState>(fast_call_state.load(std::memory_order_acquire));
    }

    //! returns the facts of a fast call; only after getFastCallState() returned FCS_ELIGIBLE
    DLLLOCAL const FastCallInfo& getFastCallInfo() const {
        assert(fast_call_state.load(std::memory_order_relaxed) == FCS_ELIGIBLE);
        return fast_call_info;
    }

    //! takes the facts of a fast call if no thread has taken them and returns them, or nullptr if the reference is
    //! always called through the generic call path or another thread is taking them
    /** Reads the variant's signature: called only once the variant's Program cannot be deleted while it reads it (the
        thread is in the Program, and it was not being deleted then: see UserVariantBase::fastCallBlocked())
    */
    DLLLOCAL const FastCallInfo* takeFastCallInfo() const;

protected:
    const QoreFunction* uf;
    //! the explicit type arguments of the reference, or null; shared with the copies that the evaluation makes
    std::shared_ptr<QoreTypeParamInstantiation> explicit_inst;
    const FunctionEntry* fe = nullptr;

    // constructor for subclasses
    DLLLOCAL LocalFunctionCallReferenceNode(const QoreProgramLocation* loc, const QoreFunction* n_uf,
            bool n_needs_eval);

    DLLLOCAL virtual QoreValue evalImpl(bool &needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool &needs_deref, ExceptionSink* xsink) const override;

private:
    //! the state of the facts of a fast call: a FastCallState; see getFastCallState()
    mutable std::atomic<uint8_t> fast_call_state{FCS_UNKNOWN};
    //! the facts of a fast call; written once, by the thread that changed fast_call_state to FCS_TAKING, before the
    //! release store of FCS_ELIGIBLE, and never after
    mutable FastCallInfo fast_call_info;
};

//! a call reference to a user function
/** The reference holds the function: a reference can outlive the Program that defines the function, which frees
    its functions when it is deleted, and a call of the reference must then fail as a call into a deleted Program
    does (see qore_get_function_pgm_context()), not use a freed function
*/
class FunctionCallReferenceNode final : public LocalFunctionCallReferenceNode {
public:
    DLLLOCAL FunctionCallReferenceNode(const QoreProgramLocation* loc, const QoreFunction* n_uf,
            QoreProgram* n_pgm) : LocalFunctionCallReferenceNode(loc, n_uf, false), pgm(n_pgm) {
        assert(pgm);
        assert(uf);
        // pgm is held with depRef() below; reuse that hold if pgm == runtime_get_program() (qore#9709)
        const bool same_pgm = (pgm == ::getProgram());
        captureCreatorParseOptions(same_pgm);
        const_cast<QoreFunction*>(uf)->ref();
        // make a weak reference to the Program - a strong reference (QoreProgram::ref()) could cause a recursive
        // reference
        pgm->depRef();
    }

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    //! keeps the declarations of the explicit type arguments; called once they are final
    /** The reference can outlive the Program that declared a type argument (a reference made by generic code of
        one Program for a class of another), whose declarations are freed with it (issue #6489)
    */
    DLLLOCAL void holdExplicitTypeArgDecls() {
        if (explicit_inst) {
            explicit_type_arg_decls.add(explicit_inst->type_args);
        }
    }

    //! marks the reference as one that a Program object gave (Program::getCallReference()): its calls record the call
    //! into the Program as the Program object's methods that run its code do (qore#7678)
    //! returns true if a Program object gave the reference: its calls are lent calls (qore#7693)
    DLLLOCAL bool isLentProgram() const {
        return lent_program;
    }

    DLLLOCAL void setLentProgram() {
        lent_program = true;
        lent_dispatch = true;
    }

    //! makes each call of the reference a part of the lent Program call whose record \a rec is (qore#8690)
    DLLLOCAL void carryLentCall(const QoreCarriedLentCall& rec) {
        assert(rec);
        carried_lent.assign(rec);
        setCarriesLentCall();
        lent_dispatch = true;
    }

    //! returns the record of the lent Program call that the reference carries, if any (see carryLentCall())
    DLLLOCAL const QoreCarriedLentCall& getCarriedLentCall() const {
        return carried_lent;
    }

protected:
    QoreProgram* pgm;
    //! true if a Program object gave the reference (see setLentProgram())
    bool lent_program = false;
    //! true if the reference's dispatch records a lent Program call: \c lent_program, or a carried record (one test in
    //! the dispatch of the other references)
    bool lent_dispatch = false;
    //! the record of the lent Program call that the reference carries, if any (see carryLentCall())
    QoreCarriedLentCall carried_lent;

    //! the bodies of the dispatchers and their variants for a reference that a Program object gave (qore#7678)
    DLLLOCAL QoreValue dispatchValueImpl(const QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue execValueTmpArgsImpl(QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchNamedImpl(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchLexicalValueImpl(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const;
    DLLLOCAL QoreValue dispatchValueLent(const QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue execValueTmpArgsLent(QoreListNode* args, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchNamedLent(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue dispatchLexicalValueLent(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const;

    //! the declarations of the explicit type arguments (see holdExplicitTypeArgDecls())
    QoreTypeDeclRefs explicit_type_arg_decls;

    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;
};

//! Returns the node as a reference to a user function if its class is exactly FunctionCallReferenceNode or
//! LocalFunctionCallReferenceNode, otherwise nullptr (qore#5578)
/** The classes are identified by the address of their type_info object, as qore_exact_node_cast() does; any other
    class, including a subclass of LocalFunctionCallReferenceNode other than FunctionCallReferenceNode and a
    sandbox-bound reference (which wraps a callback), is not identified.

    @param n a node whose type is NT_FUNCREF
    @param pgm set to the Program of the reference (FunctionCallReferenceNode::getProgram()) or nullptr for a
    LocalFunctionCallReferenceNode, whose call runs without an explicit Program (LocalFunctionCallReferenceNode::dispatchValue())
*/
DLLLOCAL inline const LocalFunctionCallReferenceNode* qore_get_exact_function_call_reference(const AbstractQoreNode* n,
        QoreProgram*& pgm) {
    assert(n && n->getType() == NT_FUNCREF);
    const std::type_info* t = &typeid(*n);
    if (t == &typeid(FunctionCallReferenceNode)) {
        const FunctionCallReferenceNode* fr = static_cast<const FunctionCallReferenceNode*>(n);
        assert(fr == dynamic_cast<const FunctionCallReferenceNode*>(n));
        pgm = fr->FunctionCallReferenceNode::getProgram();
        return fr;
    }
    if (t == &typeid(LocalFunctionCallReferenceNode)) {
        const LocalFunctionCallReferenceNode* lr = static_cast<const LocalFunctionCallReferenceNode*>(n);
        assert(lr == dynamic_cast<const LocalFunctionCallReferenceNode*>(n));
        pgm = nullptr;
        return lr;
    }
    return nullptr;
}

//! an unresolved static method call reference, only present temporarily in the parse tree
class UnresolvedStaticMethodCallReferenceNode : public AbstractUnresolvedCallReferenceNode {
public:
    //! the explicit type arguments of \\NS::f<T>(), as parsed; they belong to the resolved reference of a function
    std::vector<QoreParseTypeInfo*> explicit_parse_type_args;

    DLLLOCAL UnresolvedStaticMethodCallReferenceNode(const QoreProgramLocation* loc, NamedScope* n_scope);

    DLLLOCAL virtual ~UnresolvedStaticMethodCallReferenceNode();

    using AbstractQoreNode::deref;
    DLLLOCAL void deref() {
        if (ROdereference())
            delete this;
    }

    DLLLOCAL virtual int parseInit(QoreValue& val, QoreParseContext& parse_context);

protected:
    NamedScope* scope;
};

class ImportedFunctionEntry;
struct QoreMethodDispatchEntry;
class QoreMethod;
class QoreClass;
class qore_class_private;

//! The method that the lookup made before the arguments of a call of a reference to a method of an object by name
//! found at a call site (CallReferenceCallNode, qore#8371)
/** An entry is the object's class, the class context of the lookup, the method dispatch epoch and the method found;
    get() returns the method only for the same class, lookup context and epoch, and the caller compares the method's
    name with the name of the reference that it checks, as one call site can be given references to methods of
    different names: getMethodForEval() decides by the class, the context and the name alone in one epoch (while the
    lookup is stable, see qore_class_private::runtimeMethodLookupIsStable()), so a hit gives the result of the lookup
    that it spares.  The method is one of the class (or of a parent class) of the object that the caller checks,
    which holds the class, so it can be read when the class matches.  Readers and a writer synchronize as in
    QoreCallTargetCheckCache.
*/
class QoreCallRefLookupCache {
public:
    DLLLOCAL QoreCallRefLookupCache() = default;

    //! a copied call node starts with an empty cache
    DLLLOCAL QoreCallRefLookupCache(const QoreCallRefLookupCache&) {
    }

    QoreCallRefLookupCache& operator=(const QoreCallRefLookupCache&) = delete;

    //! returns the method that the lookup for the class @a cls from the class context @a ctx found in the current
    //! method dispatch epoch, or nullptr
    DLLLOCAL const QoreMethod* get(const QoreClass* cls, const qore_class_private* ctx) const;

    //! records the method @a m that the lookup for the class @a cls from the class context @a ctx found
    /** @param epoch the method dispatch epoch read before the lookup
    */
    DLLLOCAL void set(const QoreClass* cls, const qore_class_private* ctx, const QoreMethod* m, uint64_t epoch) const;

private:
    mutable std::atomic<uint32_t> seq{0};
    mutable std::atomic<const QoreClass*> cls{nullptr};
    mutable std::atomic<const qore_class_private*> ctx{nullptr};
    mutable std::atomic<uint64_t> epoch{0};
    mutable std::atomic<const QoreMethod*> method{nullptr};
};

//! a run-time call reference to a method of a particular object
class RunTimeObjectMethodReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    //! Raises the exception of a call of the method for an object that has been deleted, before the arguments are
    //! evaluated (issue #5784) and when the call is made: naming the class of the method and the method, as the call
    //! of the method raises it (issue #6083)
    /** @return -1 if the exception was raised, 0 if not
    */
    DLLLOCAL int checkObject(ExceptionSink* xsink) const;

    //! Raises the exception that a call raises before it evaluates its arguments (qore#8371)
    /** That of checkObject(), and that of the lookup of the method by name (an inaccessible or missing method), which
        evalMethod() (positional arguments) or dispatchNamed() (@a named) makes before it evaluates the arguments of
        the call; a lookup that found a method is not made again for the reference in the same method dispatch epoch
        while the lookup is stable (its object, class and lookup context never change), nor for the call site of
        @a call_cache, if any, that found the method of the same name for an object of the same class from the same
        lookup context (a new reference made for each call)

        @return -1 if the exception was raised, 0 if not
    */
    DLLLOCAL int checkCallBeforeArgs(ExceptionSink* xsink, bool named, const QoreCallRefLookupCache* call_cache)
            const;

    //! creates the reference
    /** @param n_missing true if the class of the object has no method of the name, so that a call runs a member
        holding code or a pseudo-method of objects (issue #995): such a call runs in the class context of the code
        that made the reference
    */
    DLLLOCAL RunTimeObjectMethodReferenceNode(const QoreProgramLocation* loc, QoreObject* n_obj,
            const char* n_method, bool n_missing = false);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override;

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return RunTimeObjectMethodReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override;

    DLLLOCAL const QoreTypeInfo* getCallReceiverTypeInfo() const override;

    DLLLOCAL const qore_class_private* getCallClassContext() const override;

    //! returns the method that a call of the reference would run now, or nullptr if there is none
    DLLLOCAL const QoreMethod* findMethod() const;

    //! returns the object whose method the reference calls
    DLLLOCAL const QoreObject* getObject() const {
        return obj;
    }

    //! reads the member that a call of the reference calls, before the arguments of the call are evaluated (qore#8409)
    /** The AST interpreter chooses the code of a call of a member holding code before it evaluates the arguments of
        the call (qore_eval_missing_method(), issue #6056), so an argument that removes or replaces the member does not
        change what is called.  The compiled modes evaluate the arguments first and call the reference afterwards;
        they pin the member with this function before them, and call the node that it returns.

        @return a new reference to a RunTimePinnedMemberReferenceNode that calls the member read, or nothing if the
        call is not one of a member holding code (a call of a method or of a pseudo-method, of an object that has been
        deleted, or one that runs in another Program), which is then called through this reference as before; an
        exception (the read of the member is refused by the sandbox) is raised in \a xsink
    */
    DLLLOCAL QoreValue pinMember(ExceptionSink* xsink) const;

private:
    friend class RunTimePinnedMemberReferenceNode;

    //! the prologue of a call of the reference that runs \a f in the class context of the reference: the checks and
    //! the permissions of the context that created it, as dispatchValue() does, for a call of the pinned member
    /** @param f called with the thread's RuntimeConfig, returns the value of the call
    */
    template <typename F>
    DLLLOCAL QoreValue callAsPinned(const QoreListNode* args, ExceptionSink* xsink, F f) const;

    QoreObject* obj;
    std::string method;
    //! the class context of the code that created the reference, if any, which a call looks the method up and selects
    //! its variants with
    /** Referenced as long as the reference exists: it can be a class of another Program than the object's, which
        releases it when it is deleted, while the reference can be called afterwards.  A call of a reference created
        with no class context is made with none (see evalInContext())
    */
    const qore_class_private* qc;
    //! true if the reference was made for a method that the object's class does not have (issue #995)
    bool missing;
    //! true if the method is looked up without a class context: \a qc has no private access to the object's class
    /** A method call in the code that created the reference looks the method up without a class context in this case
        (MethodCallNode::execImpl()) and selects its variants in the class context of that code (\a qc), as a call of
        the reference does (qore#7220)
    */
    bool lookup_without_ctx = false;
    //! true if \a qc has a lent-domain gate (qore_class_private::lent_gate, qore#8007): a call is made in that class
    //! context once the gate is set
    bool lent_ctx = false;
    //! true if a call can be made in the class context \a qc (see evalInContext()): one test for the usual call
    bool ctx_check = false;
    //! one more than the method dispatch epoch in which the lookup made before the arguments of a call
    //! (checkCallBeforeArgs()) found a method, or 0
    mutable std::atomic<uint64_t> lookup_found_epoch{0};

    //! the lookup of checkCallBeforeArgs() that the epoch of a lookup that found a method does not spare
    /** @param cacheable the lookup is stable (qore_class_private::runtimeMethodLookupIsStable())
        @param epoch the method dispatch epoch read before the lookup
    */
    DLLLOCAL int checkCallLookup(ExceptionSink* xsink, bool named, const QoreCallRefLookupCache* call_cache,
            bool cacheable, uint64_t epoch) const;

    //! the lookup of a call with named arguments (dispatchNamed()): the method, or nullptr with an exception raised
    //! or with the pseudo-method of objects that the call runs in @a pseudo
    DLLLOCAL const QoreMethod* lookupNamed(QoreMethodDispatchEntry* dispatch_entry, QoreProgram* pgm_ctx,
            const QoreMethod*& pseudo, ExceptionSink* xsink) const;

    //! the Program that a call runs the method in if not the current one (see dispatchValue())
    DLLLOCAL QoreProgram* getCallProgramContext() const;

    //! returns the class context that a call looks the method up with (see lookup_without_ctx)
    DLLLOCAL const qore_class_private* getLookupContext() const {
        return lookup_without_ctx ? nullptr : qc;
    }
    //! the Program of the code that created the reference, or nullptr if there was none, with PGM_WEAK_REF set if
    //! the reference holds a weak reference to it
    /** A call runs the method as a direct call in this Program would: called from another Program, the method runs
        in this one with its parse options; see execValue().  Held with a weak reference unless it is the object's
        Program, which the object holds while the reference holds the object.  The flag is in the pointer, so that
        the destructor tests one value that it loads anyway
    */
    uintptr_t pgm_ref;
    //! set in \c pgm_ref if the reference holds a weak reference to the Program
    static constexpr uintptr_t PGM_WEAK_REF = 1;

    DLLLOCAL virtual ~RunTimeObjectMethodReferenceNode();

    //! evaluates \a f in the class context of the code that made the reference if it was made for a method that the
    //! object's class does not have, where a pseudo-method that depends on the class context runs (issue #995), or
    //! if that code had no class context, so that the call does not select the variants of the method with the class
    //! context of the code that calls the reference
    template <typename F>
    DLLLOCAL QoreValue evalInContext(F f) const;
};

//! the call of the member holding code that a call of a RunTimeObjectMethodReferenceNode chose before it evaluated its
//! arguments (qore#8409; see RunTimeObjectMethodReferenceNode::pinMember())
/** The node lives for one call: the compiled modes make it before the arguments and release it after the call.  It
    holds the reference that made it, whose context a call applies (the permissions and class context of the code that
    created it, the check of the object), and the code that the member held.  It records no creator context of its own
    (the reference's is applied), so the call paths that apply it themselves do not apply it twice.
*/
class RunTimePinnedMemberReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL const QoreProgram* getOriginCodeProgram() const override {
        return orig->getOriginCodeProgram();
    }

    //! takes over the reference that \a n_target gives, and takes a new one to \a n_orig
    DLLLOCAL RunTimePinnedMemberReferenceNode(const QoreProgramLocation* loc,
            const RunTimeObjectMethodReferenceNode* n_orig, ResolvedCallReferenceNode* n_target);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;
    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;
    //! a named call of a member holding code is refused (see RunTimeObjectMethodReferenceNode::dispatchNamed())
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return orig->getProgram();
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return RunTimePinnedMemberReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return this == v;
    }

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return nullptr;
    }

protected:
    //! releases the reference and the code, which can hold objects, with the ExceptionSink of the dereference
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

private:
    //! the reference whose call was pinned
    const RunTimeObjectMethodReferenceNode* orig;
    //! the code that the member held
    ResolvedCallReferenceNode* target;

    DLLLOCAL virtual ~RunTimePinnedMemberReferenceNode() {
        // released in derefImpl()
        assert(!orig && !target);
    }
};


//! the code of a member that a direct call of the member (a.mc(args)) chose before its arguments (qore#8419)
/** The base of the call by name takes this in place of the receiver (QoreIROpcode::PinMemberCallTarget), and the call
    by name calls the code with the arguments (dot_eval_fallback_with_args()).  It holds the receiver, which the
    arguments can delete: a call on a deleted object raises the error of the call by name.
*/
class QorePinnedDirectMemberNode final : public ResolvedCallReferenceNodeIntern {
public:
    //! takes over the reference that \a n_target gives, and takes a new one to \a n_obj
    DLLLOCAL QorePinnedDirectMemberNode(const QoreProgramLocation* loc, QoreObject* n_obj, const char* n_name,
            ResolvedCallReferenceNode* n_target);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;
    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return obj->getProgram();
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return QorePinnedDirectMemberNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return this == v;
    }

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return nullptr;
    }

    //! returns the code of the member
    DLLLOCAL ResolvedCallReferenceNode* getTarget() const {
        return target;
    }

protected:
    //! releases the code and the receiver, which can hold objects, with the ExceptionSink of the dereference
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

private:
    //! the receiver of the call
    QoreObject* obj;
    //! the name of the member
    std::string name;
    //! the code that the member held
    ResolvedCallReferenceNode* target;

    //! runs the call \a f with the code unless the receiver was deleted, whose call by name raises its error
    template <typename F>
    DLLLOCAL QoreValue callPinned(const QoreListNode* args, ExceptionSink* xsink, F f) const;

    DLLLOCAL virtual ~QorePinnedDirectMemberNode() {
        // released in derefImpl()
        assert(!obj);
        assert(!target);
    }
};

//! returns the node that a direct call of a member holding code pinned if \a value is one, or nullptr
DLLLOCAL const QorePinnedDirectMemberNode* qore_get_pinned_direct_member(const QoreValue& value);

//! the value that a call through \a callee is made with when its arguments are evaluated after the call target was
//! chosen (QoreIROpcode::PinCallTarget, qore#8409)
/** A reference to a member holding code gives a RunTimePinnedMemberReferenceNode that calls the code that the member
    holds now (RunTimeObjectMethodReferenceNode::pinMember()); any other value gives itself

    @return a new reference to the value to call, or nothing with an exception raised in \a xsink
*/
DLLLOCAL QoreValue qore_pin_call_target(const QoreValue& callee, ExceptionSink* xsink);

//! the code that a direct call \a receiver.\a name(...) of a member holding code calls, chosen before the arguments of
//! the call are evaluated (QoreIROpcode::PinMemberCallTarget, qore#8419)
/** The class context is that of the code that makes the call, and the member is looked up as the call looks it up
    when the class has no method of the name (qore_class_private::evalMethod()).

    @param receiver the value that the method is called on
    @param name the name of the method (a string)
    @return a new reference to the code of the member if \a receiver is an object whose class has no method of the name
    and a member of the name that the call can access holds code; nothing otherwise, or with an exception raised in
    \a xsink
*/
DLLLOCAL QoreValue qore_pin_member_call_target(const QoreValue& receiver, const QoreValue& name,
        ExceptionSink* xsink);

//! as above, with the name as a C string (the compiled code holds it as a constant: no string is made for each call)
DLLLOCAL QoreValue qore_pin_member_call_target(const QoreValue& receiver, const char* name, ExceptionSink* xsink);

//! as above, with the name's length already known (qore#8536)
DLLLOCAL QoreValue qore_pin_member_call_target(const QoreValue& receiver, const char* name, size_t len,
        ExceptionSink* xsink);

//! as above, for a receiver already known to be a QoreObject (qore#8536)
DLLLOCAL QoreValue qore_pin_object_member_call_target(QoreObject* o, const char* name, size_t len,
        ExceptionSink* xsink);

//! a run-time call reference to a pseudo-method of a value that is not an object (issue #995): \c \\l.size() for a
//! list \c l
/** The reference holds the value; a call calls the method as a direct call with the value does: a code member of a
    hash with the name of the method, or the pseudo-method of the value's type (pseudo_classes_eval()).  A reference
    to a pseudo-method of an object is a RunTimeObjectMethodReferenceNode, whose call looks the method up by name as a
    direct call does.  The value is scanned for recursive references (qore_get_call_reference_scan_node())
*/
class RunTimePseudoMethodReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    //! a pseudo-method is builtin code
    DLLLOCAL const QoreProgram* getOriginCodeProgram() const override {
        return nullptr;
    }

    //! creates the reference; takes a new reference to \a n_val, which is not an object
    DLLLOCAL RunTimePseudoMethodReferenceNode(const QoreProgramLocation* loc, QoreValue n_val, const char* n_method);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    //! as dispatchValue(); a code member of a hash takes the values of the argument list over
    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;
    //! a call with named arguments, bound to the parameters of the pseudo-method as a direct call does
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return RunTimePseudoMethodReferenceNode::is_equal_hard(v, xsink);
    }

    //! returns the value that the reference holds
    DLLLOCAL const QoreValue& getValue() const {
        return val;
    }

    //! returns true if \a n is a reference to a pseudo-method
    DLLLOCAL static bool isInstance(const AbstractQoreNode* n);

    //! Frees the value of a reference whose reference count has reached zero; see qore_container_free_helper
    /** @param r the reference
        @param freed set to 1 before the value is freed
        @param xsink for exceptions raised while freeing the value

        @return false if the value was freed already
    */
    DLLLOCAL static bool freeValue(RunTimePseudoMethodReferenceNode& r, size_t& freed, ExceptionSink* xsink);

    //! Finishes freeing a reference after its value was freed
    DLLLOCAL static void finishFree(RunTimePseudoMethodReferenceNode& r, ExceptionSink* xsink);

    //! two references are equal if they refer to the same pseudo-method of the same value (hard comparison)
    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    //! returns the function of the pseudo-method of the value's type, or nullptr if there is none
    DLLLOCAL virtual QoreFunction* getFunction() const override;

protected:
    //! releases the value, which can hold objects, with the ExceptionSink of the dereference
    /** the value can be nested to any depth through further references to pseudo-methods, so it is released as the
        entries of lists and hashes are; see qore_container_free_helper
    */
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

private:
    //! the value
    QoreValue val;
    std::string method;

    DLLLOCAL virtual ~RunTimePseudoMethodReferenceNode();

public:
    //! returns the code member of a hash value with the name of the method, which a direct call calls, or nullptr
    /** @param hash_holder holds the hash of a weak reference, read with a reference of its own (qore#7198), while the
        member returned is used; also used to find the code that a call of the reference runs (qore#9492)
        @param member holds the member returned (see QoreHashCallRefHelper); destroyed before \a hash_holder
        @param xsink for the release of the member
    */
    DLLLOCAL const ResolvedCallReferenceNode* getHashMember(ReferenceHolder<QoreHashNode>& hash_holder,
            std::optional<QoreHashCallRefHelper>& member, ExceptionSink* xsink) const;
};

//! makes a call reference to the method \a method of \a val, which is not an object (issue #995)
/** raises an exception as a direct call of the pseudo-method does if the value's type has no such pseudo-method and
    the value is not a hash with a code member of the name

    @return the reference, or no value if an exception was raised
*/
DLLLOCAL QoreValue qore_make_pseudo_method_reference(const QoreProgramLocation* loc, QoreValue val,
        const char* method, ExceptionSink* xsink);

//! returns the code that a hash holds under \a method, the name of a built-in hash method (qore#9710)
/** What a reference \\h{"method"}() refers to.

    @param val a hash, a weak reference to one, or no value, which is a hash without the key
    @param method the name
    @param xsink the exception of a call h{"method"}() is raised here if the hash holds no code under the name

    @return the code referenced, or no value if an exception was raised
*/
DLLLOCAL QoreValue qore_make_hash_code_reference(QoreValue val, const char* method, ExceptionSink* xsink);

//! returns true if all values of a declared type are hashes, also if a variable of the type can hold no value yet
DLLLOCAL bool qore_type_is_hash(const QoreTypeInfo* type_info);

//! returns true if a reference \\x{"method"}() refers to code that a hash holds; see qore_make_hash_code_reference()
/** @param val the value of the expression
    @param declared_hash true if the expression has a declared hash type: no value is then a hash without the key
*/
static inline bool qore_brace_reference_is_to_hash_code(const QoreValue& val, bool declared_hash) {
    const qore_type_t t = val.getType();
    return t == NT_HASH || t == NT_WEAKREF_HASH || (declared_hash && t == NT_NOTHING);
}

//! returns what a call x{"method"}(...) calls, where \a method is the name of a built-in hash method (qore#9710)
/** For a hash \a val, the value that it holds under the name, which the call then checks: also no value, or a value
    that is not code.  For any other value, a reference that is called as x.method(...) is: to the method of an object,
    looked up by name when it is called, or to the pseudo-method of the value.

    @return the value referenced, or no value if an exception was raised
*/
DLLLOCAL QoreValue qore_make_brace_call_target(const QoreProgramLocation* loc, QoreValue val, const char* method,
        ExceptionSink* xsink);

//! returns true if an object of the class has a method of the name for a call reference that a class method does not
//! provide: a pseudo-method of objects, or a member, which a direct call calls if it holds code (issue #995)
DLLLOCAL bool qore_object_has_pseudo_or_member_method(const qore_class_private* cls, const char* method,
        const qore_class_private* class_ctx);

//! a run-time call reference to a method of a particular object where the method's class
// is known when the method reference node object is created
class RunTimeResolvedMethodReferenceNode final : public ResolvedCallReferenceNodeIntern {
public:
    DLLLOCAL const QoreProgram* getOriginCodeProgram() const override;

    //! Raises the exception of a call of the method for an object that has been deleted, before the arguments are
    //! evaluated (issue #5784) and when the call is made: naming the class of the method and the method, as the call
    //! of the method raises it (issue #6083); and the exception of a direct call through the object once the Program
    //! that owns the object's class has been deleted (qore#8098)
    /** @return -1 if the exception was raised, 0 if not
    */
    DLLLOCAL int checkObject(ExceptionSink* xsink) const;

    //! makes the checks of checkObject() for the runtime's fast call of the reference (qore#5725)
    /** Out of line, in the file of checkObject(), so that the fast call, in another file, makes the same checks
        however checkObject() is defined there

        @return -1 if the exception was raised, 0 if not
    */
    DLLLOCAL int checkObjectForFastCall(ExceptionSink* xsink) const;

    //! creates the reference with the class context of the creating code
    DLLLOCAL RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc, QoreObject* n_obj,
            const QoreMethod* n_method);

    DLLLOCAL RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc, QoreObject* n_obj,
            const QoreMethod* n_method, const qore_class_private* ctx);

    //! creates the reference in builtin code for the Qore code that called it, whose object is \a creator_self, or
    //! nullptr if it has none (qore#9565)
    DLLLOCAL RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc, QoreObject* n_obj,
            const QoreMethod* n_method, const qore_class_private* ctx, QoreObject* creator_self);

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override;

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return RunTimeResolvedMethodReferenceNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreFunction* getFunction() const override;

    DLLLOCAL const QoreTypeInfo* getCallReceiverTypeInfo() const override;

    DLLLOCAL const qore_class_private* getCallClassContext() const override {
        return qc;
    }

    //! returns the method that the reference was resolved to
    DLLLOCAL const QoreMethod* getMethod() const {
        return method;
    }

    //! returns the object that the method is called on
    DLLLOCAL const QoreObject* getObject() const {
        return obj;
    }

    //! returns the Program that a call of the reference gives a user method (the Program of the object when the
    //! reference was created), or nullptr if the reference runs its method in the Program of the code that created it
    //! (see \c pgm_ref); without the flags of \c pgm_ref (PGM_LENT_CTX can be set with either)
    DLLLOCAL QoreProgram* getMethodProgram() const {
        return pgm_ref & PGM_CREATOR ? nullptr : reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_FLAGS);
    }

    //! returns true if the creator had a class context with a lent-domain gate (PGM_LENT_CTX, qore#8007), which is
    //! then returned by getClassContext()
    DLLLOCAL bool hasLentGatedCreatorContext() const {
        return pgm_ref & PGM_LENT_CTX;
    }

    //! returns the class context of the code that created the reference (qore_no_class_ctx() if it had none)
    DLLLOCAL const qore_class_private* getClassContext() const {
        return qc;
    }

private:
    QoreObject* obj;
    const QoreMethod* method;
    //! the class context that a call of the reference selects the variants of the method with
    /** The class context of the code that created the reference, or qore_no_class_ctx() if it had none, so that a
        call selects only the public variants wherever it is made, never with the class context of the caller.  A
        class is referenced as long as the reference exists: it can be a class of another Program than the object's,
        such as a subclass of the object's class, which is released with its Program (see init())
    */
    const qore_class_private* qc;
    //! the Program of the reference, with PGM_CREATOR set if it is the Program of the code that created it
    /** Without PGM_CREATOR (a user method, or a builtin method of an object of the Program that creates the
        reference): the Program of the object when the reference was created, or nullptr; the method runs in the
        Program that defines its class, and this one is used only when that Program has released the class.  Also
        nullptr for a builtin method of a reference created with no Program, which runs with none.

        With PGM_CREATOR (a builtin method of an object of another Program): the Program of the code that created the
        reference, held with a weak reference; a call runs the method as a direct call in this Program would, not in
        the Program of the object, which for a builtin object is the Program it was created for (a reflection handle
        is created in the Program that it describes).

        See execValue().  One tagged pointer keeps the reference as small as a reference with a single Program, and
        a call and the destructor test the case in the value that they load anyway
    */
    uintptr_t pgm_ref;
    //! set in \c pgm_ref if it is the Program of the code that created the reference
    static constexpr uintptr_t PGM_CREATOR = 1;
    //! set in \c pgm_ref if the creator had a class context with a lent-domain gate (qore_class_private::lent_gate,
    //! any class of a Program; qore#8007): a call is made in that class context once the gate is set
    //! (qore_call_ref_eval_as_creator()), tested after the process-wide gate (qore_owner_rules_present); the call
    //! of a reference without it tests the flags of the value that it loads anyway, as before
    static constexpr uintptr_t PGM_LENT_CTX = 2;
    //! the flags of \c pgm_ref
    static constexpr uintptr_t PGM_FLAGS = PGM_CREATOR | PGM_LENT_CTX;

    //! sets up the Program of the reference; \a creator is the Program of the code that creates it, \a creator_self the
    //! object of that code or nullptr (qore#9565)
    DLLLOCAL void init(QoreProgram* creator, QoreObject* creator_self);

    //! makes a call of a reference with flags in \c pgm_ref with \a f, given the Program of the call: one created
    //! for a builtin method of an object of another Program (PGM_CREATOR), or by code with a class context
    //! (PGM_LENT_CTX, qore#8007), which is made in the creator's class context once a lent-domain gate can be set
    /** Out of line, so that the call of a reference without flags keeps its code as before
    */
    template <typename F>
    DLLLOCAL QoreValue evalFlagged(RuntimeConfig& rc, F f) const;

    DLLLOCAL virtual ~RunTimeResolvedMethodReferenceNode();
};

//! returns the Program whose code a call of the given call reference runs
/** For a method reference, this is the Program that defines the class of the method that a call would run now: calls
    of a method reference are dispatched on the class of the object, so a subclass that overrides the method runs
    its own code; for a closure, it is the Program that defines the closure's code; for any other reference, it is
    ResolvedCallReferenceNode::getProgram().  Returns nullptr for builtin code, which has no Program.
*/
DLLLOCAL const QoreProgram* qore_call_reference_code_program(const ResolvedCallReferenceNode* rcr);

//! returns true if the given call reference runs a method of a class whose owning Program has been deleted (qore#8592)
/** The class has then no Program (qore_call_reference_code_program() returns nullptr, as for builtin code), and the
    restrictions of its code are unknown (see qore_class_private::ownerDeleted())
*/
DLLLOCAL bool qore_call_reference_code_owner_deleted(const ResolvedCallReferenceNode* rcr);

//! Raises the exception for a call of a value that is not a call reference or a closure, as the AST interpreter
//! raises it (CallReferenceCallNode::evalImpl()); every execution mode uses it (issue #5784)
/** @param loc the location of the call, if known
*/
DLLLOCAL void qore_raise_not_call_reference(ExceptionSink* xsink, const QoreProgramLocation* loc, const QoreValue& v);

//! Raises the exception that a call through @a rcr raises before it evaluates the arguments, if any (issue #5784)
/** A reference to a method of an object that has been deleted, or of an object whose class's owning Program has been
    deleted (qore#8098); with @a lookup, also the error of the lookup of the method of a reference to a method of an
    object by name, for a call with named arguments if @a named
    (RunTimeObjectMethodReferenceNode::checkCallBeforeArgs()), which @a call_cache, the cache of the call site if any,
    spares when it found the method of the reference's name for its object's class and lookup context

    @return -1 if the exception was raised, 0 if not
*/
DLLLOCAL int qore_call_reference_check_target(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink,
        bool lookup = false, bool named = false, const QoreCallRefLookupCache* call_cache = nullptr);

//! Gets the parse options of the Program whose code a call reference runs (see qore_call_reference_code_program())
/** The Program of a user function is the Program that defined it, which can have been deleted while a Program that
    imported the function still holds it: it is taken with a reference while its options are read.  Such a Program
    is deleted once another thread has deleted it or is deleting it, also while threads still hold references to it.

    @param restricted if not nullptr, set to true if the same Program or the one that created the reference, which a
    call enters if it is sandboxed (qore#9709), is restricted (see qore_program_is_restricted(): a Program that a trusted
    (governed) sandbox governs is not; qore#7737); also valid if 0 is returned as the code has no Program
    @param library_module if not nullptr, set to true if the same Program is a library module's (see
    qore_program_is_library_module(); qore#9492)

    @return 1 if the code has a Program (\a po is set to its options), 0 if it has none (builtin code), -1 if the
    Program of its code has been deleted
*/
DLLLOCAL int qore_call_reference_code_parse_options(const ResolvedCallReferenceNode* rcr, QoreParseOptions& po,
        ExceptionSink* xsink, bool* restricted = nullptr, bool* library_module = nullptr);

//! Gets the parse options of the Programs whose code a call of a reference runs, for restrictions (qore#9492)
/** The code that a call runs: that of qore_call_reference_code_parse_options(), the code of a hash member that a
    pseudo-method reference calls, the callback that a sandbox-bound reference wraps, and, for a method of an object,
    also the Program of the object's own class, whose methods the method can call; the options of a library module's
    Program are not added.  Code whose restrictions are unknown fails closed: a Program that has been deleted or that
    released the class, a member holding code of an object (which can change before the call), and a reference
    without a Program that is not one to builtin code; so does code that a sandbox restricts: a Program that is
    restricted (qore_program_is_restricted()), and each reference that the reference wraps or calls, checked with
    \a sandbox_restricted.

    @param po the options are added to it
    @param sandbox_restricted returns true if a sandbox restricts the code of a reference or the code that created it
    (the check of SandboxManager::isCodeFromRestrictedProgram()), called for each reference that \a rcr wraps or calls

    @return 0 if the options are known (\a po has them), -1 if they are unknown or a sandbox restricts the code (the
    code must be taken as restricted, also when an exception was raised)
*/
DLLLOCAL int qore_call_reference_run_code_parse_options(const ResolvedCallReferenceNode* rcr, QoreParseOptions& po,
        ExceptionSink* xsink, bool (*sandbox_restricted)(const ResolvedCallReferenceNode*));

// declared in QoreSandboxProvenance.h: the callback that a sandbox-bound call reference wraps, otherwise nullptr
DLLLOCAL const ResolvedCallReferenceNode* qore_get_sandbox_bound_callback(const AbstractQoreNode* callback);

//! Returns the callback that a binding of a call reference that confers no privilege wraps, otherwise nullptr (qore#8862)
/** Such a binding (SandboxManager::bindCall(), HostAttestation::untrusted()) runs its callback as it is called; a
    binding of a capability (SandboxManager::createSystemPolicyCall(), a trusted build) is not unwrapped, as it runs
    its callback with the privilege of the Program that registered it.  A binding of a binding is unwrapped one
    level; a caller loops
*/
DLLLOCAL const ResolvedCallReferenceNode* qore_get_unprivileged_bound_callback(const AbstractQoreNode* callback);

//! The kinds of call reference that the check of a registration of code that a sandbox governs tells apart (qore#8245)
/** See qore_call_reference_registration_kind()
*/
enum qore_call_ref_reg_kind_e : unsigned char {
    //! a reference to a function or to a static method: bound to no object
    QCRK_UNBOUND,
    //! a closure: the Program of its code, the values that it captured and the object that it is bound to are checked
    QCRK_CLOSURE,
    //! a reference to a pseudo-method: the value that it calls the pseudo-method of is checked
    QCRK_PSEUDO_METHOD,
    //! a bound callback or a capability: the callback that it calls is checked
    //! (qore_get_call_reference_held_callback(), which must return it: a holder without one is refused)
    QCRK_HOLDER,
    //! a reference to a method bound to an object (or called on the current object): refused
    QCRK_BOUND_METHOD,
    //! a class that the check does not know (also a call reference class of a module): refused, as the check cannot
    //! see what it calls
    QCRK_UNKNOWN,
};

//! Returns the kind of a call reference for the check of a registration of code that a sandbox governs (qore#8245)
/** The exact class of the reference is looked up in a table of the call reference classes of the library: a class
    that the table does not have, also a subclass of a class that it has, is QCRK_UNKNOWN, so that the check fails
    closed for a class that is added without being classified (examples/test/runner/test_call_reference_kinds.py
    checks that every class is classified)
*/
DLLLOCAL qore_call_ref_reg_kind_e qore_call_reference_registration_kind(const ResolvedCallReferenceNode* ref);

//! Returns the callback that a bound callback or a capability calls, otherwise nullptr (qore#8245)
/** The callback of a bound callback or of a system-policy or trusted build capability (as
    qore_get_sandbox_bound_callback() returns it), of a system thread capability
    (SandboxManager::createSystemThreadCall()) and the code of the guard of a thread capability
    (get_thread_capability()): every later caller of the reference reaches it, so the registration walks follow it.
    Unlike qore_get_sandbox_bound_callback(), whose users tell a binding apart from a plain callback, it returns the
    callback of the capabilities that are not bindings too
*/
DLLLOCAL const ResolvedCallReferenceNode* qore_get_call_reference_held_callback(const ResolvedCallReferenceNode* ref);

//! The Program a capability enters for the call or its thread, held alive by the capability (qore#9037)
/** Returns nullptr for a reference that enters no separate Program. The held callback has its own code Program. */
DLLLOCAL const QoreProgram* qore_call_reference_entered_program(const ResolvedCallReferenceNode* ref);

//! Returns the Program that created the call reference or closure, or nullptr if none (qore#9709)
DLLLOCAL QoreProgram* qore_call_reference_creator_program(const ResolvedCallReferenceNode* ref);

//! Returns true if a call of the reference runs code of a sandboxed Program: the Program of the code that it names, or
//! its creating Program, which the call enters (qore#9709)
DLLLOCAL bool qore_call_reference_runs_sandboxed_code(const ResolvedCallReferenceNode* ref);

//! Returns the node as a ResolvedCallReferenceNodeIntern if its class is one of the final classes of the call
//! reference values that the library creates, otherwise nullptr (also for a closure)
/** The type tests of qore_get_resolved_call_reference_intern() without its fallback: a nullptr result does not mean
    that the node is not a ResolvedCallReferenceNodeIntern.  The classes are identified by the address of their
    type_info object, as qore_exact_node_cast() does.
*/
DLLLOCAL inline const ResolvedCallReferenceNodeIntern* qore_get_listed_call_reference_intern(
        const AbstractQoreNode* r) {
    static_assert(std::is_final_v<FunctionCallReferenceNode> && std::is_final_v<MethodCallReferenceNode>
        && std::is_final_v<StaticMethodCallReferenceNode> && std::is_final_v<RunTimeObjectMethodReferenceNode>
        && std::is_final_v<RunTimeResolvedMethodReferenceNode> && std::is_final_v<DeferredFunctionCallReferenceNode>
        && std::is_final_v<DeferredStaticMethodCallReferenceNode> && std::is_final_v<RunTimePseudoMethodReferenceNode>,
        "an exact type test is only equivalent to a dynamic_cast for a final class");
    if (!r || r->getType() == NT_RUNTIME_CLOSURE) {
        return nullptr;
    }
    const std::type_info* t = &typeid(*r);
    if (t == &typeid(FunctionCallReferenceNode) || t == &typeid(MethodCallReferenceNode)
            || t == &typeid(StaticMethodCallReferenceNode) || t == &typeid(RunTimeObjectMethodReferenceNode)
            || t == &typeid(RunTimeResolvedMethodReferenceNode) || t == &typeid(DeferredFunctionCallReferenceNode)
            || t == &typeid(DeferredStaticMethodCallReferenceNode) || t == &typeid(RunTimePseudoMethodReferenceNode)) {
        const ResolvedCallReferenceNodeIntern* rv = static_cast<const ResolvedCallReferenceNodeIntern*>(r);
        assert(rv == dynamic_cast<const ResolvedCallReferenceNodeIntern*>(r));
        return rv;
    }
    return nullptr;
}

//! Returns the node as a ResolvedCallReferenceNodeIntern if it is one, otherwise nullptr
/** The same result as dynamic_cast<const ResolvedCallReferenceNodeIntern*>(), which is too slow for the per-call
    paths: a dynamic_cast compares the type names with strcmp() as it searches the class hierarchy.

    ResolvedCallReferenceNode is a class of the public API, whose layout and vtable modules depend on, so it has no
    flag or virtual function for its internal subclasses, and all of them have the type code NT_FUNCREF.  Instead,
    a closure is excluded by its type code (only QoreClosureBase's constructor gives NT_RUNTIME_CLOSURE), and the
    classes of the call reference values that the library creates, which are final, are identified by the address of
    their type_info object (qore_get_listed_call_reference_intern()).  A call reference that wraps a callback
    (AbstractCallReferenceNode::getSandboxBoundCallback(): a sandbox-bound reference) is not one either, as no
    internal class overrides that function.  Any other class (the base classes of the references in the parse tree, a
    module's call reference, a node that is not a call reference) is tested with the dynamic_cast, so the result does
    not depend on the list being complete.
*/
DLLLOCAL inline const ResolvedCallReferenceNodeIntern* qore_get_resolved_call_reference_intern(
        const AbstractQoreNode* r) {
    if (const ResolvedCallReferenceNodeIntern* rv = qore_get_listed_call_reference_intern(r)) {
        return rv;
    }
    if (!r || r->getType() == NT_RUNTIME_CLOSURE || qore_get_sandbox_bound_callback(r)) {
        assert(!dynamic_cast<const ResolvedCallReferenceNodeIntern*>(r));
        return nullptr;
    }
    return dynamic_cast<const ResolvedCallReferenceNodeIntern*>(r);
}

#endif
