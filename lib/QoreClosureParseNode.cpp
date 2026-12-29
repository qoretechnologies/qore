/*
    QoreClosureParseNode.cpp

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
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreAllocFailure.h"

#include <mutex>
#ifdef DEBUG
#include "qore/intern/ql_debug.h"

#include <future>
#include <memory>
#include <thread>
#endif

bool QoreClosureBase::createdByModuleInit(const QoreClosureParseNode* n) {
    // only while library module code is initialized
    if (!qore_module_init_library()) {
        return false;
    }
    // the Program that defines the closure's code
    const UserClosureFunction* f = n->getFunction();
    const AbstractQoreFunctionVariant* v = f ? f->first() : nullptr;
    const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
    return uvb && qore_module_init_closure_creation(uvb->pgm);
}

static LocalVar* qore_closure_vlist_self(const LVarSet* vlist) {
    if (!vlist) {
        return nullptr;
    }

    for (LocalVar* lv : *vlist) {
        if (lv && (lv->isSelf() || (lv->getName() && !strcmp(lv->getName(), "self")))) {
            return lv;
        }
    }
    return nullptr;
}

//! Returns the class of a closure function's class type, or nullptr
static const qore_class_private* qore_closure_method_class(const UserClosureFunction* uf) {
    const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(uf->getClassType());
    return qc ? qore_class_private::get(*qc) : nullptr;
}

//! creates an object closure if the code runs in an object context; the closure takes the captured variables of \a cvh
static QoreClosureBase* qore_closure_try_object_context(const QoreClosureParseNode* closure, LocalVar* self_lv,
        ClosureVarVecHolder& cvh) {
    QoreObject* o = nullptr;
    const qore_class_private* c_ctx = nullptr;
    runtime_get_object_and_class(o, c_ctx);
    if (o) {
        // a closure of a method runs in the class context of the method, as the method's code does, also when it is
        // created outside of it: the default value of the method's parameter is evaluated with the method's object
        // before the call enters the method's class, in the caller's class context (issue #5898)
        if (const qore_class_private* method_class = closure->getMethodClass()) {
            c_ctx = method_class;
        }
#ifdef DEBUG
        qore_dbg_closure_creation_fail_point();
#endif
        QoreClosureBase* rv = new QoreObjectClosureNode(o, c_ctx, closure, *cvh);
        cvh.release();
        return rv;
    }

    if (!self_lv) {
        return nullptr;
    }

    // a probe for an object context: a self variable that is not instantiated here means there is none
    ExceptionSink xsink;
    bool needs_deref = true;
    bool found;
    QoreValue self_val = self_lv->tryEval(needs_deref, &xsink, found);
    if (!found) {
        assert(!needs_deref && !xsink);
        return nullptr;
    }
    if (xsink) {
        xsink.clear();
        if (needs_deref) {
            self_val.discard(nullptr);
        }
        return nullptr;
    }
    if (self_val.getType() != NT_OBJECT) {
        if (needs_deref) {
            self_val.discard(nullptr);
        }
        return nullptr;
    }

    o = self_val.get<QoreObject>();
    const QoreClass* qc = o->getClass();
    c_ctx = qc ? qore_class_private::get(*qc) : nullptr;
    QoreClosureBase* rv;
    try {
#ifdef DEBUG
        qore_dbg_closure_creation_fail_point();
#endif
        rv = new QoreObjectClosureNode(o, c_ctx, closure, *cvh);
    } catch (...) {
        if (needs_deref) {
            self_val.discard(nullptr);
        }
        throw;
    }
    cvh.release();
    if (needs_deref) {
        self_val.discard(nullptr);
    }
    return rv;
}

QoreClosureParseNode::QoreClosureParseNode(const QoreProgramLocation* loc, UserClosureFunction* n_uf, bool n_lambda)
        : ParseNode(loc, NT_CLOSURE), uf(n_uf), lambda(n_lambda), in_method(false) {
    set_effect_as_root(false);
    // the text of an expression that has a closure is code that stays in the Program (qore#9790)
    if (QoreProgram* pgm = getProgram()) {
        qore_program_private* pp = qore_program_private::get(*pgm);
        if (pp->expression_mode) {
            pp->expression_closure = true;
        }
    }
}

QoreClosureParseNode::QoreClosureParseNode(const QoreProgramLocation* loc, UserClosureFunction* n_uf, bool n_lambda,
        bool n_in_method) : ParseNode(loc, NT_CLOSURE), uf(n_uf), lambda(n_lambda), in_method(n_in_method) {
    set_effect_as_root(false);
    if (in_method) {
        method_class = qore_closure_method_class(uf);
    }
}

QoreClosureParseNode::~QoreClosureParseNode() {
    // a closure whose initialization is deferred is removed from the code that the commit of the parse of its
    // Program initializes; an initialized one has removed itself (parseInitDeferred())
    if (is_deferred && deferred_pgm) {
        qore_program_private::get(*deferred_pgm)->removeDeferredCode(this);
    }
    delete uf;
}

QoreClosureBase* QoreClosureParseNode::evalClosure() const {
    // Capture only the variables referenced by this closure.  Capturing the whole cvstack retains
    // unrelated AOT-preinstantiated closure locals and can create uncollectable cycles.
    // held until the closure takes them: released if the closure cannot be created (qore#8942)
    ClosureVarVecHolder cvh(thread_get_closure_vars_for_vlist(getVList()));

    // Source-stripped AOT can reconstruct a method-local closure with lexical
    // self in its vlist even if the closure's in-method flag is unavailable.
    // Preserve object-closure semantics so delayed invocation (for example
    // Program::setThreadInit()) still sees the method receiver.
    if (LocalVar* self_lv = qore_closure_vlist_self(getVList())) {
        if (QoreClosureBase* rv = qore_closure_try_object_context(this, self_lv, cvh)) {
            return rv;
        }
    }

#ifdef DEBUG
    qore_dbg_closure_creation_fail_point();
#endif
    QoreClosureBase* rv = new QoreClosureNode(this, *cvh, static_class);
    cvh.release();
    return rv;
}

QoreClosureBase* QoreClosureParseNode::evalObjectClosure() const {
    // held until the closure takes them: released if the closure cannot be created (qore#8942)
    ClosureVarVecHolder cvh(thread_get_closure_vars_for_vlist(getVList()));
    if (QoreClosureBase* rv = qore_closure_try_object_context(this, qore_closure_vlist_self(getVList()), cvh)) {
        return rv;
    }

#ifdef DEBUG
    qore_dbg_closure_creation_fail_point();
#endif
    QoreClosureBase* rv = new QoreClosureNode(this, *cvh, static_class ? static_class : runtime_get_class());
    cvh.release();
    return rv;
}

QoreValue QoreClosureParseNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return in_method ? (AbstractQoreNode*)evalObjectClosure() : (AbstractQoreNode*)evalClosure();
}

int QoreClosureParseNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("parsed closure (%slambda, %p)", lambda ? "" : "non-", this);
    return 0;
}

QoreString* QoreClosureParseNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

int QoreClosureParseNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // a closure in an expression that may not use user code is recorded (qore#9207); it is still deferred below, so
    // that it is removed from the Program's deferred code when it is released with the refused expression
    parse_context.recordUserCode("creates a closure");
    // a constant expression (ex: the value of a switch case in a method) is evaluated without an object: its closures
    // are parsed as those of a static method, so that a use of the object in their code is a parse error
    const bool has_object = parse_context.oflag && !(parse_context.pflag & PF_CONST_EXPRESSION);
    if (!has_object) {
        // a closure parsed in a class without an object context runs in the class context of its class, as the code
        // of a static method does, also when it is created by a call's default value in the caller's context
        // (issue #5907); one parsed outside a class runs in no class context, also when it is created in one, as is a
        // closure in a namespace constant whose value is first evaluated for a class constant (issue #5961)
        static_class = parse_get_class_priv();
    } else {
        in_method = true;
        uf->setClassType(parse_context.oflag->getTypeInfo());
        method_class = qore_closure_method_class(uf);
    }
    if (parse_context.pflag & PF_CONST_METHOD) {
        uf->setConstMethodContext();
    }
    int err = 0;
    if (parse_context.pflag & PF_CONST_EXPRESSION) {
        qore_program_private::get(*parse_context.pgm)->deferCodeInitialization(this);
        deferred_pgm = parse_context.pgm;
        deferred_serial = qore_program_private::get(*deferred_pgm)->getDeferralSerial();
        is_deferred = true;

        parse_qc = parse_get_class_priv();
        parse_ns = parse_get_ns();
        if (parse_qc && parse_qc->hasTypeParams()) {
            if (auto* decl = DeclarationTypeParamScopeHelper::getSharedDeclaration(parse_qc->cls)) {
                deferred_shared_decl.reset(new SharedDeclaration{decl->getKind(), decl->getName()});
            }
        }
        //printd(5, "QoreClosureParseNode::parseInitImpl() this: %p set deferred\n", this);
        // the code and the default values of the closure can refer to constants, so their initialization is
        // deferred (#4903), but the types of its signature are resolved now: the closure has the code type of its
        // signature in the expression, as outside a constant expression, also behind an operator and as the value
        // of a constant (qore#6046); the generic closure type is left for a signature whose types cannot be resolved
        parse_context.typeInfo = runTimeClosureTypeInfo;
        if (uf->getUniqueSignature()) {
            UserSignature* sig = static_cast<UserSignature*>(uf->getUniqueSignature());
            // as for the deferred initialization: a constant can be initialized while generic code is parsed, whose
            // type parameters the closure does not name (qore#5733)
            UserSignatureTypeParamContextHelper type_param_context(nullptr);
            if (!sig->resolveTypes()) {
                parse_context.typeInfo = qore_get_complex_code_type_from_signature(sig);
            }
        }
    } else {
        // in generic code, the closure names its type parameters (see UserSignatureTypeParamContextHelper), or
        // those of its class, or those of the generic hashdecl whose member default it is in, which is evaluated
        // with the instantiation as the receiver (qore#6240, qore#6269)
        const typed_hash_decl_private* hd = parse_get_hashdecl_type_param_context();
        const bool in_generic_hashdecl = hd && hd->hasTypeParams();
        {
            const qore_class_private* qc = parse_get_class_priv();
            needs_type_context = parse_get_signature_type_param_context() || (qc && qc->hasTypeParams())
                || in_generic_hashdecl;
        }
        {
            // the closure runs when it is called: any number of times, including none, and after the code parsed after
            // it, so its code is a deferred scope whose assignments and deletions of the variables it captures may
            // have run after its creation (qore#5937)
            ParseDeferredScopeHelper deferred_scope;
            ParseLoopAssignedStateHelper loop_assigned_state;
            err = uf->parseInitClosure();
        }
        uf->parseCommit();
        if (uf->defaultsNeedObject()) {
            defaults_need_object = true;
        }
        // a call of the closure with an instantiation of the hashdecl as the receiver runs its IR specialized for it
        // (qore#6269)
        if (in_generic_hashdecl && uf->numVariants()) {
            UserVariantBase* uvb = uf->first()->getUserVariantBase();
            if (uvb) {
                uvb->setGenericHashDeclCode();
            }
        }

        // After parseCommit, the signature is available - create a typed callable type
        AbstractFunctionSignature* sig = uf->getUniqueSignature();
        if (sig) {
            parse_context.typeInfo = qore_get_complex_code_type_from_signature(sig);
        } else {
            parse_context.typeInfo = runTimeClosureTypeInfo;
        }
    }
    return err;
}

//! serializes the deferred initialization of closures (issue #6243)
/** A closure of a constant expression is initialized by the commit of the parse (qore_program_private::
    initDeferredCode()) or, if it runs before that, by exec(), possibly in another thread, which initializes it on
    demand; recursive, as the initialization of a closure can run another one that is deferred as well.
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::recursive_mutex> deferred_closure_init_lock_storage;
static std::recursive_mutex& deferred_closure_init_lock = deferred_closure_init_lock_storage.value;

//! how many times the current thread holds deferred_closure_init_lock
static constinit thread_local unsigned deferred_closure_init_depth = 0;

namespace {
//! Holds deferred_closure_init_lock and counts the hold, so that a child process created with fork() can restore it
class DeferredClosureInitLockHelper {
public:
    DeferredClosureInitLockHelper() {
        deferred_closure_init_lock.lock();
        ++deferred_closure_init_depth;
    }

    ~DeferredClosureInitLockHelper() {
        assert(deferred_closure_init_depth);
        --deferred_closure_init_depth;
        deferred_closure_init_lock.unlock();
    }

    DeferredClosureInitLockHelper(const DeferredClosureInitLockHelper&) = delete;
    DeferredClosureInitLockHelper& operator=(const DeferredClosureInitLockHelper&) = delete;
};

//! The fork handler of the lock, which is held while a closure is initialized, so fork() does not wait for it
/** In the child it is created again and held again as often as the forking thread held it.  A closure that another
    thread was initializing belongs to a Program that it was parsing, which cannot be used in the child (see
    design/fork-handlers.md, "What is not covered").
*/
class DeferredClosureInitForkHandler : public QoreForkHandler {
public:
    DeferredClosureInitForkHandler() : QoreForkHandler(QFLR_DEFERRED_CLOSURE_INIT, "deferred_closure_init") {
    }

    void prepare() noexcept override {
    }

    void parent() noexcept override {
    }

    void child() noexcept override {
        new (&deferred_closure_init_lock) std::recursive_mutex();
        for (unsigned i = 0; i < deferred_closure_init_depth; ++i) {
            deferred_closure_init_lock.lock();
        }
    }
};

QoreNeverDestroyed<DeferredClosureInitForkHandler> deferred_closure_init_fork_handler;
}

#ifdef DEBUG
// documented in ql_debug.h
int qore_dbg_ut_fork_deferred_closure_init() {
    // true if a thread other than the calling one can take the lock
    auto is_free = []() -> bool {
        bool got = false;
        std::thread t([&got]() {
            if (deferred_closure_init_lock.try_lock()) {
                got = true;
                deferred_closure_init_lock.unlock();
            }
        });
        t.join();
        return got;
    };
    int rc = 0;
    {
        // another thread initializes a closure
        std::promise<void> held;
        std::promise<void> release;
        std::thread holder([&held, &release]() {
            DeferredClosureInitLockHelper lg;
            held.set_value();
            release.get_future().wait();
        });
        held.get_future().wait();
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            fpipe.childExit(is_free() ? 0 : 1);
        }
        if (pid < 0 || fpipe.waitChild(pid)) {
            rc |= 1;
        }
        release.set_value();
        holder.join();
    }
    {
        // the forking thread initializes a closure that initializes another one
        std::unique_ptr<DeferredClosureInitLockHelper> outer(new DeferredClosureInitLockHelper);
        std::unique_ptr<DeferredClosureInitLockHelper> inner(new DeferredClosureInitLockHelper);
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            int crc = is_free() ? 1 : 0;
            inner.reset();
            if (is_free()) {
                crc |= 2;
            }
            outer.reset();
            if (!is_free()) {
                crc |= 4;
            }
            fpipe.childExit(crc);
        }
        int crc = pid > 0 ? fpipe.waitChild(pid) : -1;
        if (crc) {
            rc |= crc < 0 ? 0x80 : (crc << 1);
        }
    }
    return rc;
}
#endif

//! hides the local variables of the code being parsed, also the top-level ones, while a deferred closure is initialized
/** The commit of the parse initializes the closures of constant expressions when no local variable is in scope; one
    that is called before that is initialized while the code around it is parsed, and must see the same: the variables
    of that code, also its self, do not exist when the closure is called there.
*/
class DeferredClosureParseScope {
public:
    DLLLOCAL DeferredClosureParseScope() : vstack(update_get_vstack(nullptr)), global_vnode(get_global_vnode()),
            closure_parse_env(thread_get_closure_parse_env()) {
        save_global_vnode(nullptr);
        thread_set_closure_parse_env(nullptr);
    }

    DLLLOCAL ~DeferredClosureParseScope() {
        assert(!getVStack());
        thread_set_closure_parse_env(closure_parse_env);
        save_global_vnode(global_vnode);
        updateVStack(vstack);
    }

    DeferredClosureParseScope(const DeferredClosureParseScope&) = delete;
    DeferredClosureParseScope& operator=(const DeferredClosureParseScope&) = delete;

private:
    VNode* vstack;
    VNode* global_vnode;
    ClosureParseEnvironment* closure_parse_env;
};

int QoreClosureParseNode::parseInitDeferred() {
    // a deferred closure (of a constant expression) is initialized out of the code that it is in, which can be the
    // parse of a generic function: it names no type parameters (qore#5733)
    // Idempotent: a closure in a constant expression can have its deferred parse-init forced on demand by exec()
    // when the constant's value is evaluated during parse-commit (before initDeferredCode() flushes the deferred
    // set).  In that case this is called a second time from initDeferredCode(); do nothing the second time.
    if (!is_deferred.load(std::memory_order_acquire)) {
        return 0;
    }
    // the closure is initialized in the Program that it is parsed in, also if code of another Program calls it: names
    // are resolved there, and errors are reported there.  If that Program cannot be entered, the closure stays
    // deferred, and the next call tries again.  Entered before the lock is taken and left after it is released: the
    // release can complete a deletion of the Program.  The commit of the parse runs in the Program already.
    // deferred_pgm is read without the lock: it is only written by the parse, before is_deferred is set, and the
    // closure's variant, which lives as long as this node, keeps the Program allocated (the AOT code sets the Program
    // of a variant before it creates the node).  If the initialization of a closure initializes a deferred closure of
    // another Program, that Program is left with the lock held, so a deletion that this completes must not wait for a
    // thread that waits for the lock
    assert(deferred_pgm);
    const bool other_pgm = getProgram() != deferred_pgm;
    QoreForeignCodeProgramHold hold;
    if (other_pgm && hold.hold(deferred_pgm, nullptr, false)) {
        return DeferredInitNotEntered;
    }
    QoreProgramContextHelper pch(other_pgm ? deferred_pgm : nullptr);
    // another thread waits until the closure has been initialized; the thread initializing it does nothing if it
    // reaches it again while it is initialized
    DeferredClosureInitLockHelper lg;
    if (!is_deferred.load(std::memory_order_relaxed) || deferred_init_running) {
        return 0;
    }
    if (deferred_init_failed) {
        return -1;
    }
    assert(uf);
    qore_program_private* pp = qore_program_private::get(*deferred_pgm);
    // the closure is no longer initialized by the commit: it can be freed before it, which must not find it
    // (qore#9207)
    pp->removeDeferredCode(this);
    deferred_init_running = true;
    // the closure is initialized once, also if its initialization fails: it then stays deferred, so that each call of
    // it is refused (exec()), as the Program can keep it: the commit has added the code when it initializes closures
    struct DeferredInitDone {
        QoreClosureParseNode& n;
        int rc = -1;
        ~DeferredInitDone() {
            n.deferred_init_running = false;
            if (rc) {
                n.deferred_init_failed = true;
            } else {
                n.is_deferred.store(false, std::memory_order_release);
            }
        }
    } done{*this};
    // what a committed closure declares stays with it, also if a parse that the commit runs initializes it
    QoreDeferredCodeInitHelper code_init(pp, deferred_serial != pp->commit_serial);
    int rc;
    {
        const qore_class_private* old_qc;
        qore_ns_private* old_ns;
        thread_set_class_and_ns(parse_qc, parse_ns, old_qc, old_ns);
        DeclarationTypeParamScopeHelper type_param_scope(deferred_shared_decl ? parse_qc->cls : nullptr,
            deferred_shared_decl ? deferred_shared_decl->kind : nullptr,
            deferred_shared_decl ? deferred_shared_decl->name.c_str() : nullptr);
        // the closure is initialized after the code of the Program: the functional operators in it decide which operands
        // are statements of their own when it has been initialized (qore#6288)
        QoreElementScopeParseHelper element_scope_helper;
        DeferredClosureParseScope parse_scope;
        const QoreException* prev_tail = qore_parse_exception_tail();
        rc = uf->parseInitClosure();
        // any parse error in the code counts, also one that the return code does not report
        if (!rc && qore_parse_exception_tail() != prev_tail) {
            rc = -1;
        }
        if (uf->defaultsNeedObject()) {
            defaults_need_object = true;
        }
        thread_set_class_and_ns(old_qc, old_ns);
    }
    uf->parseCommit();
    done.rc = rc;
    //printd(5, "QoreClosureParseNode::parseInitDeferred() this: %p\n", this);
    return rc;
}

const char* QoreClosureParseNode::getTypeName() const {
    return getStaticTypeName();
}

QoreValue QoreClosureParseNode::exec(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
        QoreObject* self, const qore_class_private* class_ctx, ExceptionSink* xsink, bool tmp_args) const {
    if (is_deferred.load(std::memory_order_acquire)) {
        // only the thread that parses or commits the Program initializes it while it does (issue #6243)
        if (pgm && qore_program_private::get(*pgm)->checkDeferredClosureInit(xsink)) {
            return QoreValue();
        }
        // A closure inside a constant expression has its parse-init deferred (deferCodeInitialization() in
        // parseInitImpl()) so that recursive constant values are available when it is initialized (#4903).  The
        // deferred set is normally flushed by qore_program_private::initDeferredCode() at the end of parse-commit,
        // but a constant whose value is evaluated earlier in parse-commit can execute such a closure before that
        // flush, reaching this point while still deferred (a null uf->parseInit() result => crash in release, the
        // assertion below in debug).  Complete the deferred parse-init now so the closure is callable.  By this
        // phase every constant has already been parse-initialized, so forcing it here cannot reintroduce the
        // init-order cycle the deferral guards against; parseInitDeferred() is idempotent, so the later
        // initDeferredCode() pass is a no-op for this node.
        if (int rc = const_cast<QoreClosureParseNode*>(this)->parseInitDeferred()) {
            if (xsink) {
                xsink->raiseException(rc == DeferredInitNotEntered ? "PROGRAM-ERROR" : "CLOSURE-INITIALIZATION-ERROR",
                    "the closure used in this constant expression could not be initialized");
            }
            return QoreValue();
        }
    }
    assert(uf);
    return uf->evalClosure(closure_base, pgm, args, self, class_ctx, xsink, tmp_args);
}

QoreValue QoreClosureParseNode::execNamed(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, const name_vec_t& arg_names, QoreObject* self, const qore_class_private* class_ctx,
        ExceptionSink* xsink) const {
    // a deferred closure is initialized as for a call with positional arguments (see exec())
    if (is_deferred.load(std::memory_order_acquire) && pgm
            && qore_program_private::get(*pgm)->checkDeferredClosureInit(xsink)) {
        return QoreValue();
    }
    if (is_deferred.load(std::memory_order_acquire)) {
        // see exec()
        if (int rc = const_cast<QoreClosureParseNode*>(this)->parseInitDeferred()) {
            xsink->raiseException(rc == DeferredInitNotEntered ? "PROGRAM-ERROR" : "CLOSURE-INITIALIZATION-ERROR",
                "the closure used in this constant expression could not be initialized");
            return QoreValue();
        }
    }
    assert(uf);
    return uf->evalClosureNamed(closure_base, pgm, args, arg_names, self, class_ctx, xsink);
}

QoreValue QoreClosureParseNode::execStep(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, const name_vec_t* arg_names, QoreObject* self, const qore_class_private* class_ctx,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // a deferred closure is initialized as for any other call (see exec())
    if (is_deferred.load(std::memory_order_acquire)) {
        if (pgm && qore_program_private::get(*pgm)->checkDeferredClosureInit(xsink)) {
            return QoreValue();
        }
        if (const_cast<QoreClosureParseNode*>(this)->parseInitDeferred()) {
            xsink->raiseException("CLOSURE-INITIALIZATION-ERROR", "the closure used in this constant expression "
                "could not be initialized");
            return QoreValue();
        }
    }
    assert(uf);
    return uf->evalClosureStep(closure_base, pgm, args, arg_names, self, class_ctx, policy, xsink);
}

QoreClosureBase* QoreClosureParseNode::evalBackground(ExceptionSink* xsink) const {
    // Capture only the variables the closure uses, as evalClosure() does.  The closure holds a reference to each
    // ClosureVarValue, which is shared with the frame that started the thread, so both see each other's changes.
    // Capturing the thread's whole closure-variable stack instead kept every closure-bound variable of the frame
    // that started the thread, and of all its callers, alive until the thread ended.
    // held until the closure takes them: released if the closure cannot be created (qore#8942)
    ClosureVarVecHolder cvh(thread_get_closure_vars_for_vlist(getVList()));

    QoreClosureBase* rv;
    if (in_method) {
        QoreObject* o;
        const qore_class_private* c_ctx;
        runtime_get_object_and_class(o, c_ctx);
#ifdef DEBUG
        qore_dbg_closure_creation_fail_point();
#endif
        rv = new QoreObjectClosureNode(o, c_ctx, this, *cvh);
    } else {
#ifdef DEBUG
        qore_dbg_closure_creation_fail_point();
#endif
        rv = new QoreClosureNode(this, *cvh, static_class);
    }
    cvh.release();
    return rv;
}
