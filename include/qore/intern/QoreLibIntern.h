/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLibIntern.h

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

#ifndef _QORE_QORELIBINTERN_H

#define _QORE_QORELIBINTERN_H

#include <limits>
#include <map>
#include <new>
#include <string>
#include <vector>
#include <type_traits>
#include <cstdio>
#include <dirent.h>

class MethodVariantBase;
class qore_class_private;
class ExceptionSink;
class qore_enum_decl_private;
class RuntimeConfig;
class Datasource;
class QoreSandboxManager;

//#define _QORE_CYCLE_CHECK 1
#ifdef _QORE_CYCLE_CHECK
#define QORE_DEBUG_OBJ_REFS 0
#define QRO_LVL 0
#else
#define QORE_DEBUG_OBJ_REFS 5
#define QRO_LVL 1
#endif

#include "qore/intern/config.h"
#include "qore/intern/QoreInlineMacros.h"

#include <atomic>
#include <cstdarg>
#include <sys/types.h>

#include <openssl/crypto.h>

#ifdef HAVE_SYS_STATVFS_H
#define Q_HAVE_STATVFS
#include <sys/statvfs.h>
#endif
#include <sys/stat.h>
#include <unistd.h>
#ifdef HAVE_EXECINFO_H
#include <execinfo.h>
#endif
#ifdef HAVE_ARPA_INET_H
#include <arpa/inet.h>
#endif
#ifdef HAVE_SYS_SOCKET_H
#include <sys/socket.h>
#endif
#ifdef HAVE_NETDB_H
#include <netdb.h>
#endif
#ifdef HAVE_NETINET_IN_H
#include <netinet/in.h>
#endif
#ifdef HAVE_ARPA_INET_H
#include <arpa/inet.h>
#endif
#ifdef HAVE_SYS_SOCKET_H
#include <sys/socket.h>
#endif
#ifdef HAVE_NETDB_H
#include <netdb.h>
#endif
#ifdef HAVE_ARPA_INET_H
#include <arpa/inet.h>
#endif
#ifdef HAVE_WINSOCK2_H
#include <winsock2.h>
#endif
#ifdef HAVE_WS2TCPIP_H
#include <ws2tcpip.h>
#endif
#ifdef HAVE_SYS_UN_H
#include <sys/un.h>
#endif
#ifdef HAVE_NETINET_TCP_H
#include <netinet/tcp.h>
#endif

#ifdef HAVE_STDINT_H
#include <stdint.h>
#endif
#ifdef HAVE_INTTYPES_H
#include <cinttypes>
#endif

#ifndef HAVE_STRCASESTR
extern char* strcasestr(const char* s1, const char* s2);
#endif

//! finds \a s2 in \a s1 as ASCII without regard to case, whatever the locale of the process (see
//! qore_ascii_strcasecmp()); for protocol tokens, as strcasestr() depends on the locale
static inline const char* qore_ascii_strcasestr(const char* s1, const char* s2) {
    size_t len2 = strlen(s2);
    for (const char* p = s1; *p; ++p) {
        if (!qore_ascii_strncasecmp(p, s2, len2)) {
            return p;
        }
    }
    return len2 ? nullptr : s1;
}

// make sure that intmax support is available from mpfr
#define MPFR_USE_INTMAX_T 1

// for arbitrary-precision numeric support
#include <mpfr.h>

// printf format for size_t or size_t integers
#if TARGET_BITS == 64
#define QSD QLLD
#else
#define QSD "%d"
#endif

#include <cmath>
#include <set>
#include <list>
#include <map>
#include <vector>

static inline bool isoctaldigit(const char x) {
    return x >= '0' && x <= '7';
}

// here we define virtual types
#define NT_NONE             -1
#define NT_ALL              -2
#define NT_CODE             -3
#define NT_SOFTINT          -4
#define NT_SOFTFLOAT        -5
#define NT_SOFTNUMBER       -6
#define NT_SOFTBOOLEAN      -7
#define NT_SOFTSTRING       -8
#define NT_SOFTDATE         -9
#define NT_SOFTLIST         -10
#define NT_TIMEOUT          -11
#define NT_INTORFLOAT       -12
#define NT_INTFLOATORNUMBER -13
#define NT_FLOATORNUMBER    -14
#define NT_SOFTCHAR         -15
#define NT_SOFTBINARY       -15
#define NT_HEXBINARY        -16
#define NT_BASE64BINARY     -17
#define NT_BASE64URLBINARY  -18

#define NT_SOMETHING    -101 // i.e. "not NOTHING"
#define NT_DATA         -102 // either QoreStringNode or BinaryNode
#define NT_NEVER        -103 // no value has this type; see QoreTypeInfo::setRefused()

typedef std::set<QoreObject*> obj_set_t;

// issue #3818: Qore SSL app-specific data index
DLLLOCAL extern int qore_ssl_data_index;

//! for object import APIs to set the new public / private flag
enum q_setpub_t : unsigned char {
    CSP_UNCHANGED = 0,
    CSP_SETPRIV = 1,
    CSP_SETPUB = 2,
};

#include "qore/intern/QoreParseAnalysis.h"

//! Raises an exception and returns true if user code would run while the value of an enum member is evaluated
/** The value of an enum member is a constant expression that cannot use user code (qore#9207).  The calls that the
    parser resolves are refused when the value is resolved (QoreParseContext::user_code); the calls that are resolved
    when the value is evaluated (a call of a function, a static method or an object method by name, the memberGate()
    and methodGate() methods of a user class, and the initializers of the members of a hashdecl) are refused by this
    check, which is made where they would enter user code

    @param xsink receives the exception
    @param what describes the call
    @return true if the exception was raised: the caller returns without running the code
*/
DLLLOCAL bool qore_enum_member_eval_refuses_user_code(ExceptionSink* xsink, const char* what);

//! Returns a description of the first thing in a value that gives access to user code, or nullptr if there is none
/** A call reference or a closure, or an object of a user class (whose methods, gates, copy method and destructor are
    user code), also in a list or a hash.  A value of a constant that a member of an enum references cannot be one
    (qore#9207): it would give the value access to user code that the parse initialization must not enter

    @param val the value to search
    @return a static description, or nullptr
*/
DLLLOCAL const char* qore_value_user_code_access(const QoreValue& val);

//! Raises an exception and returns true if the value of an enum member is evaluated and \a val gives access to user code
/** For the builtins that give the value of a store of the thread that code outside the value could have filled (qore#9207)

    @param xsink receives the exception
    @param val the value that the builtin returns
    @param what describes the builtin
    @return true if the exception was raised: the caller releases the value and returns nothing
*/
DLLLOCAL bool qore_enum_member_eval_refuses_value(ExceptionSink* xsink, const QoreValue& val, const char* what);

//! Returns true if the value of a constant or of a member of an enum and that of its redeclaration are the same (qore#9159)
/** The rule of the redeclaration of a constant (a value of the same type that the \c === operator finds equal, except
    that a float or a number that is not a number is the same as another one of its type); used for the members of an
    enum as well, so that the two cannot differ.  Not the rule of the run-time comparison of values, where a value that
    is not a number is not equal to itself

    @param l the value of the declaration of a module
    @param r the value of the redeclaration
*/
DLLLOCAL bool qore_redeclaration_values_same(const QoreValue& l, const QoreValue& r);

struct QoreParseContext {
    QoreProgram* pgm;
    LocalVar* oflag = nullptr;
    const QoreClass* class_ctx = nullptr;
    int pflag = 0;
    int lvids = 0;
    const QoreTypeInfo* typeInfo = nullptr;
    QoreParseAnalysis analysis;
    //! Optional, non-binding hint: when the surrounding context has a
    //! concrete declared target type (assignment lvalue, function param,
    //! return type, ...) and the rvalue's own inference would otherwise
    //! land on `auto`, sub-expressions that understand the hint may
    //! narrow to match.  NEVER mandatory — every consumer must fall back
    //! to its own inference when the hint is null or incompatible.  The
    //! authoritative type-check still happens at the assignment site via
    //! `QoreTypeInfo::parseAccepts()`; this field only tightens upstream
    //! inference when it would otherwise default to auto.
    //!
    //! Motivation + scope: see `design/parser-lvalue-type-propagation.md`.
    const QoreTypeInfo* expected_type_info = nullptr;
    //! The expression whose value is stored in a value of type @ref target_type, if any (issue #5782)
    /** Unlike @ref expected_type_info, a hint that the operands of the expression also see, this names the one
        expression whose value is assigned (the right-hand side of an assignment, the initializer of a typed
        constant, or a value of a list or hash literal that is itself such an expression): a list or hash literal
        checks its values against the value type of @ref target_type only when it is this expression.
    */
    const AbstractQoreNode* target_value = nullptr;
    //! The type of the value that @ref target_value is stored in (issue #5782)
    const QoreTypeInfo* target_type = nullptr;
    //! True when parse initialization of the current expression saw a qcc
    //! --stub external constant. Constants with such dependencies cannot be
    //! folded at compile time; AOT must preserve their initializer expression.
    bool external_stub_constant_ref = false;
    //! The number of implicit index references (\c $#) that read the index of an enclosing operator or foreach
    //! statement initialized so far (qore#6341)
    /** A context statement and a find expression compare it before and after the initialization of their
        expressions, which run as AST at run time, to know whether they read \c $#
    */
    unsigned implicit_element_reads = 0;
    //! The enum whose member value is resolved, if any (qore#9207)
    /** A bareword of the value that names a member of the enum resolves to that member before any other lookup
        (qore_enum_decl_private::parseResolveMemberBareword()); not set in the code of the functions or the closures
        that the value calls or contains, which are initialized with a context of their own
    */
    const qore_enum_decl_private* enum_ctx = nullptr;
    //! Receives the description of the first use of user code in the expression, if any (qore#9207)
    /** Set for the value of a member of an enum, which may not use user code: a call of a user function or method,
        the instantiation of a user class or of a hashdecl with member initialization expressions, a closure, a call
        reference, a call of a code value, or a reference to a constant of the parse whose initialization expression
        uses user code; and for the initialization expression of a constant, which may, so that a member value that
        references it can be refused (ConstantEntry::user_code).  Not set in the code of the functions or the
        closures that the expression calls or contains, which are initialized with a context of their own.  The first
        description is kept (recordUserCode())
    */
    std::string* user_code = nullptr;

    //! Records the description of a use of user code in the expression, if it is the first (qore#9207)
    DLLLOCAL void recordUserCode(const char* what, const char* name = nullptr, const char* suffix = nullptr) {
        if (user_code && user_code->empty()) {
            user_code->append(what);
            if (name) {
                user_code->append(" '");
                user_code->append(name);
                if (suffix) {
                    user_code->append(suffix);
                }
                user_code->append("'");
            }
        }
    }

    DLLLOCAL QoreParseContext(QoreProgram* pgm = getProgram()) : pgm(pgm) {
    }

    DLLLOCAL QoreParseContext(LocalVar* oflag, QoreProgram* pgm = getProgram());

    DLLLOCAL QoreParseContext(const QoreClass* class_ctx, QoreProgram* pgm = getProgram()) : pgm(pgm),
            class_ctx(class_ctx) {
    }

    DLLLOCAL int unsetFlags(int flags) {
        int rv = pflag;
        pflag &= ~flags;
        return rv;
    }

    DLLLOCAL int setFlags(int flags) {
        int rv = pflag;
        pflag |= flags;
        return rv;
    }

    DLLLOCAL bool isLocalDefinitelyAssigned(LocalVar* local) const;

    DLLLOCAL bool needsGuardForLocal(LocalVar* local) const;

    //! Returns the declared type of a local variable, which every value that it can hold has
    DLLLOCAL const QoreTypeInfo* guaranteedType(LocalVar* local) const;

    DLLLOCAL void markLocalAssignment(LocalVar* local, bool assigned, const QoreTypeInfo* type = nullptr);

    DLLLOCAL bool expressionCanThrow() const {
        return !analysis.neverThrows();
    }

    DLLLOCAL void markExpressionNeverThrows() {
        analysis.setFlag(QoreParseAnalysis::NeverThrows);
    }

    DLLLOCAL void markExpressionMayThrow() {
        analysis.flags &= ~QoreParseAnalysis::NeverThrows;
    }

    DLLLOCAL bool isExpressionDefinitelyAssigned() const {
        return analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned);
    }

    DLLLOCAL bool isExpressionNeverNothing() const {
        return analysis.hasFlag(QoreParseAnalysis::NeverNothing);
    }

    DLLLOCAL const QoreTypeInfo* expressionAnalysisType() const {
        return analysis.known_type;
    }

    DLLLOCAL bool expressionHasKnownType() const {
        return analysis.hasFlag(QoreParseAnalysis::KnownTypeInfo);
    }

    DLLLOCAL void markExpressionType(const QoreTypeInfo* typeInfo) {
        analysis.known_type = typeInfo;
        if (typeInfo) {
            analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        } else {
            analysis.flags &= ~QoreParseAnalysis::KnownTypeInfo;
        }
    }

    DLLLOCAL void markExpressionNeverNothing() {
        analysis.setFlag(QoreParseAnalysis::NeverNothing);
    }

    DLLLOCAL void markExpressionMayBeNothing() {
        analysis.flags &= ~QoreParseAnalysis::NeverNothing;
    }
};

//! Sets the expression whose value is stored in a value of a type for the parse initialization of the expression,
//! and restores the previous one (see QoreParseContext::target_value; issue #5782)
class QoreParseTargetHelper {
public:
    DLLLOCAL QoreParseTargetHelper(QoreParseContext& parse_context, const QoreValue& value,
            const QoreTypeInfo* type) : parse_context(parse_context), old_value(parse_context.target_value),
            old_type(parse_context.target_type) {
        parse_context.target_value = value.hasNode() ? value.getInternalNode() : nullptr;
        parse_context.target_type = type;
    }

    DLLLOCAL ~QoreParseTargetHelper() {
        parse_context.target_value = old_value;
        parse_context.target_type = old_type;
    }

private:
    QoreParseContext& parse_context;
    const AbstractQoreNode* old_value;
    const QoreTypeInfo* old_type;
};

class QoreParseContextFlagHelper {
public:
    DLLLOCAL QoreParseContextFlagHelper(QoreParseContext& parse_context) : parse_context(parse_context),
            pflag(parse_context.pflag) {
    }

    DLLLOCAL ~QoreParseContextFlagHelper() {
        if (parse_context.pflag != pflag) {
            parse_context.pflag = pflag;
        }
    }

    DLLLOCAL void unsetFlags(int flags) {
        parse_context.pflag &= ~flags;
    }

    DLLLOCAL void setFlags(int flags) {
        parse_context.pflag |= flags;
    }

    //! Copies specified flags from the current parse_context.pflag to the saved pflag
    /** This ensures that specified flags set during parsing are preserved when the helper destructs.
    */
    DLLLOCAL void preserveFlags(int flags) {
        pflag |= (parse_context.pflag & flags);
    }

private:
    QoreParseContext& parse_context;
    int pflag;
};

//! Scope of the parse of code that has an implicit index (\c $#) of its own, such as the body of a foreach statement
//! (qore#7270)
/** Counts the reads of \c $# in the code (QoreParseContext::implicit_element_reads); when the scope ends, they are
    not counted for the code around it, as a \c $# in the code reads the index of the code's own statement or
    operator.  Code that uses no such scope counts its reads for the code around it.
*/
class QoreParseImplicitElementScope {
public:
    DLLLOCAL QoreParseImplicitElementScope(QoreParseContext& parse_context) : parse_context(parse_context),
            reads(parse_context.implicit_element_reads) {
    }

    DLLLOCAL ~QoreParseImplicitElementScope() {
        parse_context.implicit_element_reads = reads;
    }

    //! returns true if a \c $# parsed in the scope so far reads the index of the statement or operator
    DLLLOCAL bool readsImplicitElement() const {
        assert(parse_context.implicit_element_reads >= reads);
        return parse_context.implicit_element_reads != reads;
    }

private:
    QoreParseContext& parse_context;
    //! the number of reads when the scope started
    unsigned reads;
};

//! Sets one parse flag while in scope and restores only that flag: unlike QoreParseContextFlagHelper, it keeps the
//! flags that the code parsed in its scope sets for the code around it (ex: PF_NARROWED_TYPE)
class QoreParseContextFlagScope {
public:
    DLLLOCAL QoreParseContextFlagScope(QoreParseContext& parse_context, int flag, bool set = true)
            : parse_context(parse_context), flag(flag), was_set(parse_context.pflag & flag) {
        if (set) {
            parse_context.pflag |= flag;
        }
    }

    DLLLOCAL ~QoreParseContextFlagScope() {
        if (was_set) {
            parse_context.pflag |= flag;
        } else {
            parse_context.pflag &= ~flag;
        }
    }

    //! Clears the flag while in scope instead of setting it; the parse of an operand that is read in all cases (ex:
    //! the key expression of an lvalue)
    struct Clear {};
    DLLLOCAL QoreParseContextFlagScope(QoreParseContext& parse_context, int flag, Clear)
            : parse_context(parse_context), flag(flag), was_set(parse_context.pflag & flag) {
        parse_context.pflag &= ~flag;
    }

    QoreParseContextFlagScope(const QoreParseContextFlagScope&) = delete;
    QoreParseContextFlagScope& operator=(const QoreParseContextFlagScope&) = delete;

private:
    QoreParseContext& parse_context;
    int flag;
    bool was_set;
};

class QoreParseContextAnalysisHelper {
public:
    DLLLOCAL QoreParseContextAnalysisHelper(QoreParseContext& parse_context)
            : parse_context(parse_context), saved(parse_context.analysis) {
    }

    DLLLOCAL ~QoreParseContextAnalysisHelper() {
        parse_context.analysis = saved;
    }

private:
    QoreParseContext& parse_context;
    QoreParseAnalysis saved;
};

//! sets the parse analysis of the expression being initialized to describe a result of the given type
/** An expression must describe its own result in the parse analysis: initializing its operands leaves the analysis
    of the last operand in \a parse_context, which would otherwise be stored and used as the analysis of the
    expression itself; for example a hash literal whose last value is an integer would be taken for an integer.

    Only the type of the result and whether it can be NOTHING are set; with no type, the analysis is empty.

    @param parse_context the parse context of the expression
    @param typeInfo the type of the result of the expression; may be nullptr if unknown
*/
DLLLOCAL void qore_set_result_parse_analysis(QoreParseContext& parse_context, const QoreTypeInfo* typeInfo);

#ifdef HAVE_NANOSLEEP
//! sleeps the given number of nanoseconds with the given nanosleep() function, as qore_usleep() does with nanosleep()
/** A sleep that a signal interrupts (\c EINTR) is continued with the time that \a sleep_func reports as left in its
    second argument, so that a signal does not lengthen the sleep (issue #6364).  The function is a parameter so that a
    unit test can report interruptions without signals.

    @param ns the number of nanoseconds to sleep
    @param sleep_func the function that sleeps, with the signature of nanosleep()

    @return 0 if the time was slept, -1 if \a sleep_func failed with an error other than \c EINTR (in \c errno)
*/
DLLLOCAL int qore_nanosleep_with(int64 ns, int (*sleep_func)(const struct timespec*, struct timespec*));
#endif

class QoreParseContextLvarHelper {
public:
    DLLLOCAL QoreParseContextLvarHelper(QoreParseContext& parse_context, LVList*& lvars)
            : parse_context(parse_context), lvars(lvars), lvids(parse_context.lvids) {
        parse_context.lvids = 0;
    }

    DLLLOCAL ~QoreParseContextLvarHelper();

private:
    QoreParseContext& parse_context;
    LVList*& lvars;
    int lvids;
};

//! returns -1 = error, 0 = OK
DLLLOCAL int parse_init_value(QoreValue& val, QoreParseContext& parse_context);

//! The largest stack that parse initialization keeps free above a thread's stack limit: its parse stack reserve
/** Parse initialization recurses with the nesting of the code; each check leaves room for a few levels of nesting.
    A thread's parse stack reserve depends on the stack that the thread can use (see qore_parse_stack_reserve())
*/
constexpr size_t QORE_PARSE_STACK_RESERVE = 64 * 1024;

//! The smallest parse stack reserve of a thread
/** The stack of a level of parse initialization and of the parse error raised when the reserve is reached; a thread
    that cannot use this much stack above its stack limit parses no code
*/
constexpr size_t QORE_PARSE_STACK_MIN_RESERVE = 8 * 1024;

//! The least stack below the position where a parse stops: the parse stack reserve and the stack guard together
/** The stack that the native code that runs between two checks of a parse (a module's initialization, for example)
    can use; where the stack guard is smaller than this less QORE_PARSE_STACK_MIN_RESERVE, the reserve is larger (see
    qore_parse_stack_reserve())
*/
constexpr size_t QORE_PARSE_STACK_MIN_MARGIN = 88 * 1024;

//! The largest stack that IR lowering keeps free above a thread's stack limit: its IR lowering stack reserve
/** IR lowering recurses with the nesting of the code, and several of its frames are large, so each check leaves room
    for a few levels of nesting.  A thread's IR lowering stack reserve depends on the stack that the thread can use (see
    qore_ir_lowering_stack_reserve()); code nested more deeply than the thread's stack allows for lowering runs on the
    AST tier, which checks the stack itself and raises \c STACK-LIMIT-EXCEEDED if it runs out
*/
constexpr size_t QORE_IR_LOWERING_STACK_RESERVE = 128 * 1024;

//! The smallest IR lowering stack reserve of a thread
/** More than twice the most stack that lowering and the IR optimization of the lowered function use between two of
    their stack checks, including from the start of a lowering to its first check: measured (qore#8033, x86_64 Linux,
    release and debug builds, code nested as deeply as the parser accepts) at most 7KB, after the walks of the code
    that recursed without a check (the collection of the locals of the statements, the check whether an arithmetic
    operand may be NOTHING, the walk of a string concatenation chain) became loops or check the stack; the stack guard
    below the stack limit is still there as well
*/
constexpr size_t QORE_IR_LOWERING_STACK_MIN_RESERVE = 16 * 1024;

//! The least additional stack with which a variant is lowered again after its lowering stopped for lack of stack
/** See qore_ir_lowering_retry_budget()
*/
constexpr size_t QORE_IR_LOWERING_RETRY_MIN_BUDGET = 16 * 1024;

//! The error code of the parse error raised for code that cannot be parsed within the stack of the parsing thread
/** Distinct from the other parse errors, as it depends on the thread that parses the code and not on the code: a
    module that cannot be parsed for this reason is not a module that is unavailable, so the error of its load is
    the error of the parse that loads it also with %%try-module (see QoreModuleManager::parseLoadModule())
*/
#define QORE_PARSE_STACK_ERR "PARSE-STACK-LIMIT-EXCEEDED"

//! The description of the parse error QORE_PARSE_STACK_ERR
#define QORE_PARSE_STACK_DESC "the code is nested too deeply to be parsed within the stack of this thread"

//! Raises a parse error and returns -1 if the thread's stack has reached its parse stack reserve, otherwise 0
/** Called before parse initialization recurses into a nested expression or statement: the parser accepts nesting
    that a thread with a small stack cannot initialize, which would otherwise overflow the stack

    The error is QORE_PARSE_STACK_ERR.  Inline, so that the common case, with enough stack, is a comparison (see
    q_thread_parse_stack_reserve_exceeded()); defined after qore_thread_intern.h is included below.

    @param loc the location of the code being initialized, if known
*/
DLLLOCAL inline int parse_check_stack(const QoreProgramLocation* loc);

//! Raises the parse error QORE_PARSE_STACK_ERR for parse_check_stack() and returns -1
DLLLOCAL int parse_raise_stack_error(const QoreProgramLocation* loc);

//! The error code of the exception raised when memory could not be allocated (see qore_raise_allocation_failure())
#define QORE_ALLOCATION_FAILURE_ERR "MEMORY-ALLOCATION-ERROR"

//! Returns true if the exception sink holds an error that depends on the stack of the thread or on the memory that is
//! left, not on the code
/** The parse error QORE_PARSE_STACK_ERR, raised where the parse of the code or of a module that it loads ran short of
    the stack of the thread, always is.  \c STACK-LIMIT-EXCEEDED, raised where code that runs while a module is loaded
    or initialized (the initialization of its constants, for example) ran short of it, is only in a thread whose stack
    is smaller than the default thread stack size (q_thread_stack_smaller_than_default(), which compares the total
    stack size, not the stack that remains): with at least that much stack, a module that exceeds it is assumed to
    have a bug, such as a recursion without end, and is handled as a module that cannot be loaded.  An allocation that
    failed (QORE_ALLOCATION_FAILURE_ERR) says nothing about the module either (qore#9202).  A module whose
    load fails with an error that depends on the thread or the memory is not a module that is not available (see
    QoreModuleManager::parseLoadModule())
*/
DLLLOCAL bool qore_has_thread_stack_error(const ExceptionSink& xsink);

//! Returns the first exception in the sink with an error that depends on the stack of the thread or on the memory that
//! is left, or nullptr
/** See qore_has_thread_stack_error() */
DLLLOCAL const QoreException* qore_find_thread_stack_error(const ExceptionSink& xsink);

//! Clears the thread-local failed-module load cache across all threads via generation bump (qore#8988)
DLLLOCAL void qore_clear_module_load_fail_cache();

//! Marks that user code ran and raised a failure during the active module load so the failure is not cached (qore#8988)
DLLLOCAL void qore_module_load_mark_user_code_ran();

#ifdef DEBUG
//! Debug-only: resets per-module load attempt counters (qore#8988)
DLLLOCAL void qore_dbg_reset_module_load_attempts();

//! Debug-only: returns the number of loadModuleInternBody() attempts for \a name since the last reset (qore#8988)
DLLLOCAL int64 qore_dbg_get_module_load_attempts(const char* name);
#endif

//! RAII scope enabling thread-local memoization of failed module loads during a parse or module-load tree (qore#8988)
struct QoreModuleLoadFailCacheScope {
    DLLLOCAL QoreModuleLoadFailCacheScope();
    DLLLOCAL ~QoreModuleLoadFailCacheScope();
    QoreModuleLoadFailCacheScope(const QoreModuleLoadFailCacheScope&) = delete;
    QoreModuleLoadFailCacheScope& operator=(const QoreModuleLoadFailCacheScope&) = delete;
};

//! Parse-initializes a node that is not a level of nesting of its own
/** For a node that parse initialization replaces with another node in the same place, and for a node that the
    expression containing it evaluates itself rather than through AbstractQoreNode::eval(), such as the method call
    of a QoreDotEvalOperatorNode; every other node is parse-initialized with parse_init_value(), which counts the levels
    of nesting (see QORE_EVAL_STACK_CHECK_INTERVAL)
*/
DLLLOCAL int parse_init_same_level(AbstractQoreNode* n, QoreValue& val, QoreParseContext& parse_context);

//! The interval of nesting at which the evaluation of an expression checks the stack
/** Evaluating an expression in the AST interpreter recurses with the nesting of the expression, which the parser
    accepts up to QORE_MAX_PARSE_DEPTH levels whatever the stack of the thread that runs the code.  Parse
    initialization (parse_init_value()) flags the nodes at every QORE_EVAL_STACK_CHECK_INTERVAL'th level of nesting
    with AbstractQoreNode::setEvalChecksStack(), and evaluating a flagged node checks the stack, so that at most this
    many levels of nesting are evaluated between two checks: their frames must fit in the stack guard
    (QORE_STACK_GUARD), as the frames of the deepest native call between two checks do.  Checking every node instead
    would cost several percent of the AST interpreter's time.
*/
constexpr unsigned QORE_EVAL_STACK_CHECK_INTERVAL = 16;

// since Qore 0.9.5
DLLLOCAL QoreValue q_call_static_method_args(QoreProgram* pgm, const QoreStringNode* class_name,
        const QoreStringNode* method, const QoreListNode* args, ExceptionSink* xsink);

DLLLOCAL QoreValue q_call_static_method_args(LexicalSemanticPolicy policy, QoreProgram* pgm,
    const QoreStringNode* class_name, const QoreStringNode* method, const QoreListNode* args, ExceptionSink* xsink);
DLLLOCAL q_func_t qore_get_lexical_object_builtin(q_func_t func);
DLLLOCAL q_method_t qore_get_lexical_program_method(q_method_t method);

//! returns true if a user or group ID given by a program fits in 32 bits, as a signed or an unsigned number
/** An ID that does not fit would designate another user or group when it is converted to uid_t or gid_t.  Negative
    numbers stand for the IDs at the end of the range: -1 for no change, and -2 for a system user on some platforms.
*/
static inline bool qore_is_user_group_id(int64 id) {
    return id >= std::numeric_limits<int32_t>::min() && id <= std::numeric_limits<uint32_t>::max();
}

//! raises an exception if a user or group ID does not fit in 32 bits (see qore_is_user_group_id())
/** @param err the exception code
    @param what the kind of ID for the description ("user ID" or "group ID")

    @return 0 for OK, -1 if an exception has been raised
*/
DLLLOCAL int qore_check_user_group_id(const char* err, const char* what, int64 id, ExceptionSink* xsink);

// returns true if the node needs to be scanned for recursive references or not
DLLLOCAL bool needs_scan(const AbstractQoreNode* n);
DLLLOCAL bool needs_scan(const QoreValue& v);
//! returns true if the list or hash \a n gives a new holder a copy (out of line; see qore_weak_shared())
DLLLOCAL bool qore_weak_shared_container(const AbstractQoreNode* n);
//! Fills the layout of the fields that JIT and AOT code test inline (qore_rt_value_layout, JITRuntime.h); called once
//! by qore_init(), before any code runs (qore#7850)
/** In a debug build of the library, the environment variable \c QORE_DEBUG_VALUE_LAYOUT_UNKNOWN leaves it unknown, so
    that the tests can check the code that takes the runtime helpers then.
*/
DLLLOCAL void qore_init_value_layout();
//! returns true if the list or hash \a n gives a local variable that it is stored in a copy (out of line; see
//! qore_weak_shared_local())
DLLLOCAL bool qore_weak_shared_local_container(const AbstractQoreNode* n);
//! returns true if \a n is a list or hash that a weak reference designates, whatever holds it (qore#7342)
DLLLOCAL bool qore_weak_designated_container(const AbstractQoreNode* n);
//! the number of the weak references to lists and hashes in the process (qore#7419)
/** A list or hash that a weak reference designates counts it (its weak holders), and this count is raised before and
    released after each container's (qore_weak_holder()); while it is zero, no container is weakly designated, and the
    share tests (qore_weak_shared(), qore_weak_shared_local()) are false without reading the container.  The share
    tests read it, and the count of the container, sequentially consistent, after the reference to the container that
    they test was taken: a weak assignment raises both, sequentially consistent, before it reads the reference count of
    the container in the window of its designation (QoreWeakSourceWord, qore#9615), which a reader that takes its
    reference without the lock of the variable is not ordered with otherwise
*/
//! set, once, by the first weak assignment or pin of a list or a hash as the target of a weak reference, and never
//! cleared: a store into a registered member or captured variable marks the pinned containers of the value that it
//! stores only if it is set (qore#8936), and a reader that needs a container that does not change tests the container
//! only if it is set (qore#9670): it treats a pinned container as a designated one (see qore_stable_view_needs_copy())
DLLLOCAL extern std::atomic<bool> qore_weak_ever_pinned;
DLLLOCAL extern std::atomic<unsigned> qore_weak_container_holders;

//! set, once, before a pinned list or hash comes to lie behind an opaque reference, and never cleared
/** The scan count of a container does not cover what it holds through an opaque reference, as the collector does not
    follow one.  The walks that look for the containers that weak references designate or designated leave out a
    container with no scan count only while this is not set (qore_weak_prune_by_scan_count()).  It is set by:
    - the creation of an opaque reference to a list or a hash that is pinned or holds a pinned container
      (QoreValue::makeOpaqueHash(), QoreValue::makeOpaqueList())
    - a weak assignment from an lvalue whose path has an opaque reference, before it pins the container
      (LValueHelper::pinWeakSource(), qore_ir_unique_container())
    - an operation on such an lvalue that leaves a pinned container in it (LValueHelper::noteBehindOpaque())

    It is not enough to set it with the first opaque reference to a list or a hash: HttpServer holds the information
    on its connections in such references, so that each process with an HTTP server would pay for it.

    A reader loads it after it has its reference to the value, as it loads qore_weak_ever_pinned, and both are
    sequentially consistent: a container is pinned where it is only if its lvalue holds it, and each container on the
    path to it, alone.  A thread that pins one either finds the reference of the reader, and pins a copy, or has set
    this before the reader loads it.  This is so for a reader that took its reference with the lock of the lvalue; one
    that reaches a container on the path through a weak reference takes no such lock.
*/
DLLLOCAL extern std::atomic<bool> qore_weak_behind_opaque;

//! sets qore_weak_behind_opaque
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_set_behind_opaque() noexcept;

//! sets qore_weak_behind_opaque if \a v, held or to be held by an opaque reference, is or holds a pinned list or hash
/** The caller has a reference to \a v from before the call, so that no other thread pins a container in it afterwards
    (it pins a copy).  It is set also if there is no memory for the search.

    @param v the value
    @param max_entries the most entries of containers to look at; if there are more, it is set without the answer, which
    is always safe
*/
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_find_behind_opaque(const QoreValue& v,
        size_t max_entries) noexcept;

//! calls qore_weak_find_behind_opaque() if the answer can change something
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void qore_weak_note_behind_opaque(const QoreValue& v,
        size_t max_entries = std::numeric_limits<size_t>::max()) noexcept {
    if (qore_weak_ever_pinned.load(std::memory_order_seq_cst)
            && !qore_weak_behind_opaque.load(std::memory_order_relaxed)) [[unlikely]] {
        qore_weak_find_behind_opaque(v, max_entries);
    }
}

//! returns true if a list or a hash with no scan count holds no pinned container; see qore_weak_behind_opaque
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_weak_prune_by_scan_count() noexcept {
    return !qore_weak_behind_opaque.load(std::memory_order_seq_cst);
}

//! Replaces in \a v each list and hash that a weak reference designates, and each container on the path to one, with a
//! copy, so that a value that is stored in a registered graph holds no container that a write through a weak reference
//! made outside the graph reaches without the rule of its owner (qore#8936); a top-level container is shared by the
//! rule of qore#7342, this makes it hold for the nested ones; returns -1 with the exception raised, and \a v unchanged.
//! Such a list or hash is copied with the lock of the changes through weak references held, as another thread can change
//! it; \a held gets what the walk gives up, which the caller releases with no lock held (qore#9701)
DLLLOCAL int qore_weak_target_detach(QoreValue& v, struct QoreWeakTargetHolder& held, ExceptionSink* xsink);

//! returns true if \a v is a list or hash that a new holder other than a local variable takes as a copy of its own: a
//! weak reference designates it (David, qore#7342: every share point copies it, also when nothing else holds it); the
//! tag and the type are tested inline
static QORE_INTERN_ALWAYS_INLINE bool qore_weak_shared(const QoreValue& v) {
    // QoreValue::getType() is not inline
    if (!v.isPlainPointer() || !qore_weak_container_holders.load(std::memory_order_seq_cst)) {
        return false;
    }
    const AbstractQoreNode* n = v.getPtr();
    qore_type_t t = n->getType();
    return (t == NT_HASH || t == NT_LIST) && qore_weak_shared_container(n);
}

//! returns true if \a v is a list or hash that a local variable that it is stored in takes as a copy of its own: a
//! weak reference designates it and another strong holder holds it; one that nothing else holds is moved, and the
//! weak references follow it (David, qore#7342)
static QORE_INTERN_ALWAYS_INLINE bool qore_weak_shared_local(const QoreValue& v) {
    if (!v.isPlainPointer() || !qore_weak_container_holders.load(std::memory_order_seq_cst)) {
        return false;
    }
    const AbstractQoreNode* n = v.getPtr();
    qore_type_t t = n->getType();
    return (t == NT_HASH || t == NT_LIST) && qore_weak_shared_local_container(n);
}
//! takes \a v, a list or hash that qore_weak_shared() is true for, and returns a copy of its own (qore#7342); the
//! values in it are shared
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) QoreValue qore_weak_share_copy(QoreValue v, ExceptionSink* xsink);
//! the value that a new holder stores: a list or hash that qore_weak_shared() is true for is replaced by a copy of its
//! own (qore#7342); returns true if the value stored needs a scan
/** A container that a weak reference designates needs a scan (a weak reference pins it); a container that a weak
    assignment holds a count of in the window of its designation is pinned only after the reference count is read
    (QoreWeakSourceWord, qore#9615), so the share is tested also for a node that does not need a scan, with the global
    count tested first inline
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_store_needs_scan(QoreValue& v) {
    // needs_scan() with the tags tested inline: only a node held as an ordinary reference, or an enum value, whose
    // member's value can be a node, can need a scan; an opaque reference and every other inline value cannot
    if (v.isPlainPointer()) {
        if (!needs_scan(v.getPtr())) {
            // a list or hash that a weak assignment is designating, not pinned yet: the store takes a copy, so that it
            // is not a new owner that the designation cannot see (qore#9615)
            if (qore_weak_shared(v)) [[unlikely]] {
                v = qore_weak_share_copy(v, nullptr);
                return needs_scan(v);
            }
            return false;
        }
    } else if (!v.isEnum() || !needs_scan(v)) {
        return false;
    }
    if (qore_weak_shared(v)) [[unlikely]] {
        v = qore_weak_share_copy(v, nullptr);
        return needs_scan(v);
    }
    return true;
}
//! the weak_holders word of a list or hash (qore_list_private::weak_holders, qore_hash_private::weak_holders): the
//! count of the weak references that designate the container in the low bits, the marks of the designation of the
//! container through a variable in the top three (qore#9615), and the mark of a container that was ever pinned below
//! them (#Pinned, qore#9670)
/** The marks of the designation are set only while the count is not zero, and the release of the last count clears them
    in the same step, so that the word without #Pinned is zero exactly when the count is: the share tests
    (qore_weak_shared(), and the inline test of JIT and AOT code) read it so.  #Pinned is never cleared: the tests of a
    reader that needs a container that does not change (QoreWeakReadGuard, QoreWeakReadSnapshot) read the whole word:
    they treat a container that was designated before as one that is (see qore_stable_view_needs_copy()).

    A container that weak references made from a variable that held it alone designate continuously is marked
    #Designated: a weak assignment from that variable designates it as it is, as the other references to it are held
    by its readers (the value of another weak assignment from the variable, a read through a weak reference to it or
    to a container that holds it, an iterator, a foreach loop, a function argument), also in other threads; a copy for
    the variable would leave every weak reference already made to it with the container that a reader holds, which is
    freed when the reader releases it.

    The designation runs in a window that the weak assignment opens (open()) while it holds a count (hold()), before
    it reads the reference count of the container, and closes (close()) once it has decided:
    - a reader takes a reference without touching the word, so it never keeps a container that the window finds
      held by the variable alone from being designated;
    - a new owner does: a share of the container itself (an assignment, an argument, a return, a store in a
      container) gives the new owner a copy while the count is not zero (qore_weak_shared(), qore#7342), also for a
      container that is not pinned yet; every store that does not test the share (the stores of a shallow copy of a
      container that holds it, see qore_weak_source_share()) sets #Copied after it took its reference (share()),
      which clears #Designated and keeps an open window from designating the container.
    The reference count increment of a new owner and its read of the word, and the hold and the read of the reference
    count of the designation, are sequentially consistent: either the designation sees the reference of the new owner
    and does not designate the container (the variable gets a copy, as when it was not designated), or the new owner
    sees the count and copies the container or sets #Copied, which keeps the window from designating it.  Opening the
    window clears #Copied, as an owner that set it before is seen by the reference count that the designation reads
    after, if it still holds the container.  A window is open for one weak assignment at a time (#Window): two of them
    are made only from two variables that hold the container, so neither can designate it, and the one that closes
    without designating the container sets #Copied, so that the clear of another window cannot hide an owner.

    A container that is not #Designated (the first weak assignment from the variable, and the first after a new owner
    set #Copied, also once that owner has released it) is designated only by a window that finds the variable its only
    holder: the reference count cannot tell a reader from an owner, so a reader then gives the variable a copy, and the
    weak references made before stay with the container that the reader holds.  Neither readers nor the owners that
    take a reference without the share test are tracked; making the weak references of a container follow the copy
    that the variable takes would remove this case.
*/
struct QoreWeakSourceWord {
    //! the container has had a single owner, the variable that a weak assignment made a weak reference from, since
    //! the weak assignment found it so, besides its readers
    static constexpr unsigned Designated = 1u << 31;
    //! a new owner took a reference to the container without the share test since the window was opened (share())
    static constexpr unsigned Copied = 1u << 30;
    //! a weak assignment is deciding whether the container is designated (open(), close())
    static constexpr unsigned Window = 1u << 29;
    //! the container was pinned (qore_weak_target_pin()); never cleared (qore#9670)
    static constexpr unsigned Pinned = 1u << 28;
    //! all marks
    static constexpr unsigned Marks = Designated | Copied | Window | Pinned;

    //! raises the count for a weak reference
    DLLLOCAL static void add(std::atomic<unsigned>& w) {
#ifndef NDEBUG
        unsigned old =
#endif
        w.fetch_add(1, std::memory_order_relaxed);
        // the count never reaches the marks
        assert((old & ~Marks) < Pinned - 1);
    }

    //! releases a count; the release of the last one clears the marks in the same step
    DLLLOCAL static void release(std::atomic<unsigned>& w) {
        unsigned old = w.load(std::memory_order_relaxed);
        unsigned nv;
        do {
            assert(old & ~Marks);
            // the weak assignment that opened a window holds a count until it has closed it: the release of the last
            // count, which clears the marks, never finds a window open, so the word without #Pinned is zero exactly
            // when the count is also while a window is open
            assert((old & ~Marks) != 1 || !(old & Window));
            nv = (old & ~Marks) == 1 ? (old & Pinned) : old - 1;
            // a thread that sees no count any more sees each reference that the holder of the weak reference has made
            // from it (see qore_hash_private::weakShared())
        } while (!w.compare_exchange_weak(old, nv, std::memory_order_release, std::memory_order_relaxed));
    }

    //! marks the container as pinned (qore#9670)
    DLLLOCAL static void pin(std::atomic<unsigned>& w) {
        // tested first, so that a further pin does not write the cache line
        if (!(w.load(std::memory_order_relaxed) & Pinned)) {
            w.fetch_or(Pinned, std::memory_order_seq_cst);
        }
    }

    //! returns true if weak references designate the container, or a weak assignment is deciding whether one does
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE bool counted(const std::atomic<unsigned>& w) {
        return w.load(std::memory_order_seq_cst) & ~Pinned;
    }

    //! raises the count for a weak assignment from a variable; returns true if the container is #Designated
    DLLLOCAL static bool hold(std::atomic<unsigned>& w) {
        unsigned old = w.fetch_add(1, std::memory_order_seq_cst);
        // the count never reaches the marks
        assert((old & ~Marks) < Pinned - 1);
        return old & Designated;
    }

    //! opens the window of a designation, before the reference count of the container is read; clears #Copied
    /** @return false if another window is open or the container is designated, in which case none is opened
    */
    DLLLOCAL static bool open(std::atomic<unsigned>& w) {
        unsigned old = w.load(std::memory_order_relaxed);
        do {
            assert(old & ~Marks);
            if (old & (Window | Designated)) {
                return false;
            }
        } while (!w.compare_exchange_weak(old, (old | Window) & ~Copied, std::memory_order_seq_cst,
            std::memory_order_relaxed));
        return true;
    }

    //! closes the window that open() opened
    /** @param unique true if the variable held the container alone when the reference count was read in the window:
        the container is then marked #Designated unless a new owner set #Copied meanwhile; false if it did not: #Copied
        is set, as another owner can hold it

        @return true if the container is designated
    */
    DLLLOCAL static bool close(std::atomic<unsigned>& w, bool unique) {
        unsigned old = w.load(std::memory_order_relaxed);
        unsigned nv;
        do {
            assert(old & Window);
            nv = old & ~Window;
            if (!unique) {
                nv |= Copied;
            } else if (!(old & Copied)) {
                nv |= Designated;
            }
        } while (!w.compare_exchange_weak(old, nv, std::memory_order_seq_cst, std::memory_order_relaxed));
        return nv & Designated;
    }

    //! marks a copy that a weak assignment made for the variable as #Designated, unless a new owner set #Copied or a
    //! window is open; the count of the copy was held before the copy was stored in the variable
    DLLLOCAL static bool designateCopy(std::atomic<unsigned>& w) {
        unsigned old = w.load(std::memory_order_relaxed);
        do {
            assert(old & ~Marks);
            if (old & (Window | Copied)) {
                return false;
            }
        } while (!w.compare_exchange_weak(old, old | Designated, std::memory_order_seq_cst,
            std::memory_order_relaxed));
        return true;
    }

    //! records a new owner that took a reference to the container without the share test (#Copied), after it took
    //! the reference: clears #Designated and keeps an open window from designating the container; nothing is done
    //! when the count is zero
    DLLLOCAL static void share(std::atomic<unsigned>& w) {
        unsigned old = w.load(std::memory_order_seq_cst);
        while (old & ~Marks) {
            unsigned nv = (old | Copied) & ~Designated;
            if (nv == old || w.compare_exchange_weak(old, nv, std::memory_order_seq_cst)) {
                return;
            }
        }
    }
};

//! raises (\a dt = 1) or releases (\a dt = -1) the count of the weak references that designate the list or hash
//! \a n (qore#7342)
DLLLOCAL void qore_weak_holder(const AbstractQoreNode* n, int dt);
//! documented in QoreClassIntern.h
DLLLOCAL extern std::atomic<bool> qore_sandbox_seen_flag;
//! the decision of qore_weak_reference_by_sandbox() in a process that has seen a sandbox
DLLLOCAL bool qore_weak_reference_by_sandbox_intern();
//! returns true if the weak reference to a list or a hash that the thread makes now is made for code that a sandbox
//! governs (qore#9599)
/** Any sandbox counts, also a trusted one, and also if the code of the host that the sandboxed code called makes the
    weak reference.  Fails closed: true if the governing sandbox cannot be resolved.
*/
static inline bool qore_weak_reference_by_sandbox() {
    // inline: no sandbox was ever seen in most processes, and one load decides (see qore_sandbox_seen())
    return __builtin_expect(qore_sandbox_seen_flag.load(std::memory_order_acquire), 0)
        && qore_weak_reference_by_sandbox_intern();
}
//! returns true if \a v is a weak reference to a list or a hash that was made for code that a sandbox governs, or that
//! was made from such a weak reference (qore#9599)
DLLLOCAL bool qore_weak_reference_is_sandbox_made(const QoreValue v);
//! raises the count of the weak references that designate the list or hash \a n for a weak assignment from the
//! variable that holds it, and returns true if it is designated through the variable (QoreWeakSourceWord::Designated,
//! qore#9615)
/** The count is raised in the same step as the mark is read, before the reference count of the container is read,
    and it is released only after the weak reference of the assignment is made (QoreWeakSourceHold), so that the
    release of the last weak reference to it in another thread meanwhile, after which another owner can share it as
    any other value, cannot clear the mark before the weak reference is made.  The global count
    (qore_weak_container_holders) is raised first.  Released with qore_weak_source_unhold().
*/
DLLLOCAL bool qore_weak_source_hold(const AbstractQoreNode* n);

//! releases the count that qore_weak_source_hold() or qore_weak_source_hold_counted() raised
DLLLOCAL void qore_weak_source_unhold(const AbstractQoreNode* n);

//! raises the count of the list or hash \a n, as qore_weak_source_hold(), if a weak reference that exists designates it
/** For a source that is not decided on by its variable (see LValueHelper::pinWeakSource()): a container that no weak
    reference designates now can have readers that found it so and read it without a guard, and gets no first one there
    (qore#9670).  The count that another weak assignment holds is not enough: it can still find the container shared
    and designate a copy.  The count is raised before the weak references are looked for: if there is one, the count
    has not been zero since it was made, and will not be until the caller has made its own.

    @return false if no weak reference designates the container; nothing is held then
*/
DLLLOCAL bool qore_weak_source_hold_counted(const AbstractQoreNode* n);
//! opens the window of the designation of the list or hash \a n, which the caller holds a count of (see
//! QoreWeakSourceWord::open(), qore#9615)
DLLLOCAL bool qore_weak_source_open(const AbstractQoreNode* n);
//! closes the window of the designation of the list or hash \a n (see QoreWeakSourceWord::close(), qore#9615)
/** With \a unique = true, the caller found the variable its only holder in the window, under the variable's lock or
    in a local variable of its own thread, and it is pinned (qore_weak_target_pin()).

    @return true if the container is designated
*/
DLLLOCAL bool qore_weak_source_close(const AbstractQoreNode* n, bool unique);
//! marks the list or hash \a n, a copy that a weak assignment made for the variable and held a count of before it
//! stored it there, as designated (see QoreWeakSourceWord::designateCopy(), qore#9615); it is pinned
DLLLOCAL bool qore_weak_source_designate_copy(const AbstractQoreNode* n);
//! records the new owner of the list or hash \a n that a store without the share test gives it, after the reference
//! of the new owner was taken (QoreWeakSourceWord::share(), qore#9615); a value of another type is ignored
/** These stores are:
    - the stores of a shallow copy of a container that holds it (the copy-on-write of a path through a parent that
      two owners share, an object's copy(), the copies of a list or hash made by +, sort and other operators and
      functions): qore_list_private::initEntryShared(), qore_hash_private::setNewMemberValue(),
      QoreListNode::reverse();
    - the initialization of a hashdecl hash from a hash (a cast, a constructor argument) and the default values of
      hashdecl and class members: typed_hash_decl_private::initHashInternImpl(), the member initialization of
      QoreClass.cpp;
    - QoreListNode::insert() and qore_list_private::swap() of the C++ API;
    a move of an entry from one container to another (qore_list_private::pushInternShared()) records it as well, which
    is only conservative.
*/
DLLLOCAL void qore_weak_source_share_container(const AbstractQoreNode* n);
//! qore_weak_source_share_container() for any value that a store without the share test stores, with the global
//! count of weak references tested first, inline (qore#9615)
/** Called for every value, not only for one that needs a scan: the container of a designation is pinned only after
    the reference count is read.  The global count (qore_weak_container_holders) is raised before the count of a
    container by a weak assignment and read here after the reference of the new owner was taken, both sequentially
    consistent: while it is zero, no window is open that the new owner could hide from.
*/
DLLLOCAL inline void qore_weak_source_share(const QoreValue& v) {
    // the global count first: it is zero unless a weak reference to a container exists, and the store then costs a
    // load and a branch
    if (!qore_weak_container_holders.load(std::memory_order_seq_cst)) [[likely]] {
        return;
    }
    // the tag and the type are tested inline (QoreValue::getType() is not inline); an opaque reference to a hash
    // (QoreValue::makeOpaqueHash()) owns it as a pointer does
    if (!v.isPointer()) {
        return;
    }
    const AbstractQoreNode* n = v.getPtr();
    qore_type_t t = n->getType();
    if (t == NT_LIST || t == NT_HASH) {
        qore_weak_source_share_container(n);
    }
}

#ifdef DEBUG
//! the point of a weak assignment that found its source designated, before its weak reference is made; runs the hook
//! of dbg_hold_weak_source_copy() ("designated list" or "designated hash", qore#9615)
DLLLOCAL void qore_dbg_weak_source_designated_point(const AbstractQoreNode* n);
//! the point of a weak assignment that found its source held by the variable alone in the window of its designation,
//! before it pins it; runs the hook of dbg_hold_weak_source_copy() ("unique list" or "unique hash", qore#9615)
DLLLOCAL void qore_dbg_weak_source_unique_point(const AbstractQoreNode* n);
//! the point of a weak assignment that found its source held by the variable alone in the window of its designation
//! (or made it as a copy), after it pinned it and before it marks it (qore_weak_source_close(),
//! qore_weak_source_designate_copy()); runs the hook of dbg_hold_weak_source_copy() ("designating list" or
//! "designating hash", qore#9615)
DLLLOCAL void qore_dbg_weak_source_designating_point(const AbstractQoreNode* n);
//! the points of a change made with the lock of the changes through weak references held, and the one before a
//! container of a registered graph is copied with it; runs the hook of dbg_hold_locked_change() ("member", "list",
//! "hash" or "copy")
DLLLOCAL void qore_dbg_locked_change_point(const char* point);
//! returns the weak_holders word of the list or hash \a n (QoreWeakSourceWord): the count of the weak references that
//! designate it and the marks; for dbg_weak_source_word() (qore#9615)
DLLLOCAL unsigned qore_dbg_weak_source_word(const AbstractQoreNode* n);
#endif

//! a count of the weak references that designate the source of a weak assignment, held until the weak reference of
//! the assignment is made, and the window of its designation (qore#9615)
/** The count is taken before the decision whether the container that the variable holds is designated as it is or
    copied, and it is released after the weak reference is made, which keeps the count from zero meanwhile: another
    owner cannot share the container without a copy before the weak reference designates it.  Destroyed while the
    container is held (by the variable, under the lock of the lvalue helper that made the decision, or by a local
    variable of the thread); a window that is still open then is closed without a designation.
*/
class QoreWeakSourceHold {
public:
    DLLLOCAL QoreWeakSourceHold() = default;

    DLLLOCAL QoreWeakSourceHold(QoreWeakSourceHold&& old) noexcept : n(old.n), window(old.window) {
        old.n = nullptr;
        old.window = false;
    }

    DLLLOCAL QoreWeakSourceHold& operator=(QoreWeakSourceHold&& old) noexcept {
        if (this != &old) {
            release();
            n = old.n;
            window = old.window;
            old.n = nullptr;
            old.window = false;
        }
        return *this;
    }

    QoreWeakSourceHold(const QoreWeakSourceHold&) = delete;
    QoreWeakSourceHold& operator=(const QoreWeakSourceHold&) = delete;

    DLLLOCAL ~QoreWeakSourceHold() {
        release();
    }

    //! takes the count for the list or hash \a c; returns true if it is designated (see qore_weak_source_hold())
    DLLLOCAL bool take(const AbstractQoreNode* c) {
        assert(!n);
        n = c;
        return qore_weak_source_hold(c);
    }

    //! takes the count for the list or hash \a c if a weak reference that exists designates it; returns false, with
    //! nothing held, if none does (see qore_weak_source_hold_counted())
    DLLLOCAL bool takeCounted(const AbstractQoreNode* c) {
        assert(!n);
        if (!qore_weak_source_hold_counted(c)) {
            return false;
        }
        n = c;
        return true;
    }

    //! takes over the count for the list or hash \a c that another hold gave up (leave())
    DLLLOCAL void adopt(const AbstractQoreNode* c) noexcept {
        assert(!n);
        n = c;
    }

    //! opens the window of the designation of the container (qore_weak_source_open()), before the reference count of
    //! the container is read
    DLLLOCAL void open() {
        assert(n && !window);
        window = qore_weak_source_open(n);
    }

    //! closes the window of the designation, if one is open (qore_weak_source_close()); returns true if the
    //! container is designated
    DLLLOCAL bool close(bool unique) {
        if (!window) {
            return false;
        }
        window = false;
        return qore_weak_source_close(n, unique);
    }

    //! marks the copy that the count is held for as designated (qore_weak_source_designate_copy())
    DLLLOCAL bool designateCopy() {
        assert(n && !window);
        return qore_weak_source_designate_copy(n);
    }

    //! releases the count, if one is held, after it closed an open window without a designation
    DLLLOCAL void release() noexcept {
        if (n) {
            if (window) {
                window = false;
                qore_weak_source_close(n, false);
            }
            qore_weak_source_unhold(n);
            n = nullptr;
        }
    }

    //! returns the container that the count is held for, and gives up the count (the caller releases it); no window
    //! is open
    DLLLOCAL const AbstractQoreNode* leave() noexcept {
        assert(!window);
        const AbstractQoreNode* rv = n;
        n = nullptr;
        return rv;
    }

    //! returns the container that the count is held for, if any
    DLLLOCAL const AbstractQoreNode* get() const noexcept {
        return n;
    }

private:
    const AbstractQoreNode* n = nullptr;
    //! true while the window of the designation of the container is open (open())
    bool window = false;
};

//! takes and releases the lock of the changes through weak references (qore_weak_write_lock(), QoreForkHandlers.h) for
//! QoreWeakReadGuard; out of line, as only containers that weak references designate need them
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_read_lock();
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_read_unlock() noexcept;

//! how often the calling thread holds the lock of the changes through weak references (qore_weak_write_lock())
/** Counted as well while the check of a store hands its releases over with the lock of an lvalue alone
    (LValueHelper::CheckReleaseScope)
*/
DLLLOCAL extern thread_local constinit unsigned qore_weak_lock_depth;

class RObject;

//! hands the release of a reference to an object or a captured variable over to the end of the lock of the changes
//! through weak references, which the calling thread holds (qore_weak_lock_depth)
/** The release can wait for the locks of other objects, scan and run a destructor, and every thread that reads a
    designated container waits for the lock.

    Called on the paths of the release that have something to decide (qore_object_private::customDerefSlow(),
    ClosureVarValue::derefSlow()).  The release goes on where it was, as if the thread had been interrupted there: an
    lvalue helper makes it after its own locks; the end of a QoreWeakReadGuard makes it at once, if no helper of the
    thread does.

    @param obj the object or the variable, kept allocated until then
    @param closure_var true for a ClosureVarValue, false for a qore_object_private
    @param real see RObject::tryFastDeref()
    @param fast the result of RObject::tryFastDeref()

    @return false if there is no memory to note it, and the reserve of the thread for this case is full: the caller
    makes the release
*/
DLLLOCAL __attribute__((cold)) bool qore_weak_defer_release(RObject* obj, bool closure_var, bool real,
        int fast) noexcept;

//! the depth of containers that qore_weak_target_detach() copies recursively; a value nested deeper is refused
#define QORE_WEAK_DETACH_MAX_DEPTH 256

//! keeps the changes that other threads make through weak references out of a list or hash while a new value is made
//! from it: the lock of these changes is held if a weak reference designates the container (qore#9670)
/** Such a change is made in place, whatever holds the container, so a reference to it does not keep it as it is, while
    everything else that changes a container that has another holder copies it first.  The caller holds a reference to
    the container that it took before: a container that nothing designates then is not designated while another holds it
    (see QoreWeakSourceWord), so it needs no lock.

    No code that can run Qore code or take the lock of a variable or an object runs while the guard exists: the values
    are referenced or copied only.  A reference to an object that is given up meanwhile is released when the lock is
    (qore_weak_defer_release()).
*/
class QoreWeakReadGuard {
public:
    //! \a holders is the weak_holders word of the container
    DLLLOCAL explicit QORE_INTERN_ALWAYS_INLINE QoreWeakReadGuard(const std::atomic<unsigned>& holders)
            : locked(holders.load(std::memory_order_seq_cst)) {
        if (locked) [[unlikely]] {
            qore_weak_read_lock();
        }
    }

    //! takes the lock if \a lock is true: for a walk over containers that weak references may designate
    DLLLOCAL explicit QoreWeakReadGuard(bool lock) : locked(lock) {
        if (locked) {
            qore_weak_read_lock();
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreWeakReadGuard() {
        if (locked) [[unlikely]] {
            qore_weak_read_unlock();
        }
    }

    //! true if weak references designate the container
    DLLLOCAL bool isLocked() const {
        return locked;
    }

    QoreWeakReadGuard(const QoreWeakReadGuard&) = delete;
    QoreWeakReadGuard& operator=(const QoreWeakReadGuard&) = delete;

private:
    const bool locked;
};

//! releases \a copy, the copy of a container that QoreWeakReadSnapshot made; \a xsink can be nullptr
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_release_copy(AbstractQoreNode* copy,
        ExceptionSink* xsink);

//! gives an operation that reads a whole list or hash, and can run other code meanwhile, a container that does not
//! change
/** A list or hash that weak references designate is changed in place by them, whatever holds it, and the lock of these
    changes (QoreWeakReadGuard) cannot be held while Qore code, a conversion or the release of a value runs.  This class
    gives a copy of such a container, which is released with this object, and any other container itself: no copy is
    made then, as everything else that changes a container that has another holder copies it first (qore#9670).

    The values in the copy are shared, so a list or hash in it that weak references designate can still change: a walk
    into the nested containers uses this class for each of them.  The caller holds a reference to the container, or
    borrows it from a holder that keeps it, while this object exists.

    @tparam T the container: QoreListNode or QoreHashNode
    @tparam P its private class: qore_list_private or qore_hash_private
*/
template <class T, class P>
class QoreWeakReadSnapshot {
public:
    //! \a node can be nullptr; \a xsink is for the release of the copy
    /** The copy can hold the last reference to a value that was removed from the container meanwhile, so its release
        can run destructors, whose exceptions are raised in \a xsink.  It is optional, as in the comparison API: without
        it, an exception of a destructor is reported as an unhandled exception.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreWeakReadSnapshot(const T* node, ExceptionSink* xsink)
            : node(node), copy(node ? P::get(*node)->copyIfDesignated() : nullptr), xsink(xsink) {
        if (copy) [[unlikely]] {
            this->node = copy;
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreWeakReadSnapshot() {
        if (copy) [[unlikely]] {
            qore_weak_release_copy(copy, xsink);
        }
    }

    DLLLOCAL const T* operator*() const {
        return node;
    }

    DLLLOCAL const T* operator->() const {
        return node;
    }

    QoreWeakReadSnapshot(const QoreWeakReadSnapshot&) = delete;
    QoreWeakReadSnapshot& operator=(const QoreWeakReadSnapshot&) = delete;

private:
    const T* node;
    T* const copy;
    ExceptionSink* const xsink;
};

//! compares two lists as far as this runs no code, with the lock of the changes through weak references (qore#9670)
/** Most comparisons of designated containers need no copy (see QoreWeakReadSnapshot) then: the sizes are different, or
    the elements up to the first different one are ints, floats and short strings, which compare in the same way in a
    soft and in a hard comparison.

    @return 1 if the lists are equal, 0 if they are not equal, -1 if an element must be compared in another way
*/
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) int qore_weak_compare_lists(const QoreListNode* l,
        const QoreListNode* r);
//! as qore_weak_compare_lists(), for the members of two hashes; the order of the members makes no difference
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) int qore_weak_compare_hashes(const QoreHashNode* l,
        const QoreHashNode* r);

//! compares two values if they are ints, floats, or short strings with the same bits
/** It gives the result that the generic soft and hard comparisons give: two ints are compared as ints, two floats as
    floats (so that NaN is not equal to anything, itself included), and two inline short strings with the same bits are
    the same UTF-8 string.

    @param l the left value
    @param r the right value
    @param rc set to the result of the comparison if the function returns true

    @return true if the values were compared and \a rc is the result, false if they must be compared in another way
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_equal_same_scalar(const QoreValue& l, const QoreValue& r, bool& rc) {
    if (l.isInt()) {
        if (r.isInt()) {
            rc = l.getInt() == r.getInt();
            return true;
        }
        return false;
    }
    if (l.isFloat()) {
        if (r.isFloat()) {
            rc = l.getDouble() == r.getDouble();
            return true;
        }
        return false;
    }
    // short strings with different bits can be equal after conversion; the generic comparison decides then
    if (l.isShortString() && r.isShortString() && l.shortStringEquals(r)) {
        rc = true;
        return true;
    }
    return false;
}

//! returns a copy of \a l and releases \a l if weak references designate it, otherwise \a l: see qore_weak_loop_list()
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) QoreListNode* qore_weak_loop_list_designated(QoreListNode* l,
        ExceptionSink* xsink);
//! as qore_weak_loop_list_designated(), for a hash
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) QoreHashNode* qore_weak_loop_hash_designated(QoreHashNode* h,
        ExceptionSink* xsink);

//! returns the list that a loop over \a l walks: \a l, or a copy if weak references designate it
/** A loop walks the contents that the container has when the loop starts, whatever the loop's code and other threads
    change through a weak reference, as it does for every other change of the container (qore#9670).

    @param l the list, whose reference the loop owns; can be nullptr
    @param xsink for the release of \a l if it is replaced; it is optional

    @return the list to walk, whose reference the loop owns
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreListNode* qore_weak_loop_list(QoreListNode* l, ExceptionSink* xsink) {
    return qore_weak_ever_pinned.load(std::memory_order_seq_cst) ? qore_weak_loop_list_designated(l, xsink) : l;
}

//! gives \a seq, the sequence whose elements a loop reads by index, a copy if it is a list that weak references
//! designate (see qore_weak_loop_list())
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void qore_weak_loop_sequence_designated(ValueEvalRefHolder& seq);

//! qore_weak_loop_sequence_designated() if there is a designated container
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void qore_weak_loop_sequence(ValueEvalRefHolder& seq) {
    if (qore_weak_ever_pinned.load(std::memory_order_seq_cst)) {
        qore_weak_loop_sequence_designated(seq);
    }
}

//! as qore_weak_loop_list(), for a hash
DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreHashNode* qore_weak_loop_hash(QoreHashNode* h, ExceptionSink* xsink) {
    return qore_weak_ever_pinned.load(std::memory_order_seq_cst) ? qore_weak_loop_hash_designated(h, xsink) : h;
}

//! qore_weak_loop_hash_of_lists() if a container was ever designated
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) QoreHashNode* qore_weak_loop_hash_of_lists_designated(
        QoreHashNode* h);

//! as qore_weak_loop_hash(), for a loop that walks the lists in the hash together: they are not changed either
/** @param h the hash, whose reference the loop owns; can be nullptr

    @return the hash to walk, whose reference the loop owns
*/
DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreHashNode* qore_weak_loop_hash_of_lists(QoreHashNode* h) {
    return qore_weak_ever_pinned.load(std::memory_order_seq_cst) ? qore_weak_loop_hash_of_lists_designated(h) : h;
}

//! returns the code of the error in \a xsink if it is that of the thread that ran the code, or nullptr
/** The thread was cancelled, its Program was interrupted, or it reached a limit of its sandbox or its stack: this says
    nothing about the value that the code worked on, such as the initializer of a constant, which another thread can
    still compute, or a value that is converted
*/
DLLLOCAL const char* qore_thread_error_code(ExceptionSink& xsink);

//! replaces \a v, which the caller owns, by a copy that no weak reference can change, at any depth, if one can
/** For code that reads the whole value while other code runs (qore#9670); without a designated container this is one
    test of the global count.

    @param designated_copies if set, gets the copies made of the lists and hashes that weak references designate, for
    QoreWeakCopyHolders; the new value of \a v holds them.  It has no meaning if an exception is raised

    @return 0 for OK, -1 with an exception raised, and \a v unchanged
*/
DLLLOCAL int qore_weak_read_value(QoreValue& v, ExceptionSink* xsink,
        std::vector<AbstractQoreNode*>* designated_copies = nullptr);

//! while it exists, the copies that qore_weak_read_value() gave count as designated by a weak reference
/** The conversion of a copied value stores the lists and hashes that it does not change again, and each kind of store
    decides whether the new holder gets a copy of its own of a designated one (qore_store_needs_scan(), qore#7342).
    With a count of its own on each of these copies, the conversion makes the same copies as one of the value itself
    (qore#9670).  A copy that counts so need not be pinned, unlike a container that a weak reference designates.

    The copies must be held by another reference until this object is destroyed.
*/
class QoreWeakCopyHolders {
public:
    DLLLOCAL explicit QoreWeakCopyHolders(const std::vector<AbstractQoreNode*>& copies);
    DLLLOCAL ~QoreWeakCopyHolders();

    QoreWeakCopyHolders(const QoreWeakCopyHolders&) = delete;
    QoreWeakCopyHolders& operator=(const QoreWeakCopyHolders&) = delete;

private:
    const std::vector<AbstractQoreNode*>& copies;
};

//! returns true if \a v still holds what \a copy, which qore_weak_read_value() made of it, was copied from (qore#9670)
/** @return false also with an exception raised (the thread was cancelled, a limit has passed or memory is missing)
*/
DLLLOCAL bool qore_weak_read_value_unchanged(QoreValue v, QoreValue copy, ExceptionSink* xsink);

//! lets \a converted, a conversion of \a copy that the caller owns, hold the lists and hashes of \a v itself
/** \a copy is the copy of \a v made by qore_weak_read_value(); a list or a hash that the conversion left as it was
    keeps its identity then, and so the weak references that designate it, as in a conversion made in place (qore#9670).
    Where such a conversion gives the converted value a copy of its own, it has one already (QoreWeakCopyHolders), or it
    gets one here if the weak reference was taken after \a v was copied.  Lists and hashes below one that is kept are
    shared with \a v, as in a store made after the weak reference was taken.

    Nothing is done if \a v was changed after it was copied: the converted value has the lists and hashes of the copy
    then, and a weak reference in it to a list or a hash of the value itself designates the one of the copy, which can
    be gone after the store.

    @param designated_copies the copies of lists and hashes that qore_weak_read_value() gave with \a copy

    @return 0 for OK, -1 with an exception raised
*/
DLLLOCAL int qore_weak_restore_containers(QoreValue& converted, QoreValue v, QoreValue copy,
        const std::vector<AbstractQoreNode*>& designated_copies, ExceptionSink* xsink);

//! Raises the publication generation if a check of a published value that may mark objects started at the current
//! one (qore#8992); called after a weak reference to a list or a hash was taken (its weak holder count raised), as the
//! container can then be changed in place, without a write of the members of the object that holds it (see
//! qore_publication_note_change() in QoreObjectIntern.h)
DLLLOCAL void qore_publication_note_weak_holder();
//! pins a list or hash that a weak reference designates (qore#7318); another value is left as it is
/** The caller makes sure that the holders of the container count it as needing a scan: the container is held by
    nothing but a variable, or the lvalue helper whose path holds it writes the change up the path
*/
DLLLOCAL void qore_weak_target_pin(const QoreValue& v);
//! returns the list or hash that a weak assignment of \a v designates (qore#7318), with a reference of its own
/** \a v itself if a weak reference designates it now, otherwise a copy of \a v, which is pinned: the container of an
    expression can have holders that a pin would not count right, and a weak reference made from an expression
    designates a value of its own.  That a weak reference designated it before (the container stays pinned) is not
    enough: threads that found it without weak references can be reading it without a guard (qore#9670).

    A source that was made unique through a path or in a variable is always returned as it is: it is held weakly from
    the step that made it unique (QoreWeakSourceHold, then the weak reference of qore_weak_assignment_source()) until
    after this call, so that a weak reference designates it.

    A value of another type is returned with a new reference.

    @param v the value
    @param hold holds nothing; takes the count of the container if this is \a v itself, which the caller
    releases once it has made the weak reference: the last other one can be released meanwhile
*/
DLLLOCAL QoreValue qore_weak_source_container(const QoreValue& v, QoreWeakSourceHold& hold);
//! pins \a copy if \a orig, which it is a copy-on-write copy of, is pinned (qore#7318); marks it as part of a
//! registered graph if \a orig is and \a registered_path is true, as the copy then replaces \a orig in that graph
//! (qore#8936): a copy that code made of a container of the graph for itself is not part of it
DLLLOCAL void qore_weak_target_pin_copy(const AbstractQoreNode* orig, const AbstractQoreNode* copy,
    bool registered_path);
//! returns true if \a n is a list or a hash that a weak reference pinned (qore#7318)
DLLLOCAL bool qore_weak_target_is_pinned(const AbstractQoreNode* n);
//! marks every pinned list and hash of the value \a v as part of a registered graph (qore#8936), not following
//! objects or weak references; may throw std::bad_alloc, with the containers that it reached marked
DLLLOCAL void qore_weak_target_mark_pinned_graph(const QoreValue& v);
//! marks the pinned list or hash \a v as part of a registered graph (qore#8936): a write through a weak reference to
//! it applies the rule of its owner (see LValueHelper::lockWeakList()); another value is left as it is
DLLLOCAL void qore_weak_target_mark_registered(const QoreValue& v);
//! marks the list or hash \a v as part of a registered graph if a weak reference pinned it (qore#8936): the walk that
//! marks a registered graph reaches it; another value is left as it is
DLLLOCAL void qore_weak_target_mark_registered_if_pinned(const QoreValue& v);

//! Marks a list or a hash as reached by a process-wide registration or a publication (qore#6948)
/** Code that a sandbox governs cannot change such a container through a weak reference (see
    LValueHelper::lockWeakHash()): a weak reference is the only reference that shares a container with its holder, and
    a change made through it passes no check of the holder; any other node is ignored
*/
DLLLOCAL void qore_container_mark_registered(const AbstractQoreNode* n);

//! Marks a list or a hash that a public member of an object with the rule of lent objects reaches (qore#9701)
/** As qore_container_mark_registered(), code that a sandbox governs cannot change it through a weak reference.  A mark
    of its own: other code changes it in place, with the lock of the changes through weak references held, as before,
    which the walks of the values for such objects wait for (qore_weak_designated_snapshot())
*/
DLLLOCAL void qore_container_mark_lent(const AbstractQoreNode* n);

//! Returns true if \a n is a list or a hash that qore_container_mark_lent() marked (qore#9701)
DLLLOCAL bool qore_container_is_lent(const AbstractQoreNode* n);

//! The values that qore_lent_value_prepare() read through weak references, copied or replaced
/** Each one is held with a reference, which can be the last one when it is released: destroyed with no lock held
*/
struct QoreWeakTargetHolder {
    ExceptionSink* xsink;
    std::vector<QoreValue> values;

    DLLLOCAL explicit QoreWeakTargetHolder(ExceptionSink* xsink) : xsink(xsink) {
    }

    QoreWeakTargetHolder(const QoreWeakTargetHolder&) = delete;
    QoreWeakTargetHolder& operator=(const QoreWeakTargetHolder&) = delete;

    //! returns a new entry, to be set to a referenced value; may throw std::bad_alloc
    DLLLOCAL QoreValue& add() {
        values.push_back(QoreValue());
        return values.back();
    }

    //! takes the reference of \a v; without memory for the entry, it is released here
    DLLLOCAL void keep(QoreValue v) {
        try {
            values.push_back(v);
        } catch (std::bad_alloc&) {
            v.discard(xsink);
        }
    }

    //! returns the list or hash \a n, or a copy of it, which this object holds, if weak references designate it
    /** For a walk that borrows the values in it, which another thread could remove from it through a weak reference
        meanwhile (qore#9670); may throw std::bad_alloc
    */
    DLLLOCAL const AbstractQoreNode* readable(const AbstractQoreNode* n);

    DLLLOCAL ~QoreWeakTargetHolder() {
        for (QoreValue& v : values) {
            v.discard(xsink);
        }
    }
};

//! Prepares \a v, which is stored in a public member of an object with the rule of lent objects (qore#9701)
/** The object's public members hold only lists and hashes that no other code changes: a list or a hash of the value
    that a weak reference designates is replaced with a copy, and so is each weak reference to a list or a hash, also
    inside those, as the holder of what it designates changes that without the object.  A value whose weak references
    form a cycle is refused

    @param v the value, owned by the caller; replaced with the value to store
    @param held what the walk read, copied or replaced, which the caller releases with no lock held
    @return 0 if \a v can be stored, -1 if an exception was raised
*/
DLLLOCAL int qore_lent_value_prepare(QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink);

//! Returns a copy of the list or hash \a n, which weak references designate, made with the lock of the changes through
//! weak references held, so that no such change is made meanwhile (qore#9701)
/** @param mark if true, \a n is marked with that lock held (qore_container_mark_lent())
    @return the copy, or no value if an exception was raised
*/
DLLLOCAL QoreValue qore_weak_designated_snapshot(const AbstractQoreNode* n, bool mark, ExceptionSink* xsink);

//! Prepares the value of a public member that the construction of the object stored (qore#9701)
/** As qore_lent_value_prepare(), but the lists and hashes that weak references designate are marked
    (qore_container_mark_lent()), not copied, so that the weak references that the class took to its own members
    stay valid; a weak reference that is itself the member's value is kept, and what it designates is marked
*/
DLLLOCAL int qore_lent_member_prepare(QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink);

//! Marks the lists and hashes of \a v that weak references designate, and the ones that the weak references in it
//! designate, also behind those (qore_container_mark_lent()); \a v itself is not changed (qore#9701)
DLLLOCAL int qore_lent_weak_targets_mark(const QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink);

//! Returns the list or hash that a weak reference designates, referenced, or nullptr if it was freed (qore#6948)
/** lock() gives a new empty one that cannot be changed then, and the reference designates nothing that a later change
    could reach
*/
DLLLOCAL AbstractQoreNode* qore_weak_container_target(const QoreValue& v);

//! Returns true if \a n is a list or a hash that qore_container_mark_registered() marked (qore#6948)
DLLLOCAL bool qore_container_is_registered(const AbstractQoreNode* n);
//! Whether retaining a replaced return could postpone an object destructor (#5992, #7022).
DLLLOCAL bool qore_return_release_observable(const QoreValue& value);

//! returns the node that a call reference value holds and that is scanned for recursive references, or nullptr
/** the callback of a sandbox-bound callback, or the value of a reference to a pseudo-method (issue #995)
*/
DLLLOCAL const AbstractQoreNode* qore_get_call_reference_scan_node(const AbstractQoreNode* n);

#ifdef DEBUG
//! the offset in microseconds that debug builds add to the system clock (q_epoch(), q_epoch_us(), q_epoch_ns()), to test
//! code under a step of the system clock; set with dbg_set_realtime_offset(); the monotonic clock is not affected
DLLLOCAL extern std::atomic<int64> qore_dbg_realtime_offset_us;
#endif

#ifdef DEBUG
//! Returns the number of heap integers (QoreBigIntNode) that exist in the process
/** An integer outside the inline range of a value is allocated on the heap, and code that fails to release one
    leaks it; tests compare the count before and after the code under test; see dbg_get_live_bigint_count().
*/
DLLLOCAL int64 q_get_live_bigint_count();

//! Returns the number of heap floats (QoreBigFloatNode) that exist in the process
/** A double whose NaN-boxed encoding would collide with a value tag is allocated on the heap, and code that fails to
    release one leaks it; tests compare the count before and after the code under test; see
    dbg_get_live_bigfloat_count().
*/
DLLLOCAL int64 q_get_live_bigfloat_count();

//! Returns the number of hashes and lists that QoreHashNode::copy() and QoreListNode::copy() made in the current thread
/** Copy-on-write in an lvalue operation copies a container that is not unique with these functions, so tests use
    the count to verify that a container that only one variable holds is changed in place and that a shared one is
    copied; see dbg_get_container_copy_count().
*/
DLLLOCAL int64 q_get_container_copy_count();

//! Counts a hash or list copy made in the current thread; see q_get_container_copy_count()
DLLLOCAL void q_inc_container_copy_count();

//! Returns the number of hashes that the current thread has created
/** Code that builds a container where it could read an existing one creates one for each time it runs, so tests
    compare the count before and after the code under test; see dbg_get_hash_create_count().
*/
DLLLOCAL int64 q_get_hash_create_count();

//! Returns the number of lists that the current thread has created; see q_get_hash_create_count()
DLLLOCAL int64 q_get_list_create_count();

//! Returns the number of cancellation checks (qore_check_cancel()) that the current thread has made
/** Code that checks for cancellation at a fixed interval of the work it does makes a number of checks that grows
    with that work, so tests use the count to verify how the work grows; see dbg_get_cancel_check_count().  The
    inline polls of native loops are not counted, only the full checks they make (see "Inline polls of native code"
    in design/cooperative-cancellation.md).
*/
DLLLOCAL int64 q_get_cancel_check_count();

//! Returns the number of cancellation checks of the current thread that looked up its governing sandbox manager
/** A check looks up the manager only while an interrupt is requested of a sandbox manager (see
    qore_sandbox_interrupt_count), so tests use the count to verify that a check with no request pending makes no
    lookup; see dbg_get_cancel_sandbox_lookup_count().
*/
DLLLOCAL int64 q_get_cancel_sandbox_lookup_count();

//! Requests the interrupt of a sandbox manager at a cancellation check of the current thread (debug builds)
/** Only the checks that would raise the interrupt of \a sm are counted: those made while \a sm governs the code and
    the cancellation of the thread is not deferred.  A test interrupts restricted code at each of its checks in turn
    with it; see dbg_sandbox_interrupt_at_check().

    @param sm the manager to interrupt; it is referenced until its interrupt is requested or the next call
    @param n the number of the check, from 1; 0 for none
*/
DLLLOCAL void q_dbg_sandbox_interrupt_at_check(QoreSandboxManager* sm, int64 n);

//! Returns the number of times a cancellation request woke a registered wait of the given thread (debug builds)
/** A wait that a request wakes through its registered condition or wakeup channel is counted once per request; a
    wait that only noticed a request at a periodic check would not be counted.  A negative TID means the current
    thread; see dbg_get_cancel_wake_count().
*/
DLLLOCAL int64 q_get_cancel_wake_count(int tid);

//! Waits until the given thread has registered a cancellable wait; returns false if it has not in \a timeout_ms
/** Tests use it to make a cancellation request only once the thread is blocked in the wait under test, without
    sleeping; see dbg_wait_for_cancellable_wait().
*/
DLLLOCAL bool q_wait_for_cancellable_wait(int tid, int64 timeout_ms);

//! Requests the cancellation of a thread while it is blocked in a registered cancellable wait (debug builds)
/** The thread cannot leave the wait before the request has been delivered to it, so a test that uses this can
    assert that the request woke the wait; see dbg_cancel_in_cancellable_wait()
*/
DLLLOCAL bool q_cancel_in_cancellable_wait(int tid, const char* reason, int64 timeout_ms);
#endif
// increments or decrements the object count depending on the sign of the argument (cannot be 0)
DLLLOCAL void inc_container_obj(const AbstractQoreNode* n, int dt);

DLLLOCAL AbstractQoreNode* missing_openssl_feature(const char* f, ExceptionSink* xsink);

//! Returns the sum of two integers
/** Integer arithmetic wraps (64-bit two's complement), as in native code: the compiler builtin gives the wrapped
    result where a signed overflow is undefined in C++ (qore#8330); with GCC it compiles as cheaply as the signed
    operation, which the operation computed as unsigned did not in the IR interpreter
*/
static inline int64 qore_int_add(int64 l, int64 r) {
    int64 rv;
    __builtin_add_overflow(l, r, &rv);
    return rv;
}

//! Returns the difference of two integers; integer arithmetic wraps (see qore_int_add())
static inline int64 qore_int_sub(int64 l, int64 r) {
    int64 rv;
    __builtin_sub_overflow(l, r, &rv);
    return rv;
}

//! Returns the product of two integers; integer arithmetic wraps (see qore_int_add())
static inline int64 qore_int_mul(int64 l, int64 r) {
    int64 rv;
    __builtin_mul_overflow(l, r, &rv);
    return rv;
}

//! Returns the negation of an integer; integer arithmetic wraps: the negation of the smallest integer is itself
static inline int64 qore_int_neg(int64 i) {
    return static_cast<int64>(0 - static_cast<uint64_t>(i));
}

//! Returns the absolute value of an integer; integer arithmetic wraps: that of the smallest integer is itself
static inline int64 qore_int_abs(int64 i) {
    return i < 0 ? qore_int_neg(i) : i;
}

//! Returns an integer shifted left
/** A shift uses the low six bits of its count, as in native code (the count modulo 64, also for a negative count):
    C++ leaves a shift by a count that is negative or not less than 64 undefined (qore#8330)
*/
static inline int64 qore_int_shl(int64 l, int64 r) {
    return static_cast<int64>(static_cast<uint64_t>(l) << (static_cast<uint64_t>(r) & 63));
}

//! Returns an integer shifted right arithmetically (the sign is kept); the count is used as by qore_int_shl()
static inline int64 qore_int_shr(int64 l, int64 r) {
    return l >> (static_cast<uint64_t>(r) & 63);
}

//! Returns the quotient of an integer division by a divisor that is not zero
/** Integer arithmetic wraps: the quotient of the smallest integer and -1 is the smallest integer, where the CPU's
    division instruction traps (SIGFPE)
*/
static inline int64 qore_int_div(int64 l, int64 r) {
    assert(r);
    return r == -1 ? static_cast<int64>(0 - static_cast<uint64_t>(l)) : l / r;
}

//! Raises DIVISION-BY-ZERO for a modulo operator (\c %, \c %=) with a divisor of zero (qore#1034)
DLLLOCAL void qore_raise_modulo_by_zero(ExceptionSink* xsink);

//! Returns the remainder of an integer division by a divisor that is not zero
/** The remainder of a division by -1 is 0, also for the smallest integer, where the CPU's division instruction
    traps (SIGFPE)
*/
static inline int64 qore_int_mod(int64 l, int64 r) {
    assert(r);
    return r == -1 ? 0 : l % r;
}

#include "qore/intern/ParseWarnOptions.h"

struct QoreProgramLineLocation {
    // NOTE: line numbers must be 32-bit; a 16-bit field silently wrapped to negative values in source files with
    // more than 32767 lines, which produced negative line numbers in stack traces and exception locations and
    // tripped assertions on any location derived from such a line
    int32_t start_line = -1,
        end_line = -1;

    // source columns (0-based; end_column is exclusive); -1 means unknown (e.g. for programmatically-created
    // or AOT-deserialized locations, which do not carry column information). 0-based to match the parser's
    // location tracking (QoreParserLocation::first_col/last_col) and the structured-diagnostics API/tests.
    int16_t start_column = -1,
        end_column = -1;

    // clamps a raw 0-based column value to the valid stored range; a negative or out-of-range value -> -1
    // (unknown). Column 0 is a valid first-character position and must be preserved.
    DLLLOCAL static int16_t normalizeColumn(int col) {
        return (col >= 0 && col <= 0x7fff) ? (int16_t)col : (int16_t)-1;
    }

    // if sline is 0 and eline is > 0 then set sline to 1
    DLLLOCAL QoreProgramLineLocation(int sline, int eline) : start_line(sline ? sline : (eline ? 1 : 0)), end_line(eline) {
        assert(sline >= -1);
        assert(eline >= -1);
    }

    // variant that also carries source column information
    DLLLOCAL QoreProgramLineLocation(int sline, int eline, int scol, int ecol)
            : start_line(sline ? sline : (eline ? 1 : 0)), end_line(eline),
            start_column(normalizeColumn(scol)), end_column(normalizeColumn(ecol)) {
        assert(sline >= -1);
        assert(eline >= -1);
    }

    DLLLOCAL QoreProgramLineLocation() {
    }

    DLLLOCAL QoreProgramLineLocation(const QoreProgramLineLocation& old) = default;

    DLLLOCAL QoreProgramLineLocation(QoreProgramLineLocation&& old) = default;
};

struct QoreProgramLocation : public QoreProgramLineLocation {
public:
    // "blank" constructor
    DLLLOCAL QoreProgramLocation() {
    }

    DLLLOCAL explicit QoreProgramLocation(const char* f, int sline, int eline, const char* source, int offset,
        const char* lang = "Qore") :
        QoreProgramLineLocation(sline, eline), file(f), source(source), lang(lang), offset(offset) {
        assert(offset <= 0xffff);
    }

    DLLLOCAL explicit QoreProgramLocation(const char* f, int sline = 0, int eline = 0) :
        QoreProgramLineLocation(sline, eline), file(f) {
    }

    // sets file position info from thread-local parse information
    DLLLOCAL QoreProgramLocation(int sline, int eline);

    // sets file position info from thread-local parse information and carries column information
    DLLLOCAL QoreProgramLocation(int sline, int eline, int scol, int ecol);

    DLLLOCAL QoreProgramLocation(const QoreProgramLocation& old) = default;

    DLLLOCAL QoreProgramLocation(QoreProgramLocation&& old) = default;

    DLLLOCAL void clear() {
        start_line = end_line = -1;
        start_column = end_column = -1;
        file = nullptr;
        source = nullptr;
        offset = 0;
    }

    DLLLOCAL void toString(QoreString& str) const;

    DLLLOCAL const char* getFile() const {
        return file;
    }

    DLLLOCAL const char* getFileValue() const {
        return file ? file : "";
    }

    DLLLOCAL const char* getSource() const {
        return source;
    }

    DLLLOCAL const char* getSourceValue() const {
        return source ? source : "";
    }

    DLLLOCAL const char* getLanguage() const {
        return lang;
    }

    DLLLOCAL const char* getLanguageValue() const {
        return lang ? lang : "";
    }

    DLLLOCAL void setFile(const char* f) {
        file = f;
    }

    DLLLOCAL void setSource(const char* s) {
        source = s;
    }

    DLLLOCAL void setLanguage(const char* l) {
        lang = l;
    }

    // proper lexicographic ordering (a valid strict weak ordering, suitable for use as a set key);
    // columns participate so that locations differing only in column are interned distinctly
    DLLLOCAL bool operator<(const QoreProgramLocation& loc) const {
        if (start_line != loc.start_line) {
            return start_line < loc.start_line;
        }
        if (end_line != loc.end_line) {
            return end_line < loc.end_line;
        }
        if (start_column != loc.start_column) {
            return start_column < loc.start_column;
        }
        if (end_column != loc.end_column) {
            return end_column < loc.end_column;
        }
        if (file != loc.file) {
            return file < loc.file;
        }
        if (source != loc.source) {
            return source < loc.source;
        }
        if (offset != loc.offset) {
            return offset < loc.offset;
        }
        return lang < loc.lang;
    }

    DLLLOCAL bool operator==(const QoreProgramLocation& loc) const {
        return start_line == loc.start_line
            && end_line == loc.end_line
            && start_column == loc.start_column
            && end_column == loc.end_column
            && file == loc.file
            && source == loc.source
            && offset == loc.offset
            && lang == loc.lang;
    }

    DLLLOCAL bool operator!=(const QoreProgramLocation& loc) const {
        return !(*this == loc);
    }

    //! The layout of a location, which AOT-compiled code holds as constant data of its image
    struct Layout {
        size_t size;
        size_t start_line, end_line, start_column, end_column, file, source, lang, offset;
    };

    //! Returns the layout of a location
    DLLLOCAL static Layout getLayout() {
        const QoreProgramLocation l;
        auto off = [&l](const void* member) -> size_t {
            return static_cast<size_t>(static_cast<const char*>(member) - reinterpret_cast<const char*>(&l));
        };
        return {sizeof(l), off(&l.start_line), off(&l.end_line), off(&l.start_column), off(&l.end_column),
            off(&l.file), off(&l.source), off(&l.lang), off(&l.offset)};
    }

protected:
    const char* file = nullptr;
    const char* source = nullptr;
    const char* lang = "Qore";

public:
    // NOTE: must be 32-bit for the same reason as start_line/end_line above; this offset is added to line numbers
    // for source blocks embedded in a larger file, so a 16-bit field wrapped for sufficiently large sources
    int32_t offset = 0;
};

// AOT-compiled code holds locations as constant data, which no constructor or destructor runs for
static_assert(std::is_trivially_copyable<QoreProgramLocation>::value
    && std::is_trivially_destructible<QoreProgramLocation>::value);

DLLLOCAL extern const QoreProgramLocation loc_builtin;

struct QoreCommandLineLocation : public QoreProgramLocation {
    DLLLOCAL QoreCommandLineLocation() : QoreProgramLocation("<command-line>", 1, 1) {
    }
};

// parse location for objects parsed on the command-line
DLLLOCAL extern QoreCommandLineLocation qoreCommandLineLocation;

// the following functions are implemented in support.cpp
DLLLOCAL void parse_error(const QoreProgramLocation& loc, const char* fmt, ...);
DLLLOCAL void parseException(const QoreProgramLocation& loc, const char* err, const char* fmt, ...);
DLLLOCAL void parseException(const QoreProgramLocation& loc, const char* err, QoreStringNode* desc);

//! Computes the Optimal String Alignment (restricted Damerau-Levenshtein) edit distance between two strings
/** Counts single-character insertions, deletions, substitutions, and adjacent transpositions.  The
    computation is bounded: if \a max >= 0 and the distance is guaranteed to exceed \a max, then a value
    > \a max is returned early without completing the full matrix.  Used to find near-matches for
    identifier-resolution error messages ("did you mean ...?").
    @param a the first string (may not be nullptr)
    @param b the second string (may not be nullptr)
    @param max the maximum distance of interest, or -1 for no bound
    @return the edit distance, or a value > \a max if the distance exceeds \a max (when \a max >= 0)
*/
DLLLOCAL int q_edit_distance(const char* a, const char* b, int max = -1);

//! Collects candidate identifier names and produces a "did you mean ...?" hint for a name that failed to resolve
/** Used to improve parse-time identifier-resolution error messages for both human developers and AI coding
    tools.  Candidates within a length-scaled edit-distance threshold of the target are retained; a pure
    capitalization difference is always retained and flagged specially.  Only names actually found in a real
    container should be added, so suggestions never invent identifiers.
    @since %Qore 3.0
*/
class QoreSuggestionList {
public:
    //! creates the list for the given (unresolved) target name
    DLLLOCAL QoreSuggestionList(const char* target);

    //! considers a candidate name; retains it if it is close enough to the target
    DLLLOCAL void add(const char* candidate);

    //! returns true if there are no suggestions
    DLLLOCAL bool empty() const;

    //! returns a hint like "did you mean 'foo'?" or "did you mean 'foo' or 'bar'?", or an empty string if none
    DLLLOCAL std::string getHint() const;

    //! returns the ranked suggestion names (closest first, at most 3), for structured diagnostics
    DLLLOCAL std::vector<std::string> getSuggestions() const;

private:
    std::string target;
    int threshold;
    // qualifying matches as (effective distance, name); a pure case difference uses distance -1
    std::vector<std::pair<int, std::string>> matches;

    // returns matches sorted closest-first, de-duplicated by name, capped at 3
    DLLLOCAL std::vector<std::pair<int, std::string>> rank() const;
};

//! A source range copied into structured diagnostic metadata
struct QoreDiagnosticSpan {
    std::string file;
    std::string source;
    int start_line = -1;
    int end_line = -1;
    int start_column = -1;
    int end_column = -1;

    DLLLOCAL QoreDiagnosticSpan() = default;

    DLLLOCAL explicit QoreDiagnosticSpan(const QoreProgramLocation& loc)
            : file(loc.getFileValue()), source(loc.getSourceValue()), start_line(loc.start_line),
            end_line(loc.end_line), start_column(loc.start_column), end_column(loc.end_column) {
    }
};

//! A related source range attached to a structured diagnostic
struct QoreDiagnosticRelatedLocation {
    std::string role;
    std::string message;
    QoreDiagnosticSpan span;

    DLLLOCAL QoreDiagnosticRelatedLocation(const char* role, const QoreProgramLocation& loc,
            const char* message = nullptr)
            : role(role ? role : ""), message(message ? message : ""), span(loc) {
    }
};

//! One source edit belonging to a structured diagnostic fix
struct QoreDiagnosticEdit {
    QoreDiagnosticSpan span;
    std::string replacement;

    DLLLOCAL QoreDiagnosticEdit(const QoreProgramLocation& loc, const char* replacement)
            : span(loc), replacement(replacement ? replacement : "") {
    }
};

//! A possible fix attached to a structured diagnostic
struct QoreDiagnosticFix {
    std::string title;
    std::string applicability;
    std::vector<QoreDiagnosticEdit> edits;

    DLLLOCAL QoreDiagnosticFix(const char* title, const char* applicability = "review-required")
            : title(title ? title : ""), applicability(applicability ? applicability : "review-required") {
    }

    DLLLOCAL QoreDiagnosticFix& addEdit(const QoreProgramLocation& loc, const char* replacement) {
        edits.emplace_back(loc, replacement);
        return *this;
    }
};

//! Optional machine-readable metadata for a parse diagnostic
/** The legacy exception or warning code remains in QoreDiagnostic::code.  The semantic id identifies the
    exact condition independently of exception compatibility, while the remaining fields let tools present or
    apply feedback without scraping the human-readable message.
*/
struct QoreDiagnosticMetadata {
    std::string id;
    std::string hint;
    std::vector<std::string> suggestions;
    std::map<std::string, std::string> facts;
    std::vector<QoreDiagnosticRelatedLocation> related_locations;
    std::vector<QoreDiagnosticFix> fixes;

    DLLLOCAL QoreDiagnosticMetadata() = default;

    DLLLOCAL explicit QoreDiagnosticMetadata(const char* id, const char* hint = nullptr)
            : id(id ? id : ""), hint(hint ? hint : "") {
    }

    DLLLOCAL QoreDiagnosticMetadata& addSuggestion(const char* suggestion) {
        if (suggestion && *suggestion) {
            suggestions.emplace_back(suggestion);
        }
        return *this;
    }

    DLLLOCAL QoreDiagnosticMetadata& addFact(const char* key, const char* value) {
        if (key && *key) {
            facts[key] = value ? value : "";
        }
        return *this;
    }

    DLLLOCAL QoreDiagnosticMetadata& addRelatedLocation(const char* role, const QoreProgramLocation& loc,
            const char* message = nullptr) {
        related_locations.emplace_back(role, loc, message);
        return *this;
    }

    DLLLOCAL QoreDiagnosticFix& addFix(const char* title, const char* applicability = "review-required") {
        fixes.emplace_back(title, applicability);
        return fixes.back();
    }
};

//! A structured representation of a single parse-time diagnostic (error or warning)
/** Captured at the parse error/warning chokepoints when structured diagnostic collection is enabled
    on a Program (see Program::setParseDiagnosticsCollected()).  Provides a machine-readable form of
    parse diagnostics for tooling and AI coding assistants.
    @since %Qore 3.0
*/
struct QoreDiagnostic {
    bool error = true;          //!< true for an error, false for a warning
    std::string code;           //!< stable identifier (the exception err string or warning name)
    int warn_code = -1;         //!< the QP_WARN_* bit for warnings, -1 for errors
    std::string file;           //!< source file or parse label (may be empty)
    std::string source;         //!< source object tag (may be empty)
    int start_line = -1;
    int end_line = -1;
    int start_column = -1;      //!< 0-based start column, or -1 if unknown
    int end_column = -1;        //!< 0-based end column (exclusive), or -1 if unknown
    std::string message;        //!< the human-readable diagnostic message
    QoreDiagnosticMetadata metadata; //!< semantic id, hints, related ranges, facts, and possible fixes

    DLLLOCAL QoreDiagnostic(bool error, const char* code, int warn_code, const QoreProgramLocation& loc,
            const char* message, const QoreDiagnosticMetadata* metadata = nullptr)
            : error(error), code(code ? code : ""), warn_code(warn_code),
            file(loc.getFileValue()), source(loc.getSourceValue()), start_line(loc.start_line),
            end_line(loc.end_line), start_column(loc.start_column), end_column(loc.end_column),
            message(message ? message : ""), metadata(metadata ? *metadata : QoreDiagnosticMetadata()) {
        if (this->metadata.id.empty()) {
            this->metadata.id = this->code;
        }
    }

    //! An error diagnostic for an exception raised in a parse, at the location of the exception
    DLLLOCAL QoreDiagnostic(const char* code, const std::string& file, const std::string& source,
            const QoreProgramLineLocation& loc, const char* message)
            : error(true), code(code ? code : ""), file(file), source(source), start_line(loc.start_line),
            end_line(loc.end_line), start_column(loc.start_column), end_column(loc.end_column),
            message(message ? message : "") {
        metadata.id = this->code;
    }
};

DLLLOCAL QoreString* findFileInPath(const char* file, const char* path);
DLLLOCAL QoreString* findFileInEnvPath(const char* file, const char* varname);
DLLLOCAL int qore_find_file_in_path(QoreString& str, const char* file, const char* path);

DLLLOCAL const QoreTypeInfo* getBuiltinUserTypeInfo(const char* str);
DLLLOCAL const QoreTypeInfo* getBuiltinUserOrNothingTypeInfo(const char* str);
//DLLLOCAL qore_type_t getBuiltinType(const char* str);
DLLLOCAL const char* getBuiltinTypeName(qore_type_t type);

// processes parameter information
DLLLOCAL void qore_process_params(unsigned num_params, type_vec_t& typeList, arg_vec_t& defaultArgList, va_list args);
DLLLOCAL void qore_process_params(unsigned num_params, type_vec_t& typeList, arg_vec_t& defaultArgList, name_vec_t& nameList, va_list args);

// call to get a node with reference count 1 (copy on write)
void ensure_unique(AbstractQoreNode** v, ExceptionSink* xsink);
//! Gives \a v a node with reference count 1 that the caller can modify in place (copy on write)
/** A short string held inline is replaced with a string node, and an enum value with an owned copy of its base value
    (see qore_enum_value_copy_for_write()).
*/
void ensure_unique(QoreValue& v, ExceptionSink* xsink);

//! Checks the elements of a list or hash that trim or chomp modify in place, before any of them is modified
/** trim and chomp replace a string element that holds an enum value with a plain string (see ensure_unique()), which
    the element type of a typed container or the type of a hashdecl member refuses if it is an enum type: then
    RUNTIME-TYPE-ERROR is raised with \a desc for the first such element, and the caller leaves the container
    unchanged (qore#6195).  The elements are only read if the type of the container can refuse a plain string.

    @param container a list or a hash
    @param desc the description of the operation
    @param xsink for the exception

    @return -1 if an exception was raised, 0 if not
*/
DLLLOCAL int qore_check_in_place_container_strings(const QoreValue& container, const char* desc,
        ExceptionSink* xsink);

//! Returns an owned copy of the base value of the enum value \a v, which the caller can modify in place
/** An enum value (QoreValue::isEnum()) holds a reference to its enum member, not to the member's base value, which is
    shared and constant: a node reached through it with QoreValue::get() or QoreValue::getInternalNode() has a
    reference count of 1 although the value that reaches it does not own it.  Code that modifies a value in place
    replaces an enum value with this copy first, so that the enum member never changes.

    @param v an enum value
    @return a string base value as a new string node (also when it is held inline), any other base value held by a
    node as a copy of the node, and a base value held inline (int, float) as it is; the caller owns the value
    returned
*/
DLLLOCAL QoreValue qore_enum_value_copy_for_write(const QoreValue& v);

//! Returns a value holding \a copy, a copy of the hash or list that \a v holds, in the representation of \a v
/** A copy of a container held through an opaque reference (the \c \@= operator) is held through an opaque
    reference, with a registration of its own with the opaque target registry, with the Program of the registration
    of \a v (the current Program if \a v has none); any other copy is held as an ordinary value.  A write through an opaque reference changes the container that the reference holds: when the
    container is shared, the reference is given a copy to change (copy-on-write), and the reference stays opaque,
    as it does when the container is changed in place, so that whether the collector follows the edge never
    depends on whether the container was shared.

    @param v the value that the copy replaces
    @param copy the copy, whose reference is taken by the value returned
*/
DLLLOCAL QoreValue qore_value_with_copy(const QoreValue& v, AbstractQoreNode* copy);

//! Replaces the node that \a v holds with a copy if it is not unique (copy-on-write), keeping the representation of \a v
/** See qore_value_with_copy().  The value replaced is returned as it was held, for the caller to release with
    QoreValue::discard() or LValueHelper::saveTemp(): releasing it as a plain node would leave the registration of
    an opaque value with the opaque target registry (see design/dgc.md, "Opaque references").

    An enum value does not own the node that it reaches (see qore_enum_value_copy_for_write()): the callers replace it
    with an owned copy of its base value instead of calling this function.

    @param v a value holding a node other than an object; not an enum value
    @return the value replaced, or NOTHING if the node was unique
*/
DLLLOCAL QoreValue qore_value_copy_on_write(QoreValue& v);

//! Returns a borrowed RHS for an ordinary hash key or list element assignment
/** The source keeps its reference and registration. The store takes its own reference to the target. */
inline QoreValue qore_ordinary_assignment_source(QoreValue value) {
    return value.isOpaque() ? QoreValue(value.getInternalNode()) : value;
}

//! Returns the value that a weak assignment holds of its source while it resolves its target (qore#7405)
/** A list or a hash, which an lvalue holds, is held through a weak reference: a strong reference of the assignment's
    own would make the container shared, so that a copy-on-write step of the target's path, which can pass through it
    (h.w := h), copied it, and the weak reference assigned, as every weak reference to the containers below it, would
    designate the original, which nothing holds.  The store locks the weak reference after the path is resolved (see
    LValueHelper::assign()).  A weak reference to an object is returned as its target, as the source is read in the
    other execution modes; any other value is returned as it is.

    @param v the value read from the source, with a reference that the call takes over
*/
DLLLOCAL QoreValue qore_weak_assignment_source(QoreValue v, ExceptionSink* xsink);

//! Returns the value that a weak assignment holds of a source that a read outside the lvalue's locks gave
/** For the rest of a path that an lvalue cannot take (WeakSourceRead).  A list or a hash that only the read gave is
    the statement's own and is returned as it is.  One that something else holds is held weakly, as by
    qore_weak_assignment_source(), if a weak reference designates it already; otherwise a copy is returned: the weak
    hold would be its first weak reference, made while other threads can read it without a guard, and the store
    (qore_weak_source_container()) could not tell it from another one (qore#9670).

    @param v the value read, with a reference that the call takes over
*/
DLLLOCAL QoreValue qore_weak_assignment_source_read(QoreValue v, ExceptionSink* xsink);

//! qore_weak_assignment_source() for the value that a local with IR storage holds, which the caller keeps
/** The value returned has a reference of its own.  A weak reference to a list or a hash is given as it is; a
    reference, which the local holds in its slot, is resolved, and the lvalue that it designates is read as the unique
    step of the source reads a variable: a shared list or hash is made unique first (qore#5756, qore#7405).

    @return the operand of the weak assignment; NOTHING if an exception was raised
*/
DLLLOCAL QoreValue qore_weak_assignment_source_borrowed(const QoreValue& v, ExceptionSink* xsink);

#ifndef HAVE_ATOLL
#ifdef HAVE_STRTOIMAX
static inline long long atoll(const char* str) {
   return strtoimax(str, 0, 10);
}
#else
static inline long long atoll(const char* str) {
   long long i;
   sscanf(str, "%lld", &i);
   return i;
}
#endif
#endif

#if !defined(HAVE_STRTOLL) && defined(HAVE_STRTOIMAX)
#include <cinttypes>
#define strtoll strtoimax
#endif

// use umem for memory allocation if available
#ifdef HAVE_UMEM_H
#include <umem.h>
#endif

typedef std::set<const AbstractQoreNode*> const_node_set_t;
//! Orders local variables by declaration: the order in which they were created at parse time
/** Closures capture and release their variables in this order, whatever the addresses of the variables are (a set of
    pointers ordered by address gave an order that depended on the memory allocator: on musl, a closure released the
    variable holding the rest of a chain of closures before the one holding its own object, which reversed the order
    of their destructors); see LocalVar::getDeclarationSeq()
*/
struct LocalVarDeclarationOrder {
    DLLLOCAL bool operator()(const LocalVar* a, const LocalVar* b) const;
};

typedef std::set<LocalVar*, LocalVarDeclarationOrder> lvar_set_t;

class LVarSet : public lvar_set_t {
protected:
   // true if at least one variable in the set could contain an object or a closure (also through a container)
   bool needs_scan;

public:
   // creates the object
   DLLLOCAL LVarSet() : needs_scan(false) {
   }

   // adds a local variable to the set
   DLLLOCAL void add(LocalVar* var);

   // returns true if at least one variable in the set could contain an object or a closure (also through a container)
   DLLLOCAL bool needsScan() const {
      return needs_scan;
   }
};

enum obe_type_e { OBE_Unconditional, OBE_Success, OBE_Error };

class StatementBlock;
typedef std::pair<enum obe_type_e, StatementBlock*> qore_conditional_block_exit_statement_t;

typedef std::list<qore_conditional_block_exit_statement_t> block_list_t;

#if defined(HAVE_CHECK_STACK_POS)
#define QORE_MANAGE_STACK
#endif

// Datasource Access Helper codes
#define DAH_NOCHANGE  0 // acquire lock temporarily
#define DAH_ACQUIRE   1 // acquire lock and hold
#define DAH_RELEASE   2 // release lock at end of action
#define DAH_NOCONN    3 // acquire lock temporarily and do not make a connection

#define DAH_TEXT(d) (d == DAH_RELEASE ? "RELEASE" : (d == DAH_ACQUIRE ? "ACQUIRE" : "NOCHANGE"))

//! what an lvalue checked by check_lvalue() is used for
enum class qore_lvalue_use_e : unsigned char {
    //! assigned or modified in place: a cast checks the value of the lvalue inside it
    MODIFY,
    //! removed by the remove or delete operators: may end in a slice, but may not be a cast
    REMOVE,
    //! the lvalue of a reference: may not contain a cast, as the reference evaluates the variables and selectors of
    //! its lvalue when it is made
    REFERENCE,
};

//! checks an lvalue expression; returns 0 for OK, -1 if it is not an lvalue, -2 for an error already reported
/** @param assign true if the lvalue is assigned
    @param use what the lvalue is used for; a cast is a converted value and not storage that can be removed, so it
    can be the lvalue only when the lvalue is modified in place, and a step of the lvalue of an operator, but it cannot
    be in the lvalue of a reference (issue #5640)
*/
DLLLOCAL int check_lvalue(QoreValue n, bool assign = true, qore_lvalue_use_e use = qore_lvalue_use_e::MODIFY);
DLLLOCAL int check_lvalue(AbstractQoreNode* n, bool assign = true, qore_lvalue_use_e use = qore_lvalue_use_e::MODIFY);
DLLLOCAL bool parse_is_readonly_receiver_expression(QoreValue n, int pflag);
DLLLOCAL int check_const_method_lvalue(const QoreProgramLocation* loc, QoreValue n);

//! what a background expression would modify with an lvalue (see parse_check_background_lvalue())
enum class qore_background_lvalue_e {
    //! a global variable, which the thread shares, or an object reached through the path: allowed
    SHARED,
    //! a local, closure-bound or thread-local variable of the code that starts the thread, or a value contained in
    //! it, which the thread takes when it starts: refused (a local declared as a reference, such as
    //! reference<list<int>>, is a local too)
    LOCAL,
    //! a member of the object of the code that starts the thread, or a value contained in it: refused
    MEMBER,
    //! a value contained in a local or a member, through a step whose type is not known: refused
    UNKNOWN,
};

//! Returns what the lvalue of a modification in a background expression modifies, by its access path (issue #5723)
/** The background operator takes the values of the local, closure-bound and thread-local variables and of the members
    of the code that starts the thread when the thread starts, so a modification of one of them, or of a value it
    contains (an element of a list, a key of a hash), changes only the thread's copy: it is refused.  A step of the path whose type is
    an object makes the rest of the path a part of that object, which the thread shares: the modification is allowed,
    as a method call on the object is.  A step whose type is not known (auto, any, no type) could be either.
*/
DLLLOCAL qore_background_lvalue_e parse_check_background_lvalue(QoreValue n);

//! Raises the parse error for the lvalue of a modification refused by parse_check_background_lvalue()
/** @param what the description of the place of the lvalue, as in the error messages of the operator */
DLLLOCAL void parse_raise_background_lvalue_error(const QoreProgramLocation* loc, qore_background_lvalue_e kind,
        const char* what);
//! Returns the effective inferred type of a read expression (a hash<auto>/list<auto> local variable, or a
//! ternary c ? h1 : h2 of two such locals) for the read compatibility rule, or nullptr (qore#10455)
DLLLOCAL const QoreTypeInfo* qore_get_read_inferred_type(const QoreValue& expr);

DLLLOCAL int check_readonly_receiver_method_call(const QoreProgramLocation* loc, const char* name,
        const MethodVariantBase* variant, const QoreFunction* func = nullptr,
        const type_vec_t* arg_types = nullptr, const name_vec_t* arg_names = nullptr,
        const std::vector<bool>* args_with_value = nullptr, const qore_class_private* class_ctx = nullptr);
//! returns true if an lvalue of the given soft type does not hold a value of the type that an operator computes, but
//! converts it when it is assigned, as for an assignment (ex: a softstring or softbool lvalue and an integer result)
/** the operator then takes the generic path that converts the value, and its result type follows the lvalue's type
    (qore#6304)
*/
DLLLOCAL bool qore_lvalue_converts_result(const QoreTypeInfo* typeInfo, qore_type_t t);
DLLLOCAL int check_lvalue_int(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name);
DLLLOCAL int check_lvalue_float(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name);
DLLLOCAL int check_lvalue_int_float_number(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name);
DLLLOCAL int check_lvalue_number(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name);
//! makes sure an lvalue can be assigned the result of a compound assignment operator, else raises a parse exception
//! and returns -1
/** The result is one of the types given; the lvalue's type is checked as for an assignment of each of them, so the
    error is raised only if the lvalue's type can accept none of them: the result can never be stored (qore#6103)

    @param loc the location of the operator
    @param typeInfo the declared type of the lvalue
    @param name the operator (ex: \c "*=")
    @param results the types that the result can have
    @param value_desc the description of the result in the error (ex: \c "a date value")
*/
DLLLOCAL int check_lvalue_accepts_result(const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo,
        const char* name, std::initializer_list<const QoreTypeInfo*> results, const char* value_desc);
// makes sure the lvalue can be assigned a string value, else raises a parse exception and returns -1
DLLLOCAL int check_lvalue_string(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name);

//! returns the one-character UTF-8 string that the += operator adds for a char operand (a new reference)
/** a char operand of += is added exactly as the one-character string is, for every lvalue type; out of line, as a
    char operand is rare and its conversion must not enlarge the callers' common paths
*/
DLLLOCAL QORE_INTERN_NOINLINE QoreStringNode* qore_plus_equals_char_string(const QoreValue v);

//! returns the integer that += adds to an integer lvalue for a char operand: the char converted as its
//! one-character string is (\c "5" gives 5, \c "a" 0); out of line, as qore_plus_equals_char_string()
DLLLOCAL QORE_INTERN_NOINLINE int64 qore_plus_equals_char_int_operand(const QoreValue v);

//! returns the float that += adds to a float lvalue for a char operand: the char converted as its one-character
//! string is (\c "5" gives 5.0, \c "a" 0.0); out of line, as qore_plus_equals_char_string()
DLLLOCAL QORE_INTERN_NOINLINE double qore_plus_equals_char_float_operand(const QoreValue v);

//! returns true if a divisor of an arbitrary-precision division is zero: the divisor as the division converts it
/** A number is tested itself, and any other value as the number that it converts to, so that a divisor that is not
    zero but converts to the float \c 0.0 (ex: \c 1e-400n) is not taken for zero (qore#6387); an int, a float, a
    boolean, NOTHING and NULL are tested by their float, which is zero exactly when their number is
*/
DLLLOCAL bool qore_number_divisor_is_zero(const QoreValue& v);

//! returns true if a constant divisor of the \c / operator is zero for every type of the dividend: as a float and as
//! a number (see qore_number_divisor_is_zero(); qore#6387)
DLLLOCAL bool qore_constant_divisor_is_zero(const QoreValue& v);

//! QoreValue::isNothing() with the test of an inline value made inline, for the compound assignment paths
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_value_is_nothing(const QoreValue& v) {
    if (v.rawBits() == QoreValue::makeNothing().rawBits()) {
        return true;
    }
    return v.isPointer() && is_nothing(v.get<const AbstractQoreNode>());
}

//! QoreValue::isNullOrNothing() with the test of an inline value made inline, for the compound assignment paths
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_value_is_null_or_nothing(const QoreValue& v) {
    uint64_t bits = v.rawBits();
    if (bits == QoreValue::makeNothing().rawBits() || bits == QoreValue::makeNull().rawBits()) {
        return true;
    }
    if (!v.isPointer()) {
        return false;
    }
    const AbstractQoreNode* n = v.get<const AbstractQoreNode>();
    return is_nothing(n) || is_null(n);
}

//! returns the integer that += adds to an integer lvalue for an operand that is not an inline integer: a char as its
//! one-character string is, any other value as QoreValue::getAsBigInt() converts it
/** It takes the same steps as QoreValue::getAsBigInt() after its test for an inline integer, which its callers make
    (the slow path of native code, and qore_plus_equals_int_operand()), so that it costs no more than that conversion
*/
DLLLOCAL QORE_INTERN_NOINLINE int64 qore_plus_equals_boxed_int_operand(const QoreValue v);

//! returns the integer that += adds to an integer lvalue for an operand: a char as its one-character string is, any
//! other value as QoreValue::getAsBigInt() converts it, in the same steps, so that it costs no more than that
//! conversion
DLLLOCAL QORE_INTERN_NOINLINE int64 qore_plus_equals_int_operand(const QoreValue v);

//! returns the float that += adds to a float lvalue for an operand that is not a float: a char as its one-character
//! string is, any other value as QoreValue::getAsFloat() converts it (the same steps after its test for a float)
DLLLOCAL QORE_INTERN_NOINLINE double qore_plus_equals_nonfloat_float_operand(const QoreValue v);

//! returns the float that += adds to a float lvalue for an operand: a float itself, else as
//! qore_plus_equals_nonfloat_float_operand()
DLLLOCAL QORE_INTERN_ALWAYS_INLINE double qore_plus_equals_float_operand(const QoreValue v) {
    return v.isFloat() ? v.getDouble() : qore_plus_equals_nonfloat_float_operand(v);
}

DLLLOCAL extern QoreClass* QC_PSEUDOVALUE;
DLLLOCAL extern QoreClass* QC_PSEUDONOTHING;

DLLLOCAL bool node_has_effect(const AbstractQoreNode* n);

//! Installs the C locale on the calling thread for the lifetime of the object, where uselocale() is available
/** uselocale() is per-thread, so unlike setlocale() this cannot disturb any other thread; the C library and MPFR
    functions that format or parse numbers with the decimal point of the locale use \c '.' while it is installed,
    whatever locale an embedding application or a module has set (issue 1556, qore#8421).
*/
class QoreClassicLocaleHelper {
public:
    DLLLOCAL QoreClassicLocaleHelper();
    DLLLOCAL ~QoreClassicLocaleHelper();

    DLLLOCAL QoreClassicLocaleHelper(const QoreClassicLocaleHelper&) = delete;
    DLLLOCAL QoreClassicLocaleHelper& operator=(const QoreClassicLocaleHelper&) = delete;

private:
    //! the locale of the thread before, as a locale_t, or nullptr if none was installed
    void* prev = nullptr;
};

//! returns the float that q_concat_float_g() wrote as the given text, with the sign of a NaN, an infinity and a zero
/** The text \c "nan", \c "-nan", \c "inf" and \c "-inf" (also with a leading \c '+') is converted here, with
    \c std::copysign() and \c std::numeric_limits, so that the result does not depend on the C library: musl's
    \c strtod() returns a positive NaN for \c "-nan" (qore#8408).  Any other text is converted with q_strtod(), which
    converts the text of a finite value exactly (\c "%.17g" round-trips every IEEE double), including the sign of
    \c "-0".

    A NaN is returned as the quiet NaN of \c std::numeric_limits with the sign given: the text has no payload.

    @param str the text to convert; nullptr gives 0.0
*/
DLLLOCAL double q_parse_float_g(const char* str) noexcept;

DLLLOCAL QoreString* q_fix_decimal(QoreString* str, size_t offset);
DLLLOCAL QoreStringNode* q_fix_decimal(QoreStringNode* str, size_t offset);

//! concatenates the string representation of a float to the given string
/** The value is written with \c "%.9g", a NaN as \c "nan" or \c "-nan" by its sign bit: the C library of macOS writes
    a negative NaN without its sign, so the C library's output for a NaN would differ by platform.  As with
    q_fix_decimal(), \c ".0" is concatenated to a value without a decimal point or an exponent.

    @param str the string to concatenate the value to
    @param f the value to render

    @return \a str
*/
DLLLOCAL QoreString& q_concat_float(QoreString& str, double f);

//! concatenates a float formatted with a printf format that has a single floating-point conversion to the string
/** A NaN is written as \c "nan" or \c "-nan" by its sign bit, as glibc writes it: the C library of macOS writes a
    negative NaN without its sign.  The conversion must be a lowercase one (\c f, \c g, \c e or \c a; asserted in
    debug builds), as the NaN is written in lowercase.  The format must have no flags or width; the decimal point is
    not fixed (see
    q_fix_decimal())

    @param str the string to concatenate the value to
    @param fmt the printf format with a single floating-point conversion, ex: \c "%f"
    @param f the value to render

    @return \a str
*/
DLLLOCAL QoreString& q_concat_float_printf(QoreString& str, const char* fmt, double f);

//! returns a new string with the string representation of a float as written by q_concat_float()
DLLLOCAL QoreStringNode* q_float_to_string_node(double f);

//! returns true if the given format offset selects one of the YAML output formats (\c "%y" and \c "%Y")
static inline bool q_yaml_format(int foff) {
    return foff == FMT_YAML_SHORT || foff <= FMT_YAML_LONG;
}

//! returns true if the given value is rendered as a nested block in the YAML long format (\c "%Y")
/** container values are rendered on their own indented lines, all other values are rendered inline in the YAML
    short format after the key or list-element marker

    @param t the type of the value to render
*/
static inline bool q_yaml_block_value(qore_type_t t) {
    return t == NT_HASH || t == NT_LIST || t == NT_OBJECT;
}

//! returns true if the given value is an empty hash or an empty list, which the YAML long format (\c "%Y") writes
//! inline (\c "{}", \c "[]") wherever it is, also as a list element or the value of a hash in a list (qore#7997)
DLLLOCAL bool q_yaml_empty_container(const QoreValue v);

//! concatenates the value of a YAML long format (\c "%Y") block-mapping entry to the given string
/** the key and its \c ':' must already have been written to \a str; container values are written on their own
    indented lines, all other values are written inline after a space in the YAML short format

    @param str the string to concatenate the value to
    @param v the value to render
    @param value_foff the format offset to use when the value is rendered as a nested block; this is the format
    offset of the entry's key line less 2
    @param xsink Qore-language exceptions are raised here

    @return 0 for OK, -1 if a Qore-language exception was raised
*/
DLLLOCAL int q_yaml_block_entry_value(QoreString& str, const QoreValue v, int value_foff, ExceptionSink* xsink);

//! concatenates the YAML representation of a non-finite floating-point value to the given string
/** YAML renders these values as \c ".nan", \c ".inf", and \c "-.inf"; %Qore's default rendering (\c "nan.0",
    \c "inf.0", \c "@NaN@", \c "@Inf@") cannot be parsed as YAML

    @param str the string to concatenate the value to
    @param nan true if the value is not a number
    @param inf true if the value is infinite
    @param neg true if the value is negative

    @return true if the value was non-finite and was rendered, false if the value is finite and nothing was written
*/
static inline bool q_concat_yaml_nonfinite(QoreString& str, bool nan, bool inf, bool neg) {
    if (nan) {
        str.concat(".nan");
        return true;
    }
    if (inf) {
        str.concat(neg ? "-.inf" : ".inf");
        return true;
    }
    return false;
}

//! concatenates the YAML representation of a non-finite floating-point value to the given string
/** @param str the string to concatenate the value to
    @param val the value to render

    @return true if the value was non-finite and was rendered, false if the value is finite and nothing was written
*/
static inline bool q_concat_yaml_nonfinite(QoreString& str, double val) {
    return q_concat_yaml_nonfinite(str, std::isnan(val), std::isinf(val), std::signbit(val));
}

//! concatenates a string to the given string quoted with the escapes of the YAML formats (\c "%y" and \c "%Y")
/** the quote character and \c "\\" are escaped with a backslash, the control characters with a name in both %Qore
    and YAML double-quoted strings are written as \c "\\a", \c "\\b", \c "\\t", \c "\\n", \c "\\v", \c "\\f",
    \c "\\r" and \c "\\e", and the other C0 control characters (including NUL) and DEL as \c "\\xNN" with two
    upper-case hexadecimal digits; in UTF-8 output, the C1 control characters (U+0080 - U+009F) and the line and
    paragraph separators (U+2028, U+2029) are written as \c "\\uNNNN"; all other characters are copied unchanged
    (qore#301)

    the string is converted to the encoding of \a str first; if \a str has an encoding that is not ASCII-compatible,
    the output is made in UTF-8 and converted to it

    @param str the string to concatenate to
    @param val the string to quote and escape
    @param quote the quote character to surround the string with (\c '"' or \c '\'')
    @param xsink Qore-language exceptions are raised here

    @return 0 for OK, -1 if a Qore-language exception was raised (an encoding conversion error)
*/
DLLLOCAL int q_concat_yaml_quoted(QoreString& str, const QoreString& val, char quote, ExceptionSink* xsink);

//! concatenates a hash key or object member name to the given string in the YAML formats (\c "%y" and \c "%Y")
/** a key with a character that q_concat_yaml_quoted() writes as an escape, other than the quote character and
    \c "\\", or that starts with a double quote, is quoted with \c '"' and escaped as with q_concat_yaml_quoted(), so
    that it cannot break the line structure of the output nor be read as another quoted key; all other keys are
    concatenated unchanged, as their bytes (qore#301)

    @param str the string to concatenate to
    @param key the key
*/
DLLLOCAL void q_concat_yaml_key(QoreString& str, const char* key);

#ifdef _Q_WINDOWS
// simulated block size for statvfs() on Windows
#define Q_SVF_BSIZE 4096
#define Q_HAVE_STATVFS
struct statvfs {
    unsigned long   f_bsize;        /* File system block size */
    unsigned long   f_frsize;       /* Fundamental file system block size */
    unsigned int    f_blocks;       /* Blocks on FS in units of f_frsize */
    unsigned int    f_bfree;        /* Free blocks */
    unsigned int    f_bavail;       /* Blocks available to non-root */
    unsigned int    f_files;        /* Total inodes */
    unsigned int    f_ffree;        /* Free inodes */
    unsigned int    f_favail;       /* Free inodes for non-root */
    unsigned long   f_fsid;         /* Filesystem ID */
    unsigned long   f_flag;         /* Bit mask of values */
    unsigned long   f_namemax;      /* Max file name length */

    DLLLOCAL void set(int64 avail, int64 total, int64 free) {
        f_frsize = f_bsize = Q_SVF_BSIZE;
        f_blocks = total / Q_SVF_BSIZE;
        f_bfree = free / Q_SVF_BSIZE;
        f_bavail = avail / Q_SVF_BSIZE;
        // simulate inodes
        f_files = f_blocks / 8;
        f_ffree = f_bfree / 8;
        f_favail = f_bavail / 8;
        f_fsid = 0;
        f_flag = 0;
        f_namemax = 256;
    }
};
DLLLOCAL int statvfs(const char* path, struct statvfs* buf);
DLLLOCAL int q_fstatvfs(const char* filepath, struct statvfs* buf);
#endif

#ifndef _Q_WINDOWS
//! creates a pipe whose two ends are close-on-exec, so that no program that the process starts inherits them
//! (qore#8641)
/** A pipe end that a program started by another thread inherits stays open while that program runs: the reader of
    the pipe then sees no end of the input until that unrelated program ends.  The pipe is created as by
    qore_pipe_cloexec() (pipe2() where the running system has it, which is checked at run time on macOS; elsewhere
    pipe() and fcntl() within the close-on-exec window that fork() and the library's own program starts wait for,
    qore#8595), but its ends are not moved off the standard descriptor numbers: the caller applies the rule that fits
    them (File::getPipe() applies the File rule, qore#8347).  A child that must get an end as a standard descriptor
    gets it with dup2(), which clears the flag on the copy.

    @param fds the descriptors of the pipe: [0] the end for reading, [1] the end for writing

    @return 0 for OK, -1 for an error (errno is set, and no descriptor is left open)
*/
DLLLOCAL int q_pipe_cloexec(int fds[2]);
#endif

//! Helps dereference values outside of locks
class SafeDerefHelper {
public:
    DLLLOCAL SafeDerefHelper(ExceptionSink* xsink) : xsink(xsink) {
    }

    //! must be destroyed outside of any locks
    DLLLOCAL ~SafeDerefHelper() {
        if (value_list) {
            for (auto& i : *value_list) {
                i.discard(xsink);
            }
            delete value_list;
        }
    }

    //! dereferences the value immediately if it cannot throw an exception, or adds it to the list for dereferencing outside the lock
    DLLLOCAL void deref(QoreValue v) {
        if (v.derefCanThrowException()) {
            add(v);
        } else {
            v.discard(nullptr);
        }
    }

    //! adds a value for dereferencing on exit
    DLLLOCAL void add(QoreValue v) {
        if (!value_list) {
            value_list = new arg_vec_t;
        }
        value_list->push_back(v);
    }

protected:
    ExceptionSink* xsink;
    arg_vec_t* value_list = nullptr;
};

class QoreParseListNode;

class DeferredCodeObject {
public:
    DLLLOCAL virtual int parseInitDeferred() = 0;
};

#include "qore/intern/NamedScope.h"
#include "qore/intern/QoreTypeInfo.h"
// the weak-borrow mark is declared here, before the headers below (LocalVar.h, QoreLValue.h, WeakReferenceNode.h,
// ...), whose inline variable reads mark or clear it

//! Tracks the QoreObject* most recently returned as a weak borrow (from NT_WEAKREF with needs_deref == false)
//! so operand snapshot holders take a weak tRef() instead of upgrading it to a strong ref() (qore#8997)
/** Invariants: every producer of a weak-borrowed object marks it (qore_mark_weak_object_borrow()); every producer
    that returns a borrowed object strongly whose holder a later operand can release (a variable read, a new object
    declaration, a background lvalue) clears the mark (qore_clear_weak_object_borrow()), so that a value read
    strongly after a weak read of the same object in the same expression is pinned strongly; the mark is only matched
    against a value of type NT_OBJECT (qore_take_weak_object_borrow() in QoreStatementTemps.h), so a non-object node
    that reuses the address of a freed object can never be taken as a weak-borrowed object.

    The producers whose holder no operand can release do not clear it: a constant node (a node that needs no
    evaluation) is held by the code, an implicit argument by the argument list of the element or call, which no
    expression of it can change, and the object that remove returns for a static assignment (<tt>remove self</tt>) by
    the call of the method that runs on it; an object they give that is also the mark is kept alive by its holder
    until the operator returns, so pinning it weakly instead of strongly cannot be observed (qore#8997).
*/
DLLLOCAL extern constinit thread_local const QoreObject* qore_last_weak_object_borrow_tls;

//! Records \a obj as the most recent weak-borrowed object on this thread
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void qore_mark_weak_object_borrow(const QoreObject* obj) {
    qore_last_weak_object_borrow_tls = obj;
}

//! Clears any recorded weak-borrowed object when a subsequent strong borrow is produced on this thread
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void qore_clear_weak_object_borrow() {
    if (qore_last_weak_object_borrow_tls) [[unlikely]] {
        qore_last_weak_object_borrow_tls = nullptr;
    }
}

#include "qore/intern/ParseNode.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/lvalue_ref.h"
#include "qore/intern/qore_thread_intern.h"

DLLLOCAL inline int parse_check_stack(const QoreProgramLocation* loc) {
    return q_thread_parse_stack_reserve_exceeded() ? parse_raise_stack_error(loc) : 0;
}
#include "qore/intern/Function.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/BuiltinFunction.h"
#include "qore/intern/AbstractStatement.h"
#include "qore/intern/Variable.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/ScopedObjectCallNode.h"
#include "qore/intern/NewComplexTypeNode.h"
#include "qore/intern/ScopedRefNode.h"
#include "qore/intern/ClassRefNode.h"
#include "qore/intern/Context.h"
#include "qore/intern/BarewordNode.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/BackquoteNode.h"
#include "qore/intern/ContextrefNode.h"
#include "qore/intern/ContextRowNode.h"
#include "qore/intern/ComplexContextrefNode.h"
#include "qore/intern/FindNode.h"
#include "qore/intern/VRMutex.h"
#include "qore/intern/VLock.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/VarRefNode.h"
#include "qore/intern/QoreRegexSubst.h"
#include "qore/intern/QoreRegex.h"
#include "qore/intern/QoreTransliteration.h"
#include "qore/intern/ObjectMethodReferenceNode.h"
#include "qore/intern/QoreClosureParseNode.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreImplicitArgumentNode.h"
#include "qore/intern/QoreImplicitElementNode.h"
#include "qore/intern/QoreOperatorNode.h"
#include "qore/intern/QoreTimeZoneManager.h"
#include "qore/intern/ContextStatement.h"
#include "qore/intern/SwitchStatement.h"
#include "qore/intern/QorePseudoMethods.h"
#include "qore/intern/ParseReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/QoreEllipsesNode.h"

DLLLOCAL extern std::atomic<bool> qore_initialized;
DLLLOCAL extern std::atomic<bool> qore_shutdown;
//! set by qore_cleanup() once no thread but the calling one runs and none can be waited for any more: no thread can be
//! started from then on (THREAD-CREATION-FAILURE), and a wait cannot be cancelled by another thread (qore#6045)
DLLLOCAL extern std::atomic<bool> qore_thread_start_closed;
//! set by qore_stop_module_uncounted_entries() if a foreign thread runs in the code of a module that its Program does
//! not count (see qore_program_private::leaveForeignThreads())
DLLLOCAL extern std::atomic<bool> qore_foreign_threads_in_module_code;
DLLLOCAL extern std::atomic<bool> qore_exiting;
//! Returns true if the calling thread is a foreign thread: a thread of another runtime registered with
//! q_register_foreign_thread() or q_register_reserved_foreign_thread()
DLLLOCAL bool q_thread_is_foreign() noexcept;
//! set by qore_cleanup() once the types are freed; Qore values released after that are released too late
DLLLOCAL extern std::atomic<bool> qore_types_deleted;

//! returns the number of module namespaces with static storage duration that still hold Qore values and are not
//! registered with QoreModuleInfo::ns: they are released by their C++ static destructors, after qore_cleanup()
/** Counted in debug builds only; always 0 otherwise.  If \a report is true, each one is named on stderr.
*/
DLLLOCAL unsigned qore_count_late_module_namespaces(bool report);

#ifdef DEBUG
//! Asserts that a hash, list or object being freed is not registered as the target of an opaque reference
/** A registered target is alive because the opaque values referring to it hold references to it (see
    qore_program_private_base::registerOpaqueTarget()); one freed while registered has had an opaque value's reference
    released without its registration, and the teardown of the Program owning the entry reads freed memory.  Called by
    the destructors of QoreHashNode, QoreListNode and QoreObject, which report the release that broke the rule where it
    happens.
*/
DLLLOCAL void qore_debug_check_freed_node_not_opaque_target(const AbstractQoreNode* n);
#endif

DLLLOCAL extern int qore_library_options;
DLLLOCAL extern std::atomic<int> qore_global_http2_mode;

//! The process-wide TLS verification modes; the values of the Qore::TlsVerifyMode enum (qore#8721)
enum qore_tls_verify_mode_e : int {
    //! client connections that do not set verification themselves verify the certificate and host name of the peer
    QORE_TLS_VERIFY_STRICT = 0,
    //! client connections that do not set verification themselves do not verify the peer (before %Qore 3.0)
    QORE_TLS_VERIFY_TOLERANT = 1,
};

//! The TLS verification mode of client connections that do not set verification themselves (qore#8721)
/** Read when a client connection is set up; see qore_socket_private::getClientSslVerifyMode()
*/
DLLLOCAL extern std::atomic<int> qore_global_tls_verify_mode;

//! The URL parse modes; the values of the Qore::UrlParseMode enum, ordered from the least to the most strict
//! (qore#8827)
enum qore_url_parse_mode_e : int {
    //! the compatibility reading of %Qore 2
    QORE_URL_PARSE_COMPAT = 0,
    //! the compatibility reading, and a warning for a URL that the strict reading refuses
    QORE_URL_PARSE_WARN = 1,
    //! the strict reading
    QORE_URL_PARSE_STRICT = 2,
};

//! The process-wide URL parse mode (qore#8827); QORE_URL_PARSE_COMPAT by default
DLLLOCAL extern std::atomic<int> qore_global_url_parse_mode;

//! True once any Program has set a URL parse mode, so that the mode of the calling Program is looked up (qore#8827)
DLLLOCAL extern std::atomic<bool> qore_url_parse_mode_program_set;

//! The number of URLs that the warnings of the URL parse mode Warn are remembered for (qore#8827)
/** A URL is reported once while it is remembered; the record keeps only keyed hashes of the URLs, and the oldest is
    removed when it is full
*/
#define QORE_URL_PARSE_WARNING_RECORD_SIZE 4096

//! Returns the URL parse mode that QoreURL options give (QORE_URL_PARSE_*), or -1 if they give none
DLLLOCAL inline int q_url_options_parse_mode(int options) {
    int bits = options & QURL_MODE_MASK;
    return bits ? (bits >> 4) - 1 : -1;
}

//! Returns the QoreURL option bits for a URL parse mode (QORE_URL_PARSE_*)
DLLLOCAL inline int q_url_parse_mode_options(int mode) {
    assert(mode >= QORE_URL_PARSE_COMPAT && mode <= QORE_URL_PARSE_STRICT);
    return (mode + 1) << 4;
}

//! Returns the URL parse mode of the caller: the mode of the calling Program if it sets one, else the process-wide
//! mode (qore#8827), or the floor of a QoreUrlParseModeFloor of the thread if that is stricter and the calling
//! Program is the one that the floor was set for
DLLLOCAL int qore_get_url_parse_mode();

//! Sets a floor of the URL parse mode of the code of the calling Program in the current thread while it exists
/** While the object exists, qore_get_url_parse_mode() gives the stricter of the mode that it gives without it and the
    floor, as long as the calling Program is the one that called the library when the object was created: the code of
    a user module that this Program calls follows it (the calling Program is still this one), and gets the floor too;
    the code of other Programs (the code of a host called back, the initialization of a module loaded meanwhile) keeps
    its own mode, and other threads, also the ones started meanwhile, are not affected.  The floors of a thread form
    a chain, so that the floor of a Program applies again in a call back into its code from inside the scope of a
    floor of another Program; a floor never makes the mode less strict: the strictest floor of the chain for the
    calling Program applies.  The object leaves the chain when it is destroyed.
*/
class QoreUrlParseModeFloor {
public:
    //! sets the floor (a QORE_URL_PARSE_* mode) for the calling Program in the current thread
    DLLLOCAL QoreUrlParseModeFloor(int floor);

    //! removes the floor from the chain of the thread
    DLLLOCAL ~QoreUrlParseModeFloor();

    QoreUrlParseModeFloor(const QoreUrlParseModeFloor&) = delete;
    QoreUrlParseModeFloor& operator=(const QoreUrlParseModeFloor&) = delete;

    //! returns the strictest floor of the chain of the thread for the given Program, or -1 if there is none
    DLLLOCAL static int getFloor(const QoreProgram* pgm);

    //! returns True if the thread has a floor
    DLLLOCAL static bool active();

private:
    //! the Program that the floor applies to
    const QoreProgram* pgm;
    //! the floor
    int floor;
    //! the enclosing floor of the thread, if any
    QoreUrlParseModeFloor* prev;
};

//! Returns the URL parse mode in effect for a Program that sets one, or -1 if it sets none (it follows the
//! process-wide mode)
/** A mode set as a floor (by code that a restricting sandbox governs) gives the process-wide mode when that is
    stricter
*/
DLLLOCAL int qore_program_get_url_parse_mode(const QoreProgram* pgm);

//! Sets the URL parse mode of a Program (QORE_URL_PARSE_*), or -1 so that it follows the process-wide mode; the caller
//! checks the change with qore_check_url_parse_mode_change()
/** @param floor true if the mode is a floor: the Program then reads URLs in the stricter of this mode and the
    process-wide mode in effect when the URL is read; set for a mode that code governed by a restricting sandbox sets,
    so that such code cannot keep a Program at a mode less strict than the process-wide one (qore#8827)
*/
DLLLOCAL void qore_program_set_url_parse_mode(QoreProgram* pgm, int mode, bool floor = false);

//! Checks a change of a URL parse mode: code that a restricting sandbox governs can only make it stricter
/** @param current the mode in effect now
    @param requested the mode that would be in effect after the change
    @param what what is changed, for the message
    @param xsink a \c URL-PARSE-MODE-ERROR exception is raised here if the change is refused

    @return 0 if the change is allowed, -1 if not (qore#8827)
*/
DLLLOCAL int qore_check_url_parse_mode_change(int current, int requested, const char* what, ExceptionSink* xsink);

//! Reports a URL that the strict reading refuses in the URL parse mode Warn (qore#8827)
/** The URL is reported once while it is remembered (see QORE_URL_PARSE_WARNING_RECORD_SIZE): a hash of the type
    UrlParseWarningInfo is pushed to the queue set with set_url_parse_warning_queue(), or else a line is written on
    stderr, unless the calling code is governed by a restricting sandbox (qore_caller_restricts_process_control()):
    its warning is then dropped and the URL is not recorded; never fails, never blocks.

    @param err the warning code: \c "URL-STRICT-REFUSED"
    @param desc the description: a fixed text of the library, which gives no text of the URL, and which is therefore
    one line of bounded length (with no control character); it is given whole
    @param origin the scheme, host and port of the compatibility reading, without user information
    @param url the URL, used only for the keyed hash of the record
*/
DLLLOCAL void q_url_report_parse_warning(const char* err, const std::string& desc, const std::string& origin,
        const char* url) noexcept;

//! Returns text of a URL for a warning of the URL parse mode Warn as one line of bounded length (qore#8827)
/** Each control character (U+0000 to U+001F, U+007F to U+009F) and line or paragraph separator (U+2028, U+2029) is
    given as \c \\xNN or \c \\uNNNN, each byte that is not valid UTF-8 as \c \\xNN and each \c '\\' as
    \c "\\\\"; the result is cut before 256 bytes are exceeded, followed by \c "..."

    It is not qore_msg_text(), which gives valid UTF-8 text unchanged, also with control characters and at any length,
    as an exception message can hold several lines; it uses the same escapes when it escapes (\c \\xNN for a byte
    that is not valid UTF-8, and a doubled \c '\\')
*/
DLLLOCAL std::string q_url_warning_text(const std::string& text);

//! Returns the origin of a URL for a warning of the URL parse mode Warn: the scheme, the host and the port that the
//! caller read, without user information, path, query or fragment (qore#8827)
/** A part that q_mask_url_password() hides in \a url or that holds one of \a passwords is given as \c "<masked>", and
    so are a host that can hold user information (qore_msg_host_masked(): an '@', a ':' outside an IPv6 address, also in
    a host that starts with '/', or a '[' or a ']' that does not enclose one) and a scheme that is not a valid scheme,
    as they can hold the user information; never gives a password that either reading finds; the host is given up to a
    '#' or a '?' that the compatibility reading takes into it (with no port then, which comes from the text after it);
    the whole origin is given as q_url_warning_text() gives it, so that no part of it, also the zone of an IPv6 address
    (any text but a ':' after its '%'), can give a control character or exceed the cap

    @param url the URL as given
    @param scheme the scheme as read, or nullptr
    @param host the host as read, or an empty string
    @param port the port as read, or -1 if none
    @param passwords the passwords that the readings found
*/
DLLLOCAL std::string q_url_warning_origin(const std::string& url, const char* scheme, const std::string& host,
        int port, const std::vector<std::string>& passwords);

//! Sets the queue that the warnings of the URL parse mode Warn are pushed to; takes the reference of \a queue, which
//! can be nullptr; the record of reported URLs is cleared (qore#8827)
DLLLOCAL void qore_set_url_parse_warning_queue(Queue* queue, ExceptionSink* xsink);

//! Clears the record of URLs reported in the URL parse mode Warn (qore#8827)
DLLLOCAL void qore_reset_url_parse_warnings() noexcept;

//! Releases the warning queue of the URL parse mode Warn at library cleanup (qore#8827)
DLLLOCAL void qore_url_parse_warning_cleanup(ExceptionSink* xsink);

//! The typed hash of the warnings of the URL parse mode Warn (qore#8827)
DLLLOCAL extern const TypedHashDecl* hashdeclUrlParseWarningInfo;

//! The Qore::UrlParseMode enum (qore#8827)
DLLLOCAL extern const QoreEnumDecl* enumUrlParseMode;

DLLLOCAL extern qore_license_t qore_license;

#ifndef NET_BUFSIZE
#define NET_BUFSIZE      1024
#endif

#ifndef HOSTNAMEBUFSIZE
#define HOSTNAMEBUFSIZE 512
#endif

#ifndef HAVE_LOCALTIME_R
DLLLOCAL extern QoreThreadLock& lck_localtime;
#endif

#ifndef HAVE_GMTIME_R
DLLLOCAL extern QoreThreadLock& lck_gmtime;
#endif

DLLLOCAL extern char table64[64];

DLLLOCAL int get_nibble(char c, ExceptionSink* xsink);

//! raises the BASE64-PARSE-ERROR exception of parse_base64_string() for a base64 string that ends at the given offset
//! inside a group of four characters
DLLLOCAL void qore_base64_raise_premature_end(ExceptionSink* xsink, size_t offset);

//! raises the BASE64-PARSE-ERROR exception of parse_base64_string() (\a url false) or parse_base64_url_string()
//! (\a url true) for an invalid character
DLLLOCAL void qore_base64_raise_invalid_char(ExceptionSink* xsink, char c, bool url);
//! runtime install prefix (resolved from the loaded libqore image when relocated on Unix; falls back to QORE_INSTALL_PREFIX)
DLLLOCAL extern const char* qore_install_prefix;
//! internal size_t-length base64 decoder (avoids int narrowing for large QoreString inputs)
DLLLOCAL BinaryNode* qore_parse_base64(const char* buf, size_t len, ExceptionSink* xsink);
//! internal size_t-length base64url decoder (avoids int narrowing for large QoreString inputs)
DLLLOCAL BinaryNode* qore_parse_base64_url(const char* buf, size_t len, ExceptionSink* xsink);
DLLLOCAL BinaryNode* parseHex(const QoreProgramLocation* loc, const char* buf, int len);
//! Writes the value as text to the C stdio stream, up to the first NUL character, as print() and printf() do
/** The text is written whole, also when the stream's descriptor is nonblocking (see qore_stdio_write()); errors
    writing it are not reported, as these functions never reported them

    @param fp the stream
    @param qv the value to write
    @param xsink for the exception raised when the thread is cancelled or its Program is interrupted while the text
    waits for room
*/
DLLLOCAL void print_node(FILE* fp, const QoreValue qv, ExceptionSink* xsink);

//! raises ILLEGAL-EXPRESSION and returns -1 if the calling code is restricted from terminal I/O (qore#7140)
/** the check of the builtins that use the process's terminal (the standard output and error files, print(),
    printf() and vprintf(), the standard output and error streams, TermIOS::getWindowSize()) for the code that library
    code serves: a module is a capability, but the terminal is not lent to code that is restricted from it; see
    SandboxManager::isTerminalIoAllowed()
*/
DLLLOCAL int qore_check_caller_terminal_io(const char* what, ExceptionSink* xsink);

//! Raises SHARED-OBJECT-ERROR and returns -1 if code that a sandbox governs, or that acts for sandboxed code, calls a
//! method that changes the state of a process-wide standard I/O object (qore#7670)
/** The objects stdin, stdout and stderr are shared by every Program of the process, so they behave like an object that
    trusted code marked with SandboxManager::shareObject(): sandboxed code, also code that may use terminal I/O, can read
    and write through them but cannot change them (reopen, close, redirect, change their encoding, position, locks,
    terminal attributes, owner or event queue).  Fails closed: the check refuses if the governing sandbox cannot be
    resolved.

    @param what the method that changes the object, such as \c "File::open"
    @param shared_descriptor true if the call is made with a File whose descriptor is, or shares the open file
    description of, a standard stream rather than with the object of the stream (qore#8338, qore#8347); only changes
    the message of the exception
*/
DLLLOCAL int qore_check_system_object_change(const char* what, ExceptionSink* xsink, bool shared_descriptor = false);

//! Reopens each of the standard descriptors 0, 1 and 2 that the process has closed on the null device (qore#8347)
/** Called when a sandbox manager is given to a Program (Program::setSandboxManager(),
    QoreProgram::setSandboxManager()): a process with a standard descriptor closed gives its number to the next
    descriptor that it creates, by any API (a socket, a pipe, a file, a descriptor that a module creates), which would
    then be a standard stream of the process for every Program and for the programs that the process starts.  The
    descriptors are checked in ascending order, so that the open of the null device takes the number of the descriptor
    checked, also when several are closed; a reopened descriptor is not close-on-exec, as a standard descriptor is
    not.  Other threads can change the descriptor table meanwhile: a descriptor that another thread creates can take
    the number instead (it is left as it is: a descriptor that may be another thread's is never replaced), and the
    descriptors are checked again from the first one if the open took another standard descriptor.

    POSIX only: does nothing on Windows.  The startup of the process reopens missing standard descriptors with
    qore_ensure_standard_fds() (include/qore/intern/qore_stdio.h), which replaces a descriptor with dup2() as no other
    thread runs then; this function runs while other threads may create descriptors, so it never uses dup2() on a
    standard descriptor number.

    @param xsink a failure is raised here as \c SANDBOX-STANDARD-DESCRIPTOR-ERROR

    @return 0 if the standard descriptors are open, -1 if one could not be checked, reopened, or made inheritable
    (with the exception raised); the descriptors reopened before the failure stay open on the null device
*/
DLLLOCAL int qore_refill_standard_descriptors(ExceptionSink* xsink);

//! True once a sandbox manager was given to a Program in the process (qore#8533)
/** Set by qore_refill_standard_descriptors() when it succeeds, and by QoreProgram::setSandboxManager(QoreSandboxManager*)
    when it sets the manager although the reopening failed; never cleared.  From then on, no socket that the library
    creates takes a standard descriptor number (qore_move_from_standard_descriptor()).
*/
DLLLOCAL extern std::atomic<bool> qore_standard_descriptors_reserved;

//! The part of qore_move_from_standard_descriptor() and qore_qf_private::moveFromStandardDescriptor() for a descriptor
//! numbered 0, 1 or 2 (qore#8347, qore#8533)
/** @param fd the descriptor, numbered 0, 1 or 2
    @param reserved true if the descriptor is moved whenever qore_standard_descriptors_reserved is set, false if it is
    moved only for code that the rule of the standard I/O objects restricts

    @return see qore_move_from_standard_descriptor()
*/
DLLLOCAL int qore_move_from_standard_descriptor_intern(int fd, bool reserved);

//! Moves a socket that the library has just created off the standard descriptor numbers (qore#8533)
/** A descriptor numbered 0, 1 or 2 that was created while a standard descriptor was closed is a standard stream of the
    process for every Program and for the programs that the process starts.  Once a sandbox was activated in the
    process (qore_standard_descriptors_reserved), whatever thread creates it, or when the code that it is created for
    is restricted by the rule of the standard I/O objects, such a descriptor is duplicated above 2 (close-on-exec) and
    the standard number is released: once a sandbox was activated, the null device is put on it, as the activation
    does for a closed standard descriptor (qore#8540), otherwise it is closed.  The reopening at activation (qore_refill_standard_descriptors()) cannot cover a descriptor that another
    thread holds on a closed standard number at that moment and closes afterwards, which leaves the number free with
    the sandbox active; this covers the sockets that the library creates at the time they are created.  The
    descriptors of Files use qore_qf_private::moveFromStandardDescriptor(), which applies only the second condition.

    The common case costs one comparison.  POSIX only: does nothing on Windows.

    @param fd the descriptor just created, or a negative number, which is returned as it is with errno unchanged

    @return the descriptor to use; -1 if it could not be duplicated, with errno set and \a fd closed (fails closed)
*/
DLLLOCAL inline int qore_move_from_standard_descriptor(int fd) {
#ifdef _Q_WINDOWS
    return fd;
#else
    // one comparison: a negative number is above 2 as unsigned
    if (static_cast<unsigned>(fd) > 2u) {
        return fd;
    }
    return qore_move_from_standard_descriptor_intern(fd, true);
#endif
}

//! Moves a descriptor that the library has just created for its own use off the standard descriptor numbers
//! (qore#8540)
/** The descriptors that the library creates for itself (wakeup channels, event notifiers and loops, the pipes of
    commands, the resolver's sockets, and the files and directories that it opens and closes again while it works) are
    never meant to be standard streams, so a descriptor numbered 0, 1 or 2 is moved above 2 whether a sandbox was
    activated in the process or not (q_move_from_standard_descriptor_intern(): duplicated close-on-exec, and the
    original released: closed, or, once a sandbox was activated in the process, replaced by the null device).  Such a descriptor therefore neither becomes a standard stream of the process nor holds a
    closed standard number across the activation of a sandbox (qore_refill_standard_descriptors() leaves an open
    descriptor to its thread, which would free the number with the sandbox active when it closes it).

    The common case costs one comparison.  POSIX only: does nothing on Windows.

    @param fd the descriptor just created, or a negative number, which is returned as it is with errno unchanged

    @return the descriptor to use; -1 if it could not be duplicated, with errno set and \a fd closed (fails closed)
*/
DLLLOCAL inline int qore_move_internal_descriptor(int fd) {
#ifdef _Q_WINDOWS
    return fd;
#else
    // one comparison: a negative number is above 2 as unsigned
    if (static_cast<unsigned>(fd) > 2u) {
        return fd;
    }
    return q_move_from_standard_descriptor_intern(fd);
#endif
}

#ifndef _Q_WINDOWS
//! Creates a pipe whose ends are close-on-exec, so that the programs that the process starts do not inherit them
//! (qore#8567), and that never takes a standard descriptor number (qore#8540)
/** With \c pipe2() the flags are set when the pipe is created.  Where the running system has no \c pipe2() (macOS
    before 27: it is checked at run time, as the build host can have it), they are set right after \c pipe(), within
    the close-on-exec window, which fork() and the library's own program starts wait for (qore#8595, see
    QoreCloexecWindowSpawnHelper); a program that other code starts with posix_spawn(), vfork() or system() in
    between can still inherit the ends.  The ends are moved off the standard descriptor numbers as with
    qore_move_internal_descriptor(): the pipes that it creates are the library's own.

    @param fds the read end and the write end
    @param nonblock true if both ends are made non-blocking as well

    @return 0 on success; -1 with errno set and no descriptor open on failure
*/
DLLLOCAL int qore_pipe_cloexec(int (&fds)[2], bool nonblock);

#endif

// declared on every platform: the method Socket::socketpair() calls it without a platform guard; Windows has a
// stub that fails with ENOTSUP (lib/QoreFile.cpp)
//! Creates a connected pair of \c AF_UNIX stream sockets that are close-on-exec and non-blocking, for Socket::socketpair()
//! (qore#9151); the ends never take a standard descriptor number (qore#8540)
/** With \c SOCK_CLOEXEC and \c SOCK_NONBLOCK in the \c socketpair() call where the system has them, else (macOS) the flags are
    set right after the call, within the close-on-exec window (see QoreCloexecWindowSpawnHelper).  The sockets of the
    library are always non-blocking (see qore_socket_cloexec_nonblock()).  The ends are given to Qore code, so they
    move off the standard descriptor numbers as the sockets of qore_socket_cloexec() do.

    @param fds the two connected ends

    @return 0 on success; -1 with errno set and no descriptor open on failure
*/
DLLLOCAL int qore_socketpair_cloexec_nonblock(int (&fds)[2]);
#ifndef _Q_WINDOWS

//! Holds the close-on-exec window exclusively while the library starts a program (qore#8595, qore#8844)
/** Where the system has no pipe2() (macOS before 27), qore_pipe_cloexec() makes the ends of a pipe close-on-exec
    right after pipe(), holding the window shared in between; a program started then would inherit the ends.  The
    same holds for the sockets that the library creates and accepts where the system has no \c SOCK_CLOEXEC and no
    \c accept4() (macOS: qore_socket_cloexec_fallback(), qore_accept_cloexec_fallback()), and for those of the
    modules (q_socket_cloexec()).  fork()
    waits for the window through a fork handler; the library's posix_spawn() and exec() calls, which run no fork
    handler, hold this helper around the call, after the environment lock (see QFLR_CLOEXEC_WINDOW).  The programs
    that other code starts with posix_spawn(), vfork() or the C library's system() cannot wait for it.
*/
class QoreCloexecWindowSpawnHelper {
public:
    DLLLOCAL QoreCloexecWindowSpawnHelper() noexcept;
    DLLLOCAL ~QoreCloexecWindowSpawnHelper() noexcept;

    QoreCloexecWindowSpawnHelper(const QoreCloexecWindowSpawnHelper&) = delete;
    QoreCloexecWindowSpawnHelper& operator=(const QoreCloexecWindowSpawnHelper&) = delete;
};

#ifdef DEBUG
//! debug builds, tests: true to make qore_pipe_cloexec() create pipes as on a system without pipe2() (pipe() and then
//! fcntl()), as on macOS before 27 (qore#8540)
DLLLOCAL extern std::atomic<bool> qore_dbg_pipe2_fallback;

//! debug builds, tests: called with the ends of a pipe inside the close-on-exec window, before they are made
//! close-on-exec (qore#8595); it must not take a lock that a thread starting a program can hold
DLLLOCAL extern std::atomic<void (*)(const int* fds)> qore_dbg_cloexec_window_hook;

//! debug builds, tests: called when a thread starts waiting for the close-on-exec window exclusively (fork() or a
//! program start of the library) and when it has it (qore#8595)
DLLLOCAL extern std::atomic<void (*)(bool waiting)> qore_dbg_cloexec_window_wait_hook;

//! debug builds, tests: called right before a thread blocks in pthread_rwlock_rdlock() on the close-on-exec window
//! after tryrdlock() returned EBUSY (qore#10038)
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_cloexec_window_rdlock_wait_hook;

//! debug builds, tests: called right before qore_dup2_cloexec() closes its kept reference to the replaced open file
//! description, so a test can verify that the close-on-exec window is no longer held (qore#8844)
DLLLOCAL extern std::atomic<void (*)(int keep_fd)> qore_dbg_cloexec_keep_close_hook;

//! debug builds, tests: returns true if the close-on-exec window rwlock is currently unlocked (no reader or writer
//! holds it), checked non-blockingly via pthread_rwlock_trywrlock() (qore#8844)
DLLLOCAL bool qore_dbg_cloexec_window_is_unlocked();

//! debug builds, tests: true to make the library create and accept sockets and duplicate descriptors as on a system
//! without \c SOCK_CLOEXEC, \c accept4() and \c dup3() (macOS): with qore_socket_cloexec_fallback(),
//! qore_accept_cloexec_fallback() and the fallback of qore_dup2_cloexec() (qore#8844)
DLLLOCAL extern std::atomic<bool> qore_dbg_sock_cloexec_fallback;
#endif

//! Creates a socket and makes it close-on-exec, for a system without \c SOCK_CLOEXEC (macOS); returns the socket, or
//! -1 with errno set and nothing open (qore#8844)
/** The flag is set right after \c socket(), within the close-on-exec window (see QoreCloexecWindowSpawnHelper).  The
    descriptor is not moved off the standard descriptor numbers; the callers do that.
*/
DLLLOCAL int qore_socket_cloexec_fallback(int family, int type, int protocol);

//! Accepts a connection and makes its socket close-on-exec, for a system without \c accept4() (macOS); returns the
//! socket, or -1 with errno set and nothing open (qore#8844)
/** The flag is set right after \c accept(), within the close-on-exec window (see QoreCloexecWindowSpawnHelper), so
    \a fd must be non-blocking: the window is never held while \c accept() waits.  A blocking \a fd is refused in every
    build (-1, \c EINVAL), and nothing is accepted.  The descriptor is not moved off the standard descriptor numbers;
    the callers do that.
*/
DLLLOCAL int qore_accept_cloexec_fallback(int fd, struct sockaddr* addr, socklen_t* size);

//! Duplicates \a fd onto the number \a target, which is close-on-exec afterwards; returns \a target, or -1 with errno
//! set (qore#8844)
/** \c dup2() clears the close-on-exec flag of \a target: on Linux \c dup3() sets it in the same call; on other systems
    (macOS, the BSDs) \c fcntl() sets it right after \c dup2(), within the close-on-exec window (see
    QoreCloexecWindowSpawnHelper).  There, the open file description that \a target referred to keeps a reference
    until the window is released, so that \c dup2() never makes its final close (which can wait) while fork() and the
    library's program starts wait for the window; the reference is closed afterwards.  Retried on \c EINTR.

    Errors: nothing is changed if the window or the reference cannot be taken or \c dup2() fails; if the \c fcntl()
    call fails, -1 is returned with \a target as \c dup2() made it (the number is the caller's, so it is not closed).
*/
DLLLOCAL int qore_dup2_cloexec(int fd, int target);
#endif

#ifndef _Q_WINDOWS
//! Opens a file that the library reads or writes for itself: close-on-exec, never on a standard descriptor number
/** As \c open() with \a flags (\c O_CLOEXEC is added), retried on \c EINTR, with the descriptor moved as with
    qore_move_internal_descriptor(); the one open of qore_fopen_internal() and qore_read_file_internal() (qore#8540,
    qore#8732).  POSIX only.

    @param path the file
    @param flags the flags of \c open()
    @param mode the mode of a file created

    @return the descriptor, or -1 with errno set
*/
DLLLOCAL int qore_open_internal(const char* path, int flags, int mode = 0666);
#endif

//! Opens a stream on a file that the library reads or writes for itself, never on a standard descriptor number
//! (qore#8540)
/** As \c fopen() with \a mode (\c "r", \c "rb", \c "re", \c "w", \c "wb"; the stream's descriptor is always
    close-on-exec), with the descriptor moved as with qore_move_internal_descriptor() before the stream is created
    (POSIX; on Windows \c fopen()).

    @return the stream, or nullptr with errno set
*/
DLLLOCAL FILE* qore_fopen_internal(const char* path, const char* mode);

//! Opens a directory stream that the library reads for itself, never on a standard descriptor number (qore#8540)
/** As \c opendir(), with the descriptor of the directory moved as with qore_move_internal_descriptor() before the
    stream is created (POSIX; on Windows \c opendir()).

    @return the stream, or nullptr with errno set
*/
DLLLOCAL DIR* qore_opendir_internal(const char* path);

//! Reads a whole file that the library reads for itself, opened with qore_fopen_internal() (qore#8540)
/** The C++ streams of the standard library open files with descriptors that cannot be moved, so the library reads
    files with this function instead of \c std::ifstream.

    @param path the file
    @param contents the contents of the file (replaced)

    @return true if the file was read, false if it could not be opened or read (errno set)

    @throw std::bad_alloc the contents could not be allocated (the file is closed)
*/
DLLLOCAL bool qore_read_file_internal(const char* path, std::string& contents);

//! Reads a stream to its end (qore#8732)
/** @param f the stream, which stays open
    @param contents the contents read (replaced)

    @return true if the stream was read to its end, false if a read failed

    @throw std::bad_alloc the contents could not be allocated
*/
DLLLOCAL bool qore_read_stream_internal(FILE* f, std::string& contents);

#ifdef DEBUG
//! The moves of standard descriptors made in a thread (debug builds, tests; qore#8540)
struct DLLLOCAL QoreDbgStdMoveRecord {
    //! the number of moves
    unsigned count = 0;
    //! the standard descriptor that the last move freed, or -1
    int from = -1;
    //! the descriptor that the last move gave, or -1 if it failed
    int to = -1;
};

//! Returns the moves of standard descriptors made in this thread since the last call, and resets the record
DLLLOCAL QoreDbgStdMoveRecord qore_dbg_std_move_take();

//! The number of moves of a descriptor off each standard descriptor number in the process (debug builds, tests;
//! qore#8540)
DLLLOCAL extern std::atomic<unsigned> qore_dbg_std_move_counts[3];

//! When true, the null device is not put on a standard descriptor that a move frees after a sandbox activation: the
//! number is closed as before an activation (debug builds, tests: a descriptor that code opens then gets the number,
//! so that the rule that moves it is seen; qore#8540)
DLLLOCAL extern std::atomic<bool> qore_dbg_std_heal_off;
#endif

#ifdef DEBUG
//! The faults and the concurrent changes of the descriptor table that qore_refill_standard_descriptors() meets in
//! the thread that sets them (debug builds, tests; qore#8347)
struct QoreDbgStandardRefillPlan {
    //! the open of the null device fails with ENFILE
    bool open_fails = false;
    //! clearing close-on-exec on a reopened descriptor fails with EBADF
    bool setfd_fails = false;
    //! the number of checks of a descriptor (fcntl(F_GETFD)) that are interrupted (EINTR) before one is made
    int getfd_eintr = 0;
    //! the number of opens of the null device that are interrupted (EINTR) before one is made
    int open_eintr = 0;
    //! when this standard descriptor is found closed (once), another thread is simulated before the open: \c race_path
    //! is opened, which takes the lowest free descriptor, then the standard descriptors in \c race_close_mask (bit n:
    //! descriptor n) are closed
    int race_fd = -1;
    //! the file that the simulated thread opens (its descriptor is left open: it is the other thread's)
    const char* race_path = nullptr;
    //! the standard descriptors that the simulated thread closes after its open
    int race_close_mask = 0;
    //! the number of times that \c race_path is opened again after the closes, as when other threads take the
    //! lowest free descriptors meanwhile (their descriptors are left open)
    int race_retake = 0;
    //! set to the standard descriptors that the opens of \c race_retake took (bit n: descriptor n)
    int race_retaken_mask = 0;
    //! set to the descriptor that the simulated thread opened, or -1
    int race_opened_fd = -1;
    //! the identification of this standard descriptor by the record of the reopening fails (once), as when another
    //! thread closes a descriptor that the check found open before the record identifies it (qore#8593); -1: none
    int record_gone_fd = -1;
    //! the number of identifications of \c record_gone_fd that succeed before the one that fails
    int record_gone_skip = 0;
};

//! Sets the plan of qore_refill_standard_descriptors() in this thread (debug builds, tests; qore#8347)
/** @param plan the plan (borrowed, changed as it is used), or nullptr for none

    @return the previous plan
*/
DLLLOCAL QoreDbgStandardRefillPlan* qore_dbg_set_standard_refill_plan(QoreDbgStandardRefillPlan* plan);

//! What the last call of qore_refill_standard_descriptors() in the process found and did with each standard
//! descriptor (debug builds, tests; qore#8533)
/** Another thread can open a descriptor on a closed standard number at any time (a library reading a configuration
    file, for example), which the reopening then leaves to it; a test checks what a standard descriptor refers to
    afterwards only when the reopening reopened it
*/
struct QoreDbgStandardRefillRecord {
    //! the states of the standard descriptors
    enum State {
        //! not checked (an earlier one failed)
        Unchecked = 0,
        //! found open (the device and inode of the file are set)
        Open = 1,
        //! reopened on the null device
        Reopened = 2,
        //! found closed, and not reopened (the reopening failed)
        Closed = 3,
        //! found open, but closed before the file could be identified: another thread's descriptor, which it closed
        //! meanwhile (qore#8593); the device and inode are 0
        Gone = 4,
    };

    //! the state of each standard descriptor
    State state[3] = {Unchecked, Unchecked, Unchecked};
    //! the device of the file of a descriptor found open (state Open), 0 otherwise
    int64 dev[3] = {0, 0, 0};
    //! the inode of the file of a descriptor found open (state Open), 0 otherwise
    int64 ino[3] = {0, 0, 0};
};

//! Returns the record of the last call of qore_refill_standard_descriptors() in the process (debug builds; qore#8533)
DLLLOCAL QoreDbgStandardRefillRecord qore_dbg_last_standard_refill();
#endif

//! The most bytes read or written with one read(2) or write(2) call of a File, a file stream, or the standard streams
/** macOS refuses a read or write of more than \c INT_MAX bytes with \c EINVAL, and Linux reads or writes at most
    about 2 GiB at once; a longer read or write is made in parts of this size
*/
#define QORE_FD_IO_MAX_SIZE (static_cast<size_t>(1) << 30)

//! Waits until a descriptor whose read or write returned EAGAIN or EWOULDBLOCK can be read or written
/** The reads and writes of a File and of the standard streams are blocking, but their descriptor can be nonblocking
    all the same: \c O_NONBLOCK is a flag of the open file description, which every holder of the description shares
    (a process that embeds a runtime such as Node.js, whose event loop sets it on the standard streams, or a parent
    process that passes a nonblocking pipe), so a read or write returns EAGAIN instead of waiting; the caller waits
    with this function and then makes the read or write again.

    @param fd the descriptor
    @param read true to wait for data to read (or the end of the input), false for room to write (or an error)
    @param xsink for the exception raised when the thread is cancelled or its Program is interrupted, which ends the
    wait at once; if nullptr, the wait cannot be cancelled (for output that must be written whole even then, such as
    the message of an unhandled exception)
    @param operation the operation named in the cancellation exception

    @return 0 when the descriptor is ready, -1 with \c errno set if the wait failed, or @ref QORE_POLL_CANCELLED if
    \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED has been raised in @p xsink
*/
DLLLOCAL int qore_fd_wait_ready(int fd, bool read, ExceptionSink* xsink, const char* operation);

#ifdef DEBUG
//! Debug-only: holds the reads of the per-Program cache that find a value, after the lookup, while \a hold is true
//! (see dbg_program_cache_hold_reads())
DLLLOCAL void qore_dbg_program_cache_hold_reads(bool hold);

//! Debug-only: waits until \a count reads of the per-Program cache are held; false if not after \a timeout_ms
DLLLOCAL bool qore_dbg_program_cache_wait_held(int count, int64 timeout_ms);

//! Debug-only: reports that a read or write of the descriptor starts waiting for it (see dbg_fd_wait_notify())
DLLLOCAL void qore_dbg_fd_wait(int fd);

//! Debug-only: reports that a read of a File starts waiting for its descriptor (see dbg_fd_wait_notify()), and holds
//! it there if dbg_hold_fd_wait() is armed for the descriptor; on Darwin, a wait for a named pipe has been registered
//! then (see qore_fifo_wait_register())
DLLLOCAL void qore_dbg_file_read_wait(int fd);

//! Debug-only: holds a read of a File right after a read of its nonblocking descriptor found no data (EAGAIN), before
//! it forgets the end of a named pipe recorded before that read and waits, if dbg_hold_fd_wait() is armed for the
//! descriptor
DLLLOCAL void qore_dbg_file_read_no_data(int fd);

//! Debug-only: holds a read of a File right after its read of a named pipe returned the end and it noted the sequence
//! number of that end, before the end is recorded for the other Files of the pipe (qore#8473), if dbg_hold_fd_wait()
//! is armed for the descriptor
DLLLOCAL void qore_dbg_file_read_end(int fd);

//! Debug-only: holds a read of lines, characters or binary integers of a File right before its read(2), after it
//! noted the sequence of the ends of named pipes, if dbg_hold_file_read_start() is armed for the descriptor
DLLLOCAL void qore_dbg_file_read_start(int fd);

//! Debug-only: called by a read of a File that found its descriptor readable, right before the read (see
//! dbg_hold_file_read_ready())
DLLLOCAL void qore_dbg_file_read_ready(int fd);

//! Debug-only: the outcome of a rendezvous of File::redirect() calls (see qore_dbg_file_redirect_rendezvous())
enum QoreDbgFileRedirectOutcome : int {
    //! not decided yet
    QDFR_NONE = 0,
    //! all the calls arrived, each with the first lock of its own: they hold different locks
    QDFR_ARRIVED = 1,
    //! a call waits for the first lock that the call at the rendezvous holds
    QDFR_WAITER = 2,
    //! the timeout of the rendezvous passed
    QDFR_TIMEOUT = 3,
};

//! Debug-only: arms a rendezvous of the next calls of File::redirect() after they take their first lock
/** The first of the next \a count calls to take its first lock waits there, with the lock held, until the outcome is
    known: either \a count calls have arrived, each with a first lock of its own, or another call waits for the lock
    that it holds, or, as a safety net, \a timeout_ms has passed (see dbg_file_redirect_rendezvous(), issue #6567)
*/
DLLLOCAL void qore_dbg_file_redirect_rendezvous(int count, int timeout_ms);

//! Debug-only: waits until the outcome of the armed rendezvous is known, for up to \a timeout_ms; returns it
DLLLOCAL QoreDbgFileRedirectOutcome qore_dbg_file_redirect_rendezvous_wait(int timeout_ms);

//! Debug-only: returns the calls that arrived at the last rendezvous, those that waited until the timeout, and its
//! outcome
DLLLOCAL void qore_dbg_file_redirect_rendezvous_result(int& arrived, int& timed_out,
        QoreDbgFileRedirectOutcome& outcome);

//! Debug-only: a call of File::redirect() starts or stops waiting for the first lock of its two files
/** @param lock the File (its private data) whose lock it waits for
    @param waiting true when it is about to lock it, false when it has it
*/
DLLLOCAL void qore_dbg_file_redirect_lock_wait(const void* lock, bool waiting);

//! Debug-only: the rendezvous of a call of File::redirect() with the first lock of its two files held, if one is armed
/** @param lock the File (its private data) whose lock it holds
*/
DLLLOCAL void qore_dbg_file_redirect_locked(const void* lock);
#endif

//! Handles writes to inherited Program destinations before taking a standard File's lock.
DLLLOCAL bool qore_program_inherited_output(int fd, size_t len, ExceptionSink* xsink);

//! Routes a standard write to the calling Program. A null buffer tests whether flush() has work to do.
/** Returns false only for ordinary process output. A refused write never falls back to the process descriptor. */
DLLLOCAL bool qore_program_output(int fd, const void* data, size_t len, ExceptionSink* xsink);

//! Writes all of the data to the descriptor, waiting for room after EAGAIN (see qore_fd_wait_ready())
/** @return 0 if all of the data was written, -1 with \c errno set for an error, or @ref QORE_POLL_CANCELLED if an
    exception has been raised in @p xsink
*/
DLLLOCAL int qore_fd_write_all(int fd, const void* data, size_t len, ExceptionSink* xsink, const char* operation);

//! Writes the data to the descriptor of the C stdio stream, after the text buffered in the stream
/** The data is written whole, also when the descriptor is nonblocking (see qore_fd_wait_ready()), with the stream
    locked, so that it is not mixed with other output to the stream; the C library would drop the text that a
    nonblocking descriptor does not take at once

    @return 0 if all of the data was written, -1 with \c errno set for an error, or @ref QORE_POLL_CANCELLED if an
    exception has been raised in @p xsink
*/
DLLLOCAL int qore_stdio_write(FILE* fp, const char* data, size_t len, ExceptionSink* xsink, const char* operation);
DLLLOCAL void delete_global_variables();
//! tags the strings of ARGV and QORE_ARGV with the default encoding once it is set (qore#7045)
/** qore_setup_argv() makes them from the command line before the library is initialized, when the default encoding is
    not set yet; the bytes of the command line are in the default encoding of the process
*/
DLLLOCAL void qore_tag_argv_encoding();
//! releases ARGV and QORE_ARGV, which qore_setup_argv() makes before qore_init(), before a startup error ends the
//! process with exit() (qore#7000)
DLLLOCAL void qore_release_argv();
DLLLOCAL void init_lib_intern(char* env[]);
//! runs the one-time initializations of the network code when the library is initialized (see QoreForkHandlers.h)
DLLLOCAL void qore_network_init_once();
//! runs the one-time initializations of the QUIC code (see qore_network_init_once())
DLLLOCAL void qore_quic_init_once();
//! runs the one-time initializations of the AOT runtime when the library is initialized (see QoreForkHandlers.h)
DLLLOCAL void qore_aot_runtime_init_once();

//! returns true if the given environment variable is set, even to an empty value
/** Reads the environment under the process environment lock (see SystemEnvironment); never call \c getenv()
    directly in the library: a concurrent change to the environment can free the memory it reads and returns.
    Use QoreEnvironmentValue to read a value.

    This calls the exported SystemEnvironment::isSet(), so that inline functions of internal headers that use it
    also link in the executables and modules that include them.
*/
//! the number of lookups of single environment variables by the library (SystemEnvironment::isSet() and
//! QoreEnvironmentValue), for tests (dbg_environment_lookups(); qore#7086)
DLLLOCAL extern std::atomic<uint64_t> qore_env_lookup_count;

#ifdef DEBUG
//! the number of private data lookups of objects that raised an exception (a deleted object, or one of another class:
//! qore_object_private::getReferencedPrivateData() and tryGetReferencedPrivateData()), for tests
//! (dbg_object_raised_private_data_lookups(); qore#8116)
DLLLOCAL extern std::atomic<uint64_t> qore_raised_private_data_lookup_count;

//! the number of exceptions that escaped a variant callable check (QoreClass::setVariantCallableCheck()) and that the
//! variant search caught, for tests (dbg_variant_callable_check_exceptions(); qore#8463)
DLLLOCAL extern std::atomic<uint64_t> qore_variant_callable_check_exception_count;
#endif

//! the number of resolutions of the type of an AOT instanceof (qore_rt_instanceof_by_type_path()), for tests
//! (dbg_aot_instanceof_resolves(); qore#7416)
DLLLOCAL extern std::atomic<uint64_t> qore_aot_instanceof_resolve_count;

#ifdef DEBUG
//! debug builds: maps every type path to one set of the AOT instanceof type cache, so that tests can make paths share
//! a set whatever the layout of the compiled code (dbg_aot_instanceof_one_set(); qore#7416)
DLLLOCAL extern std::atomic<bool> qore_aot_instanceof_one_set;
#endif

static inline bool q_env_is_set(const char* name) {
    return SystemEnvironment::isSet(name);
}

//! a flag read from the environment the first time it is needed, without a static initialization guard
/** A function-local static is initialized under a guard of the C++ runtime: a child process created with fork()
    while another thread was initializing it (for example, waiting for the environment lock, which the fork handlers
    hold while the process is copied) waits for the guard forever.  This object is constant-initialized instead;
    declare it \c constinit, as a function-local static or at namespace scope:
    @code{.cpp}
    static constinit QoreEnvFlag disable_env("QORE_DISABLE_X");
    const bool disable = disable_env.get();
    @endcode

    Threads that read the flag for the first time at the same time all return the value that the first of them
    stored.
*/
class QoreEnvFlag {
public:
    //! the name must be a string literal
    constexpr QoreEnvFlag(const char* name) : name(name) {
    }

    //! returns true if the variable is set (even to an empty value)
    /** The read of the stored state is inlined explicitly, and the first read of the variable is out of line: GCC's
        decision to inline the whole function at its call sites (in the IR interpreter's loop among them) depended on
        the size of the libqore unit (qore#8024)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool get() const {
        int v = state.load(std::memory_order_acquire);
        if (v < 0) {
            v = readFirst();
        }
        return v != 0;
    }

private:
    //! reads the variable the first time and stores the result; returns the state stored (0 or 1)
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD int readFirst() const {
        int v = q_env_is_set(name) ? 1 : 0;
        int expected = -1;
        if (!state.compare_exchange_strong(expected, v, std::memory_order_acq_rel, std::memory_order_acquire)) {
            v = expected;
        }
        return v;
    }

    const char* name;
    //! -1 = not read yet, 0 = not set, 1 = set
    mutable std::atomic<int> state{-1};
};

//! true if the environment variable is set (even to an empty value), read once for the call site (qore#7086)
/** For a check in code that runs often, such as a pass of the IR optimizer that runs for each instruction:
    q_env_is_set() scans the whole environment each time, so the cost of such code would depend on the size of the
    environment.  Each call site has a QoreEnvFlag of its own, read the first time the site runs; \a name must be a
    string literal.
    @code{.cpp}
    if (QORE_ENV_IS_SET("QORE_DISABLE_X")) {
        return;
    }
    @endcode
*/
#define QORE_ENV_IS_SET(name) ([]() -> bool { \
        static constinit QoreEnvFlag qore_env_flag_(name); \
        return qore_env_flag_.get(); \
    }())

//! Reports a copy that copy-on-write makes of a shared string, list, hash or binary value before changing it
/** Called by the code that changes a value in place (LValueHelper::copyOnWriteNode() and the string append and list
    push helpers of the compiled tiers) only when the value is shared and is copied, so it costs nothing when the value
    is changed in place.  If the environment variable \c QORE_TRACE_COW_COPY is set, writes a line with the type and
    size of the value copied to standard error; a test uses it to check that a loop changing a variable does not copy
    its value on every iteration, which makes the loop quadratic (qore#5578).

    @param node the shared value that is copied
*/
DLLLOCAL void qore_trace_cow_copy(const AbstractQoreNode* node);

//! a value computed the first time it is needed, without a static initialization guard
/** For settings computed from the environment; see QoreEnvFlag.  Declare it \c constinit:
    @code{.cpp}
    static constinit QoreLazyValue<size_t> budget_setting([]() -> size_t {
        QoreEnvironmentValue env("QORE_X_BUDGET");
        return env ? strtoull(env.c_str(), nullptr, 10) : 4096;
    });
    const size_t budget = budget_setting.get();
    @endcode

    Threads that call get() for the first time at the same time can all run the function, so it must have no
    effects other than computing the value; they all return the value that the first of them stored, which is kept
    for the life of the process.
*/
template <typename T>
class QoreLazyValue {
public:
    //! the type of the function that computes the value
    using compute_t = T (*)();

    constexpr QoreLazyValue(compute_t compute) : compute(compute) {
    }

    //! returns the value, computing it the first time
    DLLLOCAL const T& get() const {
        const T* p = value.load(std::memory_order_acquire);
        if (!p) {
            T* v = new T(compute());
            const T* expected = nullptr;
            if (value.compare_exchange_strong(expected, v, std::memory_order_acq_rel, std::memory_order_acquire)) {
                p = v;
            } else {
                delete v;
                p = expected;
            }
        }
        return *p;
    }

private:
    compute_t compute;
    //! the value; never freed, so that it is valid during static destruction
    mutable std::atomic<const T*> value{nullptr};
};

DLLLOCAL QoreParseListNode* make_args(const QoreProgramLocation* loc, QoreValue arg);

DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs(const QoreValue& n, ExceptionSink* xsink);
DLLLOCAL QoreValue copy_value_and_resolve_lvar_refs(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink);

DLLLOCAL void init_qore_types();
DLLLOCAL void delete_qore_types();

DLLLOCAL QoreListNode* stat_to_list(const struct stat& sbuf);
DLLLOCAL QoreHashNode* stat_to_hash(const struct stat& sbuf, const TypedHashDecl* hd = hashdeclStatInfo);
DLLLOCAL QoreHashNode* statvfs_to_hash(const struct statvfs& statvfs);

// only called in stage 1 parsing: true means node requires run-time evaluation
//DLLLOCAL bool needsEval(AbstractQoreNode* n);

//! gets the string value of the given key, if any, in the default encoding; raises \a err if the value is not a string
//! or contains a NUL, and \c ENCODING-CONVERSION-ERROR if the default encoding cannot represent it
/** The value is converted to the default encoding, in which datasources keep their connection values (see
    q_ds_value_to_default(), which raises another exception of the conversion as it is)

    @param secret if true, the value is a secret (ex: a password) and is not shown in the exception raised for a NUL
    character

    @return true if the key has a string value with no NUL character that could be converted, false if not, in which
    case an exception may have been raised
*/
DLLLOCAL bool check_hash_key(const QoreHashNode* h, const char* key, const char* err, std::string& value,
        ExceptionSink* xsink, bool secret = false);

//! converts a datasource value to the default encoding
/** A datasource keeps its connection values (user name, password, database name, database encoding name and
    hostname) as bytes in the default encoding: the C++ API takes them as C strings (ex:
    Datasource::setPendingDBName()), returns them tagged with the default encoding (ex:
    Datasource::getPendingDBName()), and drivers read them in it; a datasource string is parsed into strings in the
    default encoding (parseDatasource()).  A value given in another encoding (ex: a UTF-8 string literal while the
    default encoding is ISO-8859-1) is therefore converted before its bytes are used; a value that the default
    encoding cannot represent raises \c ENCODING-CONVERSION-ERROR instead of being kept as bytes that its encoding tag
    would misdescribe.  The exception does not show the value, which can be a password or a datasource string with a
    password.  Another exception of the conversion (ex: \c THREAD-CANCELLED, where the conversion validates its input
    and is a cancellation point) is raised as it is.

    @param value set to \a str in the default encoding
    @param str the value
    @param what the description of the value for the exception (ex: \c "user name")
    @param xsink for the exception

    @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int q_ds_value_to_default(TempEncodingHelper& value, const QoreString* str, const char* what,
        ExceptionSink* xsink);

//! parses a datasource string given in any encoding and returns a hash of its component parts in the default encoding
/** The string is converted to the default encoding (see q_ds_value_to_default()) and checked for a NUL character,
    which raises \c DATASOURCE-PARSE-ERROR without showing the string, as it can contain a password; then it is parsed
    with parseDatasource()

    @return the hash of the component parts, or nullptr if an exception was raised
*/
DLLLOCAL QoreHashNode* q_parse_datasource_string(const QoreString& ds, ExceptionSink* xsink);

//! the text that replaces the user name, the password and the database name of a datasource in messages (qore#6961)
#define QORE_DS_MASK "****"

//! returns true if the given string can be the name of a DBI driver (qore#6961)
/** A DBI driver name has only ASCII letters, digits, \c '_' and \c '-', and is not empty; any other string, such as a
    datasource string, which can contain a user name, a password and a database name, or a path, is never looked up
    as a driver or loaded as a module, and is never shown in an exception
*/
DLLLOCAL bool q_dbi_valid_driver_name(const char* name);

//! raises \a err for a DBI driver name that is not valid (see q_dbi_valid_driver_name()), without showing it
/** @return -1
*/
DLLLOCAL int q_dbi_raise_invalid_driver_name(ExceptionSink* xsink, const char* err);

//! appends the description of a datasource for a message, with its user name, password and database name masked
/** The description has the form <tt>driver:****</tt><tt>&#47;****</tt><tt>\@****[%host[:port]]</tt>, as in the database
    test helpers (qore#6934): the user name, the password and the database name are always replaced with
    \ref QORE_DS_MASK, whether they are set or not, so that a message shows none of them, and not whether they are set;
    the driver name is shown only if it is a valid driver name (see q_dbi_valid_driver_name()), as otherwise it can be
    a datasource string; the host and port are shown if set (qore#6961)

    @param str the string to append the description to
    @param driver the driver name, if any
    @param host the host name, if any
    @param port the port, if any
*/
DLLLOCAL void q_ds_append_masked(QoreString& str, const char* driver, const char* host, int port);

//! appends the description of a datasource for a message, with its user name, password and database name masked
/** See q_ds_append_masked(QoreString&, const char*, const char*, int); \a host_len is the byte length of \a host,
    so that a host with a NUL character is not shown (qore#6988)
*/
DLLLOCAL void q_ds_append_masked(QoreString& str, const char* driver, const char* host, size_t host_len, int port);

//! appends the description of a datasource for a message, with its user name, password and database name masked
/** See q_ds_append_masked(QoreString&, const char*, const char*, int); the values in use of the datasource are read,
    so the caller must be able to read them (as for Datasource::getUsernameStr())
*/
DLLLOCAL void q_ds_append_masked(QoreString& str, const Datasource& ds);

//! appends the description of a datasource for a message with its pending host and port, read together (qore#6988)
/** See q_ds_append_masked(QoreString&, const char*, const char*, int); the pending host and port are read in one
    critical section, so that the description never pairs the host with a port set for another; never raises an
    exception
*/
DLLLOCAL void q_ds_append_masked_pending(QoreString& str, const Datasource& ds);

//! appends the description of a datasource string that cannot be parsed for a message, with no part that can contain a credential
/** The string is described as <tt>driver:****</tt> if it starts with a valid driver name followed by \c ':', or as
    \c "****" otherwise (qore#6961)
*/
DLLLOCAL void q_ds_append_masked_string(QoreString& str, const char* ds);

//! appends the masked description of a datasource string for a message (qore#6988)
/** The string is parsed as with parse_datasource(); the description of a string that can be parsed is made with
    q_ds_append_masked(QoreString&, const char*, const char*, int) from its driver name, host and port, and that of a
    string that cannot be parsed with q_ds_append_masked_string(); never raises an exception
*/
DLLLOCAL void q_ds_append_masked_string_desc(QoreString& str, const QoreString& ds);

//! returns a copy of the options of a datasource with the value of each option that cannot be shown masked (qore#7070)
/** The value of an option is shown only as in q_ds_masked_hash(): if \a driver is a driver already loaded that
    registers the option with option flags without \ref QDBI_OPT_SENSITIVE, if its name names no credential, and only
    as a string, if it can be shown in a datasource string; every other value is replaced with \ref QORE_DS_MASK
    (fail-closed: an option of a driver that is not loaded, or that the driver registers without flags or does not
    register, is masked); no module is loaded;
    never raises an exception

    @param driver the driver name, if any
    @param opts the options, if any

    @return a new hash with the keys of \a opts, owned by the caller
*/
DLLLOCAL QoreHashNode* q_dbi_mask_options(const char* driver, const QoreHashNode* opts);

//! appends the masked description of a datasource hash for a message (qore#6988)
/** The description is made with q_ds_append_masked(QoreString&, const char*, const char*, int) from the \c "type",
    \c "host" and \c "port" keys of the hash (as in a datasource hash returned by parse_datasource()); a \c "type" or
    \c "host" value that is not a string is ignored, as is a \c "port" value that is not an integer or a string with
    an integer; never raises an exception
*/
DLLLOCAL void q_ds_append_masked_hash(QoreString& str, const QoreHashNode* h);

//! the database name is shown in a masked datasource (see q_ds_masked_hash()); a db:// safe URL shows it (qore#7017)
#define QDS_MASK_SHOW_DB (1 << 0)
//! the character encoding and the option names are shown in a masked datasource, with the option values that can be shown
/** See q_ds_masked_hash(); a db:// safe URL and serialized SqlUtil data show them (qore#7016, qore#7017); only the
    value of an option that the driver, already loaded, registers with option flags without declaring it sensitive,
    and whose name names no credential, is shown (qore#7070)
*/
#define QDS_MASK_SHOW_OPTIONS (1 << 1)

//! returns the masked form of a datasource hash as a hash (qore#7016, qore#7017)
/** The hash has the keys of a datasource hash, with the masking of q_ds_append_masked_flags():
    - \c "type": the driver name, or \ref QORE_DS_MASK if it is not a valid driver name
    - \c "user": always \ref QORE_DS_MASK, whether a user is set or not
    - \c "db": the database name in UTF-8 with \ref QDS_MASK_SHOW_DB if it can be only a database name (valid in its
      encoding, with no control or bidirectional formatting character, no separator of a datasource string, and no
      \c "=", \c ";" or \c "://", as a connection string with credentials has), otherwise always \ref QORE_DS_MASK
    - \c "charset": the encoding, with \ref QDS_MASK_SHOW_OPTIONS only, if it is a valid encoding name
    - \c "host" and \c "port": as in q_ds_append_masked()
    - \c "options": with \ref QDS_MASK_SHOW_OPTIONS only: the option names, each with the value
      \ref QORE_DS_MASK, except an option that the driver, if it is already loaded, registers with option flags
      without \ref QDBI_OPT_SENSITIVE and whose name names no credential, whose value is shown as a string if it is a
      string, a number or a boolean whose string form has only printable ASCII characters and no separator of a
      datasource string or of its option block (q_dbi_shown_option(); qore#7070; fail-closed: every option of a driver
      that is not loaded, an option registered without flags or not registered, an option whose name names a
      credential and a sensitive option are masked, and the driver is never loaded); if a name is not a valid option
      name, the value of \c "options" is \ref QORE_DS_MASK instead

    The password is never in the hash.  Never raises an exception; values are read with QoreStringDataHelper, so
    inline short strings are read as well.

    @param h the datasource hash, if any
    @param flags a combination of QDS_MASK_* flags
*/
DLLLOCAL QoreHashNode* q_ds_masked_hash(const QoreHashNode* h, unsigned flags);

//! appends the masked description of a datasource hash with the given flags (qore#7016, qore#7017)
/** The description has the form
    <tt>driver:****</tt><tt>/</tt><tt>****</tt><tt>\@db[(charset)][%host[:port]][{opt=value,...}]</tt>, made from
    q_ds_masked_hash(); with no flags, it is identical to the description of q_ds_append_masked_hash().  A separate
    name, so that a call with flags never resolves to an overload of q_ds_append_masked().
*/
DLLLOCAL void q_ds_append_masked_flags(QoreString& str, const QoreHashNode* h, unsigned flags);

//! appends the masked description of a datasource string with the given flags (qore#7016, qore#7017)
/** As q_ds_append_masked_string_desc() with no flags: a string that cannot be parsed, or whose option block has an
    \c '@', is described by its driver name only
*/
DLLLOCAL void q_ds_append_masked_string_flags(QoreString& str, const QoreString& ds, unsigned flags);

//! returns the masked form of a datasource string as a hash (qore#7016, qore#7017)
/** As q_ds_masked_hash(); a string that cannot be parsed, or whose option block has an \c '@', gives a hash with
    only \c "type": the driver name, or \ref QORE_DS_MASK
*/
DLLLOCAL QoreHashNode* q_ds_masked_string_hash(const QoreString& ds, unsigned flags);

//! sets the name of the connection that a datasource was created for, once (qore#7016)
/** @return 0 for OK, -1 if \c DATASOURCE-CONNECTION-NAME-ERROR was raised (an empty name, or another name is set)
*/
DLLLOCAL int q_ds_set_connection_name(Datasource& ds, const QoreString& name, ExceptionSink* xsink);

//! returns the name of the connection that a datasource was created for with a reference, or nullptr (qore#7016)
DLLLOCAL QoreStringNode* q_ds_get_connection_name(const Datasource& ds);

//! returns the QDS_MASK_* flags for the options of mask_datasource() and mask_datasource_hash()
/** The options are \c "show_db" (\ref QDS_MASK_SHOW_DB) and \c "show_options" (\ref QDS_MASK_SHOW_OPTIONS), each
    taken as a boolean value.

    @return 0 for OK, -1 if \c DATASOURCE-MASK-ERROR was raised for an unknown option (whose name is not shown)
*/
DLLLOCAL int q_ds_mask_flags(const QoreHashNode* opts, unsigned& flags, ExceptionSink* xsink);

//! checks that a secret string (a password, a datasource or URL string with a password) has no NUL character
/** Like q_check_no_nul(const char*, size_t, const char*, const char*, const char*, ExceptionSink*), except that the
    exception raised does not show the string or the position of the NUL character, so that no part of the secret
    appears in the exception; the description is: <tt>\<what\> contains a NUL character; \<what_plural\> cannot
    contain NUL characters</tt>

    @return 0 if the string has no NUL character, -1 if it has one and an exception was raised
*/
DLLLOCAL int q_check_secret_no_nul(const char* str, size_t len, const char* what, const char* what_plural,
        const char* err, ExceptionSink* xsink);

//! checks that a host name or address and a service name for the resolver or a socket have no NUL character
/** @param host the host name or address, if any
    @param service the service name or port number, if any
    @param err the error code of the exception to raise if either string contains a NUL character

    @return 0 if neither string contains a NUL character, -1 if one does and an exception was raised
*/
DLLLOCAL int q_check_host_service(const QoreString* host, const QoreString* service, const char* err,
        ExceptionSink* xsink);

//! how q_check_http_header_values() checks a header field name, besides its control and NEL characters
enum q_http_name_rule_e : unsigned char {
    //! no other check: for callers that check names themselves or give no headers (the request checks of the HTTP/1.1
    //! client poll operation, which checks each name as a token when it writes the request and drops a pseudo-header
    //! field, and the request-line checks of the HTTP/2, HTTP/3 and HTTPClient methods, which give no headers)
    QHNR_TEXT = 0,
    //! a name is an ASCII HTTP token, and a pseudo-header field name is refused as one that an HTTP/1.1 message cannot
    //! have (the HTTP/1.1 writers of Socket, which write every field as given; see q_check_http_field_name())
    QHNR_TOKEN = 1,
    //! a name is an ASCII HTTP token, and a pseudo-header field name is refused as one that the client sets itself
    //! (HTTPClient, on every protocol: the method, target, authority and scheme of a request come from its own
    //! arguments and URL, and the protocol of an extended CONNECT from the call's protocol argument; qore#9195)
    QHNR_TOKEN_NO_PSEUDO = 2,
};

//! checks the names and string values of HTTP headers to be sent
/** Names, string values and the strings in list values cannot contain NUL or other control characters than
    horizontal tab, or a NEL character, in any encoding (see q_check_http_string()); a value is not shown in the
    exception, as a header can carry credentials (ex: \c Authorization or \c Cookie), and the error of a value names
    the field only if its name is an ASCII HTTP token, as a name given as <tt>"name: value"</tt> can
    carry one too, and otherwise gives only the length of the name and the offset of its first byte that is not
    allowed; the error of a name that has a control or NEL character gives only its length and the offset of that
    character, as over HTTP/2 and HTTP/3; with a \a name_rule other than QHNR_TEXT, a name is also checked as an
    ASCII HTTP token by q_check_http_field_name() in the same pass, after its values

    @return 0 if the headers can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_header_values(const QoreHashNode* headers, const char* err, ExceptionSink* xsink,
        q_http_name_rule_e name_rule = QHNR_TEXT);

//! checks the name and value of an HTTP/2 or HTTP/3 header field to be sent, which are UTF-8 text
/** The name is checked by q_check_http_field_name(), with pseudo-header fields allowed for a \a request; the value
    cannot contain NUL, NEL or other control characters than horizontal tab, by the text rule of
    q_check_http_string() for a string in UTF-8; neither is shown in the exception, as a header can carry credentials
    (ex: \c Authorization or \c Cookie), and so can a name given as <tt>"name: value"</tt>: the error of a value
    names the field only if its name is an ASCII HTTP token (or ":" and a token), and otherwise gives only the length
    of the name and the offset of its first byte that is not allowed

    @return 0 if the field can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_field(const char* name, size_t name_len, const char* value, size_t value_len,
        bool request, const char* err, ExceptionSink* xsink);

//! sets \a desc to the error of an HTTP header value that cannot be converted from its encoding to UTF-8
/** The field is named only if its name is an ASCII HTTP token (the error can be made before the name is checked);
    the value is not given
*/
DLLLOCAL void q_http_header_text_error(std::string& desc, const char* name, size_t name_len, const QoreEncoding* enc);

//! checks the name of an HTTP header field to be sent
/** The name must be an ASCII HTTP token (RFC 9110 section 5.6.2; RFC 9113 section 8.2.1 and RFC 9114 section 4.2
    for HTTP/2 and HTTP/3, whose sessions send it in lower case), on every protocol.  A pseudo-header field name
    (\c ":authority", \c ":method", \c ":path", \c ":protocol" or \c ":scheme") is allowed only if \a pseudo_ok
    (the fields of an HTTP/2 or HTTP/3 request).  No character of the name is given in the exception, only its length
    and the offset of its first byte that is not allowed.

    @return 0 if the name can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_field_name(const char* name, size_t name_len, bool pseudo_ok, const char* err,
        ExceptionSink* xsink);

//! checks the fields of an HTTP/2 or HTTP/3 header block to be submitted, with q_check_http_field()
/** Every request, response and push promise that Http2Session and QuicSession submit is checked here, whichever API
    gives it (the Socket class, the poll operations and the client connections), so that a CR or LF in a field cannot
    reach an intermediary that writes the message to HTTP/1.1, where it would end the field and start another one

    @param headers a range of name and value pairs of std::string, pseudo-header fields included
    @param request true for the fields of a request or HTTP/2 push promise, which can have request pseudo-header fields
    (see q_check_http_field_name()); false for a response, which can have none

    @return 0 if the fields can be sent, -1 if not and an exception was raised
*/
template<typename HeaderRange>
DLLLOCAL int q_check_http_fields(const HeaderRange& headers, bool request, ExceptionSink* xsink) {
    for (const auto& h : headers) {
        if (q_check_http_field(h.first.data(), h.first.size(), h.second.data(), h.second.size(), request,
                "HTTP-HEADER-ERROR", xsink)) {
            return -1;
        }
    }
    return 0;
}

//! checks a field of an HTTP trailer section to be sent
/** The name must be an HTTP token (RFC 9110 section 5.6.2) and not a field that frames or routes the message, is
    specific to the connection, or carries authentication, a request modifier or content metadata (RFC 9110 section
    6.5.1), or a variant of one of their names in other characters than letters and digits (ex: \c Content_Length);
    the value, which is UTF-8 text, cannot contain NUL, NEL or other control characters than horizontal tab (the
    text rule of q_check_http_string()).  Neither a name that is not a token nor a value is given in the exception.

    @return 0 if the field can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_trailer_field(const char* name, size_t name_len, const char* value, size_t value_len,
        const char* err, ExceptionSink* xsink);

//! The server that receives an HTTP request from a client request builder
enum class QoreHttpHop {
    //! a proxy: a plain \c http request sent through a configured proxy, in absolute-form
    Proxy,
    //! any other server: the server of the request's origin, contacted directly or through a tunnel
    Server,
};

//! returns true if a header field name is \c Proxy-Authorization, without regard to case and with every character
//! other than a letter or a digit read as \c "-" (ex: \c Proxy_Authorization)
DLLLOCAL bool q_http_is_proxy_authorization(const char* name, size_t name_len);

//! returns true if a header field that the caller gives is not sent to the given server
/** The caller's \c Proxy-Authorization field carries credentials for a proxy, and it is sent only to a proxy: never
    to a server contacted directly, through a tunnel or after a redirect.  The name is compared without regard to case
    and with every character other than a letter or a digit read as \c "-" (ex: \c Proxy_Authorization), as a server
    that maps such characters to \c "-" reads it.  A field that is left out is named in a trace message of a debug
    build (printd()), never its value.
*/
DLLLOCAL bool q_http_caller_field_not_sent(const char* name, size_t name_len, QoreHttpHop hop);

//! returns a copy of the caller's header fields without the fields that q_http_caller_field_not_sent() leaves out
//! for the server, or nullptr if no field is left out
DLLLOCAL QoreHashNode* q_http_caller_fields_for(const QoreHashNode* headers, QoreHttpHop hop, ExceptionSink* xsink);

//! checks the fields of an HTTP trailer section to be sent, with their values converted to strings as written and
//! checked as text in their encoding (q_check_http_string())
/** @see q_check_http_trailer_field()
*/
DLLLOCAL int q_check_http_trailers(const QoreHashNode* trailers, const char* err, ExceptionSink* xsink);

//! checks the method, request target and headers of an HTTP request to be sent
/** The method and header names and values cannot contain NUL or other control characters than horizontal tab (see
    q_check_http_text()), and the method must be an HTTP token (RFC 9110 section 5.6.2), so that it cannot be read as
    more than one field of the request line (qore#9089).

    @param method the HTTP method, if any
    @param path the request target, if any; not shown in the exception, as a query can carry credentials
    @param headers the request headers, if any; see q_check_http_header_values()
    @param path_sent_as_is true if the request target is written to the message as given, so that it cannot contain
    control characters, a horizontal tab or a space either (RFC 9112 sections 3 and 3.2); false if it is
    percent-encoded before it is sent, so that only a NUL character, which would cut it, is refused
    @param name_rule how a header name is checked besides its control and NEL characters (see
    q_check_http_header_values())

    @return 0 if the request can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_request(const QoreString* method, const QoreString* path, const QoreHashNode* headers,
        const char* method_err, const char* path_err, const char* header_err, ExceptionSink* xsink,
        bool path_sent_as_is = true, q_http_name_rule_e name_rule = QHNR_TEXT);

//! checks the method and request target of a request as the bytes that are sent
/** For a transport that takes the method and target from more than one source (such as HTTP/2, where the caller's
    \c ":method" and \c ":path" pseudo-headers are sent), so that the values sent are checked: the method must be an
    HTTP token (RFC 9110 section 5.6.2), and the target cannot contain whitespace or another control character
    (qore#9089); the target is not shown in the exception, as a query can carry credentials

    @return 0 if the request can be sent, -1 if not and an exception was raised with \a err and \c EINVAL as its
    argument
*/
DLLLOCAL int q_check_http_request_line_parts(const char* method, size_t method_len, const char* target,
        size_t target_len, const char* err, ExceptionSink* xsink);

//! checks a string written to a line or field of an HTTP message: a request or status line or a header
/** The string cannot contain a NUL character, which would cut it, or another control character than horizontal tab,
    since CR and LF would end the line or field and start another one (request splitting, header injection), and no
    other control character can be in an HTTP line or field (RFC 9110 section 5.5, RFC 9112 sections 3 and 4).

    @param secret if true, the string is not shown in the exception, and neither is the position of the character

    @return 0 if the string can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_text(const char* str, size_t len, const char* what, const char* what_plural,
        const char* err, bool secret, ExceptionSink* xsink);

//! checks a string written to a line or field of an HTTP message as text, in any encoding
/** The text of the string in UTF-8 is checked as by q_check_http_text(), and it cannot contain a NEL character
    (U+0085), which some parsers read as a line end either: in an encoding whose bytes are not those of its characters
    in UTF-8 (EBCDIC, UTF-7), a CR, LF or NEL character is another byte, and the string is converted before it is
    sent (qore#9022).  A string that cannot be converted to UTF-8 is refused without its text.

    @param secret if true, the string is not shown in the exception, and neither is the position of the character
    @param check_bytes if true, the bytes of a string in another encoding than UTF-8 are checked as by
    q_check_http_text() too, for a string that can be written as it is (so that a string in UTF-16, which has NUL
    bytes, is refused); false for a string that is always converted to UTF-8 or the default encoding before it is
    used, such as a URL

    @return 0 if the string can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_http_string(const QoreString& str, const char* what, const char* what_plural,
        const char* err, bool secret, ExceptionSink* xsink, bool check_bytes = true);

//! Decode a URL credential without exposing its contents in diagnostics
DLLLOCAL int q_decode_url_userinfo(const QoreString* str, const QoreEncoding* enc, std::string& out,
        bool is_password, const char* err, ExceptionSink* xsink);

//! Escape a decoded credential when reconstructing a URL
DLLLOCAL void q_concat_url_userinfo(QoreString& url, const std::string& str, bool is_password);

//! checks a string written to a command line of a line-based protocol such as FTP
/** The string cannot contain a NUL character, which would cut it, or a CR or LF character, which would end the
    command line and start another command (command injection).

    @param secret if true, the string is not shown in the exception, and neither is the position of the character

    @return 0 if the string can be sent, -1 if not and an exception was raised
*/
DLLLOCAL int q_check_line_text(const char* str, size_t len, const char* what, const char* what_plural,
        const char* err, bool secret, ExceptionSink* xsink);

//! appends a string to an exception description: escaped, with at most its first 64 characters
DLLLOCAL void q_append_escaped(QoreString& desc, const char* str, size_t len);

// class for master namespace of all builtin classes, constants, etc
class StaticSystemNamespace : public RootQoreNamespace {
public:
    DLLLOCAL StaticSystemNamespace();

    DLLLOCAL ~StaticSystemNamespace();
};

// master namespace of all builtin classes, constants, etc
DLLLOCAL extern StaticSystemNamespace* staticSystemNamespace;

class QoreParseListNodeParseInitHelper {
public:
    DLLLOCAL QoreParseListNodeParseInitHelper(QoreParseListNode* l) : l(l) {
    }

    DLLLOCAL QoreValue parseInit(QoreParseContext& parse_context) {
        //printd(5, "QoreListNodeParseInitHelper::parseInit() this=%p %d/%d (l=%p)\n", this, index(),
        //  getList()->size(), getList());

        parse_context.typeInfo = nullptr;
        QoreValue& n = l->getReference(pos);
        int pflag = parse_context.setFlags(PF_FOR_ASSIGNMENT);
        bool err = (bool)parse_init_value(n, parse_context);
        parse_context.pflag = pflag;
        if (err && !error) {
            error = true;
        }
        return n;
    }

    DLLLOCAL bool next() {
        ++pos;
        if (pos == (int)l->size()) {
            pos = -1;
            return false;
        }
        return true;
    }

    DLLLOCAL int index() {
        return pos;
    }

    DLLLOCAL bool hasError() const {
        return error;
    }

private:
    QoreParseListNode* l;
    int pos = -1;
    bool error = false;
};

class QorePossibleListNodeParseInitHelper {
public:
    DLLLOCAL QorePossibleListNodeParseInitHelper(QoreValue& n, QoreParseContext& parse_context) {
        // if the expression is not a list, then initialize it now
        // and save the return type
        parse_context.typeInfo = nullptr;
        error = parse_init_value(n, parse_context);
        typeInfo = parse_context.typeInfo;
        //printd(5, "QorePossibleListNodeParseInitHelper::QorePossibleListNodeParseInitHelper() n: %s\n",
        //    n.getFullTypeName());
        if (n.getType() == NT_LIST) {
            l = n.get<QoreListNode>();
            finished = false;
        } else if (n.getType() == NT_PARSE_LIST) {
            pl = n.get<QoreParseListNode>();
            finished = false;
        } else {
            // set type info to 0 if the expression can return a list
            // FIXME: set list element type here when list elements can have types
            //printd(5, "singleTypeInfo: %s la: %d\n", n.getFullTypeName(),
            //    QoreTypeInfo::parseAccepts(listTypeInfo, singleTypeInfo));
            if (!QoreTypeInfo::parseAccepts(listTypeInfo, parse_context.typeInfo)) {
                singleTypeInfo = parse_context.typeInfo;
            }
            single_val = n;
        }
    }

    //! Returns the RHS value at position \a idx (or NOTHING if out of range) for read compatibility checks (qore#10455)
    DLLLOCAL QoreValue getCurrentValue(int idx) const {
        if (idx < 0) {
            return QoreValue();
        }
        size_t i = static_cast<size_t>(idx);
        if (pl) {
            return i < pl->size() ? pl->get(i) : QoreValue();
        }
        if (l) {
            return i < l->size() ? l->retrieveEntry(i) : QoreValue();
        }
        return i == 0 ? single_val : QoreValue();
    }

    DLLLOCAL bool noArgument() const {
        return finished;
    }

    //! Returns the parse type of the whole expression, as its parse initialization gave it
    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL bool next() {
        if (finished) {
            return false;
        }

        if (++pos == sizeIntern()) {
            finished = true;
            return false;
        }
        return true;
    }

    DLLLOCAL size_t size() const {
        return finished ? 1 : sizeIntern();
    }

    DLLLOCAL void parseInit(QoreParseContext& parse_context);

    DLLLOCAL bool hasError() const {
        return error;
    }

private:
    QoreListNode* l = nullptr;
    QoreParseListNode* pl = nullptr;
    QoreValue single_val{};
    bool finished = true;
    size_t pos = -1;
    const QoreTypeInfo* singleTypeInfo = nullptr;
    //! the parse type of the whole expression
    const QoreTypeInfo* typeInfo = nullptr;
    bool error = false;

    DLLLOCAL size_t sizeIntern() const {
        return l ? l->size() : pl->size();
    }
};

DLLLOCAL void raise_nonexistent_method_call_warning(const QoreProgramLocation* loc, const QoreClass* qc,
        const char* method);

/*
class abstract_assignment_helper {
public:
   DLLLOCAL virtual AbstractQoreNode* swapImpl(AbstractQoreNode* v, ExceptionSink* xsink) = 0;
   DLLLOCAL virtual AbstractQoreNode* getValueImpl() const = 0;
};
*/

class qore_hash_private;
class qore_object_private;
class HashMember;

class hash_assignment_priv {
public:
    qore_hash_private& h;
    HashMember* om = nullptr;
    qore_object_private* o = nullptr;
    //! true if the member did not exist and was created for this assignment
    bool created_member = false;

    DLLLOCAL hash_assignment_priv(qore_hash_private& n_h, HashMember* n_om, bool n_created_member = false)
            : h(n_h), om(n_om), created_member(n_created_member) {
    }

    DLLLOCAL hash_assignment_priv(qore_hash_private& n_h, const char* key, bool must_already_exist = false,
            qore_object_private* obj = nullptr);

    DLLLOCAL hash_assignment_priv(QoreHashNode& n_h, const char* key, bool must_already_exist = false);

    DLLLOCAL hash_assignment_priv(QoreHashNode& n_h, const std::string &key, bool must_already_exist = false);

    DLLLOCAL hash_assignment_priv(ExceptionSink* xsink, QoreHashNode& n_h, const QoreString& key,
            bool must_already_exist = false);

    DLLLOCAL hash_assignment_priv(ExceptionSink* xsink, QoreHashNode& n_h, const QoreString* key,
            bool must_already_exist = false);

    DLLLOCAL void reassign(const char* key, bool must_already_exist = false);

    DLLLOCAL const char* getKey() const;

    DLLLOCAL QoreValue swapImpl(QoreValue v);

    DLLLOCAL QoreValue getImpl() const;

    DLLLOCAL QoreValue operator*() const {
        return getImpl();
    }

    DLLLOCAL bool exists() const {
        return (bool)om;
    }

    //! assigns the value to the key; returns 0 for OK, -1 if THIS assignment failed
    /** the return value reflects only this assignment; it is not derived from the state of \a xsink, which may
        already hold an unrelated exception when a caller reuses a long-lived sink
    */
    DLLLOCAL int assign(QoreValue v, ExceptionSink* xsink);
    DLLLOCAL int assignNative(QoreValue v, ExceptionSink* xsink);
    template <bool Native>
    DLLLOCAL int assignNativeImpl(QoreValue v, ExceptionSink* xsink);
    //! assign() that gives the value to release to the caller: the value replaced, or the value that was not assigned
    /** The caller releases it when it does not use the hash any more and holds no lock: the release can run a
        destructor that removes the key, and with it the member that this object refers to.  Values are released here
        only by the conversion of the new value to the type of the hash's values (the one that was converted), and when
        the hash takes a copy of its own of a value that a weak reference designates (the original, also when the copy
        cannot be made: a caller that holds a lock keeps a reference of its own to it)

        @param old an empty value, set to the value replaced, or to the value that the hash refused, with its reference

        @throw std::bad_alloc a copy of the value could not be made; the value is released, \a old is empty and the
        value of the key is not changed (a key created for the assignment stays without a value)
    */
    DLLLOCAL int assignTakeOld(QoreValue v, QoreValue& old, ExceptionSink* xsink,
        q_lvalue_vts_e source = QLVTS_None);
    template <bool Native>
    DLLLOCAL int assignTakeOldImpl(QoreValue v, QoreValue& old, ExceptionSink* xsink,
        q_lvalue_vts_e source = QLVTS_None);

    //! assigns the value to the key; returns 0 for OK, -1 if THIS assignment failed (see the overload above)
    DLLLOCAL int assign(QoreValue v, SafeDerefHelper& sdh, ExceptionSink* xsink);

    DLLLOCAL int assign(QoreValue v, SafeDerefHelper& sdh, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    template <bool Lexical>
    DLLLOCAL int assignImpl(QoreValue v, SafeDerefHelper& sdh, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    DLLLOCAL QoreValue swap(QoreValue v) {
        return swapImpl(v);
    }

    //! removes a member created for this assignment when the assignment was rejected
    /** a member declared by a hashdecl belongs to the hash even when it was created here, so it is kept
    */
    DLLLOCAL void removeMemberCreatedForAssignment();

    DLLLOCAL static hash_assignment_priv* get(HashAssignmentHelper& h) {
        return h.priv;
    }
};

DLLLOCAL void qore_machine_backtrace();

#ifndef QORE_THREAD_STACK_BLOCK
#define QORE_THREAD_STACK_BLOCK 64
#endif

template <typename T, int S1 = QORE_THREAD_STACK_BLOCK>
class ThreadBlock {
private:
    DLLLOCAL ThreadBlock(const ThreadBlock&);

public:
    T var[S1];
    int pos = 0;
    ThreadBlock<T, S1>* prev, * next = nullptr;

    DLLLOCAL ThreadBlock(ThreadBlock* prev = nullptr) : prev(prev) { }
    DLLLOCAL ~ThreadBlock() { }
    DLLLOCAL T& get(int p) {
        return var[p];
    }

    DLLLOCAL bool frameBoundary(int p);
};

template <typename T, int S1 = QORE_THREAD_STACK_BLOCK>
class ThreadLocalDataIterator {
    typedef ThreadLocalDataIterator<T, S1> self_t;

public:
    typedef ThreadBlock<T, S1> Block;

protected:
    Block* orig = nullptr, * curr = nullptr;
    int pos = 0;

public:
    DLLLOCAL ThreadLocalDataIterator(Block* n_orig)
        : orig(n_orig && n_orig->pos ? n_orig : nullptr) {
    }

    DLLLOCAL ThreadLocalDataIterator() {
    }

    DLLLOCAL bool next() {
        if (!orig) {
            return false;
        }

        do {
            if (!curr) {
                curr = orig;
                pos = orig->pos - 1;
            } else {
                --pos;
                if (pos < 0) {
                    if (!curr->prev) {
                        curr = 0;
                        pos = 0;
                        return false;
                    }
                    curr = curr->prev;
                    pos = curr->pos - 1;
                }
            }
            //printd(5, "ThreadLocalDataIterator::next() this: %p curr: %p pos: %d b: %d\n", this, curr, pos, curr->frameBoundary(pos));
        } while (curr->frameBoundary(pos));

        return true;
    }

    DLLLOCAL T& get() {
        assert(curr);
        return curr->get(pos);
    }
};

#ifdef DEBUG
//! true if the debug hook armed with qore_dbg_fail_stack_block() makes this allocation of a block of a thread's local
//! or closure variable stack fail (dbg_fail_allocation(n, -3); qore#8106)
DLLLOCAL bool qore_dbg_stack_block_fails();

//! the frame boundaries whose push failed for a stack block that the debug hook failed (dbg_stack_block_failures())
enum qore_dbg_stack_block_failure_site {
    //! the frame boundary of the local variable stack
    QDSBF_LOCAL_FRAME_BOUNDARY = 0,
    //! the frame boundary of the closure variable stack, after the one of the local variable stack was pushed
    QDSBF_CLOSURE_FRAME_BOUNDARY = 1,
};

//! counts a frame boundary whose push failed in the current thread (debug builds only; qore#8106)
DLLLOCAL void qore_dbg_note_stack_block_failure(qore_dbg_stack_block_failure_site site);

//! counts a variable that the frame left on the local (\a closure false) or closure variable stack of the current
//! thread above its frame boundary, which popping the boundary removed (debug builds only, qore#8470)
/** A frame uninstantiates the variables that it instantiated itself: an entry left there comes from an instantiation
    or a release that was not unwound (dbg_frame_boundary_leftovers())
*/
DLLLOCAL void qore_dbg_note_frame_boundary_leftover(bool closure);
#endif

//! A stack of a thread in blocks of \a S1 entries: the local variable stack and the closure variable stack
/** The entries are in a doubly-linked list of blocks; \c curr is the block of the top of the stack.  The blocks after
    the current one that the stack has used are kept for reuse, up to MaxSpareBlocks of them (qore#8106): a call
    whose frame fills more than one block then allocates nothing once the thread has made one of its size, as the
    arguments of a call do (qore#5728, qore#8056).  A stack that kept only one block after the current one freed all
    the others when the call returned and allocated them again in the next call.

    The bound is small, as the blocks kept are never trimmed while the thread runs (the stack of a thread's outermost
    frame never empties) and a thread has a stack of each kind for each Program that it runs code of: a thread pool
    that runs the code of many Programs keeps them for each thread and Program.  16 spare blocks (about 58 KB of
    local variable stack, 25 KB of closure variable stack) cover the locals of calls of up to about 1000 parameters
    and locals beyond the caller's block; a deeper recursion allocates and frees the blocks beyond them as before.
    IRCallScratch (qore#5728) keeps up to 1 MB, but only one per thread, and trims it to that when its stack empties.
    The bound holds at all times, so trimming the stack again when it empties would free nothing more; all blocks are
    freed when the stack is destroyed, at the end of the thread or of the Program.

    The fast paths of instantiation and uninstantiation (the test of the position in the current block) are inline in
    the subclasses; the moves between blocks are out of line (nextBlock(), prevBlock()), so the code of the fast paths
    is as small as it was.
*/
template <typename T, int S1 = QORE_THREAD_STACK_BLOCK>
class ThreadLocalData {
public:
    typedef ThreadBlock<T, S1> Block;
    typedef ThreadLocalDataIterator<T, S1> iterator;

    //! the number of spare blocks after the current one that the stack keeps at most (qore#8106)
    /** 16 blocks of 64 entries cover the locals of a call of up to about 1000 parameters and locals beyond the block
        of its caller, for about 58 KB (local variable stack) or 25 KB (closure variable stack) kept for each thread
        and Program; see the class description
    */
    static constexpr int MaxSpareBlocks = 16;

    //! the block of the top of the stack
    Block* curr;

    DLLLOCAL ThreadLocalData() : curr(new Block), tail(curr) {
        //printf("this=%p: first curr=%p\n", this, curr);
    }

    DLLLOCAL ~ThreadLocalData() {
#ifdef DEBUG
        //if (curr->pos)
            //printf("~ThreadLocalData::~~ThreadLocalData() this=%p: del curr=%p pos=%d next=%p prev=%p\n", this, curr, curr->pos, curr->next, curr->prev);
#endif
        assert(!curr->prev);
        assert(!curr->pos);
        // frees the first block and the spare blocks after it
        Block* b = curr;
        while (b) {
            Block* n = b->next;
            delete b;
            b = n;
        }
    }

#ifdef DEBUG
    DLLLOCAL bool empty() const {
        return (!curr->pos && !curr->prev);
    }
#endif

    DLLLOCAL int getFrameCount() const {
        return frame_count;
    }

protected:
    int frame_count = -1;

    //! makes the next block the current one when the current block is full: a spare block, or a new one
    /** @return the new current block

        @throw std::bad_alloc if a new block cannot be allocated; the stack is then unchanged
    */
    DLLLOCAL QORE_INTERN_NOINLINE Block* nextBlock() {
        assert(curr->pos == S1);
        if (curr->next) {
            assert(spare_blocks > 0);
            assert(!curr->next->pos);
            --spare_blocks;
        } else {
            assert(!spare_blocks);
            assert(curr == tail);
#ifdef DEBUG
            if (qore_dbg_stack_block_fails()) {
                throw std::bad_alloc();
            }
#endif
            // allocated before the stack is changed, so that a failure leaves it unchanged
            curr->next = new Block(curr);
            tail = curr->next;
        }
        curr = curr->next;
        return curr;
    }

    //! makes the previous block the current one when the current block is empty
    /** The block left is kept as a spare block; the farthest spare block is freed if there are more than
        MaxSpareBlocks then
    */
    DLLLOCAL QORE_INTERN_NOINLINE void prevBlock() {
        assert(!curr->pos);
        assert(curr->prev);
        curr = curr->prev;
        if (++spare_blocks > MaxSpareBlocks) {
            Block* b = tail;
            assert(b != curr);
            assert(!b->pos);
            tail = b->prev;
            tail->next = nullptr;
            delete b;
            --spare_blocks;
        }
    }

private:
    //! the last block: the current one or the farthest spare block
    Block* tail;
    //! the number of spare blocks after the current one; at most MaxSpareBlocks
    int spare_blocks = 0;

    DLLLOCAL ThreadLocalData(const ThreadLocalData&);
};

// maps from Q_AF_* to standard system AF_ constants
DLLLOCAL int q_get_af(int type);
// maps from AF_* to Q_AF_ constants
DLLLOCAL int q_get_raf(int type);
// maps from Q_SOCK_ to standard system SOCK_ constants
DLLLOCAL int q_get_sock_type(int t);

class OptHashRefHelper {
    const ReferenceNode* ref;
    ExceptionSink* xsink;
    ReferenceHolder<QoreHashNode> info;

public:
    DLLLOCAL OptHashRefHelper(QoreListNode* args, unsigned i, ExceptionSink* n_xsink) : ref(test_reference_param(args, i)), xsink(n_xsink), info(ref ? new QoreHashNode(autoTypeInfo) : 0, xsink) {
    }
    DLLLOCAL OptHashRefHelper(const ReferenceNode* n_ref, ExceptionSink* n_xsink) : ref(n_ref), xsink(n_xsink), info(ref ? new QoreHashNode(autoTypeInfo) : 0, xsink) {
    }
    DLLLOCAL ~OptHashRefHelper() {
        if (!ref)
            return;

        ExceptionSink xs;
        QoreTypeSafeReferenceHelper rh(ref, &xs);
        if (xs)
            xsink->assimilate(xs);
        if (!rh)
            return;

        rh.assign(info.release());
        if (xs)
            xsink->assimilate(xs);
    }
    DLLLOCAL QoreHashNode* operator*() {
        return *info;
    }
};

class ClosureParseEnvironment;
class VNode;

//! A variable or member whose initialization expression is being parsed (qore#526)
/** A use of the variable or member in its own initialization expression reads it before it has a value: the
    expression is parsed while an object of this class exists, a use is recorded with parseUse(), and the code that
    parses the declaration raises the parse error with raiseUseError() if getUseLoc() gives a location.

    A use in the body of a closure created in the expression is not recorded: the closure captures the variable and
    reads it when it is called, which can be after the variable is assigned (ex: a closure that calls itself).  The
    targets are hidden in a new variable block (VariableBlockHelper), such as a function body parsed on demand while
    the expression is parsed.
*/
class QoreParseInitializerTarget {
public:
    //! starts the parse of the initialization expression of the given variable or member
    /** @param target the local variable (LocalVar), the static class variable (QoreVarInfo) or the class of the
        member (qore_class_private)
        @param member the name of the member for a member, otherwise nullptr
    */
    DLLLOCAL QoreParseInitializerTarget(const void* target, const char* member = nullptr);

    DLLLOCAL ~QoreParseInitializerTarget();

    //! returns the location of the first use of the target in its initialization expression, or nullptr
    DLLLOCAL const QoreProgramLocation* getUseLoc() const {
        return use_loc;
    }

    //! raises the parse error for a use of the target in its initialization expression, if there was one
    /** @param what the kind of the target in the message (ex: \c "local variable")
        @param name the name of the target

        @return -1 if the error was raised, 0 if not
    */
    DLLLOCAL int raiseUseError(const char* what, const char* name) const {
        return raiseUseError(use_loc, what, name);
    }

    //! raises the parse error for a use of a variable or member at the given location in its initialization
    //! expression, if a location is given
    /** for a declaration that raises the error after its other parse errors, such as type errors

        @return -1 if the error was raised, 0 if not
    */
    DLLLOCAL static int raiseUseError(const QoreProgramLocation* use_loc, const char* what, const char* name);

    //! records a use of the given variable or member at parse time
    DLLLOCAL static void parseUse(const void* target, const char* member, const QoreProgramLocation* loc);

    //! sets the targets of the current parse and returns the previous ones (for a new variable block)
    DLLLOCAL static QoreParseInitializerTarget* swapCurrent(QoreParseInitializerTarget* targets);

private:
    const void* target;
    const char* member;
    //! the closure parse environment of the initialization expression
    ClosureParseEnvironment* cenv;
    //! the location of the first use, if any
    const QoreProgramLocation* use_loc = nullptr;
    QoreParseInitializerTarget* prev;
};

//! Records whether the initialization expression of a class member being parsed needs an object (qore#8987)
/** The initialization expression of a member runs with the object being constructed; an expression needs it if it
    refers to \c self, to a member of the object or to a method of the object (a call of a normal method or a call
    reference to one; a call of a method that can be static or not counts, as does a call reference without the
    class name, which is resolved with the object also for a static method), or if it starts a \c background
    expression in the object's context, also in the code or the default values of a closure that it creates.  The
    parse code of these elements calls parseUse(), which marks the recorder of the expression being parsed.

    Code parsed on demand while the expression is parsed runs at another time and in another context: a function or
    method body, or a constant, is parsed in a VariableBlockHelper, which hides the recorder, as does the parse of the
    default values of a function or method (UserSignature::resolve(); not those of a closure, which are its code), and
    the initialization expression of a member of another class has a recorder of its own.

    AbstractMember::getDefaultValue() of the reflection module evaluates a member's initialization expression without
    an object, and refuses one that needs it (see QoreExternalMemberBase::getDefaultValue())
*/
class QoreParseObjectUseRecorder {
public:
    DLLLOCAL QoreParseObjectUseRecorder() : prev(swapCurrent(this)) {
    }

    DLLLOCAL ~QoreParseObjectUseRecorder() {
        swapCurrent(prev);
    }

    DLLLOCAL QoreParseObjectUseRecorder(const QoreParseObjectUseRecorder&) = delete;
    DLLLOCAL QoreParseObjectUseRecorder& operator=(const QoreParseObjectUseRecorder&) = delete;

    //! returns true if the expression parsed while the recorder was the current one needs an object
    DLLLOCAL bool used() const {
        return use;
    }

    //! records that the code being parsed needs an object, if an initialization expression is being parsed
    DLLLOCAL static void parseUse();

    //! sets the recorder of the current parse and returns the previous one (to hide it for a new scope)
    DLLLOCAL static QoreParseObjectUseRecorder* swapCurrent(QoreParseObjectUseRecorder* recorder);

private:
    QoreParseObjectUseRecorder* prev;
    bool use = false;
};

//! hides the recorder of the use of an object of the initialization expression being parsed for its scope (qore#8987)
class QoreParseObjectUseRecorderHide {
public:
    DLLLOCAL QoreParseObjectUseRecorderHide() : saved(QoreParseObjectUseRecorder::swapCurrent(nullptr)) {
    }

    DLLLOCAL ~QoreParseObjectUseRecorderHide() {
        QoreParseObjectUseRecorder::swapCurrent(saved);
    }

    DLLLOCAL QoreParseObjectUseRecorderHide(const QoreParseObjectUseRecorderHide&) = delete;
    DLLLOCAL QoreParseObjectUseRecorderHide& operator=(const QoreParseObjectUseRecorderHide&) = delete;

private:
    QoreParseObjectUseRecorder* saved;
};

//! hides the initialization expressions being parsed for its scope (qore#526)
/** For the initialization expression of a member or a static class variable, which can be parsed on demand while
    another initialization expression is parsed, and which runs at another time than that expression
*/
class QoreParseInitializerTargetBarrier {
public:
    DLLLOCAL QoreParseInitializerTargetBarrier() : saved(QoreParseInitializerTarget::swapCurrent(nullptr)) {
    }

    DLLLOCAL ~QoreParseInitializerTargetBarrier() {
        QoreParseInitializerTarget::swapCurrent(saved);
    }

private:
    QoreParseInitializerTarget* saved;
};

// pushes a marker on the local variable parse stack so that searches can skip to global thread-local variables when the search hits the marker
/* the block is also a new capture root: a closure being parsed in the enclosing context (e.g. one whose body
   references a function whose body is parsed on demand) cannot capture variables found from inside the block, so
   its parse environment is hidden until the block is left
*/
class VariableBlockHelper {
public:
    DLLLOCAL VariableBlockHelper();
    DLLLOCAL ~VariableBlockHelper();

private:
    ClosureParseEnvironment* closure_parse_env;
    //! the initialization expressions being parsed outside of the block (qore#526)
    QoreParseInitializerTarget* initializer_targets;
    //! the recorder of the use of an object of the initialization expression being parsed outside of the block
    //! (qore#8987)
    QoreParseObjectUseRecorder* object_use_recorder;
};

//! Parses the initializer of a declaration (a class or hashdecl member, a class static variable) in its own scope
/** A declaration's initializer is code of the declaration, not of the code whose parse makes it parse it: a class or
    a hashdecl is parsed when it is first used, which can be in a function, a method or a closure.  The initializer
    sees the program's top-level local variables, as the code of a function does, and none of the local variables of
    the code being parsed, and it is in no closure, so that a top-level variable that it refers to is not captured by
    the closure being parsed (qore#6268)
*/
class DeclarationParseScopeHelper {
public:
    DLLLOCAL DeclarationParseScopeHelper();
    DLLLOCAL ~DeclarationParseScopeHelper();

private:
    VNode* vstack;
    ClosureParseEnvironment* closure_parse_env;
};

class ParseOptionMaps {
protected:
    DLLLOCAL void doMap(int64 code, const char* desc, const char* dom = nullptr);

public:
    typedef std::map<int64, const char*> pomap_t;
    typedef std::map<const char*, int64, ltstr> pormap_t;

    pomap_t pomap, dommap;
    pormap_t pormap, domrmap;

    DLLLOCAL ParseOptionMaps();

    DLLLOCAL QoreHashNode* getCodeToStringMap() const;
    DLLLOCAL QoreHashNode* getStringToCodeMap() const;

    DLLLOCAL QoreHashNode* getDomainToStringMap() const;
    DLLLOCAL QoreHashNode* getStringToDomainMap() const;
};

DLLLOCAL extern ParseOptionMaps& pomaps;

//! Returns the QDOM_* bit for a functional domain name as given in a \c [dom=...] attribute list or a module's
//! \c domains key (the names of the \c DOM_* constants, or the qpp names PROCESS and MODULES; case-insensitive,
//! without the \c QDOM_ prefix), or -1 if the name is unknown
DLLLOCAL int64 qore_get_source_domain(const char* name);

//! Returns the domain names of the given QDOM_* bits as written in a \c [dom=...] attribute list
//! ("PROCESS_CONTROL,NETWORK")
DLLLOCAL std::string qore_get_source_domain_names(int64 dom);

//! Returns a description of the given QDOM_* bits for error messages: each domain name with the parse option that
//! restricts it ("PROCESS_CONTROL (restricted by PO_NO_PROCESS_CONTROL)")
DLLLOCAL std::string qore_describe_source_domains(int64 dom);

//! returns the functional domains of \a domain that the parse options \a po deny: a restricting domain that is set,
//! and a domain that the code has to allow explicitly that is not (see qore_parse_options_allow_domain(), qore#152)
DLLLOCAL int64 qore_parse_options_denied_domains(const QoreParseOptions& po, int64 domain);

//! sets the functional domains that deleting an object of the builtin class needs (the qpp class property delete_dom,
//! qore#9125); its subclasses inherit them
DLLLOCAL void qore_class_set_delete_domain(QoreClass& cls, int64 dom);

class QoreReflectionCaller;

//! returns the functional domains of \a dom that the calling code of a reflection API or the target Program does not
//! allow (see QoreReflectionCaller::allowsDomain()), for the errors that name them (qore#152)
DLLLOCAL int64 qore_reflection_denied_domains(const QoreReflectionCaller& caller, int64 dom,
        const QoreProgram* target);

//! The parse options that code must be parsed with to be run by IR, JIT or tiered execution or compiled by qcc
/** This is \c PO_MODERN: \c PO_ALLOW_BARE_REFS | \c PO_ASSUME_LOCAL (together \c PO_NEW_STYLE) | \c PO_REQUIRE_TYPES |
    \c PO_STRICT_ARGS | \c PO_STRONG_ENCAPSULATION.  \c PO_MODERN also implies the extended option
    QoreParseOptions::NO_SUMMARIZE, but that bit is set whenever all of the bits above are (see
    qore_program_private::applyParseOptionImplications()), so it is not tested separately.

    The option-setting APIs also forbid incompatible compatibility bits while %modern is in effect. Native
    lowering checks the lexical context of every statement and expression with QoreNativeParseInfo, rather than
    relying on the first statement or the Program's final options alone. Code whose final parse options lack any
    of these bits (for example a <tt>.q</tt> file without \c %modern, code with only
    \c %new-style, or \c %modern code in which a later \c %old-style, \c %require-dollar, \c %assume-global or
    \c %loose-args directive disabled one of them) is executed by the AST interpreter only.
*/
static constexpr int64 QORE_IR_REQUIRED_PARSE_OPTIONS = PO_MODERN;

//! Returns true if code with the given parse options may be run by IR, JIT or tiered execution or compiled by qcc
/** This is the single acceptance rule for all of them: the interpreter's explicit \c --exec-mode=ir/jit/tiered check
    (qore_program_private::ensureIrExecMode()), the default execution mode, IR lowering and tiered/JIT promotion, and
    every qcc (AOT) compilation path use it.

    @param po the final parse options of the code (after parse directives)

    @return true if all bits of \ref QORE_IR_REQUIRED_PARSE_OPTIONS are set in @a po
*/
static inline bool qore_parse_options_support_ir(const QoreParseOptions& po) {
    const QoreParseOptions required(QORE_IR_REQUIRED_PARSE_OPTIONS);
    return (po & required) == required;
}

//! Returns a description of the required parse options missing from @a po, or an empty string if there are none
/** Each missing option is given with its \c PO_* name and the parse directive that sets it, e.g.
    <tt>PO_STRICT_ARGS (%strict-args)</tt>, separated by ", ".
*/
DLLLOCAL std::string qore_describe_missing_ir_parse_options(const QoreParseOptions& po);

//! Returns a URL with any password replaced by \c "<masked>", for messages; never fails
/** The password that the parser finds is masked where it appears, and so is the password that release 2.2.1 read in
    the URL as given (a raw \c '#' ends the authority now, but it did not then, so that the parser does not find a
    password with a raw \c '#'; see q_url_legacy_password_differs()); when they differ, the text between them is masked
    too.  In a URL that cannot be parsed, any text between the first \c ':' (outside an IPv6 address in brackets at the
    start of the authority) and the last \c '@' is taken for a password and masked as well.
*/
DLLLOCAL std::string q_mask_url_password(const char* url);
// masks the password in the whole string, including any part after a NUL character
DLLLOCAL std::string q_mask_url_password(const std::string& url);

//! Returns a URL for an error message: masked as q_mask_url_password() masks it, or \c "<masked>" for a URL that the
//! parser refuses, as the credentials in such a URL cannot be found reliably (qore#8959), and for a URL whose host can
//! hold credentials (q_url_compat_host_masked(), qore#9640); an empty string is returned as is; this is also what
//! get_masked_url() returns
DLLLOCAL std::string q_url_message_text(const std::string& url);

//! Returns true if q_url_message_text() (get_masked_url()) of the text of a URL hides more of it than the password
//! that a reader of the URL found in it, which a URL that the reader rebuilds from its parts masks (qore#9640)
/** The hidden text is the text between the longest common prefix and the longest common suffix of the URL and of the
    result of q_url_message_text(); it is "more" unless it is exactly the raw text of \a password (as
    QoreURL::getPassword() gives it) and not empty; an empty hidden text of a masked result is "more" too (ex: for a
    password such as "<", the mask shares its prefix and suffix).  A URL rebuilt from the parts of another reading than
    that of get_masked_url() can show the text that get_masked_url() hides (ex: the path "/SECRET@host" of
    "http:user:8080/SECRET@host"); a reader that gets true gives \a masked, the result of q_url_message_text(),
    instead.  Fails safe: a password whose text cannot be told apart from the mask (ex: one that starts with '<') gives
    true.

    @param url the text of the URL as the reader read it
    @param password the raw password that the reader found in the URL, or nullptr if none
    @param masked set to the result of q_url_message_text() of \a url
*/
DLLLOCAL bool q_url_masked_text_hides_more(const std::string& url, const QoreString* password, std::string& masked);

//! Returns true if the compatibility reading of a URL gives a host that can hold credentials (qore_msg_host_masked())
//! and the strict reading does not give the same host (qore#9640)
/** The compatibility reading can take text of the user information of a URL, with a password, for the host (ex:
    \c "user:password" in <tt>http://user:password:3128/</tt>).  The URL is read with the compatibility reading in
    every URL parse mode, without a warning: it is displayed where the mode can differ from that of the code that reads
    it.  The \c QURL_MODE_* bits of \a options are ignored; the URL is given in UTF-8; never raises an exception

    Used by q_url_message_text() (get_masked_url()) and get_safe_url()
*/
DLLLOCAL bool q_url_compat_host_masked(const std::string& url, int options = 0);
//! returns true if the compatibility reading refuses a URL by the rule of its text authority (qore#9640)
/** The strict reading refuses the whole URL, and the text of the URL before its path (after the first "://" if the
    text before it has none of '/', '?', '#', '@' and ':', otherwise from its start, up to the first '/', '?' or '#')
    is an authority whose host, port or user information is not that of the compatibility reading of the whole URL
    (an empty port and user information with an '@' after the text count too); for a parser of its own that takes
    the authority from the text of a URL (ex: the proxy URL of a connection manager), so that it refuses what
    parse_url() refuses in the compatibility reading
*/
DLLLOCAL bool q_url_compat_refuses_text_authority(const std::string& url);

//! Gives the text of a URL string in UTF-8, for parsing and masking it (qore#9022)
/** The bytes of a string are the text of the URL only in an encoding in which every ASCII character is the same
    byte as in UTF-8 and in which no byte of another character is an ASCII byte; otherwise (ex: UTF-16, UTF-32,
    EBCDIC, UTF-7, ISO-2022-JP), and for any string other than UTF-8 with a character other than ASCII (ex: the trail
    bytes of Shift_JIS can be ASCII delimiters), the string is converted to UTF-8.

    @param url the URL string
    @param utf8 set to the text of the URL in UTF-8
    @param converted set to true if the string was converted

    @return false if the string cannot be converted to UTF-8 (it is not valid in its encoding); \a utf8 is then not
    set
*/
DLLLOCAL bool q_url_utf8_text(const QoreString& url, std::string& utf8, bool& converted);

//! Returns the text of a URL that a client parses and sends: its bytes, or its text in UTF-8 for an encoding whose
//! ASCII characters are other bytes
/** A string in an encoding in which every ASCII character is the same byte as in ASCII and no other character
    has an ASCII byte except as a trail byte (UTF-8, the ISO-8859 encodings, Shift_JIS, GB18030 and the like; see
    qore_encoding_private::isAsciiIdentical()) is given as is, so that the user name, password and path are sent
    with the bytes of the URL, as before (the delimiters of the URL are the same bytes in it); a string in any other
    encoding (EBCDIC, UTF-16, UTF-32, UTF-7, a stateful encoding) is converted to UTF-8, as its bytes would be read
    as a host name holding the user information (qore#9022).  Unlike q_url_utf8_text(), which converts a string
    with characters other than ASCII in any encoding but UTF-8 to find a password reliably for masking, the bytes
    sent are kept for the encodings that clients parsed as bytes in release 2.2.1.

    @param url the URL string
    @param text set to the text of the URL to parse, if it is converted
    @param converted set to true if the string was converted; \a text is then set, otherwise the string is used as
    given
    @param xsink an exception other than a conversion error (ex: the cancellation of the thread during the
    conversion) is raised here as it is

    @return false if the string cannot be converted to UTF-8: if \a xsink has no exception, the string is not valid
    in its encoding, and the caller raises its own error, which does not give the string
*/
DLLLOCAL bool q_url_wire_text(const QoreString& url, std::string& text, bool& converted, ExceptionSink* xsink);

//! Returns a URL string with any password masked, in the encoding of the argument: what get_masked_url() returns
/** The text of the URL in UTF-8 (see q_url_utf8_text()) is masked as q_url_message_text() masks it; a string that
    was converted to UTF-8 is returned as given if nothing is masked, otherwise the result is converted back to its
    encoding; \c "<masked>" is returned for a string that cannot be converted to UTF-8 (qore#9022); never fails
*/
DLLLOCAL QoreStringNode* q_get_masked_url(const QoreStringNode* url);

//! Returns the text of a URL in UTF-8, as q_mask_url_password() or q_url_message_text() gives it, in the given
//! encoding, or \c "<masked>" in UTF-8 if it cannot be converted to it (qore#9022); never fails
DLLLOCAL QoreStringNode* q_url_text_to_encoding(const std::string& utf8, const QoreEncoding* enc);

//! Returns true if release 2.2.1 read a non-empty password in a URL that the parser does not find where it read it
/** That is, the parser finds no password, another one, or none at all, as the URL cannot be parsed; a URL with a NUL
    character gives false.  q_mask_url_password() masks the password that release 2.2.1 read too.
*/
DLLLOCAL bool q_url_legacy_password_differs(const std::string& url);

//! The result of q_url_parse_ip_literal()
enum class QoreUrlIpLiteral {
    //! an IPv6 address, optionally with a zone
    Ok,
    //! not an IPv6 address, or a raw zone that is empty or has a ':'
    NotIpLiteral,
    //! an IPv6 address with an invalid zone: one that is not one or more unreserved characters
    InvalidZone,
};

//! Parses the text in the brackets of a URL host: an IPv6 address, optionally followed by a zone (qore#8789)
/** The zone follows the first '%'.  When that '%' is followed by "25", it is the RFC 6874 delimiter, and the zone
    after it is percent-decoded ("%" and two hexadecimal digits); otherwise the zone is taken verbatim.  Either way the
    zone must be one or more unreserved characters (RFC 3986 section 2.3: letters, digits, '-', '.', '_' and '~'),
    which q_url_append_uri_host() writes back as they are.  A raw zone that is empty or has a ':' makes the text no
    IPv6 address (qore#8827).  A raw zone that starts with "25" (the numeric zone 251 as "%251") is read with the
    RFC 6874 delimiter: the zone "25" is given as "%2525".

    @param p the text in the brackets
    @param len the length of the text
    @param host if not null and the text is valid, set to the host: the address, followed by '%' and the decoded zone
    if there is one ("fe80::1%eth0" for "fe80::1%25eth0" and for "fe80::1%eth0")

    @return QoreUrlIpLiteral::Ok if the text is valid
*/
DLLLOCAL QoreUrlIpLiteral q_url_parse_ip_literal(const char* p, size_t len, std::string* host = nullptr);

//! Returns true if the text in the brackets of a URL host is an IPv6 address, optionally followed by a zone
/** The same as q_url_parse_ip_literal() returning QoreUrlIpLiteral::Ok (qore#8827, qore#8789)
*/
DLLLOCAL bool q_url_is_ip_literal(const char* p, size_t len);

//! Appends a host as it is written in the authority of a URL (RFC 3986 section 3.2.2, RFC 6874; qore#8789)
/** A host that does not start with '[' and whose text before any '%' is an IPv6 address is enclosed in brackets; its
    zone, which the host gives after a single '%' ("fe80::1%eth0"), follows the RFC 6874 delimiter "%25"
    ("[fe80::1%25eth0]"), so that q_url_parse_ip_literal() gives the host back; any other host (also a host list
    such as "h1:1,h2") is appended as given.  A zone that is not one or more unreserved characters, which the parser
    never gives, is written after "%25" with its bytes that are not unreserved percent-encoded, which the parser
    refuses, and false is returned; so is a host with a NUL character before any '%', which is appended as given.  For a URL
    only: the Host header, the ":authority" pseudo-header and the authority-form of a CONNECT request are written with
    qore_append_url_host() (qore_url_authority.h).

    @param out the string to append to
    @param host the host
    @param len the length of the host

    @return true if the host is written so that the parser gives it back, false if it has an invalid zone
*/
DLLLOCAL bool q_url_append_uri_host(std::string& out, const char* host, size_t len);

//! Appends a host value in brackets as it is written in the authority of a URL (qore#8789)
/** A host value that the URL parser gives in brackets (with QURL_KEEP_BRACKETS, or for a "socket=" host in
    brackets) has the address and its decoded zone after a single '%' ("[fe80::1%eth0]"); its brackets are taken off
    and the inner text is written with q_url_append_uri_host(), which writes the zone after the RFC 6874 delimiter
    "%25" ("[fe80::1%25eth0]").  This is done only for a single value "[inner]" with more than 2 bytes that ends with
    ']' and does not start with "[[", whose inner text q_url_append_uri_host() accepts and encloses in brackets (an
    IPv6 address with an optional valid zone); nothing is appended for any other value.

    @param out the string to append to
    @param host the host value
    @param len the length of the host value

    @return true if the host value was appended, false if it is no IPv6 host value in brackets and nothing was
    appended
*/
DLLLOCAL bool q_url_append_bracketed_host_value(std::string& out, const char* host, size_t len);

//! Appends a host value as the URL writers write it in the authority of a URL (qore#8789)
/** An IPv6 host value in brackets is written with q_url_append_bracketed_host_value(); any other host value is
    written with q_url_append_uri_host().  Used by the URL writers of the HTTP and FTP clients.

    @param out the string to append to
    @param host the host value
    @param len the length of the host value
*/
DLLLOCAL void q_url_append_host_value(std::string& out, const char* host, size_t len);

//! Appends the authority "host[:port]" of a parsed host and port to a URL, so that the URL is read back with the
//! same host and port (qore#9640)
/** The host is written with q_url_append_host_value().  The port is written if it is positive and not \a
    default_port, as the URL writers leave out the default port of a scheme; it is also written, or \a default_port
    if the port is not positive, when the written host has a ':' and is not one host in brackets: such a host, which
    the compatibility reading of a URL can take from its user information (ex: "user:1234" in
    "http://user:1234:80/"), would otherwise be read back as a host and a port (ex: "http://user:1234/" as the host
    "user" with the port 1234), with the text of a password as the port.  With the port, the URL is read back with
    the same host and port by the compatibility reading, the strict reading refuses it, and get_masked_url() masks
    it; an IPv6 address (in brackets) and a host without ':' are written as before.

    @param out the string to append to
    @param host the host value
    @param len the length of the host value
    @param port the port; not written if not positive (but see above)
    @param default_port the default port of the scheme, which is not written for a host without ':' or in brackets;
    a negative value writes any positive port
*/
DLLLOCAL void q_url_append_host_port(std::string& out, const char* host, size_t len, int port, int default_port);

//! Returns true if a host cannot be written in a URL that gives it back: an IPv6 address with a zone that is not one
//! or more unreserved characters, or a host with a NUL character before any '%' (see q_url_append_uri_host())
DLLLOCAL bool q_url_host_has_invalid_zone(const char* host, size_t len);

//! Returns true if the percent-decoded host after "socket=" in a URL can be used
/** It must be the absolute path of a UNIX domain socket without ASCII control characters and without a port, or a plain
    host name or an IP address with the rule of is_plain_url_host() in the Util module; an IPv6 address, also one in
    brackets, can have a zone of unreserved characters after a single '%'.  The one rule of the URL parser and of the
    proxy URL parser of the HTTP client connection manager.

    @param host the decoded host
    @param len the length of the host, which can have NUL characters
    @param has_port true if the URL gives a port
*/
DLLLOCAL bool q_url_socket_host_is_valid(const char* host, size_t len, bool has_port);

//! The fixed text of the error for a host that q_url_socket_host_is_valid() refuses; it follows the name of the URL
//! ("URL ", "the proxy URL ") and gives no text of the URL
DLLLOCAL extern const char q_url_invalid_socket_host_text[];

//! The message of the exception for a host that q_url_host_has_invalid_zone() refuses (qore#8789)
DLLLOCAL extern const char q_url_invalid_host_zone_text[];

//! The message of the PARSE-URL-ERROR exception for an IPv6 address with an invalid zone (qore#8789)
DLLLOCAL extern const char q_url_invalid_zone_text[];


//! Returns true if the authority of a URL ends at or before the '@' that release 2.2.1 took for the end of its user
//! information
/** The authority ends at a raw '#', '?' or '/' (RFC 3986 section 3.2), but release 2.2.1 ended the user information
    at an '@' after them: then the text before the '#', '?' or '/' can be a user name and a password that looks like a
    port, which would be read as the host and the port, and the text after it a fragment, a query or a path with an
    '@', which would be read as user information followed by another host.  Such a URL is refused by parse_url() and
    by the proxy URL parser of the HTTP client connection manager, so that the two cannot read it differently
    (qore#8827).  An authority that is an IPv6 address in brackets, with an optional port, and no '@' is not
    ambiguous: the ':' in the brackets starts no password.

    @param url the URL as given, without a NUL character
    @param authority_end the offset in \a url of the end of the authority as the caller's parser ends it
*/
DLLLOCAL bool q_url_authority_is_ambiguous(const std::string& url, size_t authority_end);

//! Returns true if parse_url() reads a user name or a password in a URL, also in one that it then refuses
/** parse_url() ends the authority, with its user information, at the first '/', '?' or '#', as the proxy URL parser
    does, and refuses a URL in which release 2.2.1 read user information that ends after it; a URL that parse_url()
    refuses for its host or port after it has read the user information is ambiguous for such a parser as well, as
    its user name and password would be taken for the host and the port (qore#8827).

    @param url the URL as given, without a NUL character
*/
DLLLOCAL bool q_url_parser_reads_user_info(const std::string& url);

//! Returns true if a URL that can be parsed has a ':' before its last '@' that can start a password that is not found
/** Every ':' after the scheme and before the last '@' must be accounted for by the parser's own reading of the URL:
    the ':' before the password that the parser finds (or before an empty one) and any ':' in that password, a ':' in
    an IPv6 address in brackets, and the ':' before a port (digits up to the end of the authority) where release 2.2.1
    read no password.  Any other ':' can start a password that neither the parser nor release 2.2.1 reads as such (as
    after a raw '#', '?', '/' or '@' in a user name, in a UNC-like path, or in a second user name and password), so
    that the URL is masked as one that cannot be parsed, from that ':' to the last '@' (qore#8827).  This is a
    fail-safe rule for display only: it also masks URLs without a password, such as a URL with a ':' and a later '@'
    in its path, query or fragment.

    @param url the URL as given, without a NUL character
    @param colon set to the offset of the first ':' that is not accounted for when the function returns true

    @return true if the URL can be parsed and has a ':' before its last '@' that the parser's reading does not account
    for
*/
DLLLOCAL bool q_url_may_hide_password(const std::string& url, size_t& colon);

//! Returns true if a URL has a "://" whose preceding text is not a scheme (RFC 3986 section 3.1)
/** Release 2.2.1 took all text before the first "://" for the scheme, also user information and a host before a
    "://" in a path, a query or a fragment of a URL without a scheme, so that such a URL is masked as one that cannot be
    parsed (qore#8827); unlike q_url_has_invalid_scheme(), a "://" in the fragment counts too.
*/
DLLLOCAL bool q_url_misreads_scheme(const std::string& url);

//! Returns the offset after the "://" that ends the scheme of a URL, or 0 if it has no "://" or if the text before its
//! first "://" is not a valid scheme
/** This is the scheme rule of all URL parsers and masking helpers of the library: the text before the first "://" is
    a scheme only if QoreUriReference::isValidScheme() accepts it (RFC 3986 section 3.1: a letter followed by letters,
    digits, '+', '-' or '.'), as for get_masked_url_scheme() (qore#8827, qore#8959).
*/
DLLLOCAL size_t q_url_scheme_end(const std::string& url);

//! Returns true if the text before the first "://" outside the fragment of a URL is not a valid scheme
/** parse_url() and the URL parsers of the library refuse such a URL (with q_url_invalid_scheme_text), as that text
    can hold the user information of the URL and the rest of it would be read as another host (qore#8959); a "://"
    after the first '#' is part of the fragment.

    @param url the URL as given
*/
DLLLOCAL bool q_url_has_invalid_scheme(const std::string& url);

//! The fixed text of the error for a URL refused by q_url_has_invalid_scheme(); it gives no text of the URL
DLLLOCAL extern const char q_url_invalid_scheme_text[];

//! The fixed text of the error for a URL with an ambiguous authority (see q_url_authority_is_ambiguous()); it follows
//! the name of the URL ("URL ", "the proxy URL ") and gives no text of the URL
DLLLOCAL extern const char q_url_ambiguous_authority_text[];

//! Returns true if \a str contains a raw backslash ('\') or ASCII control character (< 0x20 or 0x7f)
/** Used by QoreURL and the proxy URL parser of the HTTP client connection manager to refuse authority components that
    WHATWG and other URL parsers interpret differently from RFC 3986 (qore#9545).
*/
DLLLOCAL bool q_url_has_invalid_authority_char(const char* str, size_t len);

//! The fixed text of the error for a URL with a raw backslash or control character in user information; it follows
//! the name of the URL ("URL ", "the proxy URL ") and gives no text of the URL (qore#9545)
DLLLOCAL extern const char q_url_invalid_userinfo_text[];

//! The fixed text of the error for a URL with a raw backslash or control character in the host; it follows the name
//! of the URL ("URL ", "the proxy URL ") and gives no text of the URL (qore#9545)
DLLLOCAL extern const char q_url_invalid_host_text[];

//! Raises an exception for a URL that the URL parser refused, with the parser's message
/** Every message of the parser is fixed text that gives no text of the URL, so it is given as it is, after
    \a prefix ("proxy " for a proxy URL); without one, the message is "URL cannot be parsed" (qore#8827, qore#8959).

    @param xsink the exception is raised here
    @param err the error code of the exception
    @param prefix the text before the parser's message, which starts with "URL"
    @param parse_sink the ExceptionSink given to the parser; it is cleared
*/
DLLLOCAL void q_raise_url_refused(ExceptionSink* xsink, const char* err, const char* prefix,
        ExceptionSink& parse_sink);

DLLLOCAL extern QoreString& YamlNullString;

DLLLOCAL extern bool q_disable_gc;

//! Returns the value of an option of the library for this process: an option that also depends on how the library
//! was initialized (garbage collection, signal handling) is false when it is disabled (qore#8357)
DLLLOCAL bool qore_option_runtime_value(const qore_option_s& o);

DLLLOCAL QoreValue qore_parse_get_define_value(const QoreProgramLocation* loc, const char* str, QoreString& arg,
    bool& ok);

#ifndef HAVE_INET_NTOP
DLLLOCAL const char* inet_ntop(int af, const void* src, char* dst, size_t size);
#endif
#ifndef HAVE_INET_PTON
DLLLOCAL int inet_pton(int af, const char* src, void* dst);
#endif

DLLLOCAL AbstractQoreNode* missing_function_error(const char* func, ExceptionSink* xsink);
DLLLOCAL AbstractQoreNode* missing_function_error(const char* func, const char* opt, ExceptionSink* xsink);
DLLLOCAL AbstractQoreNode* missing_method_error(const char* meth, const char* opt, ExceptionSink* xsink);

// checks for illegal "self" assignments in an object context
DLLLOCAL int check_self_assignment(const QoreProgramLocation* loc, QoreValue n, LocalVar* selfid);

DLLLOCAL void ignore_return_value(const QoreSimpleValue& n);

DLLLOCAL void qore_string_init();

DLLLOCAL QoreListNode* split_regex_intern(QoreRegex& regex, const char* str, size_t sl, const QoreEncoding* enc,
    bool with_separator = false);
//! splits text by a separator in the same encoding
/** Text in a stateful encoding (ex: ISO-2022-JP) is split in UTF-8, and the pieces are converted back; if the text is
    not valid in its encoding, nullptr is returned with an exception if \a xsink is given, otherwise the text is split
    byte by byte.  With \a xsink, nullptr is also returned with an exception if a limit of the sandbox is reached
*/
DLLLOCAL QoreListNode* split_intern(const char* pattern, size_t pl, const char* str, size_t sl,
    const QoreEncoding* enc, bool with_separator = false, bool keep_trailing_empty = false,
    ExceptionSink* xsink = nullptr, bool bom_stripped = false);
DLLLOCAL QoreStringNode* join_intern(const QoreStringNode* p0, const QoreListNode* l, int offset,
    ExceptionSink* xsink);
class QoreLineTerminatorSource;
class LineRecordIteratorHelper;
//! splits a string at a separator, where fields can be quoted
/** @param h the line iterator whose next lines continue a quoted field, if any
    @param eol the line separator joining the lines of a quoted field if \a lts is null; nullptr for \c "\n"
    @param esc the escape of a quote in a quoted field: a quote preceded by it is part of the field's text; if it is
    empty or the quote itself, a quote in a quoted field is only escaped by doubling it (RFC 4180), and a doubled
    quote is an escaped quote in either case
    @param lts if not null, the source of the line end removed from each line of \a h, which joins the lines of a
    quoted field as they are in the data
*/
DLLLOCAL QoreListNode* split_with_quote(ExceptionSink* xsink, const char* sep, size_t seplen, const QoreString* str,
    const char* quote, size_t quotelen, bool trim_unquoted, LineRecordIteratorHelper* h = nullptr,
    const QoreString* eol = nullptr, bool keep_trailing_empty = false, const char* esc = "\\", size_t esclen = 1,
    QoreLineTerminatorSource* lts = nullptr);
//! splits a string at a separator, where fields can be quoted
/** @param quote_escape the escape of a quote in a quoted field; nullptr for a backslash; see the other variant
*/
DLLLOCAL QoreListNode* split_with_quote(ExceptionSink* xsink, const QoreString* sep, const QoreString* str,
    const QoreString* quote, bool trim_unquoted, LineRecordIteratorHelper* h = nullptr,
    const QoreString* eol = nullptr, bool keep_trailing_empty = false, const QoreString* quote_escape = nullptr,
    QoreLineTerminatorSource* lts = nullptr);
DLLLOCAL bool inlist_intern(const QoreValue arg, const QoreListNode* l, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* format_float_intern(const QoreString& fmt, double num, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* format_float_intern(int prec, const QoreString& dsep, const QoreString& tsep, double num,
    ExceptionSink* xsink);
DLLLOCAL DateTimeNode* make_date_with_mask(const AbstractQoreZoneInfo* tz, const QoreString& dtstr,
    const QoreString& mask, ExceptionSink* xsink);
DLLLOCAL QoreHashNode* date_info(const DateTime& d);
DLLLOCAL void init_charmaps();
DLLLOCAL int do_unaccent(QoreString& str, const QoreString& src, ExceptionSink* xsink);
DLLLOCAL int do_unaccent(QoreString& str, const QoreString& src, ExceptionSink* xsink);
DLLLOCAL int do_tolower(QoreString& str, const QoreString& src, ExceptionSink* xsink);
DLLLOCAL int do_toupper(QoreString& str, const QoreString& src, ExceptionSink* xsink);
DLLLOCAL int do_tolower_measure(const QoreString& src, bool characters,
    int64_t& result, ExceptionSink* xsink);
DLLLOCAL int do_toupper_measure(const QoreString& src, bool characters,
    int64_t& result, ExceptionSink* xsink);
//! returns the Unicode simple (1-to-1) lower-case mapping of the codepoint or the codepoint itself
DLLLOCAL unsigned q_unicode_tolower(unsigned cp);
//! returns the Unicode simple (1-to-1) upper-case mapping of the codepoint or the codepoint itself
DLLLOCAL unsigned q_unicode_toupper(unsigned cp);

DLLLOCAL int64 q_clock_getmillis();
DLLLOCAL int64 q_clock_getmicros();
// q_clock_getmicros_monotonic() is declared DLLEXPORT in <qore/QoreLib.h> (monotonic microsecond
// clock for measuring elapsed durations/timeouts; immune to wall-clock steps)
DLLLOCAL int64 q_clock_getnanos();

DLLLOCAL void qore_init_random_salt();
DLLLOCAL int qore_get_ptr_hash(QoreString& str, const void* ptr);
DLLLOCAL int qore_get_object_hash(QoreString& str, const void* ptr, uint64_t id);

// find the position of the first path separator in the string, or 0
DLLLOCAL const char* q_find_first_path_sep(const char* path);
// find the position of the last path separator in the string, or 0
DLLLOCAL const char* q_find_last_path_sep(const char* path);
// find the byte offset of the last path separator in the whole string, including any part after a NUL character, or
// (size_t)-1 if there is none
DLLLOCAL size_t q_find_last_path_sep(const QoreString& path);
//! Finds the byte offset of the last Windows path separator ('/' or '\\'), walking character boundaries for DBCS
DLLLOCAL size_t q_find_last_path_sep_windows(const QoreString& path);

// reutrns the given file's mode or 0 if the stat() call fails
DLLLOCAL int q_get_mode(const QoreString& path);

//! gets an absolute path of an open file and verifies that the path reaches that file now
/** The path is taken from the descriptor (F_GETPATH on macOS, /proc/self/fd on Linux), not from the name it was
    opened with: a name can reach a file other than the one it appears to name (ex: a descriptor alias such as
    /dev/fd/N on macOS, which realpath() does not resolve).  The name is resolved with realpath() where the
    descriptor cannot be asked (no F_GETPATH and no procfs), and for a linked unnamed file, whose /proc/self/fd
    target is the name of its creation, marked as deleted.  The path reaches the file (device and inode) when it is
    followed; its last component can be a symbolic link to it, so callers that apply a policy to the path resolve it
    again.

    @param fd the descriptor of the open file
    @param sbuf the status of the open file (fstat())
    @param opened_path the path the file was opened with, or nullptr
    @param canon the path of the file

    @return 0 for OK, -1 if the file has no path (a pipe, a socket, a removed file), the path cannot be determined
    or it does not name the open file (it was replaced or moved)
*/
DLLLOCAL int q_get_open_file_path(int fd, const struct stat& sbuf, const char* opened_path, std::string& canon);

//! gets the canonical path of a file that exists: absolute, without links, and with one separator at its start
/** POSIX allows a system to keep exactly two slashes at the start of a path, and realpath() of musl does so
    (\c "//etc" gives \c "//etc"), although both forms name the same file on the systems supported.  A path that is
    compared with another one must have a single form, so it is resolved with this function and not with realpath().

    @param path the path to resolve
    @param canon the canonical path; not changed if there is an error

    @return 0 for OK, -1 for an error (errno is set)
*/
DLLLOCAL int q_canonical_path(const char* path, std::string& canon);

#ifdef HAVE_READLINK
//! gets the whole target of a symbolic link
/** The target is given whole, whatever its length, or there is an error: it is never cut.  A target that is replaced
    by a longer one while it is read is read again.

    @param dirfd the directory that a relative path is relative to, or \c AT_FDCWD
    @param path the path of the link; its last component is not followed
    @param target the target of the link; empty if there is an error

    @return 0 for OK, -1 for an error (errno is set; \c ENAMETOOLONG if the target is longer than any that the
    operating system follows)
*/
DLLLOCAL int q_readlink(int dirfd, const char* path, std::string& target);
#endif

//! checks the sandbox filesystem policy for the file actually opened by a name that the policy allowed
/** The policy is checked for the canonical path of the open descriptor (q_get_open_file_path()) unless it is the name
    that was checked before it was opened.  The exception names the file as given, not the file reached.

    @param sm the sandbox manager whose policy applies
    @param fd the descriptor opened
    @param name the name it was opened with, which the policy allowed
    @param access_mode the QSEC_* access requested
    @param xsink exceptions are raised here: FILESYSTEM-ACCESS-DENIED if the file cannot be identified, or the error
    of the policy check

    @return 0 if the policy allows the access to the file opened, -1 if not (an exception has been raised)
*/
DLLLOCAL int q_check_opened_file_policy(QoreSandboxManager& sm, int fd, const char* name, int access_mode,
        ExceptionSink* xsink);

//! returns whether an open file or directory is on a procfs file system, wherever it is mounted (qore#9106)
/** @return 1 if it is, 0 if not, or a negative error number if it is not known, which the rules of a sandbox treat as a
    file of procfs, so that no error allows anything
*/
DLLLOCAL int q_procfs_fd(int fd);

//! returns whether an object in an open directory is on a procfs file system, as q_procfs_fd() does (qore#9106)
/** The last component is not followed, so the answer for a link is the one for the link itself; for an object that does
    not exist, the directory answers

    @param dirfd the directory
    @param leaf the name of the object in the directory; nullptr, "" and "." name the directory itself
*/
DLLLOCAL int q_procfs_at(int dirfd, const char* leaf);

#ifndef _Q_WINDOWS
//! sets \a name to the stored name of the entry of \a comp in a directory that does not distinguish case
/** It reads the entries of the directory; returns false if there is none or the directory cannot be read

    @param dirfd the directory
    @param comp the name as given
    @param name set to the stored name
    @param unique if true, returns false also if it is not known for sure which entry \a comp names, for example if
    more than one entry reaches the same file
*/
DLLLOCAL bool q_find_stored_entry_name(int dirfd, const std::string& comp, std::string& name, bool unique = false);
#endif

#ifdef __APPLE__
//! reads the name of a directory entry as it is stored, without following a link; returns false if it cannot be read
DLLLOCAL bool q_get_stored_entry_name(int dirfd, const char* leaf, std::string& name);
#endif

//! returns whether a canonical path is on a procfs file system, as q_procfs_fd() does (qore#9106)
/** For a path that does not exist, its deepest existing ancestor answers.  The answer is for the moment only: code that
    opens the path or pins it asks the object with q_procfs_fd() or q_procfs_at()
*/
DLLLOCAL int q_procfs_path(std::string canon);

//! opens a file descriptor (close-on-exec) for a name that the sandbox filesystem policy, if any, allowed
/** With a policy, the file actually opened is checked too (q_check_opened_file_policy()), and O_TRUNC is applied only
    once it is allowed; for code that opens a file by name outside of QoreFile

    @param xsink a denial is raised here; if nullptr, the open fails with errno EACCES

    @return the descriptor, or -1 for an error: errno is set, or an exception has been raised in xsink
*/
DLLLOCAL int q_open_policy_checked(const char* fn, int flags, int mode, ExceptionSink* xsink);

//! returns true if the file-system policy of a sandbox applies to the sources that the code on this thread reads by
//! name (\c %include, modules loaded by path): a sandbox governs the code, and no library module is being loaded
DLLLOCAL bool q_source_read_policy_applies();

//! opens a source for reading with the file-system policy of the calling code (qore#7518)
/** The file opened is the file that the policy checked; it must be a regular file

    @return the stream, or nullptr: an exception has been raised (a denial), or errno is set
*/
DLLLOCAL FILE* q_open_policy_checked_source(const char* fn, ExceptionSink* xsink);

//! reads a source with the file-system policy of the calling code into \a out (see q_open_policy_checked_source())
/** @return 0 for OK, -1 for an error: an exception has been raised (a denial), or errno is set
*/
DLLLOCAL int q_read_policy_checked_source(const char* fn, std::string& out, ExceptionSink* xsink);

//! the directory of a path that the sandbox filesystem policy allowed, pinned for a name-based operation (qore#7518)
/** The operation acts relative to dirfd on leaf with the *at() functions without following a link, so that it reaches
    the object that the policy checked even if a component of the path is replaced afterwards
*/
struct QoreSandboxPinnedPath {
    //! the descriptor of the directory holding the object
    int dirfd = -1;
    //! the name of the object in the directory
    std::string leaf;
    //! the canonical path of the object, which the policy allowed
    std::string canon;
    //! true if the name requires a directory: for an entry operation, the leaf keeps the trailing '/' for it; for an
    //! operation on the object, the object was checked to be a directory
    bool dir_required = false;
    //! true for a descriptor alias (/dev/fd/N on macOS) read through a duplicate of its descriptor (dirfd; the leaf is
    //! empty)
    bool alias = false;
    //! whether the object is on procfs (see q_procfs_at())
    int procfs = 0;

    DLLLOCAL QoreSandboxPinnedPath() = default;
    DLLLOCAL ~QoreSandboxPinnedPath();
    QoreSandboxPinnedPath(const QoreSandboxPinnedPath&) = delete;
    QoreSandboxPinnedPath& operator=(const QoreSandboxPinnedPath&) = delete;
};

//! resolves and pins a path for a name-based operation that the sandbox filesystem policy allows (qore#7518)
/** The canonical path is resolved (for an entry operation, the directory holding the entry, whose last component is
    not followed; otherwise the object that the name reaches), the directory holding it is opened without following
    any link (a component that has become a link denies the operation), and the policy is checked for the canonical
    path again with the access given

    @param sm the sandbox manager whose policy applies; the caller has checked the name with it
    @param name the name given, which errors name
    @param mode the QSEC_* access of the operation
    @param entry true for an operation on the directory entry itself (unlink, rmdir, rename, mkdir, symlink, lchown),
    false for one on the object that the name reaches (chmod, chown); in the second case, a name that requires a
    directory (it ends with '/', '.' or '..') must reach one (otherwise the error is ENOTDIR)
    @param pin the pinned path
    @param xsink for exceptions
    @param lookup true for an entry operation that looks the name up as lstat() does: a name that requires a
    directory, or '/', reaches the object that it names, which is pinned as for an operation on the object

    @return 0 for OK, -1 if an exception has been raised, -2 for an error of the operating system (errno is set)
*/
//! a flag for the mode of q_sandbox_pin_path(): the operation only queries the object, whatever access is checked
#define QSEC_PIN_QUERY (1 << 30)
//! a flag for the mode of a check of the file-system policy: the access is made to everything below the path as well (a
//! rename, for example), so a path above a denied one is not permitted
#define QSEC_PIN_TREE (1 << 29)

DLLLOCAL int q_sandbox_pin_path(QoreSandboxManager& sm, const char* name, int mode, bool entry,
        QoreSandboxPinnedPath& pin, ExceptionSink* xsink, bool lookup = false);

//! pins a path with the policies of several sandbox managers (see q_sandbox_pin_path(); qore#8548)
/** The path is pinned with the first manager, and the canonical path pinned is checked with the others, so that every
    policy judges the path pinned; without a manager, the path is pinned without a policy check.  The caller has
    checked the name with every manager

    @return 0 for OK, -1 if an exception has been raised, -2 for an error of the operating system (errno is set)
*/
DLLLOCAL int q_sandbox_pin_path_managers(const std::vector<QoreSandboxManager*>& managers, const char* name, int mode,
        bool entry, QoreSandboxPinnedPath& pin, ExceptionSink* xsink);

#ifndef _Q_WINDOWS
//! renames an entry without replacing the target, with the atomic call of the system (qore#8069)
/** @return 0 for OK, -1 for an error (errno is set: EEXIST if the target exists, ENOSYS if the system has no such
    call; see q_rename_no_replace_call_unsupported())
*/
DLLLOCAL int q_renameat_no_replace(int odirfd, const char* oname, int ndirfd, const char* nname);

//! true if the error \a err of q_renameat_no_replace() for the source given means that the system or the file system
//! does not support the call, so that the caller falls back to another way
DLLLOCAL bool q_rename_no_replace_call_unsupported(int odirfd, const char* oname, int err);
#endif

//! checks that a name is a single component of a path, for an operation relative to a pinned directory (qore#8548)
/** @return 0 if the name is not empty, not "." or "..", and has no '/' (nor '\\' or ':' on Windows); otherwise -1
    with errno set to EINVAL
*/
DLLLOCAL int q_pinned_name_check(const char* name);

//! checks the access of a file in a pinned directory without following a link or opening the file if possible
/** @return 0 for access, -1 otherwise (errno is set)
*/
DLLLOCAL int q_pinned_faccessat(int dirfd, const char* leaf, int amode);

//! gets the status of a path that the sandbox policy allows, pinned against a concurrent change (qore#7518)
/** @param follow true for the object that the name reaches (stat()), false for the entry itself (lstat())

    @return 0 for OK, -1 for an error (an exception is raised, or errno is set)
*/
DLLLOCAL int q_sandbox_pinned_stat(QoreSandboxManager& sm, const char* name, bool follow, struct stat& sbuf,
        ExceptionSink* xsink);

//! checks whether an open file descriptor has a non-trivial access control list inspected on this platform (qore#10326)
/** @return 0 for OK (result in @a has_acl), -1 for an error (errno is set)
*/
DLLLOCAL int q_fd_has_acl(int fd, bool& has_acl);

//! checks whether a path has a non-trivial access control list inspected on this platform (qore#10326)
/** @param follow true to follow symbolic links, false to inspect the link itself

    @return 0 for OK (result in @a has_acl), -1 for an error (errno is set)
*/
DLLLOCAL int q_path_has_acl(const char* path, bool follow, bool& has_acl);

#ifdef __linux__
//! inspects Linux POSIX ACL extended attributes on @a path (qore#10326)
/** @return 0 for OK (result in @a has_acl), -1 for an error (errno is set)
*/
DLLLOCAL int q_linux_path_xattr_has_acl(const char* path, bool is_dir, bool follow, bool& has_acl);
#endif

//! checks whether a path allowed by the sandbox policy has an access control list (qore#10326)
/** The path is pinned against concurrent changes.

    @param follow true for the object that the name reaches, false for the entry itself

    @return 0 for OK (result in @a has_acl), -1 for an error (an exception is raised, or errno is set)
*/
DLLLOCAL int q_sandbox_pinned_has_acl(QoreSandboxManager& sm, const char* name, bool follow, bool& has_acl,
        ExceptionSink* xsink);

#ifdef Q_HAVE_STATVFS
//! gets the file system status of a path that the sandbox policy allows, pinned against a concurrent change
/** @return 0 for OK, -1 for an error (an exception is raised, or errno is set)
*/
DLLLOCAL int q_sandbox_pinned_statvfs(QoreSandboxManager& sm, const char* name, struct statvfs& vfs,
        ExceptionSink* xsink);
#endif

//! checks the access of a path that the sandbox policy allows, pinned against a concurrent change
/** @param mode the QSEC_* access checked by the policy
    @param amode the access checked for the object (R_OK, W_OK)

    @return 0 for access, -1 for no access or an error (an exception is raised, or errno is set)
*/
DLLLOCAL int q_sandbox_pinned_access(QoreSandboxManager& sm, const char* name, int mode, int amode,
        ExceptionSink* xsink);

//! changes the mode of an entry of a pinned directory without following a link (see q_sandbox_pin_path())
/** @return 0 for OK, -1 for an error (errno is set; ELOOP for a link)
*/
DLLLOCAL int q_fchmodat_nofollow(int dirfd, const char* leaf, int mode);

//! test hook: a place where a concurrent change of the file system can replace the given name (see
//! dbg_fs_swap_on_open() in a debug build; does nothing in other builds; qore#7498)
DLLLOCAL void q_dbg_fs_swap_point(const char* name);
//! returns the byte length of the next UTF-8 character, 0 for an invalid character (RFC 3629: also an overlong form,
//! a surrogate or a code point above U+10FFFF) or minus the length of the character if the valid_len bytes are a
//! valid start of it (qore#6604)
DLLLOCAL qore_offset_t q_UTF8_get_char_len(const char* p, size_t valid_len);

//! returns the byte length of the next UTF-16 (big-endian encoded) character or 0 for an encoding error or a negative number if the string is too short to represent the character
DLLLOCAL qore_offset_t q_UTF16BE_get_char_len(const char* p, size_t valid_len);
DLLLOCAL qore_offset_t q_UTF16LE_get_char_len(const char* p, size_t len);

DLLLOCAL int64 get_ms_zero(const QoreValue& v);

//! returns true if a list or a hash has a type of its own; the types of the values in it are not looked at
DLLLOCAL bool has_complex_type(const AbstractQoreNode* n);
DLLLOCAL AbstractQoreNode* copy_strip_complex_types(const AbstractQoreNode* n);
DLLLOCAL QoreValue copy_strip_complex_types(const QoreValue& n);
//! the copy of a list or a hash, out of line, so that a loop over other values has no call for each of them
DLLLOCAL AbstractQoreNode* copy_strip_shared(const AbstractQoreNode* n, class QoreSharedCopies& shared);
//! For a loop over the elements of one container: \a shared holds what was copied for the elements before
DLLLOCAL inline QoreValue copy_strip_complex_types(const QoreValue& n, class QoreSharedCopies& shared) {
    switch (n.getType()) {
        case NT_LIST:
        case NT_HASH:
            return QoreValue(copy_strip_shared(n.getInternalNode(), shared));
        default:
            return n.refSelf();
    }
}

//! applies the element type of a list whose element type has no type (untyped or auto) to a pointer value
/** as the AST interpreter's assignment does (QoreTypeInfo::acceptAssignment()): an untyped element (list, softlist,
    list<any>) strips the complex type of a container, an auto element (list<auto>) keeps it; used by the IR
    interpreter and native code, out of line so that a store of another value costs one test (qore#7573)
*/
DLLLOCAL void strip_untyped_list_element(const QoreTypeInfo* vti, QoreValue& entry, ExceptionSink* xsink);

// for IPv4/v6 only
DLLLOCAL void* qore_get_in_addr(struct sockaddr *sa);
// for IPv4/v6 only
DLLLOCAL size_t qore_get_in_len(struct sockaddr *sa);

DLLLOCAL QoreHashNode* get_source_location(const QoreProgramLocation* loc);

DLLLOCAL void qore_delete_module_options();
DLLLOCAL void qore_delete_app_registry();

//! Releases the values of the module options and the application registry that are or can hold objects (qore#9830)
/** Called at the end of the process while the Programs of the objects can still run their destructors; the other values
    stay until qore_delete_module_options() and qore_delete_app_registry() are called.  No lock may be held.
*/
DLLLOCAL void qore_release_stored_objects(ExceptionSink* xsink);

DLLLOCAL const QoreTypeInfo* qore_get_type_from_string_intern(const char* str);

//! makes a call reference from a name
/** @param self the object that a method is looked up in, or nullptr
    @param identifier the name
    @param code_obj the object of the Qore code that called the builtin that makes the reference (not the builtin's own
    object), or nullptr if it has none: see QoreCallRefCreatorOptions::creator_self (qore#9565)
    @param xsink for an exception
*/
DLLLOCAL QoreValue get_call_reference_intern(QoreObject* self, const QoreStringNode* identifier, QoreObject* code_obj,
        ExceptionSink* xsink);
//! get_call_reference_intern() for a builtin that makes the reference from a name (get_call_reference(),
//! <object>::getCallReference()): a reference made in a lent Program call carries its record (qore#8690)
DLLLOCAL QoreValue get_call_reference_by_name(QoreObject* self, const QoreStringNode* identifier,
        QoreObject* code_obj, ExceptionSink* xsink);
class QoreCarriedLentCall;
//! makes \a rv, a call reference, carry \a rec, if set; returns \a rv, or nothing with an exception raised if it
//! cannot carry it (fails closed; qore#8690)
DLLLOCAL QoreValue qore_call_reference_with_lent_call(QoreValue rv, const QoreCarriedLentCall& rec,
        ExceptionSink* xsink);

// initialize thread-local storage
DLLLOCAL void qore_thread_local_storage_init();

// destroy thread-local storage
DLLLOCAL void qore_thread_local_storage_destroy();

//! True while the namespace of a Program is copied for a debugger: also the non-public user code is inherited
/** Set with InheritAllUserCodeHelper; the namespace copy constructors, which copy only public user code otherwise,
    check it when a Program is created
*/
DLLLOCAL extern thread_local constinit bool q_inherit_all_user_code;

//! Makes a Program created in its scope inherit all user code of its parent, also the non-public code
class InheritAllUserCodeHelper {
public:
    DLLLOCAL InheritAllUserCodeHelper() : old(q_inherit_all_user_code) {
        q_inherit_all_user_code = true;
    }

    DLLLOCAL ~InheritAllUserCodeHelper() {
        q_inherit_all_user_code = old;
    }

private:
    bool old;
};

// the inline check of the state of a list or hash that the fast path of parameters makes (QoreTypeInfo.h): the
// private data of lists and hashes is complete here (qore#7760)
#include "qore/intern/QoreContainerFreed.h"

//! The stack check of AbstractQoreNode::eval() for the evaluation of \a node (see eval_check_stack() there)
/** For code that evaluates a node as AbstractQoreNode::eval() does without calling it

    @return -1 if an exception was raised, 0 if not
*/
DLLLOCAL int qore_eval_check_stack(const AbstractQoreNode& node, ExceptionSink* xsink);

//! The value of the result \a rv of an evaluation as AbstractQoreNode::eval() returns it: the target of a weak
//! reference, the value itself otherwise (\a needs_deref: whether \a rv is a reference of the caller's own)
DLLLOCAL QoreValue qore_eval_resolve_weakref(QoreValue rv, bool needs_deref, ExceptionSink* xsink);

//! Returns the value that a parameter gets for the argument \a val, a node that can be evaluated, as a new reference
/** The argument of a compiled call is a value already: only a weak reference is left to evaluate, such as an element of
    a list that map gives as $1.  It gives the object, list or hash that it designates, as in the AST interpreter: an
    object also if it has been deleted, so that it exists and a call of a method of it raises OBJECT-ALREADY-DELETED
    (WeakReferenceNode::evalImpl() gives no value for it), and an empty list or hash, a change of which raises
    LIST-ERROR or HASH-ERROR, for one that was freed (qore#9925)
*/
DLLLOCAL QoreValue qore_eval_call_arg(QoreValue val, ExceptionSink* xsink);

//! qore_eval_call_arg() for the binding of a parameter: memory that cannot be allocated raises MEMORY-ALLOCATION-ERROR,
//! as any other error of the binding, so that the caller releases the parameters bound before it
/** Without a sink, the std::bad_alloc goes on to the caller's handler
*/
DLLLOCAL QoreValue qore_eval_bound_arg(QoreValue val, ExceptionSink* xsink);

//! Returns a new reference to the argument \a val of a compiled call for the list of the call's arguments
/** An argument that is a weak reference is evaluated (see qore_eval_call_arg()): the variant of the call is looked up
    with the list, and the list of a background call is read in the new thread, when the list or hash that the weak
    reference designates can be gone (qore#9925); a reference (<tt>\\x</tt>) is given as it is
*/
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_ref_call_arg(QoreValue val, ExceptionSink* xsink) {
    if (!val.needsRef()) {
        return val;
    }
    // one test of the tag: an opaque reference or an enum value is never evaluated, and hasNode() and getInternalNode()
    // are calls
    if (val.isPlainPointer()) {
        const AbstractQoreNode* n = val.getPtr();
        if (n && n->needs_eval() && n->getType() != NT_REFERENCE) [[unlikely]] {
            return qore_eval_call_arg(val, xsink);
        }
    }
    return val.refSelf();
}

#endif
