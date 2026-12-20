/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePseudoNoArgsCalls.cpp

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

// The calls of the builtin pseudo-methods without arguments that need no CodeEvaluationHelper (qore#7936, see
// design/pseudo-method-no-arg-calls.md).  Compiled in a unit of its own, outside the single compilation unit, as
// QoreAOTStringRuntime.cpp is: in that unit, the code below would change how the compiler inlines the call helpers
// that it shares with the other calls (CodeContextHelper, the stack location updates), and so the code of those calls.

#include <qore/Qore.h>

#include "qore/intern/QoreBuiltinCallFrame.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QorePseudoMethods.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"

#include <atomic>

//! the number of the calls made by NormalMethodFunction::evalPseudoMethodNoArgs() (dbg_pseudo_no_args_calls())
static std::atomic<int64> qore_dbg_pseudo_no_args_call_count{0};

thread_local constinit bool qore_dbg_pseudo_no_args_ordinary = false;
#endif

bool NormalMethodFunction::initPseudoNoArgsCall() {
    if (pseudo_no_args_variant) {
        return true;
    }
    assert(qc);
    // a call without arguments selects the first variant of the method's own list that has no parameters: the match
    // of such a variant is perfect (qore_match_default_call()), the only one that is, and the run-time search takes the
    // first perfect match in the first function of the inheritance list (QoreFunction::runtimeFindVariantImpl()); the
    // variants of the ancestors are not reached
    const AbstractQoreFunctionVariant* v = nullptr;
    for (const AbstractQoreFunctionVariant* i : vlist) {
        if (!i->getSignature()->numParams()) {
            v = i;
            break;
        }
    }
    if (!v || v->isUser()) {
        return false;
    }
    // none of the filters of the variant search or of the call applies to it: no flag that removes a variant from the
    // search or makes it conditional, no extra arguments, not deprecated (which has no effect at run time, but keeps
    // the calls of such a variant on the path that the others take), no functional domain (the domain check of the search and
    // check_sandbox_uncontrolled_api()), no type parameters, public access and no abstract variant
    if (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP | QCF_NO_PARTIAL_ARGS | QCF_CONDITIONAL_ACCESS
            | QCF_USES_EXTRA_ARGS | QCF_DEPRECATED)) {
        return false;
    }
    if (v->getFunctionality()) {
        return false;
    }
    const AbstractFunctionSignature* sig = v->getSignature();
    if (sig->declaresTypeParameters() || sig->needsTypeParameterSubstitution()) {
        return false;
    }
    const MethodVariantBase* mv = static_cast<const MethodVariantBase*>(v);
    if (mv->isAbstract() || mv->getAccess() != Public) {
        return false;
    }
    const BuiltinNormalMethodVariantBase* bv = dynamic_cast<const BuiltinNormalMethodVariantBase*>(v);
    if (!bv) {
        return false;
    }
    // the frame's name, as CodeEvaluationCallName::build() makes it
    pseudo_no_args_call_name = qc->getName();
    pseudo_no_args_call_name += "::";
    pseudo_no_args_call_name += getName();
    pseudo_no_args_variant = bv;
    return true;
}

QoreValue NormalMethodFunction::evalPseudoMethodNoArgs(RuntimeConfig& rc, const QoreValue n,
        q_rt_flags_t native_flags, ExceptionSink* xsink) const {
    assert(pseudo_no_args_variant);
#ifdef DEBUG
    // the variant is the one of a call without arguments in any case; no arguments are checked against it
    qore_dbg_runtime_chosen_variant = false;
    qore_dbg_pseudo_no_args_call_count.fetch_add(1, std::memory_order_relaxed);
#endif
    QoreBuiltinCallFrame frame(rc, pseudo_no_args_call_name, *pseudo_no_args_variant, nullptr, xsink, native_flags);
    if (!frame.ready()) {
        return QoreValue();
    }
    return pseudo_no_args_variant->evalPseudoMethodIntern(n, nullptr, rc, xsink);
}

unsigned qore_pseudo_init_no_args_calls(QoreClass& qc) {
    unsigned rc = 0;
    for (auto& i : qore_class_private::get(qc)->hm) {
        if (NMETHF(qore_method_private::get(*i.second)->func)->initPseudoNoArgsCall()) {
            ++rc;
        }
    }
    return rc;
}

#ifdef DEBUG
int64 qore_dbg_pseudo_no_args_calls() {
    return qore_dbg_pseudo_no_args_call_count.load(std::memory_order_relaxed);
}

static QoreValue qore_dbg_pseudo_no_args_test_method(QoreObject* self, AbstractPrivateData* private_data,
        const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return QoreValue();
}

QoreHashNode* qore_dbg_pseudo_no_args_eligibility() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), nullptr);
    // the method name -> whether initPseudoNoArgsCall() marks it, of a builtin class made for the check
    auto check = [&rv](QoreClass& qc) {
        for (auto& i : qore_class_private::get(qc)->hm) {
            NormalMethodFunction* nmf = NMETHF(qore_method_private::get(*i.second)->func);
            bool marked = nmf->initPseudoNoArgsCall();
            rv->setKeyValue(i.first.c_str(), marked, nullptr);
            if (!marked || i.first != "overloaded") {
                continue;
            }
            // a call without arguments with a variant given takes the path only with the marked variant
            ExceptionSink xsink;
            RuntimeConfig& rc = rc_get_current_ref();
            QoreFunctionIterator fi(*nmf);
            while (fi.next()) {
                const AbstractQoreFunctionVariant* v = fi.getVariant();
                int64 calls = qore_dbg_pseudo_no_args_calls();
                ValueHolder val(nmf->evalPseudoMethod(&xsink, rc, v, QoreValue(), nullptr), &xsink);
                std::string key = "overloaded_";
                key += v->getSignature()->numParams() ? "other" : "marked";
                key += "_variant_fast";
                rv->setKeyValue(key.c_str(), qore_dbg_pseudo_no_args_calls() != calls, nullptr);
            }
            xsink.clear();
        }
        qore_class_private::derefClass(qc, true, false, true);
    };
    q_method_t f = qore_dbg_pseudo_no_args_test_method;
    // the classes are made only for the check and are never added to a namespace, so their methods are not builtins
    // that a Program can call (debug-builtin-guards.qtest derives the debug-only builtins from add...Method() calls)
    QoreClass* qc;
    auto def = [&qc, f](const char* name, ClassAccess access, int64 flags, int64 domain, unsigned num_params = 0,
            QoreSimpleValue arg = QoreSimpleValue()) {
        if (num_params) {
            qc->addConstMethod(name, f, access, flags, domain, bigIntTypeInfo, 1, bigIntTypeInfo, arg, "n");
        } else {
            qc->addConstMethod(name, f, access, flags, domain, bigIntTypeInfo);
        }
    };
    qc = new QoreClass("<dbgpseudo>", "::Qore::<dbgpseudo>");
    def("plain", Public, QCF_CONSTANT, QDOM_DEFAULT);
    def("domain", Public, QCF_CONSTANT, QDOM_FILESYSTEM);
    def("deprecated", Public, QCF_DEPRECATED, QDOM_DEFAULT);
    def("extra", Public, QCF_USES_EXTRA_ARGS, QDOM_DEFAULT);
    def("noop", Public, QCF_RUNTIME_NOOP, QDOM_DEFAULT);
    def("conditional", Public, QCF_CONDITIONAL_ACCESS, QDOM_DEFAULT);
    def("private", Private, QCF_CONSTANT, QDOM_DEFAULT);
    def("args", Public, QCF_CONSTANT, QDOM_DEFAULT, 1, QORE_PARAM_NO_ARG);
    // a variant whose parameter has a default: a call without arguments selects the variant without parameters
    def("overloaded", Public, QCF_CONSTANT, QDOM_DEFAULT, 1, QoreSimpleValue((int64)1));
    def("overloaded", Public, QCF_CONSTANT, QDOM_DEFAULT);
    check(*qc);
    // the domain of the class is the domain of its variants too
    qc = new QoreClass("<dbgpseudodom>", "::Qore::<dbgpseudodom>", QDOM_FILESYSTEM);
    def("class_domain", Public, QCF_CONSTANT, QDOM_DEFAULT);
    check(*qc);
    return rv.release();
}

namespace {
//! makes the calls of the thread take the ordinary path for its lifetime
class QoreDbgPseudoNoArgsOrdinaryHelper {
public:
    explicit QoreDbgPseudoNoArgsOrdinaryHelper(bool ordinary) : old(qore_dbg_pseudo_no_args_ordinary) {
        qore_dbg_pseudo_no_args_ordinary = ordinary;
    }

    QoreDbgPseudoNoArgsOrdinaryHelper(const QoreDbgPseudoNoArgsOrdinaryHelper&) = delete;
    QoreDbgPseudoNoArgsOrdinaryHelper& operator=(const QoreDbgPseudoNoArgsOrdinaryHelper&) = delete;

    ~QoreDbgPseudoNoArgsOrdinaryHelper() {
        qore_dbg_pseudo_no_args_ordinary = old;
    }

private:
    bool old;
};

//! sets a call site for the next call for its lifetime and restores the previous one at its end
class QoreDbgRuntimeCallSiteHelper {
public:
    explicit QoreDbgRuntimeCallSiteHelper(const QoreProgramLocation* call_site) {
        td = set_runtime_call_site(call_site, prev_site);
    }

    QoreDbgRuntimeCallSiteHelper(const QoreDbgRuntimeCallSiteHelper&) = delete;
    QoreDbgRuntimeCallSiteHelper& operator=(const QoreDbgRuntimeCallSiteHelper&) = delete;

    ~QoreDbgRuntimeCallSiteHelper() {
        restore_runtime_call_site(td, prev_site);
    }

private:
    void* td;
    const QoreProgramLocation* prev_site;
};

//! records a frame of the thread as the current foreign call reference frame for its lifetime if \a enter, so that a
//! call's restore of the frame that it found is told apart from a reset of the frame
class QoreDbgOuterForeignFrameHelper {
public:
    explicit QoreDbgOuterForeignFrameHelper(bool enter) : enter(enter) {
        if (enter) {
            const QoreStackLocation* frame = get_runtime_stack_location();
            assert(frame);
            old_frame = qore_enter_foreign_call_reference_frame(frame);
        }
    }

    QoreDbgOuterForeignFrameHelper(const QoreDbgOuterForeignFrameHelper&) = delete;
    QoreDbgOuterForeignFrameHelper& operator=(const QoreDbgOuterForeignFrameHelper&) = delete;

    ~QoreDbgOuterForeignFrameHelper() {
        if (enter) {
            qore_leave_foreign_call_reference_frame(old_frame);
        }
    }

private:
    bool enter;
    const QoreStackLocation* old_frame = nullptr;
};

#ifdef QORE_MANAGE_STACK
//! closes the stack of the thread for its lifetime if \a close
class QoreDbgClosedStackHelper {
public:
    explicit QoreDbgClosedStackHelper(bool close) : close(close) {
        if (close) {
            old_limit = qore_dbg_close_stack();
        }
    }

    QoreDbgClosedStackHelper(const QoreDbgClosedStackHelper&) = delete;
    QoreDbgClosedStackHelper& operator=(const QoreDbgClosedStackHelper&) = delete;

    ~QoreDbgClosedStackHelper() {
        if (close) {
            qore_dbg_restore_stack(old_limit);
        }
    }

private:
    bool close;
    size_t old_limit = 0;
};
#endif
}

QoreHashNode* qore_dbg_pseudo_no_args_handoffs(const QoreValue v, const char* method, bool ordinary,
        const char* state, const QoreProgram* caller, ExceptionSink* xsink) {
    // a call for a call reference that other code created, with the stack closed: the call is refused before it
    // records the frame
    bool foreign_closed_stack = !strcmp(state, "foreign-closed-stack");
#ifdef QORE_MANAGE_STACK
    bool close_stack = foreign_closed_stack || !strcmp(state, "closed-stack");
#endif
    bool pending_ex = !strcmp(state, "pending-exception");
    bool pending_entry = !strcmp(state, "pending-entry");
    bool foreign_call_ref = foreign_closed_stack || !strcmp(state, "foreign-call-ref");
    // an outer foreign call reference frame of its own, so that the call must restore that frame, not reset it
    QoreDbgOuterForeignFrameHelper outer_foreign_frame(foreign_call_ref);
    QoreDbgPseudoNoArgsOrdinaryHelper ordinary_helper(ordinary);
    RuntimeConfig& rc = rc_get_current_ref();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    int64 calls = qore_dbg_pseudo_no_args_calls();
    // the handoffs of the next call: a call site, the mark of a call reference's call, and the Program of a
    // callback's caller, each of its own, so that a handoff that the call did not take is told apart
    const QoreProgramLocation* runtime_loc = get_runtime_location();
    QoreProgramLocation outer_site(runtime_loc ? *runtime_loc : QoreProgramLocation());
    QoreProgramLocation call_site(runtime_loc ? *runtime_loc : QoreProgramLocation());
    QoreParseOptions creator_po = runtime_get_parse_options();
    QoreCallRefCreatorOptions creator;
    creator.po = creator_po;
    creator.class_po = creator_po;
    const QoreStackLocation* old_foreign_frame = qore_dbg_foreign_call_reference_frame();
    int64 foreign_frames = qore_dbg_foreign_call_reference_frames();
    ValueHolder result(xsink);
    ExceptionSink call_xsink;
    {
        // sentinel outer call site so the test can directly verify that call_site_helper restores the previous call
        // site on every exit from the inner block (including a refused Program entry)
        QoreDbgRuntimeCallSiteHelper outer_site_helper(&outer_site);
        {
            QoreCallbackCallerHelper callback_caller(caller);
            QoreCallReferenceCallHelper call_ref(rc, nullptr, &creator, true);
            if (foreign_call_ref) {
                // a call that library code makes for a call reference that other code created (qore#9172)
                RuntimeConfigCallRefAccess::impl(rc).call_ref_foreign = true;
            }
            // restored however the block is left; the handoff bookkeeping at the end of the block runs while the stack
            // limit is still closed, which is safe because none of those calls are stack-checked
            QoreDbgRuntimeCallSiteHelper call_site_helper(&call_site);
#ifdef QORE_MANAGE_STACK
            QoreDbgClosedStackHelper closed_stack(close_stack);
#endif
            // an exception raised before the call: the ordinary call returns without running the builtin
            if (pending_ex) {
                call_xsink.raiseException("DBG-PENDING-EXCEPTION", "raised before the call");
            }
            // a Program entry of a dynamic method lookup that is pending for the call: the ordinary call releases it
            QoreProgramLookupEntry entry(&call_xsink);
            bool call = true;
            if (pending_entry) {
                // a Program that refuses the entry: no call is made, and its error is returned as the call's
                if (entry.enter(const_cast<QoreProgram*>(caller))) {
                    call = false;
                } else {
                    entry.activate();
                    assert(qore_has_pending_program_entry());
                }
            }
            if (call) {
                result = pseudo_classes_eval(v, method, nullptr, &call_xsink);
                if (pending_entry) {
                    rv->setKeyValue("entry_pending", qore_has_pending_program_entry(), xsink);
                    entry.release();
                }
            }
            // each handoff that the call did not take is still pending
            rv->setKeyValue("call_site", take_runtime_call_location() != &call_site, xsink);
            rv->setKeyValue("call_ref", !rc_take_call_reference_call(rc, nullptr), xsink);
            QoreCallerCode code;
            runtime_take_call_caller_parse_options(code);
            rv->setKeyValue("callback_caller", code.pgm != caller, xsink);
        }
        rv->setKeyValue("call_site_restored", take_runtime_call_location() == &outer_site, xsink);
    }
    rv->setKeyValue("fast", qore_dbg_pseudo_no_args_calls() != calls, xsink);
    rv->setKeyValue("foreign_frame", qore_dbg_foreign_call_reference_frames() != foreign_frames, xsink);
    rv->setKeyValue("foreign_frame_restored", qore_dbg_foreign_call_reference_frame() == old_foreign_frame, xsink);
    if (call_xsink) {
        QoreValue err = call_xsink.getExceptionErr();
        rv->setKeyValue("err", err.refSelf(), xsink);
        call_xsink.clear();
    }
    rv->setKeyValue("value", result.release(), xsink);
    return rv.release();
}
#endif
