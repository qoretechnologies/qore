/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    AbstractStatement.h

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

#ifndef _QORE_ABSTRACTSTATEMENT_H

#define _QORE_ABSTRACTSTATEMENT_H

#include <qore/common.h>
#include "qore/intern/ParseWarnOptions.h"
#include "qore/intern/LexicalSemanticPolicy.h"

#define RC_RETURN       1
#define RC_BREAK        2
#define RC_CONTINUE     3

#define PF_RETURN_VALUE_IGNORED  (1 << 0)
#define PF_BACKGROUND            (1 << 1)
#define PF_RETHROW_OK            (1 << 2)
#define PF_FOR_ASSIGNMENT        (1 << 3)
#define PF_CONST_EXPRESSION      (1 << 4)
#define PF_TOP_LEVEL             (1 << 5) //!< parsing at the top-level of the program
#define PF_BREAK_OK              (1 << 6)
#define PF_CONTINUE_OK           (1 << 7)
// (1 << 8) was PF_NO_TOP_LEVEL_LVARS
#define PF_NARROWED_TYPE         (1 << 9) //!< current expression involves a narrowed auto type
#define PF_CONST_METHOD          (1 << 10) //!< parsing a const method body
#define PF_EXISTENCE_CHECK       (1 << 11) //!< parsing the operand of exists; an unassigned value is intentional
#define PF_IN_TRY                (1 << 12) //!< parsing the body of a try statement of the function being parsed
//! parsing anywhere in a background expression, also in the arguments of its calls: the expression may not modify the
//! local variables or the members of the code that starts the thread (PF_BACKGROUND is set for the expression run in
//! the new thread only, not for the arguments of its calls)
#define PF_BACKGROUND_EXPR       (1 << 13)
//! parsing code that an operator or a foreach statement runs for each element with the element's index as the
//! implicit element (\c $#); a \c $# parsed without it is a parse error (qore#5690, qore#803)
#define PF_IMPLICIT_ELEMENT      (1 << 14)
//! parsing the operand of the reference (\\x), delete or remove operator, which does not read a variable that is the
//! operand (qore#5937)
#define PF_LVALUE_NOT_READ       (1 << 15)
//! parsing the body of an exit block (on_exit, on_success, on_error), with the blocks of the statements in it; not the
//! closures in it, which have a parse context of their own (see StatementBlock::chooseExitBlockStackChecks())
#define PF_EXIT_BLOCK_BODY       (1 << 16)

// all definitions in this file are private to the library and subject to change
// forward references
class LocalVar;
class LVList;
class StatementBlock;
class QoreBreakpoint;
class RuntimeConfig;

// forward declaration
class qore_program_private_base;

class AbstractStatement {
public:
    const QoreProgramLocation* loc;

    //! Binds a condition's own source context before parse initialization (not the later body context).
    DLLLOCAL void setSemanticPolicy(LexicalSemanticPolicy policy) {
        semantic_policy = policy;
        semantic_policy_bound = true;
    }

    //! Returns the semantic policy of the statement
    DLLLOCAL LexicalSemanticPolicy getSemanticPolicy() const {
        return semantic_policy;
    }
    struct ParseWarnOptions pwo;

    DLLLOCAL AbstractStatement(qore_program_private_base* p);

    DLLLOCAL AbstractStatement(const QoreProgramLocation* loc);
    DLLLOCAL AbstractStatement(int sline, int eline);
    DLLLOCAL virtual ~AbstractStatement();

    DLLLOCAL int exec(QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL int exec(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);
    DLLLOCAL int parseInit(QoreParseContext& parse_context);

    DLLLOCAL void finalizeBlock(int sline, int eline);

    //! Sets the columns of the location of the statement, which the parser knows only after creating it
    /** @param scol the 0-based column of the first character of the statement
        @param ecol the 0-based column after the last character of the statement

        Debuggers use the columns to find a statement of a line with more than one statement
    */
    DLLLOCAL void setColumns(int scol, int ecol);

    //! Returns true if the statement is in the body of a try statement of its function, method or top-level code
    /** An exception that the statement raises can then be caught in its function; set at parse time, for debuggers
    */
    DLLLOCAL bool isInTry() const {
        return in_try;
    }

    //! Returns true if the local variables that the statement can refer to are known; see getScopeLocalVars()
    /** They are known for a statement that was parsed, and not for one of AOT-compiled code
    */
    DLLLOCAL bool isScopeKnown() const {
        return scope_known;
    }

    //! Returns the innermost local variable that the statement can refer to, if any
    /** The other variables follow with LocalVar::getParseScopePrev(); set at parse time, for debuggers, which check
        the expressions of breakpoints with them
    */
    DLLLOCAL const LocalVar* getScopeLocalVars() const {
        return scope_top;
    }

    DLLLOCAL bool getBreakpointFlag() const {
        return breakpointFlag;
    }

    // statement should return true if it ends a block (break, continue, return, throw, etc)
    // meaning that any subsequent statements will be unconditionally skipped
    DLLLOCAL virtual bool endsBlock() const {
        return false;
    }

    // should return true if the statement is a declaration processed at parse time and should not go into the parse
    // tree
    DLLLOCAL virtual bool isParseDeclaration() const {
        return false;
    }

    // should return true if the statement is a declaration and does not represent an executable statement
    DLLLOCAL virtual bool isDeclaration() const {
        return false;
    }

    //! Returns false only when this statement provably opens no nested lexical scope with locals
    /** Used to decide whether a block carrying on_exit/on_error handlers has to anchor an
        exception target so the scopes nested inside it can destroy their locals before the
        handler runs.  The anchor costs the enclosing function its AOT outlining, so it is worth
        not raising one when there is nothing to order.

        The default is the conservative answer on purpose: a statement kind that does not
        override this keeps the anchor, so a new statement class is safe without anyone
        remembering it here, and a wrong answer can only cost outlining, never the ordering.

        @param depth recursion depth; a scope's own locals count from depth 1 down, since the
        block being asked about is allowed to keep its own locals alive for its handler
    */
    DLLLOCAL virtual bool mayHaveNestedScopeLocals(unsigned depth) const {
        return true;
    }

    DLLLOCAL virtual void parseCommit(QoreProgram* pgm);

protected:
    //! Captured before publication; authority restrictions remain in the existing runtime option context.
    LexicalSemanticPolicy semantic_policy;
    bool semantic_policy_bound = false;
    QoreBreakpointList_t* breakpoints = nullptr;
    volatile bool breakpointFlag = false;  // fast access to check if breakpoints are non-empty
    bool in_try = false;  // in the body of a try statement of its function; see isInTry()
    bool scope_known = false;  // see isScopeKnown()
    const LocalVar* scope_top = nullptr;  // see getScopeLocalVars()

    DLLLOCAL virtual int execImpl(QoreValue& return_value, ExceptionSink* xsink) = 0;
    DLLLOCAL virtual int execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink);

    //! Returns -1 = parse error raised, 0 = OK
    DLLLOCAL virtual int parseInitImpl(QoreParseContext& parse_context) = 0;

    //! Records the local variables of the current parse scope as those that the statement can refer to
    /** Called after the statement is initialized, when the variables that it declares are in scope; see
        getScopeLocalVars()
    */
    DLLLOCAL void setParseScope();

    friend class qore_program_private;
    // executed when qore_program_private::lck_breakpoint lock is acquired
    DLLLOCAL QoreBreakpoint* getBreakpoint() const;

    friend class QoreBreakpoint;
    friend class qore_breakpoint_ops;
    DLLLOCAL void assignBreakpoint(QoreBreakpoint *bkpt);
    DLLLOCAL void unassignBreakpoint(QoreBreakpoint *bkpt);
};

DLLLOCAL void push_cvar(const char* name);
DLLLOCAL void pop_cvar();
DLLLOCAL LocalVar* pop_local_var(bool set_unassigned = false);
DLLLOCAL int pop_local_var_get_id();
// used for constructor methods sharing a common "self" local variable and for top-level local variables
DLLLOCAL void push_local_var(LocalVar* lv, const QoreProgramLocation* loc);

// push a local variable on the stack at parse time
/** @param name the name of the var
    @param loc the location of the declaration
    @param typeInfo the declared type of the variable
    @param is_auto true if it's an automatic variable (already assigned - ex: parameter var or "self"/"argv")
    @param n_refs reference count
    @param pflag parse flags

    @return the LocalVar ptr (caller owns the pointer returned)
*/
DLLLOCAL LocalVar* push_local_var(const char* name, const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo,
        int& err, bool is_auto = true, int n_refs = 0, int pflag = 0);

//! Finds the local variable with the given name in the current parse scope
/** @param name the name of the variable
    @param in_closure set to true if the variable is bound in a closure being parsed
    @param include_top_level if false, the search does not continue from the variables of a function (or method)
    to the top-level local variables of the program: these have global scope (they are in effect global
    thread-local variables), so in a class they come after the class's own members, constants and static variables,
    like global variables; the local variables of top-level code being parsed are found in any case

    @return the local variable, or nullptr if not found
*/
DLLLOCAL LocalVar* find_local_var(const char* name, bool &in_closure, bool include_top_level = true);

#endif // _QORE_ABSTRACTSTATEMENT_H
