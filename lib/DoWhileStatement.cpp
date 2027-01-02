/*
    DoWhileStatement.cpp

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
#include "qore/intern/DoWhileStatement.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/StatementBlock.h"

namespace {
class StrictBooleanDoWhileStatement : public DoWhileStatement {
public:
    using DoWhileStatement::DoWhileStatement;
private:
    int execImpl(QoreValue& return_value, ExceptionSink* xsink) override {
        return execCommon<true>(return_value, xsink);
    }
    int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) override {
        return execCommon<true>(rc, return_value, xsink);
    }
};
}

DoWhileStatement* DoWhileStatement::create(LexicalSemanticPolicy policy, int start_line, int end_line,
        QoreValue c, StatementBlock* cd) {
    DoWhileStatement* rv = policy.strictBoolean()
        ? new StrictBooleanDoWhileStatement(start_line, end_line, c, cd)
        : new DoWhileStatement(start_line, end_line, c, cd);
    rv->setSemanticPolicy(policy);
    return rv;
}

int DoWhileStatement::execImpl(QoreValue& return_value, ExceptionSink* xsink) {
    return execCommon<false>(return_value, xsink);
}

int DoWhileStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    return execCommon<false>(rc, return_value, xsink);
}


template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE int DoWhileStatement::execCommon(QoreValue& return_value, ExceptionSink* xsink) {
    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    int rc = 0;

    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "do-while loop")) {
            break;
        }

        if (code) {
            rc = code->execLoopBody(return_value, xsink);
            if (*xsink || rc == RC_BREAK) {
                rc = 0;
                break;
            }
            if (rc == RC_RETURN) {
                break;
            }
            if (rc == RC_CONTINUE) {
                rc = 0;
            }
        }

        // the condition and its temporaries are released before the body runs again
        bool b;
        if (qore_eval_condition<StrictBoolean>(cond, b, xsink) || !b) {
            break;
        }
    }

    return rc;
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE int DoWhileStatement::execCommon(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    int rc_state = 0;

    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "do-while loop")) {
            break;
        }

        if (code) {
            rc_state = code->execLoopBody(rc, return_value, xsink);
            if (*xsink || rc_state == RC_BREAK) {
                rc_state = 0;
                break;
            }
            if (rc_state == RC_RETURN) {
                break;
            }
            if (rc_state == RC_CONTINUE) {
                rc_state = 0;
            }
        }

        // the condition and its temporaries are released before the body runs again
        bool b;
        if (qore_eval_condition<StrictBoolean>(cond, b, xsink, rc) || !b) {
            break;
        }
    }

    return rc_state;
}

/* do ... while statements can have variables local to the statement
 * however, it doesn't do much good :-) */
int DoWhileStatement::parseInitImpl(QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);

    // saves local variables after parsing
    QoreParseContextLvarHelper lh(parse_context, lvars);

    int err = 0;
    const uint64_t loop_seq = parse_get_assignment_seq();

    if (code) {
        // Breaks can skip later body statements and the condition, so do not
        // let loop-local parse facts unconditionally escape the statement.
        NarrowedTypeHelper nth;
        AssignedStateHelper ash;
        nth.saveState();
        ash.saveState();

        QoreParseContextFlagHelper fh0(parse_context);
        fh0.setFlags(PF_BREAK_OK | PF_CONTINUE_OK);

        {
            // a continue statement runs the condition before the end of the body
            ParseContinueStateHelper continue_state;
            err = code->parseInitImpl(parse_context);
            continue_state.finishBody();
        }

        if (cond) {
            parse_context.typeInfo = nullptr;
            if (parse_init_value(cond, parse_context) && !err) {
                err = -1;
            }
            if (!err) {
                qore_warn_hash_member_truth_test(parse_context.pgm, cond);
            }
        }

        nth.recordBranchAndRestore();
        ash.recordBranchAndRestore();
        nth.recordSavedAsImplicitBranch();
        ash.recordSavedAsImplicitBranch();
        nth.mergeAndApply();
        ash.mergeAndApply();
        // break and continue leave the body before its end (qore#5937)
        ash.applyChangesSinceSave();
    } else if (cond) {
        parse_context.typeInfo = nullptr;
        if (parse_init_value(cond, parse_context) && !err) {
            err = -1;
        }
        if (!err) {
            qore_warn_hash_member_truth_test(parse_context.pgm, cond);
        }
        // FIXME: raise a parse warning if cond cannot be converted to a bool (i.e. always false)
    }
    parse_drop_narrowed_lvalues_since(loop_seq);

    return err;
}
