/*
  OnBlockExitStatement.cpp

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
#include "qore/intern/OnBlockExitStatement.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/QoreDeferredRelease.h"

OnBlockExitStatement::OnBlockExitStatement(int start_line, int end_line, StatementBlock* n_code,
        enum obe_type_e n_type) : AbstractStatement(start_line, end_line), code(n_code), type(n_type) {
}

OnBlockExitStatement::~OnBlockExitStatement() {
    qore_delete_statement(code);
}

int OnBlockExitStatement::execImpl(QoreValue& return_value, ExceptionSink *xsink) {
    // "activate" this block when the block exits in the thread "on block exit" stack
    advance_on_block_exit();
    // the block is registered: if the stack left is not enough for it, it runs because of the exception raised here
    if (checks_stack) {
        qore_exit_block_check_stack(xsink);
    }
    return 0;
}

int OnBlockExitStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    // "activate" this block when the block exits in the thread "on block exit" stack
    advance_on_block_exit();
    // the block is registered: if the stack left is not enough for it, it runs because of the exception raised here
    if (checks_stack) {
        qore_exit_block_check_stack(xsink);
    }
    return 0;
}

int OnBlockExitStatement::parseInitImpl(QoreParseContext& parse_context) {
    if (!code) {
        return 0;
    }

    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL | PF_BREAK_OK | PF_CONTINUE_OK);
    fh.setFlags(PF_EXIT_BLOCK_BODY | (type == OBE_Error ? PF_RETHROW_OK : 0));
    // issue #4961: set implicit arg type; only an on_error block runs with implicit arguments of its own (the
    // exception), the code of an on_exit or on_success block reads those of the enclosing code (qore#5805)
    ParseImplicitArgTypeHelper pia(type == OBE_Error ? hashdeclExceptionInfo->getTypeInfo() : nothingTypeInfo, nullptr,
        type == OBE_Error);

    // the block runs when the enclosing block exits, after the code parsed after it, which it can follow in a loop
    // (qore#5937): reads in it are not proven to precede the assignments parsed after them, and its own assignments
    // and deletions are merged into the state of the code after it as those of a branch that may not run
    ParseDeferredScopeHelper deferred_scope;
    NarrowedTypeHelper nth;
    AssignedStateHelper ash;
    nth.saveState();
    ash.saveState();
    int rc = code->parseInitImpl(parse_context);
    // the block runs when the enclosing block exits, after the code after it in that block: its effects apply then
    ash.recordChangesAsBlockExitEffects();
    nth.recordBranchAndRestore();
    ash.recordBranchAndRestore();
    nth.recordSavedAsImplicitBranch();
    ash.recordSavedAsImplicitBranch();
    nth.mergeAndApply();
    ash.mergeAndApply();
    return rc;
}

void OnBlockExitStatement::parseCommit(QoreProgram* pgm) {
    AbstractStatement::parseCommit(pgm);
    if (code) {
        code->parseCommit(pgm);
    }
}
