/*
    ForStatement.cpp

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
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/ForStatement.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/QoreDeferredRelease.h"

namespace {
class StrictBooleanForStatement : public ForStatement {
public:
    using ForStatement::ForStatement;
private:
    int execImpl(QoreValue& return_value, ExceptionSink* xsink) override {
        return execCommon<true>(return_value, xsink);
    }
    int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) override {
        return execCommon<true>(rc, return_value, xsink);
    }
};
}

ForStatement* ForStatement::create(LexicalSemanticPolicy policy, int start_line, int end_line,
        QoreValue a, QoreValue c, QoreValue i, StatementBlock* cd) {
    ForStatement* rv = policy.strictBoolean()
        ? new StrictBooleanForStatement(start_line, end_line, a, c, i, cd)
        : new ForStatement(start_line, end_line, a, c, i, cd);
    rv->setSemanticPolicy(policy);
    return rv;
}

int ForStatement::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    return execCommon<false>(return_value, xsink);
}

int ForStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    return execCommon<false>(rc, return_value, xsink);
}


ForStatement::ForStatement(int start_line, int end_line, QoreValue a, QoreValue c, QoreValue i, StatementBlock* cd)
        : AbstractStatement(start_line, end_line), assignment(a), cond(c), iterator(i), code(cd) {
}

ForStatement::~ForStatement() {
    assignment.discard(nullptr);
    cond.discard(nullptr);
    iterator.discard(nullptr);
    qore_delete_statement(code);
    delete lvars;
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE int ForStatement::execCommon(QoreValue& return_value, ExceptionSink *xsink) {
    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    // evaluate assignment expression and discard results if any
    if (assignment) {
        // the initializer is a statement of its own: its temporaries are released before the loop runs
        QoreStatementTempScope temps(xsink);
        {
            ValueEvalOptimizedRefHolder tmp(assignment, xsink);
        }
        temps.release();
        if (*xsink) {
            return 0;
        }
    }

    int rc = 0;

    // execute "for" body
    while (!*xsink) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "for loop")) {
            break;
        }

        // check conditional expression, exit "for" loop if condition is false
        if (cond) {
            bool b;
            if (qore_eval_condition<StrictBoolean>(cond, b, xsink) || !b) {
                break;
            }
        }

        // otherwise, execute "for" body
        if (code) {
            rc = code->execLoopBody(return_value, xsink);
            if (*xsink || rc == RC_BREAK) {
                rc = 0;
                break;
            }

            if (rc == RC_RETURN) {
                break;
            } else if (rc == RC_CONTINUE) {
                rc = 0;
            }
        }

        // evaluate iterator expression and discard results if any
        if (iterator) {
            // the iterator is a statement of its own: its temporaries are released before the condition runs
            QoreStatementTempScope temps(xsink);
            {
                ValueEvalOptimizedRefHolder tmp(iterator, xsink);
            }
            temps.release();
            if (*xsink) {
                break;
            }
        }
    }

    return rc;
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE int ForStatement::execCommon(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    // evaluate assignment expression and discard results if any
    if (assignment) {
        // the initializer is a statement of its own: its temporaries are released before the loop runs
        QoreStatementTempScope temps(xsink);
        {
            ValueEvalRefHolder tmp(rc, assignment, xsink);
        }
        temps.release();
        if (*xsink) {
            return 0;
        }
    }

    int rc_state = 0;

    // execute "for" body
    while (!*xsink) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "for loop")) {
            break;
        }

        // check conditional expression, exit "for" loop if condition is false
        if (cond) {
            bool b;
            if (qore_eval_condition<StrictBoolean>(cond, b, xsink, rc) || !b) {
                break;
            }
        }

        // otherwise, execute "for" body
        if (code) {
            rc_state = code->execLoopBody(rc, return_value, xsink);
            if (*xsink || rc_state == RC_BREAK) {
                rc_state = 0;
                break;
            }

            if (rc_state == RC_RETURN) {
                break;
            } else if (rc_state == RC_CONTINUE) {
                rc_state = 0;
            }
        }

        // evaluate iterator expression and discard results if any
        if (iterator) {
            // the iterator is a statement of its own: its temporaries are released before the condition runs
            QoreStatementTempScope temps(xsink);
            {
                ValueEvalRefHolder tmp(rc, iterator, xsink);
            }
            temps.release();
            if (*xsink) {
                break;
            }
        }
    }

    return rc_state;
}

int ForStatement::parseInitImpl(QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);

    // saves local variables after parsing
    QoreParseContextLvarHelper lh(parse_context, lvars);

    int err = 0;

    //const QoreTypeInfo* argTypeInfo = nullptr;
    if (assignment) {
        parse_context.typeInfo = nullptr;
        QoreParseContextFlagHelper fh0(parse_context);
        fh0.setFlags(PF_RETURN_VALUE_IGNORED);
        err = parse_init_value(assignment, parse_context);
        // enable optimizations when return value is ignored for operator expressions
        ignore_return_value(assignment);
    }
    const uint64_t loop_seq = parse_get_assignment_seq();
    if (cond) {
        parse_context.typeInfo = nullptr;
        if (parse_init_value(cond, parse_context) && !err) {
            err = -1;
        }
        if (!err) {
            qore_warn_hash_member_truth_test(parse_context.pgm, cond);
        }
        // FIXME: raise a parse warning if cond cannot be converted to a bool (i.e. always false)
    }
    if (iterator || code) {
        // The iterator and body may not execute, so facts from them must be
        // merged with the pre-loop state.
        NarrowedTypeHelper nth;
        AssignedStateHelper ash;
        nth.saveState();
        ash.saveState();

        if (iterator) {
            parse_context.typeInfo = nullptr;
            QoreParseContextFlagHelper fh0(parse_context);
            fh0.setFlags(PF_RETURN_VALUE_IGNORED);
            if (parse_init_value(iterator, parse_context) && !err) {
                err = -1;
            }
            // enable optimizations when return value is ignored for operator expressions
            ignore_return_value(iterator);
        }

        if (code) {
            if (iterator) {
                // the iterator is parsed before the body but runs after it: the first run of the body has the state
                // before the loop, and the next ones the state after the iterator
                ash.mergeLoopAndApply();
            }
            QoreParseContextFlagHelper fh0(parse_context);
            fh0.setFlags(PF_BREAK_OK | PF_CONTINUE_OK);

            if (code->parseInitImpl(parse_context) && !err) {
                err = -1;
            }
        }

        // Record the loop branch and restore parse state
        nth.recordBranchAndRestore();
        // The loop may not execute, so record the saved pre-loop state as implicit branch
        nth.recordSavedAsImplicitBranch();
        // Merge facts from both branches (loop executed vs. loop didn't execute)
        nth.mergeAndApply();
        if (iterator && code) {
            // Parse order is iterator then body, but runtime order is body then
            // iterator. Without operation-level assignment deltas, keep this
            // shape conservative for definitely-assigned analysis by restoring
            // the pre-loop assignment state: the loop body may not execute, so
            // no assignment made inside it can be treated as definitely assigned
            // afterwards. Restoring (rather than unconditionally unassigning) is
            // required so that variables already assigned before the loop -- in
            // particular reference/output parameters bound on entry -- keep their
            // assigned state; otherwise a bound reference<T> parameter used after
            // the loop would revert to its raw reference<T> type and fail to
            // dereference to T at value-argument positions.
            ash.restoreState();
        } else {
            ash.recordBranchAndRestore();
            ash.recordSavedAsImplicitBranch();
            ash.mergeAndApply();
        }
        // the code after the loop can follow any point of the body that break or continue leaves, and assignments
        // in the body may have run (qore#5937)
        ash.applyChangesSinceSave();
    }
    parse_drop_narrowed_lvalues_since(loop_seq);

    return err;
}

void ForStatement::parseCommit(QoreProgram* pgm) {
    AbstractStatement::parseCommit(pgm);
    if (code) {
        code->parseCommit(pgm);
    }
}
