/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreClosureNode.h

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

#ifndef _QORE_QORECLOSURENODE_H

#define _QORE_QORECLOSURENODE_H

#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreSandboxProvenance.h"

#include <map>

//! Ensures the calling thread has a ThreadLocalProgramData before CVecInstantiator runs.
/** Closures may be invoked on threads that have no program context — for example,
    AsyncIoController's ioThread or a ThreadPool worker that has not yet entered any
    Qore program. CVecInstantiator pushes captured vars onto the cvstack via
    thread_instantiate_closure_var(), which dereferences td->tlpd; if td->tlpd is null
    the dispatch crashes (lib/thread.cpp:1218 NULL deref).

    This helper conditionally installs a ProgramThreadCountContextHelper only when the
    current thread has no tlpd. When a tlpd already exists the helper is a no-op so the
    caller's existing TLPD/lvstack semantics remain intact — unconditional installation
    breaks DataProvider's child-program module-init flow because switching tlpd changes
    the active lvstack.
*/
class ClosureTlpdEnsureHelper {
protected:
    ProgramThreadCountContextHelper ptcch;

public:
    DLLLOCAL ClosureTlpdEnsureHelper(ExceptionSink* xsink, QoreProgram* pgm) {
        if (pgm && !get_thread_local_program_data()) {
            ptcch.set(xsink, pgm, true);
        }
    }
};

class QoreClosureSelfContextHelper {
private:
    const QoreObject* prev;

public:
    DLLLOCAL QoreClosureSelfContextHelper(const QoreObject* obj);
    DLLLOCAL ~QoreClosureSelfContextHelper();
};

DLLLOCAL bool qore_closure_self_context(const QoreObject* obj);

//! Holds the object of a closure created in a method for the length of a call of the closure
/** Such a closure keeps its object through a weak reference, and runs whether or not the object has been deleted
    (issue #1303): the reference is taken here, if the object has not been deleted, in one step with the test, and not
    by the helper of the call's frame, whose reference raises \c OBJECT-ALREADY-DELETED for a deleted object
    (qore#7555).  A call on the current object takes none, as the helper of a frame takes none: its caller holds it.

    Every path that runs a closure needs it: UserClosureVariant::evalClosure(), and the fast paths of the IR interpreter
    and of JIT and AOT code (qore#10050).  It is created before the helper that makes the object the current one, and
    released after it is destroyed.
*/
class QoreClosureObjectRefHelper {
public:
    DLLLOCAL QoreClosureObjectRefHelper(QoreObject* self, ExceptionSink* xsink) : xsink(xsink) {
        if (self && self != runtime_get_stack_object() && qore_object_private::get(*self)->tryStartCall(xsink)) {
            obj = self;
        }
    }

    DLLLOCAL ~QoreClosureObjectRefHelper() {
        release();
    }

    //! Releases the object, which can run its destructor
    DLLLOCAL void release() {
        if (obj) {
            QoreObject* o = obj;
            obj = nullptr;
            qore_object_private::get(*o)->endCall(xsink);
        }
    }

    QoreClosureObjectRefHelper(const QoreClosureObjectRefHelper&) = delete;
    QoreClosureObjectRefHelper& operator=(const QoreClosureObjectRefHelper&) = delete;

private:
    QoreObject* obj = nullptr;
    ExceptionSink* xsink;
};

class CVecInstantiator {
protected:
    cvv_vec_t* cvec;
    ExceptionSink* xsink;
    // count of CVVs actually pushed onto cvstack (CVVs already present on cvstack are skipped
    // to avoid aliasing with lexical-scope entries — see ctor comment)
    unsigned pushed = 0;

public:
    DLLLOCAL CVecInstantiator(cvv_vec_t* cv, ExceptionSink* xs) : cvec(cv), xsink(xs) {
        if (!cvec) {
            return;
        }
        // cvec was captured via thread_get_closure_vars_for_vlist() when the closure was created; it
        // holds the CVVs of the variables the closure uses, including those used only by closures
        // nested in it. For BACKGROUND-thread invocations the worker cvstack is empty and we must push
        // every captured CVV to restore the lexical environment. For SAME-thread invocations the captured CVVs are already on
        // cvstack and re-pushing them causes aliasing in name-based lookup: a caller-frame CVV
        // can shadow the current frame's own CVV with the same name (e.g. a recursive function
        // whose local is captured via `\var` into a closure — the nested call's own local is
        // lexically correct but gets masked by the re-push). To fix both cases uniformly we skip
        // any CVV that's already on cvstack; the lexical binding already reachable by name/id
        // lookup is the correct one, and we only push CVVs that are genuinely missing.
        //
        // Push in reverse iteration order (bottom→top from the capture) so that if the closure
        // is actually invoked on a worker thread with an empty cvstack, the original topology
        // is preserved (what was topmost at capture time stays topmost here).
        for (cvv_vec_t::reverse_iterator i = cvec->rbegin(), e = cvec->rend(); i != e; ++i) {
            ClosureVarValue* cvv = *i;
            if (thread_closure_var_on_stack(cvv)) {
                continue;
            }
            thread_instantiate_closure_var(cvv->refSelf());
            ++pushed;
        }
    }

    DLLLOCAL ~CVecInstantiator() {
        // elements are dereferenced when uninstantiated — only pop what we actually pushed
        for (unsigned i = 0; i < pushed; ++i) {
            thread_uninstantiate_closure_var(xsink);
        }
    }
};

//! the type arguments and the receiver type of the generic code that created a closure (qore#5733)
struct QoreClosureTypeContext {
    //! a copy of the type arguments of the creating code's call; empty if it had none
    QoreTypeParamInstantiation inst;
    //! the receiver type of the creating code if it is a generic class, or nullptr
    const QoreTypeInfo* receiver_type_info = nullptr;
    //! the declarations of the type arguments and of the receiver type, which the closure can outlive (a closure
    //! made by generic code of one Program for a class of another; issue #6489)
    QoreTypeDeclRefs decls;
};

//! What the value-aware walks of the variables that a closure captured get for a variable that holds a reference
//! (QoreClosureBase::getCapturedValuesForCheck(); qore#7745, qore#9043)
enum class QoreCapturedReferenceMode : unsigned char {
    //! the read fails: the registration checks, which cannot judge the target of the reference, refuse it
    Fail,
    //! the variable is left out: the check of a publication of code that no sandbox governs, which follows no
    //! reference (qore#6945)
    Skip,
    //! the reference itself is given: the walk that marks a registered graph for code that no sandbox governs follows
    //! it to the variable that it designates, which it registers and walks (qore#9043)
    Give,
};

//! Reads the value of a variable that a reference that a closure captured designates, for the walk that marks a
//! registered graph (qore#9043)
/** The caller marks the variable as registered (ClosureVarValue::setRegistered()) before it calls this, so that a
    write that the read does not see is checked.  The value is given as QoreClosureBase::getCapturedValuesForCheck()
    gives a captured variable's with QoreCapturedReferenceMode::Give: a reference itself, the target of a weak
    reference to an object, a weak reference to a list or a hash itself (qore#6948), nothing for the variable that
    the thread writes (ClosureVarValue::writeWalkCell()).

    @param try_lock true to take the variable's lock only if it is free now (a walk whose thread holds a lock)

    @return 0 for OK (\a rv is referenced), -1 if the thread holds the variable's write lock, -2 if another thread
    holds its lock and \a try_lock is true
*/
DLLLOCAL int qore_closure_var_value_for_mark(const ClosureVarValue* cvv, QoreValue& rv, bool try_lock);

class QoreClosureBase : public ResolvedCallReferenceNode {
public:
    //! returns true if the closure's own Program is not the one that compiled its code (qore#7202); the closure then
    //! runs in the Program that compiled it (see UserClosureFunction::evalForeignClosure())
    DLLLOCAL bool runsForeign() const {
        return runs_foreign;
    }

    QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override = 0;

    //! calls the closure with a temporary argument list, whose values its parameters take over, as the AST
    //! interpreter's call does (issue #5882); the caller keeps its reference to the list
    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const = 0;

    //! calls the closure with arguments in source order with the names in \a arg_names, which are bound to the
    //! parameters of its single variant by name (see qore_call_ref_invoke_named())
    DLLLOCAL virtual QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            ExceptionSink* xsink) const = 0;

    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return dispatchValue(args, xsink);
    }

    //! Returns the class context of the code that created the closure, or nullptr if it has none
    DLLLOCAL const qore_class_private* getClassContext() const {
        return class_ctx;
    }

    //! Marks the closure as used for the update of a shared object; returns false if it was used already
    /** A closure is run in an update scope once only (see SandboxManager::updateSharedObject()), so that code that
        obtains it cannot run the update again (qore#6843)
    */
    DLLLOCAL bool takeSharedUpdate() const {
        return !shared_update_used.exchange(true);
    }

    // A closure is user code; its declaration owns the argument filters, and its body owns its operations.
    QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override {
        // the steps of a call of a sandbox capability are the closure's too (qore#9731)
        if (policy.hasCallStep()) {
            return dispatchStep(args, nullptr, policy, xsink);
        }
        return dispatchValue(args, xsink);
    }

    //! makes a call of the closure in two steps (qore#9731)
    /** As dispatchValue() or, with \a arg_names, dispatchNamed()

        @param policy a policy with a call step (see QoreCallArgumentRecord)
    */
    DLLLOCAL virtual QoreValue dispatchStep(const QoreListNode* args, const name_vec_t* arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const = 0;

    //! Gives references to the values that the closure captured (and the object that it is bound to), for the
    //! value-aware registration checks (qore#7745)
    /** The caller releases the values given, also when it fails.

        @param values the values given, referenced
        @param refs what is given for a captured variable that holds a reference, whose storage is not part of the
        closure: see QoreCapturedReferenceMode

        @param busy if not nullptr, the lock of a captured variable is taken only if it is free now (a walk whose thread
        holds the lock of an object, qore#7882); for one that another thread holds, it is set to the variable, and -2
        returned

        @param with_bound_object false to leave out the object that the closure is bound to, which the caller then
        gets with getBoundObjectForCheck() (the registration walks, which follow it only if it records the provenance
        of a sandbox, qore#7882)

        @return 0 for OK, -1 if a captured variable cannot be read safely now (the thread holds its lock), holds a
        reference (with \a refs QoreCapturedReferenceMode::Fail), or an allocation failed (fails closed); -2: see
        \a busy
    */
    DLLLOCAL virtual int getCapturedValuesForCheck(std::vector<QoreValue>& values,
            QoreCapturedReferenceMode refs = QoreCapturedReferenceMode::Fail,
            const ClosureVarValue** busy = nullptr, bool with_bound_object = true) const;

    //! Returns the object that the closure is bound to (the \c self of the method that created it), or nullptr
    DLLLOCAL virtual const QoreObject* getBoundObjectForCheck() const {
        return nullptr;
    }

    //! returns true if the closure was created on a thread whose chain origin was not clean (qore#8257)
    DLLLOCAL bool attestUncleanOrigin() const {
        return attest_unclean_origin;
    }

protected:
    const QoreClosureParseNode* closure;
    mutable ThreadSafeLocalVarRuntimeEnvironment closure_env;
    cvv_vec_t* cvec;
    //! the class of the code that created the closure, or nullptr; referenced while the closure lives (qore#8894)
    /** The closure can outlive the Program that defines the class (ex: a callback that Java holds until the JVM is
        destroyed): the Program's dependency reference that the closure holds does not keep its classes, which are
        released when the Program's code is deleted, and the class is read when the closure is called or released
        (ex: for the Program that a call of the closure enters, see qore_call_entered_program())
    */
    const qore_class_private* class_ctx;
    //! the type arguments and the receiver type of the generic code that created the closure, if any (qore#5733)
    /** Allocated only for a closure in generic code that was created with either; deleted with the closure.  One
        pointer, so that the creation, the call and the destruction of any other closure only test it
    */
    QoreClosureTypeContext* type_context = nullptr;
    //! true if the initialization of the closure's library module created it (qore#6337)
    /** Only such a closure can be run later as deferred module initialization (call_module_init_closure()); set when
        the closure is created and never changed
    */
    bool module_init;
    //! true if the closure's own Program is not the one that compiled its code (qore#7202); set when the closure is
    //! created and never changed (see qore_closure_note_execution_program())
    bool runs_foreign = false;
    //! true if the closure was created on a thread whose chain origin was not clean (qore#8257); set when the closure
    //! is created and never changed (see qore_capture_call_reference_origin())
    bool attest_unclean_origin = false;
    //! true once the closure has been run in an update scope of a shared object (see takeSharedUpdate())
    mutable std::atomic<bool> shared_update_used{false};

    //! copies the type arguments and the receiver type of the code that creates the closure
    DLLLOCAL void captureTypeContext();

    //! returns true if a closure of \a n created now is created by the initialization of its library module
    /** The closure's code is that of the Program that defines it, which is not necessarily the current one (see
        qore_call_reference_code_program())
    */
    DLLLOCAL static bool createdByModuleInit(const QoreClosureParseNode* n);

    //! sets the receiver type of the closure's type context if none was current when it was created
    /** For a closure created in a method with the method's object: the object's class binds the type parameters of
        its (base) classes, as the receiver type of a call of the method does (code that binds them statically, such
        as an IR function, does not make the receiver type current)
    */
    DLLLOCAL void captureObjectReceiver(const QoreObject* obj);

    //! releases what the constructor of the closure has taken when it fails (qore#8942)
    /** A constructor that throws runs no destructor of its own class.  The caller keeps the captured variables (\a cv
        of the constructor), as the duplicate references are dropped only by finishConstruction(), which the
        constructor of the final class calls last, when nothing can fail anymore; the parse node's reference, taken
        last by the constructor of QoreClosureBase, and the type context are released by ~QoreClosureBase() if the
        constructor of a derived class fails
    */
    DLLLOCAL void abortConstruction();

    //! completes the construction of the closure, which then owns its captured variables; cannot fail
    /** Called last by the constructor of the final class (see abortConstruction())
    */
    DLLLOCAL void finishConstruction() {
        // thread_get_closure_vars_for_vlist() ref'd every CVV in cvec; closure_env
        // additionally ref'd each CVV that's in its cmap (subset of cvec).
        // That duplicate ref on cmap-members masks cycles from the rsection
        // scan (which walks only cmap), so drop it here. The remaining cvec
        // refs cover CVVs of the vlist that closure_env does not hold.
        if (cvec) {
            for (cvv_vec_t::iterator i = cvec->begin(), e = cvec->end(); i != e; ++i) {
                if (closure_env.hasVar(*i)) {
                    (*i)->deref(nullptr);
                }
            }
        }
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        // cvec and closure_env both reference ClosureVarValues captured by the closure;
        // cmap (closure_env) is a strict subset of cvec (same-thread capture). To avoid
        // double-holding refs on CVVs in both containers — which breaks DGC cycle
        // detection because the rsection scan walks only cmap and undercounts rcount —
        // cvec drops its ref on CVVs that are in cmap at construction time. Here, match
        // that by derefing only cvec-only entries; cmap entries are derefed by
        // closure_env.del().
        if (cvec) {
            for (cvv_vec_t::iterator i = cvec->begin(), e = cvec->end(); i != e; ++i) {
                if (!closure_env.hasVar(*i)) {
                    (*i)->deref(xsink);
                }
            }
            delete cvec;
#ifdef DEBUG
            cvec = nullptr;
#endif
        }
        closure_env.del(xsink);
    }

public:
    //! returns true if the initialization of the closure's library module created it (qore#6337)
    DLLLOCAL bool isModuleInit() const {
        return module_init;
    }

   //! constructor is not exported outside the library
   /** @param cv the captured variables, each referenced (see thread_get_closure_vars_for_vlist()); the closure owns
       them once the constructor of the final class has completed; if a constructor throws, the caller keeps them
       (qore#8942)
   */
    DLLLOCAL QoreClosureBase(const QoreClosureParseNode* n_closure, cvv_vec_t* cv,
            const qore_class_private* class_ctx)
            : ResolvedCallReferenceNode(false, NT_RUNTIME_CLOSURE), closure(n_closure),
            closure_env(n_closure->getVList()), cvec(cv), class_ctx(class_ctx),
            module_init(createdByModuleInit(n_closure)) {
        //printd(5, "QoreClosureBase::QoreClosureBase() this: %p closure: %p\n", this, closure);
        if (closure->needsTypeContext()) {
            try {
                captureTypeContext();
            } catch (...) {
                abortConstruction();
                throw;
            }
        }
        // referenced after everything that can throw here, as a constructor that throws runs no destructor; released
        // by ~QoreClosureBase(), also if the constructor of a derived class fails (qore#8942)
        closure->ref();
        // the class is referenced last, after everything that can throw, as a constructor that throws runs no
        // destructor; released by ~QoreClosureBase(), also if the constructor of a derived class fails (qore#8894)
        if (class_ctx) {
            class_ctx->ref();
        }
    }

    DLLLOCAL ~QoreClosureBase() {
        //printd(5, "QoreClosureBase::~QoreClosureBase() this: %p closure: %p\n", this, closure);
        delete type_context;
        const_cast<QoreClosureParseNode*>(closure)->deref();
        // the class can be deleted here, when the closure outlived the Program that defined it (qore#8894)
        if (class_ctx) {
            const_cast<qore_class_private*>(class_ctx)->deref(false, false, false);
        }
        assert(!cvec);
    }

    DLLLOCAL ClosureVarValue* find(const LocalVar* id) const {
        return closure_env.find(id);
    }

    DLLLOCAL bool hasVar(ClosureVarValue* cvv) const {
        return closure_env.hasVar(cvv);
    }

    DLLLOCAL const cvar_map_t& getMap() const {
        return closure_env.getMap();
    }

    // returns true if at least one variable in the set of closure-bound local variables could contain an object or a
    // closure (also through a container)
    DLLLOCAL bool needsScan() const {
        return closure->needsScan();
    }

    DLLLOCAL static const char* getStaticTypeName() {
        return "closure";
    }

    DLLLOCAL virtual QoreFunction* getFunction() const override {
        return closure->getFunction();
    }

    //! Returns the captured variable vector for fast closure dispatch
    DLLLOCAL cvv_vec_t* getCvec() const {
        return cvec;
    }

    //! Returns the parsed closure expression backing this runtime closure
    DLLLOCAL const QoreClosureParseNode* getClosureParseNode() const {
        return closure;
    }

    //! Returns the class context for fast closure dispatch
    DLLLOCAL const qore_class_private* getClassCtx() const {
        return class_ctx;
    }

    DLLLOCAL virtual QoreObject* getObject() const {
        return nullptr;
    }

    DLLLOCAL virtual QoreObject* refSelfForBackground(ExceptionSink* xsink) const {
        return nullptr;
    }

    //! Returns the full typed code type info (e.g., code<int(string)>) from the closure's signature
    DLLLOCAL const QoreTypeInfo* getCallTypeInfo() const;

    //! returns the type arguments and the receiver type of the code that created the closure, if any
    DLLLOCAL const QoreClosureTypeContext* getTypeContext() const {
        return type_context;
    }
};

//! makes the type arguments and the receiver type of the code that created a closure current while it is called
/** (qore#5733); the closure's own call, which has no type parameters, does not change them
*/
class QoreClosureTypeContextHelper {
public:
    DLLLOCAL QoreClosureTypeContextHelper(const QoreClosureBase* cb) : ctx(cb ? cb->getTypeContext() : nullptr) {
        if (ctx) {
            set();
        }
    }

    DLLLOCAL ~QoreClosureTypeContextHelper() {
        if (ctx) {
            restore();
        }
    }

private:
    const QoreClosureTypeContext* ctx;
    // set by set(), read only by restore(): not initialized, so that a closure created with no type context only
    // tests ctx
    const QoreTypeParamInstantiation* old_inst;
    const QoreTypeInfo* old_receiver_type_info;
    //! true if the closure runs with type arguments or a receiver type of its own: a frame that holds types read
    //! through derived types (issue #6419; see qore_type_unsafe_frame_add())
    bool type_unsafe_frame;

    DLLLOCAL void set();
    DLLLOCAL void restore();
};

class QoreClosureNode : public QoreClosureBase {
private:
    QoreProgram* pgm;

    DLLLOCAL QoreClosureNode(const QoreClosureNode&); // not implemented
    DLLLOCAL QoreClosureNode& operator=(const QoreClosureNode&); // not implemented

protected:
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

public:
    DLLLOCAL QoreClosureNode(const QoreClosureParseNode* n_closure, cvv_vec_t* cv = nullptr,
            const qore_class_private* class_ctx = nullptr) : QoreClosureBase(n_closure, cv, class_ctx),
            pgm(::getProgram()) {
        try {
            // a closure of library module code records the restrictions of the code that creates it (qore#6520)
            attest_unclean_origin = qore_capture_call_reference_origin(this, qore_closure_code_program(this));
        } catch (...) {
            abortConstruction();
            throw;
        }
        // nothing below can fail (qore#8942)
        pgm->depRef();
        runs_foreign = qore_closure_note_execution_program(this, pgm);
        finishConstruction();
    }

    DLLLOCAL virtual ~QoreClosureNode() {
    }

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchStep(const QoreListNode* args, const name_vec_t* arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    //! returns false unless perl-boolean-evaluation is enabled, in which case it returns true
    /** @return false unless perl-boolean-evaluation is enabled, in which case it returns true
     */
    DLLEXPORT virtual bool getAsBoolImpl() const override;

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override {
        str.sprintf("function closure (%slambda, %p)", closure->isLambda() ? "" : "non-", this);
        return 0;
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override {
        del = true;
        QoreString* rv = new QoreString;
        getAsString(*rv, foff, xsink);
        return rv;
    }

    DLLLOCAL virtual const char* getTypeName() const override {
        return getStaticTypeName();
    }

    DLLLOCAL bool isLambda() const { return closure->isLambda(); }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return QoreClosureNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return v == this;
    }
};

class QoreObjectClosureNode : public QoreClosureBase {
public:
    DLLLOCAL QoreObjectClosureNode(QoreObject* n_obj, const qore_class_private* c_ctx,
            const QoreClosureParseNode* n_closure, cvv_vec_t* cv = nullptr)
            : QoreClosureBase(n_closure, cv, c_ctx),
                obj(n_obj) {
        // the caller holds the object while the closure is created
        try {
            if (closure->needsTypeContext()) {
                captureObjectReceiver(obj);
            }
            // a closure of library module code records the restrictions of the code that creates it (qore#6520)
            attest_unclean_origin = qore_capture_call_reference_origin(this, qore_closure_code_program(this));
        } catch (...) {
            abortConstruction();
            throw;
        }
        // nothing below can fail (qore#8942)
        obj->tRef();
        runs_foreign = qore_closure_note_execution_program(this, obj->getProgram());
        finishConstruction();
    }

    DLLLOCAL ~QoreObjectClosureNode() {
        assert(!obj);
    }

    DLLLOCAL virtual QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
            ExceptionSink* xsink) const override;
    DLLLOCAL QoreValue dispatchStep(const QoreListNode* args, const name_vec_t* arg_names,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreValue execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const override;

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return obj->getProgram();
    }

    //! The captured values, and the object that the closure is bound to (qore#7745)
    DLLLOCAL int getCapturedValuesForCheck(std::vector<QoreValue>& values,
            QoreCapturedReferenceMode refs = QoreCapturedReferenceMode::Fail,
            const ClosureVarValue** busy = nullptr, bool with_bound_object = true) const override;

    DLLLOCAL const QoreObject* getBoundObjectForCheck() const override {
        return obj;
    }

    DLLLOCAL virtual QoreObject* refSelfForBackground(ExceptionSink* xsink) const override;

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override {
        str.sprintf("function closure (%slambda, in object of class '%s', %p)",
            closure->isLambda() ? "" : "non-", obj->getClassName(), this);
        return 0;
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override {
        del = true;
        QoreString* rv = new QoreString;
        getAsString(*rv, foff, xsink);
        return rv;
    }

    DLLLOCAL virtual const char* getTypeName() const override {
        return getStaticTypeName();
    }

    DLLLOCAL bool isLambda() const { return closure->isLambda(); }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return QoreObjectClosureNode::is_equal_hard(v, xsink);
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const override {
        return v == this;
    }

    DLLLOCAL virtual QoreObject* getObject() const override {
        return obj;
    }

protected:
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) override;

private:
    QoreObject* obj;

    QoreObjectClosureNode(const QoreObjectClosureNode&) = delete;
    QoreObjectClosureNode& operator=(const QoreObjectClosureNode&) = delete;
};

#endif
