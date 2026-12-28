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
struct QoreMethodDispatchEntry;
//! as dot_eval_fallback_with_args() for object \a self, with method \a method that the interpreter's inline call
//! resolution found by the name \a method_name with \a entry, whose Program entry the call adopts (qore#8395)
/** For a call that cannot be made inline after its lookup, which would otherwise look the method up, and enter its
    Program, a second time. A null \a method completes a miss (qore#10162). The call releases \a entry before the
    arguments if it does not adopt it.
*/
DLLLOCAL uint64_t dot_eval_resolved_method_with_args(QoreObject* self, const char* method_name,
    const QoreMethod* method, const QoreMethod* pseudo, QoreMethodDispatchEntry& entry,
    const qore_class_private* class_ctx, uint64_t* args,
    int nargs, ExceptionSink* xsink);
//! as dot_eval_resolved_method_with_args(), for a call that gives the references of its temporary arguments, as
//! dot_eval_fallback_with_args_consume() (compiled in JITRuntimeTakeOver.cpp)
DLLLOCAL uint64_t dot_eval_resolved_method_with_args_consume(QoreObject* self, const char* method_name,
    const QoreMethod* method, const QoreMethod* pseudo, QoreMethodDispatchEntry& entry,
    const qore_class_private* class_ctx, uint64_t* args,
    uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);
//! the pseudo-method call of the JIT runtime (qore_rt_dot_eval_pseudo_method_direct()) for a call that gives the
//! references of its temporary arguments (\a arg_cleanups), whose callee takes them over when the call is made by name
//! (issue #5958)
DLLLOCAL uint64_t qore_rt_dot_eval_pseudo_method_direct_given(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args, uint64_t** arg_cleanups,
    int nargs, ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    std::atomic<QoreAOTMethodDispatchCache*>* site = nullptr);
//! makes the call of a pseudo-method call site, or of a call site by name, of the IR interpreter or of native code
//! on \a base by name, with the site's dispatch cache \a site (qore#8160, qore#8163)
/** Once the site has recorded the class of an object (with the class context and the Programs of the call, valid
    until the method dispatch epoch changes), the call gets without the lookup of evalMethod() the method that the
    lookup found (qore#8162) or, for a class with no method of the name, no member that can hold code of it and a
    pseudo-method of it, the pseudo-method; any other call of an object (a member that holds code, methodGate(), an
    error) is recorded as made by name and made as evalMethod() makes it, with one lookup.  A site whose cache holds
    entries for as many classes as it can (a megamorphic site) makes the calls of the other classes as evalMethod()
    makes them, without a lookup of its own.  Any value other than an object is called as
    dot_eval_fallback_with_args() calls it.  \a arg_cleanups: the references of the temporary arguments that the call
    gives (see dot_eval_fallback_with_args_consume()), or nullptr
*/
DLLLOCAL uint64_t qore_rt_dot_eval_object_pseudo_site(std::atomic<QoreAOTMethodDispatchCache*>& site,
    QoreValue base, const char* method_name, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation);
//! records in the dispatch cache \a site of a call site by name the method \a method that a lookup of \a method_name
//! for the object \a o found, as qore_rt_dot_eval_object_pseudo_site() records the method that its own lookup finds
/** For a lookup that the IR interpreter's call site makes itself: one whose call it then makes without the site's
    cache (the resolved call of an inline call site that cannot run the method inline, qore#8395), after which the
    next calls of the class, by the IR interpreter or by the native code compiled for the function, call the method
    without the lookup (qore#8163), and one whose method the site then runs inline, whose calls the native code of
    the function makes without the lookup once the function tiers up (qore#8534; see
    qore_rt_ir_dot_eval_object_site()).  \a dispatch_epoch is the method dispatch epoch read before the lookup: if it has changed
    since, nothing is recorded.  A call that the site makes without its cache (copy(), a deleted object, an object of
    another Program that the call must enter) is not recorded. A null \a method records a stable pseudo-method
    or a call by name. Returns the stable pseudo-method if one was selected, otherwise nullptr.
*/
DLLLOCAL const QoreMethod* qore_rt_object_pseudo_site_record_found(std::atomic<QoreAOTMethodDispatchCache*>& site, QoreObject* o,
    const char* method_name, const QoreMethod* method, uint64_t dispatch_epoch);
//! makes the call by name of a call site of the IR interpreter that gives no arguments: an object's call with the
//! site's dispatch cache \a site, as qore_rt_dot_eval_object_pseudo_site() makes it, any other as
//! dot_eval_fallback_with_args() makes it (qore#8160, qore#8163)
/** The call sites are inlined into the loop of the IR interpreter (QoreIRInterpreter::execute()), whose frame is on
    the stack at each level of a recursion of interpreted code: this one call with the arguments of the call by name
    that the sites made before keeps the test of the object and the cache out of it (with them, the
    frame was 16 bytes larger; see tools/stack-usage-budgets.txt and qore/stack/recursion-frame-budget.qtest)
*/
DLLLOCAL uint64_t qore_rt_ir_dot_eval_by_name(QoreValue base, const char* method_name, uint64_t* args, int nargs,
    ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    const QoreIRInstruction& inst);
//! makes the call by name of the call site of the IR instruction \a inst (a DotEvalMethodDirect or an
//! InvokeDotEvalMethodDirect instruction) for the object \a base with the site's dispatch cache, as
//! qore_rt_dot_eval_object_pseudo_site() makes it (qore#8534)
/** The entry that the site records for the class whose calls it runs inline (see
    qore_rt_object_pseudo_site_record_found()) makes room for another class in a full cache: the site does not read the
    cache for the calls that it runs inline, so that a megamorphic site of the IR interpreter holds one class more
    than its cache does; the entry is kept for the native code of the site's function, which reads it once the
    function tiers up, if no other class needs its slot first.  qore_rt_ir_dot_eval_by_name() makes its calls of
    objects in the same way.
*/
DLLLOCAL uint64_t qore_rt_ir_dot_eval_object_site(const QoreIRInstruction& inst, QoreValue base,
    const char* method_name, uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation);
//! calls the method \a method_name of \a object, found by name, with \a args, whose values a call gave, so that the
//! method's parameters take them over (qore_class_private::evalMethodGivenArgs(), issue #5958)
/** This, qore_rt_dot_eval_pseudo_method_direct_given() and dot_eval_fallback_with_args_consume() are compiled in
    JITRuntimeTakeOver.cpp, outside the single compilation unit of libqore, so that the code of the other calls does
    not change
*/
DLLLOCAL uint64_t qore_rt_eval_method_given_args(const qore_class_private* object_class, QoreObject* object,
    const char* method_name, QoreListNode* args, const qore_class_private* class_ctx, ExceptionSink* xsink);

#endif
