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

#ifndef _QORE_QORECLOSUREPARSENODE_H

#define _QORE_QORECLOSUREPARSENODE_H

#include "qore/intern/ParseNode.h"

#include <atomic>
#include <vector>

class LocalVar;
class ThreadSafeLocalVarRuntimeEnvironment;

class ClosureParseEnvironment {
private:
    LVarSet* vlist;
    VNode* high_water_mark;
    ClosureParseEnvironment* prev;
    class UserClosureFunction* owning_cf;   // pointer to the closure being parsed

public:
    DLLLOCAL ClosureParseEnvironment(LVarSet* n_vlist, class UserClosureFunction* cf = nullptr)
            : vlist(n_vlist), high_water_mark(getVStack()), owning_cf(cf) {
        prev = thread_get_closure_parse_env();
        // If we're nested inside another closure, mark the outer closure
        // as having nested closures for correct background capture.
        if (prev && prev->owning_cf) {
            prev->owning_cf->setHasNestedClosures();
        }
        thread_set_closure_parse_env(this);
    }

    DLLLOCAL ~ClosureParseEnvironment() {
        thread_set_closure_parse_env(prev);
    }

    DLLLOCAL VNode* getHighWaterMark() {
        return high_water_mark;
    }

    DLLLOCAL ClosureParseEnvironment* getPrev() {
        return prev;
    }

    DLLLOCAL void add(LocalVar* var) {
        // add var to the set
        vlist->add(var);
    }
};

class QoreClosureNode;
class QoreObjectClosureNode;
class qore_class_private;
class qore_ns_private;

class QoreClosureParseNode : public ParseNode, public DeferredCodeObject {
    friend class QoreClosureParseNodeBackground;
public:
    DLLLOCAL QoreClosureParseNode(const QoreProgramLocation* loc, UserClosureFunction* n_uf, bool n_lambda = false);

    //! AOT constructor: creates a closure parse node from pre-built function, whose class type is set
    DLLLOCAL QoreClosureParseNode(const QoreProgramLocation* loc, UserClosureFunction* n_uf,
            bool n_lambda, bool n_in_method);

    DLLLOCAL ~QoreClosureParseNode();

    //! returned by parseInitDeferred() if the Program of the closure could not be entered
    static constexpr int DeferredInitNotEntered = -2;

    //! Initializes a closure whose initialization is deferred
    /** @return 0 if the closure is initialized or this thread is initializing it, -1 if its initialization failed, now
        or before, DeferredInitNotEntered if its Program could not be entered; the next call tries again then
    */
    DLLLOCAL virtual int parseInitDeferred();

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual const char* getTypeName() const;
    DLLLOCAL static const char* getStaticTypeName() {
        return "function closure";
    }

    DLLLOCAL bool isLambda() const { return lambda; }

    DLLLOCAL bool isInMethod() const { return in_method; }

    //! returns true if the closure is in generic code: a function with type parameters, a method of a generic class
    //! or a member default of a generic hashdecl
    /** Only such a closure is created with the type arguments and the receiver type of the code that creates it
        (qore#5733, qore#6269)
    */
    DLLLOCAL bool needsTypeContext() const { return needs_type_context; }

    //! sets the flag of needsTypeContext() for a closure read from compiled code
    DLLLOCAL void setNeedsTypeContext(bool n) { needs_type_context = n; }

    //! Returns the class that a closure without an object context was parsed in, if any
    /** A closure in a static method or in its default values, or in a static member initializer, runs in the class
        context of its class, also when it is created by a call's default value in the caller's context (issue #5907),
        and one parsed outside a class runs in no class context (issue #5961)
    */
    DLLLOCAL const qore_class_private* getStaticClass() const { return static_class; }

    //! Sets the class that a closure without an object context runs in (from an AOT image)
    DLLLOCAL void setStaticClass(const qore_class_private* qc) { static_class = qc; }

    //! returns the class of the method that the closure is in, or nullptr
    DLLLOCAL const qore_class_private* getMethodClass() const { return method_class; }

    //! Marks a closure whose default values use its object: they use self or create a closure (issue #5931)
    DLLLOCAL void setDefaultsNeedObject() { defaults_need_object = true; }

    //! Returns true if the default values of the closure are evaluated with its object (issue #5931)
    DLLLOCAL bool defaultsNeedObject() const { return defaults_need_object; }

    //! calls the closure
    /** @param tmp_args true if \a args is a temporary list whose values the parameters can take over (see
        UserClosureFunction::evalClosure())
    */
    DLLLOCAL QoreValue exec(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
        QoreObject* self, const qore_class_private* class_ctx, ExceptionSink* xsink, bool tmp_args = false) const;

    //! calls the closure with arguments in source order with the names in \a arg_names, which are bound to the
    //! parameters of the closure by name (M4 phase 3)
    DLLLOCAL QoreValue execNamed(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
            const name_vec_t& arg_names, QoreObject* self, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const;

    //! calls the closure in two steps (qore#9731); see UserClosureFunction::evalClosureStep()
    DLLLOCAL QoreValue execStep(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
            const name_vec_t* arg_names, QoreObject* self, const qore_class_private* class_ctx,
            LexicalSemanticPolicy policy, ExceptionSink* xsink) const;

    DLLLOCAL QoreClosureBase* evalBackground(ExceptionSink* xsink) const;

    DLLLOCAL const LVarSet* getVList() const {
        return uf->getVList();
    }

    // returns true if at least one variable in the set of closure-bound local variables could contain an object or a closure (also through a container)
    DLLLOCAL bool needsScan() const {
        return uf->needsScan();
    }

    DLLLOCAL UserClosureFunction* getFunction() const {
        return uf;
    }

    DLLLOCAL QoreClosureParseNode* refSelf() const {
        ref();
        return const_cast<QoreClosureParseNode*>(this);
    }

private:
    UserClosureFunction* uf;
    //! the class of the method that the closure is in, whose class context the closure runs in (issue #5898)
    const qore_class_private* method_class = nullptr;
    //! the class that a closure without an object context was parsed in (see getStaticClass())
    const qore_class_private* static_class = nullptr;
    qore_class_private* parse_qc = nullptr;
    qore_ns_private* parse_ns = nullptr;
    //! the Program whose commit initializes the closure if it is deferred (see parseInitDeferred())
    QoreProgram* deferred_pgm = nullptr;
    //! tells if the closure is committed when it is initialized (see qore_program_private::getDeferralSerial())
    uint64_t deferred_serial = 0;
    // A deferred body must resolve types in the same shared declaration as its signature.
    struct SharedDeclaration {
        const char* kind;
        std::string name;
    };
    std::unique_ptr<SharedDeclaration> deferred_shared_decl;
    //! true while the parse initialization of the closure is deferred (see parseInitDeferred())
    /** Read without a lock by exec(), execNamed() and execStep(), which can run in other threads than the commit that
        initializes the closure (issue #6243); cleared (release) once the initialization has finished.
    */
    std::atomic<bool> is_deferred{false};
    //! true while parseInitDeferred() initializes the closure; read and written with the lock of the deferred
    //! initialization held
    bool deferred_init_running = false;
    //! true if the deferred initialization failed: is_deferred stays set, so that no call runs the closure's code
    /** Read and written with the lock of the deferred initialization held */
    bool deferred_init_failed = false;
    bool lambda, in_method,
        //! true if the closure is in generic code, whose type arguments it is created with (qore#5733)
        needs_type_context = false,
        //! the default values of the closure use its object (see setDefaultsNeedObject())
        defaults_need_object = false;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);
    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return runTimeClosureTypeInfo;
    }

    DLLLOCAL QoreClosureBase* evalClosure() const;
    DLLLOCAL QoreClosureBase* evalObjectClosure() const;
};

//! Returns the node as a QoreClosureParseNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const QoreClosureParseNode*>(), from the node type: QoreClosureParseNode has no
    subclasses, and only its constructors give NT_CLOSURE.  A dynamic_cast searches the class hierarchy with string
    comparisons of the type names, which costs about 47 instructions on every closure that AOT code creates.
*/
DLLLOCAL inline const QoreClosureParseNode* qore_get_closure_parse_node(const AbstractQoreNode* n) {
    const QoreClosureParseNode* rv = (n && n->getType() == NT_CLOSURE)
        ? static_cast<const QoreClosureParseNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const QoreClosureParseNode*>(n));
    return rv;
}

#endif
