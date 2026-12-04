/* -*- indent-tabs-mode: nil -*- */
/*
    QoreJITIncludes.h

    Common includes for JIT/AOT compilation files — ensures all prerequisites
    are available for non-SCU builds.

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.
*/

#ifndef _QORE_INTERN_QOREJITINCLUDES_H
#define _QORE_INTERN_QOREJITINCLUDES_H

#include <qore/Qore.h>
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/OnBlockExitStatement.h"
#include "qore/intern/CaseNodeRegex.h"
#include "qore/intern/JITRuntime.h"

#include <bit>
#include <cstring>
#include <type_traits>

// NaN-boxing helpers shared between JITRuntime.cpp and QoreIRInterpreter.cpp
/* They convert with std::bit_cast and not std::memcpy: a C library whose headers fortify memcpy() (musl with
   fortify-headers, as on Alpine Linux, where GCC defines _FORTIFY_SOURCE by default) makes each memcpy() an inlined
   function that compares the addresses of its arguments, which keeps both values in memory; inlined more than a
   hundred times into the IR interpreter, that made the frame of QoreIRInterpreter::execute() 6016 bytes instead of
   3600 (issue #5852).  A bit cast between two values of the same size has nothing to check.
*/
static_assert(std::is_trivially_copyable_v<QoreValue>, "QoreValue must be trivially copyable for bit casts");
static_assert(sizeof(QoreValue) == sizeof(uint64_t), "QoreValue must have the size of its 64-bit representation");

static inline QoreValue fromBits(uint64_t bits) {
    return std::bit_cast<QoreValue>(bits);
}

static inline uint64_t toBits(const QoreValue& v) {
    return std::bit_cast<uint64_t>(v);
}

static inline uint64_t toBitsNB(const QoreValue& v) {
    return toBits(v);
}

// Forward declarations for JIT runtime functions used by QoreIRInterpreter
class QoreIRInstruction;
//! list.string.join (\a identity false) or list.string.join.identity-map for the IR interpreter: the join of
//! <list>::join(), or of join() if the instruction is a call of join(), which is found only for an exception (qore#7731)
DLLLOCAL uint64_t qore_rt_list_string_join_inst(const QoreIRInstruction* inst, bool identity, uint64_t separator_bits,
    uint64_t list_bits, ExceptionSink* xsink);
DLLLOCAL uint64_t dot_eval_fallback_with_args(QoreValue base, const char* method_name,
    uint64_t* args, int nargs, ExceptionSink* xsink,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr);
//! as dot_eval_fallback_with_args(), for a call that gives the references of its temporary arguments (\a arg_cleanups,
//! see IRGivenCallArgs), whose parameters take them over (issues #5882, #5958)
DLLLOCAL uint64_t dot_eval_fallback_with_args_consume(QoreValue base, const char* method_name,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr);
//! the pseudo-method call of the JIT runtime (qore_rt_dot_eval_pseudo_method_direct()) for a call that gives the
//! references of its temporary arguments (\a arg_cleanups), whose callee takes them over when the call is made by name
//! (issue #5958)
DLLLOCAL uint64_t qore_rt_dot_eval_pseudo_method_direct_given(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args, uint64_t** arg_cleanups,
    int nargs, ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    std::atomic<QoreAOTMethodDispatchCache*>* site = nullptr);
//! makes the call of a pseudo-method call site of the IR interpreter or of native code on \a base by name, with the
//! site's dispatch cache \a site (qore#8160)
/** An object whose class has no method of the name, no member that can hold code of it and a pseudo-method of it
    gets the pseudo-method without the lookups of evalMethod() once the site has recorded its class (with the class
    context and the Programs of the call, valid until the method dispatch epoch changes); any other call is made as
    dot_eval_fallback_with_args() makes it.  \a arg_cleanups: the references of the temporary arguments that the call
    gives (see dot_eval_fallback_with_args_consume()), or nullptr
*/
//! returns true if \a name, the name of a call dispatched by name, is that of an <object> pseudo-method, whose calls
//! of an object use the site's cache (qore_rt_dot_eval_object_pseudo_site(), qore#8160); \a state caches the answer
//! for the site (0 not known yet, 1 yes, 2 no), so that the other calls by name cost one load and a branch; out of
//! line, so that the lookup of the first call does not make the callers save registers and check the stack protector
//! on every call
DLLLOCAL QORE_INTERN_NOINLINE bool qore_rt_resolve_object_pseudo_name_site(std::atomic<int8_t>& state,
    const char* name);
static inline bool qore_rt_object_pseudo_name_site(std::atomic<int8_t>& state, const char* name) {
    int8_t v = state.load(std::memory_order_relaxed);
    if (!v) [[unlikely]] {
        return qore_rt_resolve_object_pseudo_name_site(state, name);
    }
    return v == 1;
}
DLLLOCAL uint64_t qore_rt_dot_eval_object_pseudo_site(std::atomic<QoreAOTMethodDispatchCache*>& site,
    QoreValue base, const char* method_name, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation);
//! makes the call by name of a pseudo-method call site of the IR interpreter that gives no arguments: an object's call
//! with the site's dispatch cache \a site, as qore_rt_dot_eval_object_pseudo_site() makes it, any other as
//! dot_eval_fallback_with_args() makes it (qore#8160)
/** @param name_state the gate of a call by name whose method is not known (see qore_rt_object_pseudo_name_site()):
    the cache is used only for the name of an <object> pseudo-method; nullptr for the call of a pseudo-method

    The call sites are inlined into the loop of the IR interpreter (QoreIRInterpreter::execute()), whose frame is on
    the stack at each level of a recursion of interpreted code: this one call with the arguments of the call by name
    that the sites made before keeps the test of the object, the name's gate and the cache out of it (with them, the
    frame was 16 bytes larger; see tools/stack-usage-budgets.txt and qore/stack/recursion-frame-budget.qtest)
*/
DLLLOCAL uint64_t qore_rt_ir_dot_eval_by_name(QoreValue base, const char* method_name, uint64_t* args, int nargs,
    ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    std::atomic<QoreAOTMethodDispatchCache*>& site, std::atomic<int8_t>* name_state);
//! calls the method \a method_name of \a object, found by name, with \a args, whose values a call gave, so that the
//! method's parameters take them over (qore_class_private::evalMethodGivenArgs(), issue #5958)
/** This, qore_rt_dot_eval_pseudo_method_direct_given() and dot_eval_fallback_with_args_consume() are compiled in
    JITRuntimeTakeOver.cpp, outside the single compilation unit of libqore, so that the code of the other calls does
    not change
*/
DLLLOCAL uint64_t qore_rt_eval_method_given_args(const qore_class_private* object_class, QoreObject* object,
    const char* method_name, QoreListNode* args, const qore_class_private* class_ctx, ExceptionSink* xsink);

#endif
