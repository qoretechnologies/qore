/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreBuiltinCallFrame.h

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

#ifndef _QORE_INTERN_QOREBUILTINCALLFRAME_H
#define _QORE_INTERN_QOREBUILTINCALLFRAME_H

#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif

#include <string>


//! The frame of a builtin call made without an argument list and without CodeEvaluationHelper
/** It does what CodeEvaluationHelper does for a call of a builtin variant that is known before the call and that has
    no receiver object, no type parameters and no defaults to evaluate, in the same order: it takes the pending call
    site and the call reference's mark, checks the stack, takes the caller's parse options, enters the call's Program
    (\a pgm_ctx: the Program of a function call, nullptr for a pseudo-method), switches the runtime parse options to
    the Program's, sets the return type and the variant's runtime flags (with \a native_flags, the native semantic
    policy of a lexical call), and pushes the builtin's stack location, which an exception records; the destructor
    restores all of it in the reverse order.  In a debug build it checks a QCF_NO_DOMAIN_THROW claim as
    ~CodeEvaluationHelper() does.

    Used by the AOT calls of the canonical <string>::split() and trim() builtins (QoreAOTStringRuntime.cpp) and by the
    calls of the builtin pseudo-methods without arguments (QorePseudoNoArgsCalls.cpp, qore#7936); see
    design/pseudo-method-no-arg-calls.md for the effects of CodeEvaluationHelper that it leaves out.

    A call of a function enters its Program only if it is the thread's current Program: the AOT helpers take the
    ordinary path otherwise, as for a module call, which needs the runtime parse options override of the crossing.
*/
class QoreBuiltinCallFrame final : public QoreInternalStackLocation {
public:
    QoreBuiltinCallFrame(RuntimeConfig& rc, const std::string& call_name,
            const AbstractQoreFunctionVariant& variant, QoreProgram* pgm_ctx, ExceptionSink* xsink,
            q_rt_flags_t native_flags = 0)
            : rc(rc), call_name(call_name), loc(take_runtime_call_location())
#ifdef DEBUG
            , xsink(xsink)
#endif
            {
        // Qore code must never be started on an async I/O thread answering a fast route
        QORE_ASSERT_NOT_IN_FAST_ROUTE();
        assert(&rc == &rc_get_tls_ref());
        assert(!variant.isUser());
        assert(!variant.getFunctionality());
        // the mark of a call through a call reference is for the call that it makes, not for this one; a call that
        // library code makes for a call reference that other code created is recorded below as the
        // CodeEvaluationHelper records it (qore#9135, qore#9172)
        rc_take_call_reference_call(rc, nullptr, &call_ref_foreign);
#ifdef QORE_MANAGE_STACK
        if (check_stack(xsink)) {
            return;
        }
#endif
        // the first call made in the scope of a QoreCallbackCallerHelper is made on behalf of its Program, also when
        // it is a builtin call
        QoreCallerCode caller_code;
        runtime_take_call_caller_parse_options(caller_code);

        QoreProgram* frame_pgm = nullptr;
        if (pgm_ctx) {
            assert(pgm_ctx == ::getProgram());
            frame_pgm = qore_get_call_program_context();
            ptcch.set(xsink, pgm_ctx, true);
            if (*xsink) {
                return;
            }
            QoreParseOptions pgm_po = qore_program_private::getParseOptions(*pgm_ctx);
            if (pgm_ctx != frame_pgm || runtime_get_parse_options() != pgm_po) {
                old_rc_po = rc.getParseOptions();
                rc.setParseOptions(pgm_po);
                swap_runtime_parse_options(pgm_po, old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
                restore_runtime_ctx = true;
            }
        }

#ifdef DEBUG
        // the call is made from here on, as in CodeEvaluationHelper::initImpl()
        dbg_variant = &variant;
        dbg_no_exception_on_entry = !*xsink;
#endif
        // the signature's return type, as CodeEvaluationHelper::prepareCallArgumentsImpl() gives it
        old_return_type = saveReturnTypeInfo(variant.getSignature()->getReturnTypeInfo());
        restore_return_type = true;
        old_rtflags = QoreRuntimeFlags::get(rc);
        QoreRuntimeFlags::set(rc, static_cast<q_rt_flags_t>(variant.getFlags()) | native_flags);
        restore_rtflags = true;
        stack_loc = update_get_runtime_stack_builtin_location(this, stmt, pgm, old_runtime_loc, frame_pgm);
        restore_stack = true;
        // the frame of a call that library code made for a call reference that other code created, as in
        // CodeEvaluationHelper::initImpl(): the caller checks do not count it as library code
        if (call_ref_foreign) [[unlikely]] {
            old_foreign_call_ref_frame = qore_enter_foreign_call_reference_frame(this);
        }
    }

    ~QoreBuiltinCallFrame() override {
#ifdef DEBUG
        if (dbg_variant && dbg_no_exception_on_entry && *xsink && (dbg_variant->getFlags() & QCF_NO_DOMAIN_THROW)) {
            qore_report_flag_violation(dbg_variant, xsink, call_name.c_str());
        }
#endif
        if (call_ref_foreign && restore_stack) [[unlikely]] {
            qore_leave_foreign_call_reference_frame(old_foreign_call_ref_frame);
        }
        if (restore_stack) {
            update_runtime_stack_location(stack_loc, old_runtime_loc);
        }
        if (restore_runtime_ctx) {
            rc.setParseOptions(old_rc_po);
            update_runtime_statement_location(old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
        }
        if (restore_rtflags) {
            QoreRuntimeFlags::set(rc, old_rtflags);
        }
        if (restore_return_type) {
            saveReturnTypeInfo(old_return_type);
        }
    }

    //! true if the call can be made: its frame is in place
    bool ready() const {
        return restore_stack;
    }

    QoreProgram* getProgram() const override {
        return pgm;
    }

    const QoreProgram* getCodeProgram() const override {
        return pgm;
    }

    const AbstractStatement* getStatement() const override {
        return stmt;
    }

    const std::string& getCallName() const override {
        return call_name;
    }

    qore_call_t getCallType() const override {
        return CT_BUILTIN;
    }

    const QoreProgramLocation& getLocation() const override {
        return loc ? *loc : loc_builtin;
    }

    QoreBuiltinCallFrame(const QoreBuiltinCallFrame&) = delete;
    QoreBuiltinCallFrame& operator=(const QoreBuiltinCallFrame&) = delete;

private:
    //! the entry of the call's Program; destroyed after the frame is restored, as CodeEvaluationHelper's base
    ProgramThreadCountContextHelper ptcch;
    RuntimeConfig& rc;
    const std::string& call_name;
    const QoreProgramLocation* loc;
    const AbstractStatement* stmt = nullptr;
    QoreProgram* pgm = nullptr;
    const QoreProgramLocation* old_runtime_loc = nullptr;
    const QoreStackLocation* stack_loc = nullptr;
    //! the previous foreign call reference frame, restored by the destructor when call_ref_foreign is set
    const QoreStackLocation* old_foreign_call_ref_frame = nullptr;
    const QoreTypeInfo* old_return_type = nullptr;
    q_rt_flags_t old_rtflags = 0;
    QoreParseOptions old_rc_po;
    QoreParseOptions old_runtime_po;
    const AbstractStatement* old_runtime_stmt = nullptr;
    const QoreProgramLocation* old_runtime_ctx_loc = nullptr;
#ifdef DEBUG
    ExceptionSink* xsink;
    const AbstractQoreFunctionVariant* dbg_variant = nullptr;
    bool dbg_no_exception_on_entry = false;
#endif
    bool restore_stack = false;
    //! true if the call is one that library code made for a call reference that other code created
    bool call_ref_foreign = false;
    bool restore_runtime_ctx = false;
    bool restore_rtflags = false;
    bool restore_return_type = false;
};

#endif
