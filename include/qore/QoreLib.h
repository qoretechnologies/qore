/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLib.h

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

#ifndef _QORE_QORELIB_H

#define _QORE_QORELIB_H

#include <qore/AbstractQoreNode.h>
#include <qore/QoreValue.h>

class QoreString;

#include <string>

#include <qore/common.h>
#include <qore/QoreThreadLock.h>
#include <qore/qore_bitopts.h>
#include <qore/safe_dslist>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <sys/types.h>
#include <vector>

//! signal vector
typedef std::vector<int> sig_vec_t;

/** @file QoreLib.h
    contains prototypes for various helper functions in the Qore library
 */

//! not defined because this version of Qore has moved all XML functionality to the "xml" module
#undef _QORE_HAS_QORE_XMLNODE_CLASS

//! not defined because this version of Qore has moved all XML functionality to the "xml" module
#undef _QORE_HAS_QORE_XMLREADER_CLASS

//! not defined because this version of Qore has moved all XML functionality to the "xml" module
#undef _QORE_HAS_QORE_XMLDOC_CLASS

//! defined because this version of Qore supports hard typing, overloading, default arguments, etc
#define _QORE_HAS_HARD_TYPING 1

//! defined because this version of Qore supports the execRaw() DBI function
#define _QORE_HAS_DBI_EXECRAW 1

//! defined because this version of Qore has time zone support
#define _QORE_HAS_TIME_ZONES 1

//! defined because this version of Qore has thread resource IDs
#define _QORE_HAS_THREAD_RESOURCE_IDS 1

//! defined because this version of Qore has the prepared statement API
#define _QORE_HAS_PREPARED_STATMENT_API 1

//! defined because this version of Qore has the Datasource::activeTransaction() function
#define _QORE_HAS_DATASOURCE_ACTIVETRANSACTION 1

//! defined because this version of Qore supports the DBI selectRow() function
#define _QORE_HAS_DBI_SELECT_ROW 1

//! defined because this version of Qore supports the number type (QoreNumberNode)
#define _QORE_HAS_NUMBER_TYPE 1

//! defined because this version of Qore has the q_path_is_readable() function
#define _QORE_HAS_PATH_IS_READABLE 1

//! defined because this version of Qore supports the DBI option APIs
#define _QORE_HAS_DBI_OPTIONS 1

//! defined because this version of Qore has the find_create_timezone() function
#define _QORE_HAS_FIND_CREATE_TIMEZONE 1

//! defined because this version of Qore has a QoreNumberNode constructor with a precision specifier
#define _QORE_HAS_NUMBER_CONS_WITH_PREC 1

//! defined because this version of Qore has the QoreFileOjectHelper class
#define _QORE_HAS_FILE_OBJECT_HELPER 1

//! defined because this version of Qore has the QoreQueueOjectHelper class
#define _QORE_HAS_QUEUE_OBJECT_HELPER 1

//! defined becaus this version of Qore has the QoreHttpClientObject class
#define _QORE_HAS_QOREHTTPCLIENTOBJECT 1

//! defined because this version of Qore supports the DBI describe API
#define _QORE_HAS_DBI_DESCRIBE 1

//! defined because this version of Qore supports the DBI event API
#define _QORE_HAS_DBI_EVENTS 1

//! defined because this version of Qore has a Queue class definition in public headers
#define _QORE_HAS_QUEUE_OBJECT 1

//! defined because this version of Qore has a public Socket performance API
#define _QORE_HAS_SOCKET_PERF_API 1

//! defined because this version of Qore has the QL_MIT license enum value
#define _QORE_HAS_QL_MIT 1

//! defined because this version of Qore has the DateTime::addSecondsTo() API
#define _QORE_HAS_DATETIME_ADD_SECONDS_TO 1

//! defined for q_enforce_thread_size_on_primary_thread()
#define _QORE_HAS_ENFORCE_THREAD_SIZE_ON_PRIMARY_THREAD 1

//! defined for q_enforce_stack_size_on_primary_thread()
#define _QORE_HAS_ENFORCE_STACK_SIZE_ON_PRIMARY_THREAD 1

//! defined for qore_cancellable_poll() and the cancellation wakeup descriptor API (qore_cancel_wakeup_register())
#define _QORE_HAS_CANCELLABLE_POLL 1

//! defined for qore_cancellable_openat() and qore_enable_open_cancellation()
#define _QORE_HAS_CANCELLABLE_OPEN 1

//! defined for QoreQuiescentWaitHelper, which makes the blocking waits of binary modules quiescent points of the
//! retirement of types (qore#8758)
#define _QORE_HAS_QUIESCENT_WAIT_HELPER 1

//! defined for QoreClass::addBuiltinMemberWithAccessors()
#define _QORE_HAS_BUILTIN_MEMBER_ACCESSORS 1

//! defined for the forms of QoreClass::addMember() and QoreClass::addBuiltinMemberWithAccessors() with an
//! ExceptionSink* argument, which raise CLASS-MEMBER-ADD-ERROR once code in other threads can reach the class (#6422)
#define _QORE_HAS_CLASS_MEMBER_ADD_XSINK 1

//! defined for QoreSandboxManager::restricts(), networkRestricts(), filesystemRestricts(), limitsRestrict() and
//! trustsUncontrolledApis(), and for
//! the isRestricting() methods of QoreNetworkSecurityManager and QoreFilesystemSecurityManager
#define _QORE_HAS_SANDBOX_RESTRICTS_API 1

//! defined for QoreSandboxManager::setCPUPeriodLimit() and getCPUPeriodLimit() (qore#10150)
#define _QORE_HAS_SANDBOX_CPU_PERIOD_LIMIT 1

//! defined for QoreClass::finalizeBuiltinWithoutRegistration(), which completes the members of the subclasses of a
//! builtin class that is not registered in a namespace (qore#7701)
#define _QORE_HAS_QORECLASS_FINALIZE_WITHOUT_REGISTRATION 1

//! defined for QoreClassOwnerModuleHelper, with which a binary module gives the classes that it creates on demand an
//! owner of its own, which does not depend on the code that uses them first (qore#7858)
#define _QORE_HAS_CLASS_OWNER_MODULE_HELPER 1

/** @defgroup qore_code_flags Qore Code Flags
    Flags describing properties of a builtin function or method variant.

    @note Resource-exhaustion exceptions are outside every contract expressed by these flags and
    are possible at any call: \c STACK-LIMIT-EXCEEDED (the shared call-setup path checks the stack
    before the callee body runs), out-of-memory, and thread cancellation.  No flag here excludes
    them, and none can: an absolute "cannot throw" guarantee is unsatisfiable in %Qore.
*/
///@{
// qore code flags
#define QCF_NO_FLAGS                     0   //!< no flag
#define QCF_NOOP                   (1 << 0)  //!< this variant is a noop, meaning it returns a constant value with the given argument types; not a candidate for programs with %require-types or %strict-args (PO_REQUIRE_TYPES, PO_STRICT_ARGS), at parse time or at run time
#define QCF_USES_EXTRA_ARGS        (1 << 1)  //!< code accesses arguments beyond the declared parameter list
#define QCF_CONSTANT_INTERN        (1 << 2)  //!< internal constant flag, use QCF_CONSTANT instead
#define QCF_DEPRECATED             (1 << 3)  //!< function or method is deprecated and will be removed in a later release
#define QCF_RET_VALUE_ONLY         (1 << 4)  //!< code only returns a value and has no other side effects
#define QCF_RUNTIME_NOOP           (1 << 5)  //!< this variant is a noop like QCF_NOOP, but additionally is not available to programs executing with %require-types (PO_REQUIRE_TYPES)
#define QCF_ABSTRACT_OVERRIDE_ALL  (1 << 6)  //!< this variant overrides all abstract base class variants in the same method
#define QCF_NAMED_ARGS             (1 << 7)  //!< builtin variant opts in to named-argument calls
#define QCF_NO_SIDE_EFFECTS        (1 << 8)  //!< code mutates no observable state; calling it twice is indistinguishable from calling it once
#define QCF_DETERMINISTIC          (1 << 9)  //!< the result depends only on the arguments and on immutable state; no clock, RNG, PID/TID, environment, locale, time zone, filesystem, network, or mutable global is read
#define QCF_NO_DOMAIN_THROW        (1 << 10) //!< code raises no exception determined by its arguments or by program state (resource-exhaustion exceptions remain possible; see @ref qore_code_flags)
#define QCF_HOST_PORTABLE          (1 << 11) //!< the result is bit-identical on every conforming host, not merely repeatable on one; see @ref qore_code_flags_portability
#define QCF_OWN_PROGRAM_STATE      (1 << 12) //!< code changes or reads only the state that the Program running it keeps for the current thread, so module code running in its own Program checks its functional domain without the restrictions it inherits from its caller
#define QCF_CURRENT_THREAD_ONLY    (1 << 13) //!< code affects or reads only the calling thread (it waits, yields, or reads the thread's own state), so module code running in its own Program checks its functional domain without the restrictions it inherits from its caller
#define QCF_MODULE_OWNED           (1 << 14) //!< code runs code passed to it asynchronously or with thread cancellation deferred, or acts on timers; module code running in its own Program for a caller with restrictions checks its functional domain without them, and the variant accepts only code of a Program that allows what the caller may not, and timers created for the same application
#define QCF_NO_PARTIAL_ARGS        (1 << 15) //!< a call that gives some but not all of the variant's parameters without a default value does not match the variant (see below)

//! QCF_NO_PARTIAL_ARGS is available
/** @par QCF_NO_PARTIAL_ARGS
    A builtin variant with this flag is not a candidate for a call that gives some, but not all, of the parameters of
    the variant that have no default value: a parameter after the last argument is otherwise given no value, so a
    call with fewer arguments can match a variant whose missing parameters accept no value, and win over a variant
    with as many parameters as the call has arguments.  A call with no arguments still matches the variant (each
    parameter is given no value), as does one that gives all of them; an argument given explicitly as @ref NOTHING
    counts as given (but a call whose only argument is the literal @ref NOTHING is parsed as a call without
    arguments).  The flag is checked by the parse-time and run-time variant searches, which never choose the
    variant for such a call, and when a variant chosen explicitly by the caller (reflection, the explicit-variant calls of
    the C++ API) is called.  An AOT module compiled before a variant had the flag keeps the variants its calls were
    bound to; it is to be compiled again.  Modules that map methods of another language, whose
    parameters accept no value to pass a null, set it so that a call with fewer arguments is not taken as a call of an
    overload with more parameters (qore#7990)

    @since %Qore 3.0
*/
#define _QORE_HAS_QCF_NO_PARTIAL_ARGS 1

#define QCF_CONDITIONAL_ACCESS     (1 << 16) //!< the module of the builtin method variant decides when it is called whether it can be called (see below)

//! QCF_CONDITIONAL_ACCESS is available
/** @par QCF_CONDITIONAL_ACCESS
    A builtin method or constructor variant with this flag, of a class whose module registered a check with
    QoreClass::setVariantCallableCheck(), is not selected by the run-time variant search while the check says that it
    cannot be called: the search takes the next-best variant that matches the call instead.  If no other variant
    matches, the best of the variants skipped this way is called, so that its module raises its own error.  The check
    runs for each run-time search, so a variant that becomes callable (a module that opens access to it at run time)
    is selected again by the same call site.  The parse-time searches do not commit a call to a variant with the flag:
    the call is resolved at run time.  A call that no variant matches, of a method with a variant with the flag (in
    its class or a parent class), is searched twice before its error is raised.  The flag is not part of the class
    signature, and AOT files do not store it; an AOT module compiled before a variant had the flag keeps the variants
    its calls were bound to, and is to be compiled again.
    Only the external builtin variants of a class (QoreClass::addMethod(), addConstMethod(), addStaticMethod() and
    addConstructor() with a \c ptr argument) are checked; a variant with the flag of a class without a check is always
    callable.  Modules that map members of another language whose access depends on the run-time state of the other
    language set it, so that a member that cannot be called does not take a call that another member can take
    (qore#8285)

    @since %Qore 3.0
*/
#define _QORE_HAS_QCF_CONDITIONAL_ACCESS 1

//! QoreClass::setVariantCallableObjectCheck() is available
/** The check of a variant with QCF_CONDITIONAL_ACCESS can get the object that the call is made for (qore#8566)

    @since %Qore 3.0
*/
#define _QORE_HAS_VARIANT_CALLABLE_OBJECT_CHECK 1

// composite flags

//! the call yields a value and has no side effects the caller need care about; discarding the result is almost certainly an error
/** @warning This is a <b>diagnostic</b> flag only.  Despite the name it does <b>not</b> guarantee
    determinism, freedom from exceptions, or freedom from reads of mutable external state, and no
    optimizer may fold, hoist, common up, or eliminate a call on the strength of it.  Use
    @ref QCF_PURE or @ref QCF_TOTAL for contracts that an optimizer may rely on.
*/
#define QCF_CONSTANT (QCF_CONSTANT_INTERN | QCF_RET_VALUE_ONLY)

//! the call may be evaluated at compile time or commoned up with an identical call
/** Sufficient for constant folding and common subexpression elimination.  It is <b>not</b>
    sufficient on its own for hoisting out of a loop that may not execute, nor for eliminating a
    call whose result is unused, because a pure function may still raise a domain exception; see
    @ref QCF_TOTAL.

    @warning Sufficient for folding at run time only.  Folding at <b>compile</b> time - where the
    value is computed on the build host and consumed on another - additionally requires
    @ref QCF_HOST_PORTABLE; see @ref qore_code_flags_portability.
*/
#define QCF_PURE (QCF_RET_VALUE_ONLY | QCF_NO_SIDE_EFFECTS | QCF_DETERMINISTIC)

//! a total function: pure, and raising no exception determined by its arguments or by program state
/** Additionally permits eliminating a call whose result is unused and speculative execution,
    subject to the resource-exhaustion carve-out in @ref qore_code_flags.
*/
#define QCF_TOTAL (QCF_PURE | QCF_NO_DOMAIN_THROW)

/** @defgroup qore_code_flags_portability Determinism versus Host Portability
    @ref QCF_DETERMINISTIC and @ref QCF_HOST_PORTABLE answer two different questions, and an
    optimizer that folds a call needs whichever one matches where the folding happens.

    @ref QCF_DETERMINISTIC says that repeating a call with the same arguments in the same process
    yields the same result.  That is what a JIT or interpreter needs: it folds and the folded value
    is consumed on the same host that produced it.

    @ref QCF_HOST_PORTABLE says something strictly stronger - that the result is bit-identical on
    any conforming host.  Ahead-of-time compilation needs this one, because \c qcc evaluates the
    call on the build host and bakes the result into an image that runs somewhere else.  Folding a
    merely-deterministic call at AOT time freezes the build host's answer, so an AOT-compiled reader
    and an interpreted reader of the same expression can disagree - structurally the same defect as
    baking in a compile-time value for a runtime-dependent constant, or baking in \c QCS_DEFAULT
    when the runtime host's locale differs.

    The distinction is real for floating point.  IEEE 754 requires correct rounding only for a
    handful of operations - addition, subtraction, multiplication, division, square root, fused
    multiply-add, and conversions - so \c sqrt() agrees everywhere, while \c sin(), \c exp(),
    \c pow() and the rest of the transcendentals are permitted to differ in the last ulp between
    libm implementations, and do.  Arbitrary-precision \c number arithmetic is not affected: MPFR
    guarantees correct rounding for every function it exposes, so the \c number variants are
    portable even where the \c float variants are not.

    @note @ref QCF_HOST_PORTABLE implies @ref QCF_DETERMINISTIC; \c qpp rejects a declaration that
    claims the former without the latter.
*/

///@}

class BinaryNode;
class QoreStringNode;
class ExceptionSink;

//! function to try and make a class name out of a file path, returns a new string that must be free()ed
DLLEXPORT char* make_class_name(const char* fn);

//! a string formatting function that works with Qore data structures
DLLEXPORT QoreStringNode* q_sprintf(const QoreListNode* params, int field, int offset, ExceptionSink* xsink);

//! a string formatting function that works with Qore data structures
DLLEXPORT QoreStringNode* q_vsprintf(const QoreListNode* params, int field, int offset, ExceptionSink* xsink);

//! bounds applied when formatting a value with the bounded formatting functions
/** the standard value-formatting conversions (\c "%n", \c "%N", \c "%y", and \c "%Y") expand containers without
    any limit on the size of the output, and shared containers in a directed acyclic graph are expanded once for
    every reference path leading to them, which can make the cost of formatting a value exponential in the depth
    of the graph; the bounded formatting functions apply the bounds in this class while the output is being
    generated, so that the cost of formatting a value is bounded by \a max_bytes no matter how large or how
    densely-shared the value is

    @see
    - q_format_bounded()
    - q_vsprintf_bounded()

    @since %Qore 3.0
*/
struct QoreFormatBounds {
    //! the maximum number of bytes of output generated for each value formatted; 0 means unlimited
    /** this is a soft limit; delimiters and truncation markers can add a small bounded amount of output after
        the limit is reached
    */
    size_t max_bytes = 16 * 1024;

    //! the maximum container nesting depth expanded; 0 means unlimited
    unsigned max_depth = 8;

    //! the maximum number of elements expanded in any single container; 0 means unlimited
    size_t max_elements = 128;

    //! if true, a container referenced more than once is expanded each time, without anchors and aliases
    /** the output is then the same as that of the standard formatting functions as long as no bound is reached;
        \a max_bytes should be set, as it is what bounds the cost of formatting a densely-shared value
    */
    bool expand_shared = false;
};

//! formats a value in the format given by the format offset, subject to the bounds given
/** containers referenced more than once (including recursive references) are expanded only once and are rendered
    with a YAML anchor (ex: \c "&1 {...}"); further references to the same container are rendered as YAML aliases
    (ex: \c "*1"), unless \a expand_shared is set in the bounds

    @param val the value to format
    @param foff the format offset; one of \c FMT_NONE, \c FMT_NORMAL, \c FMT_YAML_SHORT, or \c FMT_YAML_LONG, or
    a format offset for the normal description format, as with the \c "%N" conversion
    @param bounds the bounds to apply while generating the output
    @param xsink Qore-language exceptions are raised here

    @return the formatted string; nullptr if a Qore-language exception was raised

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* q_format_bounded(const QoreValue val, int foff, const QoreFormatBounds& bounds,
        ExceptionSink* xsink);

//! a string formatting function like q_vsprintf() that bounds the value-formatting conversions
/** the value-formatting conversions (\c "%n", \c "%N", \c "%y", and \c "%Y") are formatted as with
    q_format_bounded() subject to the bounds given, each in its own output format; all other conversions are
    formatted as with q_vsprintf()

    @param fmt the format string
    @param args the arguments corresponding to the conversions in the format string
    @param field if non-zero then field widths are hard limits
    @param bounds the bounds applied to each value formatted with a value-formatting conversion
    @param xsink Qore-language exceptions are raised here

    @return the formatted string; nullptr if a Qore-language exception was raised

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* q_vsprintf_bounded(const QoreString& fmt, const QoreListNode* args, int field,
        const QoreFormatBounds& bounds, ExceptionSink* xsink);

//! a string formatting function like q_sprintf() that bounds the value-formatting conversions
/** the format string is the argument at \a offset in \a params; the arguments for the conversions in the format
    string follow it

    @see q_vsprintf_bounded()

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* q_sprintf_bounded(const QoreListNode* params, int field, int offset,
        const QoreFormatBounds& bounds, ExceptionSink* xsink);

//! sets format bounds from a @ref Qore::FormatBounds "FormatBounds" hash
/** @param bounds the bounds to set; keys missing from the hash are left unchanged
    @param h the hash with the bounds; can be nullptr, in which case no bounds are changed
    @param xsink Qore-language exceptions are raised here

    @return 0 for OK, -1 if a Qore-language exception was raised

    @throw FORMAT-BOUNDS-ERROR a bounds value is negative

    @since %Qore 3.0
*/
DLLEXPORT int q_get_format_bounds(QoreFormatBounds& bounds, const QoreHashNode* h, ExceptionSink* xsink);

//! thread-safe version of "localtime()"
DLLEXPORT struct tm* q_localtime(const time_t* clock, struct tm* tms);

//! thread-safe version of "gmtime()"
DLLEXPORT struct tm* q_gmtime(const time_t* clock, struct tm* tms);

//! returns the seconds from the epoch
DLLEXPORT int64 q_epoch();

//! returns the seconds and microseconds from the epoch
DLLEXPORT int64 q_epoch_us(int &us);

//! returns the seconds and nanoseconds from the epoch
DLLEXPORT int64 q_epoch_ns(int &us);

//! returns a monotonic-clock timestamp in microseconds (immune to realtime clock adjustments)
/** Use for deadline arithmetic and elapsed-time measurements where wall-clock semantics
    are not required.  On Linux/BSD this uses CLOCK_MONOTONIC; on Darwin it uses
    CLOCK_UPTIME_RAW.  Falls back to CLOCK_REALTIME-based gettimeofday() only on systems
    that lack a monotonic clock (extremely rare).
*/
DLLEXPORT int64 q_get_monotonic_us();

//! returns a monotonic clock value in microseconds
/** Unlike q_epoch_us() and the other epoch/wall-clock functions, this value comes from a monotonic
    clock (CLOCK_MONOTONIC where available) and is therefore immune to wall-clock (CLOCK_REALTIME)
    steps from NTP or host time adjustments.  It has no defined epoch and is only meaningful for
    measuring elapsed durations and enforcing timeouts.  Falls back to the wall clock if no monotonic
    clock is available.

    @since %Qore 3.0
*/
DLLEXPORT int64 q_clock_getmicros_monotonic();

//! thread-safe basename function (resulting pointer must be free()ed)
DLLEXPORT char* q_basename(const char* path);

//! returns a pointer within the same string
DLLEXPORT char* q_basenameptr(const char* path);

//! thread-safe dirname function (resulting pointer must be free()ed)
DLLEXPORT char* q_dirname(const char* path);

//! frees memory if there is an allocation error
DLLEXPORT void* q_realloc(void* ptr, size_t size);

#ifndef _Q_WINDOWS
//! thread-safe version of getpwuid(): returns a Qore hash of the passwd information from the uid if possible, otherwise 0
DLLEXPORT QoreHashNode* q_getpwuid(uid_t uid);

//! thread-safe version of getpwnam(): returns a Qore hash of the passwd information from the username if possible, otherwise 0
DLLEXPORT QoreHashNode* q_getpwnam(const char* name);

//! thread-safe version of getgrgid(): returns a Qore hash of the group information from the gid if possible, otherwise 0
DLLEXPORT QoreHashNode* q_getgrgid(uid_t uid);

//! thread-safe version of getgrnam(): returns a Qore hash of the group information from the group name if possible, otherwise 0
DLLEXPORT QoreHashNode* q_getgrnam(const char* name);

//! thread-safe way to lookup a uid from a username
/**
   @param name the username to look up
   @param uid the uid returned
   @return 0 for no error, non-zero is an error code like errno
 */
int q_uname2uid(const char* name, uid_t &uid);

//! thread-safe way to lookup a gid from a group name
/**
   @param name the group to look up
   @param gid the gid returned
   @return 0 for no error, non-zero is an error code like errno
 */
int q_gname2gid(const char* name, gid_t &gid);
#endif // ! windows

//! sets up the Qore ARGV and QORE_ARGV values
DLLEXPORT void qore_setup_argv(int pos, int argc, char* argv[]);

//! returns the license type that the library has been initialized under
DLLEXPORT qore_license_t qore_get_license();

//! instead of calling "exit()", call qore_exit_process() to exit without risking a crash if other threads are running
DLLEXPORT void qore_exit_process(int rc);

//! STL-like list containing all presently-loaded Qore features
/** this list must be thread-safe for reading, writing under a lock
 */
class FeatureList : public safe_dslist<std::string> {
private:
   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL FeatureList(const FeatureList&);

   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL FeatureList& operator=(const FeatureList&);

public:
   //! initialized by the library, constructor not exported
   DLLLOCAL FeatureList();

   //! destructor not exported
   DLLLOCAL ~FeatureList();
};

//! list of qore features
DLLEXPORT extern FeatureList qoreFeatureList;

//! find one of any characters in a string
static inline char* strchrs(const char* str, const char* chars) {
   while (*str) {
      if (strchr(chars, *str))
	 return (char* )str;
      str++;
   }
   return 0;
}

//! find a character in a string up to len
static inline char* strnchr(const char* str, int len, char c) {
   int i = 0;
   while (i++ != len) {
      if (*str == c)
	 return (char* )str;
      ++str;
   }
   return 0;
}

//! Safe ctype wrappers taking unsigned char to avoid UB on negative plain char values (qore#8767)
//! Note: qore_isblank(a) is already defined in <qore/support.h>.
static inline bool qore_isalnum(unsigned char c) { return std::isalnum(c) != 0; }
static inline bool qore_isalpha(unsigned char c) { return std::isalpha(c) != 0; }
static inline bool qore_iscntrl(unsigned char c) { return std::iscntrl(c) != 0; }
static inline bool qore_isdigit(unsigned char c) { return std::isdigit(c) != 0; }
static inline bool qore_isgraph(unsigned char c) { return std::isgraph(c) != 0; }
static inline bool qore_islower(unsigned char c) { return std::islower(c) != 0; }
static inline bool qore_isprint(unsigned char c) { return std::isprint(c) != 0; }
static inline bool qore_ispunct(unsigned char c) { return std::ispunct(c) != 0; }
static inline bool qore_isspace(unsigned char c) { return std::isspace(c) != 0; }
static inline bool qore_isupper(unsigned char c) { return std::isupper(c) != 0; }
static inline bool qore_isxdigit(unsigned char c) { return std::isxdigit(c) != 0; }
//! returns the lower-case form of a character as the C library's tolower() gives it in the LC_CTYPE locale
/** @note depends on the locale (ex: in tr_TR.ISO-8859-9, 'I' is lowered to 0xFD); use qore_ascii_tolower() (see
    qore/common.h) for protocol tokens and identifiers, which are compared as ASCII
*/
static inline char qore_tolower(unsigned char c) { return static_cast<char>(std::tolower(c)); }
//! returns the upper-case form of a character as the C library's toupper() gives it in the LC_CTYPE locale
/** @note depends on the locale; use qore_ascii_toupper() (see qore/common.h) for protocol tokens and identifiers
*/
static inline char qore_toupper(unsigned char c) { return static_cast<char>(std::toupper(c)); }

//! convert a string to lower-case in place
/** @note uses qore_tolower(), so the result depends on the LC_CTYPE locale; protocol tokens and identifiers are
    lowered with qore_ascii_tolower() and compared with qore_ascii_strcasecmp() (see qore/common.h)
*/
static inline void strtolower(char* str) {
   while (*(str)) {
      (*str) = qore_tolower(*str);
      str++;
   }
}

//! convert a string to upper-case in place
/** @note uses qore_toupper(), so the result depends on the LC_CTYPE locale; use qore_ascii_toupper() (see
    qore/common.h) for protocol tokens and identifiers
*/
static inline char* strtoupper(char* str) {
   char* p = str;
   while (*(p)) {
      *p = qore_toupper(*p);
      p++;
   }
   return str;
}

//! for getting an integer number of seconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int getSecZeroInt(QoreValue a);

//! for getting an integer number of seconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int64 getSecZeroBigInt(QoreValue a);

//! for getting an integer number of seconds, with -1 as the default, from either a relative time value or an integer value
DLLEXPORT int getSecMinusOneInt(QoreValue a);

//! for getting an integer number of seconds, with -1 as the default, from either a relative time value or an integer value
DLLEXPORT int64 getSecMinusOneBigInt(QoreValue a);

//! for getting an integer number of milliseconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int getMsZeroInt(QoreValue a);

//! for getting an integer number of milliseconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int64 getMsZeroBigInt(QoreValue a);

//! for getting an integer number of milliseconds, with -1 as the default, from either a relative time value or an integer value
DLLEXPORT int getMsMinusOneInt(QoreValue a);

//! for getting an integer number of milliseconds, with -1 as the default, from either a relative time value or an integer value
DLLEXPORT int64 getMsMinusOneBigInt(QoreValue a);

//! for getting an integer number of microseconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int getMicroSecZeroInt(QoreValue a);

//! for getting an integer number of microseconds, with 0 as the default, from either a relative time value or an integer value
DLLEXPORT int64 getMicroSecZeroInt64(QoreValue a);

//! to check if an AbstractQoreNode object is NOTHING
static inline bool is_nothing(const AbstractQoreNode* n) {
    if (!n || n->getType() == NT_NOTHING)
        return true;

    return false;
}

//! to deref an AbstractQoreNode (when the pointer may be 0)
static inline void discard(AbstractQoreNode* n, ExceptionSink* xsink) {
    if (n)
        n->deref(xsink);
}

static inline const char* get_type_name(const AbstractQoreNode* n) {
    return n ? n->getTypeName() : "nothing";
}

//! returns a string type description of the full type of the value contained (ex: \c "nothing" for a null AbstractQoreNode pointer)
/** differs from the return value of get_type_name() for complex types (ex: \c "hash<string, int>")

    @param n the value to process

    @since %Qore 0.8.13
*/
DLLEXPORT const char* get_full_type_name(const AbstractQoreNode* n);

//! returns a string type description of the full type of the value contained (ex: \c "nothing" for a null AbstractQoreNode pointer)
/** differs from the return value of get_type_name() for complex types (ex: \c "hash<string, int>")

    @param n the value to process

    @param with_namespaces if true then class and hashdecl names are given with full namespace paths

    @since %Qore 1.0
*/
DLLEXPORT const char* get_full_type_name(const AbstractQoreNode* n, bool with_namespaces);

//! returns a string type description of the full type of the value contained (ex: \c "nothing" for a null AbstractQoreNode pointer)
/** will return NOTHING (delete object of class ...) for invalid objects

    @param n the value to process
    @param with_namespaces if true then class and hashdecl names are given with full namespace paths
    @param scratch scratch space for creating formatting string return values

    @since %Qore 1.18
*/
DLLEXPORT const char* get_full_type_name(const AbstractQoreNode* n, bool with_namespaces, QoreString& scratch);

static inline qore_type_t get_node_type(const AbstractQoreNode* n) {
    return n ? n->getType() : NT_NOTHING;
}

typedef QoreStringNode* (*qore_uncompress_to_string_t)(const BinaryNode* b, const QoreEncoding* enc,
    ExceptionSink* xsink);
typedef BinaryNode* (*qore_uncompress_to_binary_t)(const BinaryNode* b, ExceptionSink* xsink);

//! compresses data with the DEFLATE algorithm
DLLEXPORT BinaryNode* qore_deflate(void* ptr, unsigned long len, int level, ExceptionSink* xsink);
//! decompresses data compressed with the DEFLATE algorithm to a string
DLLEXPORT QoreStringNode* qore_inflate_to_string(const BinaryNode* b, const QoreEncoding* enc, ExceptionSink* xsink);
//! decompresses data compressed with the DEFLATE algorithm to a binary
DLLEXPORT BinaryNode* qore_inflate_to_binary(const BinaryNode* b, ExceptionSink* xsink);
//! gzips data
DLLEXPORT BinaryNode* qore_gzip(void* ptr, unsigned long len, int level, ExceptionSink* xsink);
//! gunzips compressed data to a string
DLLEXPORT QoreStringNode* qore_gunzip_to_string(const BinaryNode* bin, const QoreEncoding* enc, ExceptionSink* xsink);
//! gunzips compressed data to a binary
DLLEXPORT BinaryNode* qore_gunzip_to_binary(const BinaryNode* bin, ExceptionSink* xsink);
//! compresses data with bzip2
DLLEXPORT BinaryNode* qore_bzip2(void* ptr, unsigned long len, int level, ExceptionSink* xsink);
//! decompresses bzip2 data to a string
DLLEXPORT QoreStringNode* qore_bunzip2_to_string(const BinaryNode* bin, const QoreEncoding* enc,
    ExceptionSink* xsink);
//! decompresses bzip2 data to a binary
DLLEXPORT BinaryNode* qore_bunzip2_to_binary(const BinaryNode* bin, ExceptionSink* xsink);

//! A function that decompresses data to a string with an optional maximum decompressed size
/** @since %Qore 3.0
*/
typedef QoreStringNode* (*qore_uncompress_to_string_max_t)(const BinaryNode* b, const QoreEncoding* enc,
    size_t max_size, ExceptionSink* xsink);
//! A function that decompresses data to a binary with an optional maximum decompressed size
/** @since %Qore 3.0
*/
typedef BinaryNode* (*qore_uncompress_to_binary_max_t)(const BinaryNode* b, size_t max_size, ExceptionSink* xsink);

//! decompresses data compressed with the DEFLATE algorithm to a string with a maximum decompressed size
/** @param b the compressed data
    @param enc the encoding of the string
    @param max_size the maximum decompressed size in bytes; 0 = no limit
    @param xsink raises \c DECOMPRESSION-LIMIT-EXCEEDED as soon as the decompressed data would exceed @p max_size;
    no more than @p max_size + 1 bytes of output are ever allocated

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* qore_inflate_to_string(const BinaryNode* b, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);
//! decompresses data compressed with the DEFLATE algorithm to a binary with a maximum decompressed size
/** @see qore_inflate_to_string(const BinaryNode*, const QoreEncoding*, size_t, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT BinaryNode* qore_inflate_to_binary(const BinaryNode* b, size_t max_size, ExceptionSink* xsink);
//! gunzips compressed data to a string with a maximum decompressed size
/** @see qore_inflate_to_string(const BinaryNode*, const QoreEncoding*, size_t, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* qore_gunzip_to_string(const BinaryNode* bin, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);
//! gunzips compressed data to a binary with a maximum decompressed size
/** @see qore_inflate_to_string(const BinaryNode*, const QoreEncoding*, size_t, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT BinaryNode* qore_gunzip_to_binary(const BinaryNode* bin, size_t max_size, ExceptionSink* xsink);
//! decompresses bzip2 data to a string with a maximum decompressed size
/** @see qore_inflate_to_string(const BinaryNode*, const QoreEncoding*, size_t, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT QoreStringNode* qore_bunzip2_to_string(const BinaryNode* bin, const QoreEncoding* enc, size_t max_size,
    ExceptionSink* xsink);
//! decompresses bzip2 data to a binary with a maximum decompressed size
/** @see qore_inflate_to_string(const BinaryNode*, const QoreEncoding*, size_t, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT BinaryNode* qore_bunzip2_to_binary(const BinaryNode* bin, size_t max_size, ExceptionSink* xsink);

//! parses a string of base64-encoded data and returns a BinaryNode
DLLEXPORT BinaryNode* parseBase64(const char* buf, int len, ExceptionSink* xsink);

//! parses a string of base64-url-encoded data and returns a BinaryNode
DLLEXPORT BinaryNode* parseBase64Url(const char* buf, int len, ExceptionSink* xsink);

//! parses a string of hex characters and returns a BinaryNode
DLLEXPORT BinaryNode* parseHex(const char* buf, int len, ExceptionSink* xsink);

class AbstractQoreZoneInfo;

//! returns a time zone for the given time zone UTC offset
DLLEXPORT const AbstractQoreZoneInfo* findCreateOffsetZone(int seconds_east);

//! returns a time zone for the given region name or UTC offset given as a string ("+01:00")
/** The name is a time zone name from data (ex: a database value or an imported file): it is never loaded as a path;
    only a canonical region name in the zoneinfo directory, the name of the local zone or a UTC offset is accepted,
    and any other name raises \c TZINFO-ERROR (<tt>unknown time zone region</tt>); for restricted code (see the
    sandboxing documentation), a region gets the time zone of the canonical name of its file (the path in the
    zoneinfo directory with links resolved), for other code the time zone named as given (a spelling of a region
    that is not the name of the zoneinfo entry that it reaches, such as a case variant on macOS, only up to a limit
    of such spellings in the process; after it, the time zone of the entry's name)

    @param name the name of the region to find or a UTC offset given as a string ("+01:00")
    @param xsink if the given region is not found or valid or any error occur finding or loading the given region, exception info is stored here and the function returns 0

    @return the time zone region found or 0 if the timezone is UTC (also in case of an exception 0 is returned - check xsink after calling)
 */
DLLEXPORT const AbstractQoreZoneInfo* find_create_timezone(const char* name, ExceptionSink* xsink);

//! returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
DLLEXPORT int tz_get_utc_offset(const AbstractQoreZoneInfo* tz, int64 epoch_offset, bool &is_dst, const char* &zone_name);
//! returns true if the zone has daylight savings time ever
DLLEXPORT bool tz_has_dst(const AbstractQoreZoneInfo* tz);
//! returns the reion name for the given time zone
DLLEXPORT const char* tz_get_region_name(const AbstractQoreZoneInfo* tz);

//! option: atomic operations
#define QORE_OPT_ATOMIC_OPERATIONS       "atomic operations"
//! option: stack guard
#define QORE_OPT_STACK_GUARD             "stack guard"
//! option: signal handling
#define QORE_OPT_SIGNAL_HANDLING         "signal handling"
//! option: runtime stack tracing
#define QORE_OPT_RUNTIME_STACK_TRACE     "runtime stack tracing"
//! option: library debugging
#define QORE_OPT_LIBRARY_DEBUGGING       "library debugging"
//! option: ssh0 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_SHA                     "openssl sha"
//! option: ssh224 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_SHA224                  "openssl sha224"
//! option: ssh256 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_SHA256                  "openssl sha256"
//! option: ssh384 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_SHA384                  "openssl sha384"
//! option: ssh512 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_SHA512                  "openssl sha512"
//! option: mdc2 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_MDC2                    "openssl mdc2"
//! option: rc5 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_RC5                     "openssl rc5"
//! option: md2 algorithm supported (depends on openssl used to compile qore)
#define QORE_OPT_MD2                     "openssl md2"
//! option: dss & dss1 algorithms supported (depends on openssl used to compile qore)
#define QORE_OPT_DSS                     "openssl dss"
//! option: TermIOS class available
#define QORE_OPT_TERMIOS                 "termios"
//! option: file locking
#define QORE_OPT_FILE_LOCKING            "file locking"
//! option: unix user/group management functions available
#define QORE_OPT_UNIX_USERMGT            "unix user management"
//! option: unix file management functions available
#define QORE_OPT_UNIX_FILEMGT            "unix file management"
//! options: deterministic garbage collection
#define QORE_OPT_DETERMINISTIC_GC        "deterministic GC"
//! option: code restricted from files, the network or external processes is refused uncontrolled APIs (qore#7832)
/** @since %Qore 3.0
*/
#define QORE_OPT_UNCONTROLLED_API_RESTRICTION_CLASSES "uncontrolled API restriction classes"
//! option: round() function available
#define QORE_OPT_FUNC_ROUND              "round()"
//! option: timegm() function available
#define QORE_OPT_FUNC_TIMEGM             "timegm()"
//! option: seteuid() function available
#define QORE_OPT_FUNC_SETEUID            "seteuid()"
//! option: setegid() function available
#define QORE_OPT_FUNC_SETEGID            "setegid()"
//! option: system() function available
#define QORE_OPT_FUNC_SYSTEM             "system()"
//! option: kill() function available
#define QORE_OPT_FUNC_KILL               "kill()"
//! option: fork() function available
#define QORE_OPT_FUNC_FORK               "fork()"
//! option: getppid() function available
#define QORE_OPT_FUNC_GETPPID            "getppid()"
//! option: statvfs() function available
#define QORE_OPT_FUNC_STATVFS            "statvfs()"
//! option: setsid() function available
#define QORE_OPT_FUNC_SETSID             "setsid()"
//! option: is_executable() function available
#define QORE_OPT_FUNC_IS_EXECUTABLE      "is_executable()"
//! option: close_all_fd() function available
#define QORE_OPT_FUNC_CLOSE_ALL_FD       "close_all_fd()"
//! option: get_netif_list() function available
#define QORE_OPT_FUNC_GET_NETIF_LIST     "get_netif_list()"
//! option: brotli() compression function available
#define QORE_OPT_FUNC_BROTLI             "brotli()"
//! option: zstd() compression function available
#define QORE_OPT_FUNC_ZSTD               "zstd()"
//! option: lz4() compression function available
#define QORE_OPT_FUNC_LZ4                "lz4()"
//! option: TLS certificate pinning available (Socket::setSslPinnedCertificate(), the ssl_pinned_cert options)
/** @since %Qore 3.0
*/
#define QORE_OPT_SSL_PINNED_CERT         "ssl pinned certificate"
//! option: HTTPClient::setPersistent() binds the client to its connection
/** @since %Qore 3.0
*/
#define QORE_OPT_HTTPCLIENT_PERSISTENT_CONNECTION "httpclient persistent connection"
//! option: per-allocation transaction IDs on DatasourcePool, Datasource, and AbstractDatasource
/** @since %Qore 3.0
*/
#define QORE_OPT_DATASOURCE_TRANSACTION_ID "datasource transaction id"

//! option type feature
#define QO_OPTION     0
#define QO_ALGORITHM  1
#define QO_FUNCTION   2

//! definition of the elements in the qore_option_list
struct qore_option_s {
    const char* option;   //!< name of the option
    const char* constant; //!< name of the constant for this option
    int type;             //!< the type of the option
    bool value;           //!< the value of the option
};

//! returns the error string as a QoreStringNode
DLLEXPORT QoreStringNode* q_strerror(int errnum);
//! concatenates the error string to the given string
DLLEXPORT void q_strerror(QoreString &str, int errnum);

//! Moves a descriptor numbered 0, 1 or 2 above the standard descriptors; called by q_move_from_standard_descriptor()
/** @param fd a descriptor that the caller has just created, numbered 0, 1 or 2 (another number is returned as it is)

    @return see q_move_from_standard_descriptor()

    @since %Qore 3.0
*/
DLLEXPORT int q_move_from_standard_descriptor_intern(int fd);

//! Moves a descriptor that a module has just created for its own use off the standard descriptor numbers 0, 1 and 2
/** A descriptor numbered 0, 1 or 2 is a standard stream of the process, whatever holds it: a process that has a
    standard descriptor closed gives its number to the next descriptor that it creates, and the standard I/O objects,
    C stdio and the programs that the process starts would then use the module's descriptor as a standard stream.  A
    binary module calls this function with each descriptor that it creates for itself (a socket, a file, a directory,
    a pipe, an event descriptor) right after creating it; descriptors that a library creates inside its own code can
    often be reached through the library's hooks (a socket-creation callback, for example).  A descriptor numbered 0,
    1 or 2 is duplicated above 2 and closed; once a sandbox was activated in the process, the null device is put on
    the standard descriptor instead of leaving it closed.  The duplicate is always close-on-exec: a descriptor that
    was created inheritable on 0, 1 or 2 is not inherited by the programs that the process starts after the move (a
    module that wants to pass it to a program makes it inheritable again).  See
    @ref sandbox_standard_descriptors and @ref interruptible_io_descriptors.

    The common case (a descriptor above 2, or a negative number) costs one comparison.  POSIX only: on Windows the
    descriptor is returned as it is.

    @param fd the descriptor just created, or a negative number, which is returned as it is with errno unchanged

    @return the descriptor to use; -1 if it could not be duplicated, with errno set and \a fd closed (the creation
    fails closed)

    @par Example:
    @code{.cpp}
int fd = q_move_from_standard_descriptor(::open(path, O_RDONLY | O_CLOEXEC));
if (fd < 0) {
    return xsink->raiseErrnoException("MY-MODULE-OPEN-ERROR", errno, "cannot open '%s'", path);
}
    @endcode

    @since %Qore 3.0
*/
static inline int q_move_from_standard_descriptor(int fd) {
    // one comparison: a negative number is above 2 as unsigned
    if (static_cast<unsigned>(fd) > 2u) {
        return fd;
    }
    return q_move_from_standard_descriptor_intern(fd);
}

#ifndef _Q_WINDOWS
//! Creates a socket for a module's own use: close-on-exec from its creation on, never on a standard descriptor number
/** Where the system has \c SOCK_CLOEXEC, the flag is set when the socket is created; elsewhere (macOS) right after
    \c socket(), within the close-on-exec window of the library, which fork() and the library's own program starts
    wait for, so that no program that they start inherits the socket.  A module that calls \c socket() and then sets
    the flag with \c fcntl() leaves a window in which a program that another thread starts inherits the socket.  The
    socket is moved off the standard descriptor numbers as with q_move_from_standard_descriptor().  See
    @ref interruptible_io_descriptors.

    @param family the address family (\c AF_INET, \c AF_INET6, \c AF_UNIX, ...)
    @param type the socket type (\c SOCK_STREAM, \c SOCK_DGRAM, ...)
    @param protocol the protocol, or 0

    @return the socket, or -1 with errno set and nothing open

    @par Example:
    @code{.cpp}
int fd = q_socket_cloexec(AF_INET, SOCK_STREAM, IPPROTO_TCP);
if (fd < 0) {
    return xsink->raiseErrnoException("MY-MODULE-SOCKET-ERROR", errno, "cannot create a socket");
}
    @endcode

    @note POSIX only

    @since %Qore 3.0
*/
DLLEXPORT int q_socket_cloexec(int family, int type, int protocol);
#endif

//! list of qore options
DLLEXPORT extern const qore_option_s* qore_option_list;
//! number of elements in the option list
DLLEXPORT extern size_t qore_option_list_size;

//! allows a module to take over ownership of a signal
/** @param sig signal number
    @param name module name taking ownership of managing the signal

    @return nullptr for OK, non-zero for failed (error message); in case a QoreStringNode pointer is returned, the
    caller must dereference it

    @note this is equivalent to qore_reassign_signal(sig, name, false)

    @see
    - @ref qore_reassign_signals() to allocate multiple signals to a module atomically
    - @ref qore_release_signal() to release a signal allocation manually
    - @ref qore_release_signals() to release multiple signal allocations manually
 */
DLLEXPORT QoreStringNode* qore_reassign_signal(int sig, const char* name);

//! allows a module to take over ownership of a signal
/** @param sig signal number
    @param name module name taking ownership of managing the signal
    @param reuse_sys do not fail if signals are allocated to the system already; in this case a failuse will only
    happen when %Qore code has a signal handler assigned

    @return nullptr for OK, non-zero for failed (error message); in case a QoreStringNode pointer is returned, the
    caller must dereference it

    @since %Qore 1.19

    @see
    - @ref qore_reassign_signals() to allocate multiple signals to a module atomically
    - @ref qore_release_signal() to release a signal allocation manually
    - @ref qore_release_signals() to release multiple signal allocations manually
 */
DLLEXPORT QoreStringNode* qore_reassign_signal(int sig, const char* name, bool reuse_sys);

//! allows a module to take over ownership of multiple signals atomically
/** @param sig_vec a vector of signal numbers to allocate to the module
    @param name module name taking ownership of managing the signal

    @return nullptr for OK (all signals were allocated to the module), non-zero for failed (error message; no signals
    were allocated); in case a QoreStringNode pointer is returned, the caller must dereference it

    @note
    - if any signal cannot be allocated to the module, no signals are allocated to the module; the call either
      succeeds for all or fails for all; no partial failures are possible; use this variant when allocating multiple
      signals to a module
    - this is equivalent to qore_reassign_signals(sig_vec, name, false)

    @see
    - @ref qore_reassign_signal() to allocate a single signal to a module
    - @ref qore_release_signal() to release a signal allocation manually
    - @ref qore_release_signals() to release multiple signal allocations manually

    @since %Qore 0.8.13.1
*/
DLLEXPORT QoreStringNode* qore_reassign_signals(const sig_vec_t& sig_vec, const char* name);

//! allows a module to take over ownership of multiple signals atomically
/** @param sig_vec a vector of signal numbers to allocate to the module
    @param name module name taking ownership of managing the signal
    @param reuse_sys do not fail if signals are allocated to the system already; in this case a failuse will only
    happen when %Qore code has a signal handler assigned

    @return nullptr for OK (all signals were allocated to the module), non-zero for failed (error message; no signals
    were allocated); in case a QoreStringNode pointer is returned, the caller must dereference it

    @note if any signal cannot be allocated to the module, no signals are allocated to the module; the call either
    succeeds for all or fails for all; no partial failures are possible; use this variant when allocating multiple
    signals to a module

    @see
    - @ref qore_reassign_signal() to allocate a single signal to a module
    - @ref qore_release_signal() to release a signal allocation manually
    - @ref qore_release_signals() to release multiple signal allocations manually

    @since %Qore 1.19
*/
DLLEXPORT QoreStringNode* qore_reassign_signals(const sig_vec_t& sig_vec, const char* name, bool reuse_sys);

//! releases the signal allocated to the given module
/** @param sig the signal number allocated to the module
    @param name module name owning the signal

    @return 0 = signal allocation released, -1 = no changes were made (module does not manage signal)

    @see
    - @ref qore_reassign_signal() to allocate a single signal to a module
    - @ref qore_reassign_signals() to allocate multiple signals to a module atomically
    - @ref qore_release_signals() to release multiple signal allocations manually

    @since %Qore 0.8.13.1
*/
DLLEXPORT int qore_release_signal(int sig, const char* name);

//! releases multiple signals allocated to the given module atomically
/** @param sig_vec a vector of signal numbers to allocate to the module
    @param name module name owning the signals

    @return 0 = signal allocations released, -1 = no changes were made (module does not manage at least one signal)

    @since %Qore 0.8.13.1
*/
DLLEXPORT int qore_release_signals(const sig_vec_t& sig_vec, const char* name);

//! macro to return the maximum of 2 numbers
#define QORE_MAX(a, b) ((a) > (b) ? (a) : (b))

//! macro to return the minimum of 2 numbers
#define QORE_MIN(a, b) ((a) < (b) ? (a) : (b))

//! macro for no argument
#define QORE_PARAM_NO_ARG QoreSimpleValue{}

// define QORE_PATH_MAX
#ifndef QORE_PATH_MAX
#ifdef _XOPEN_PATH_MAX
#define QORE_PATH_MAX _XOPEN_PATH_MAX
#else
#define QORE_PATH_MAX 1024
#endif
#endif

//! to set the time zone from the command line
/** @note this function can only be called when a program exists
 */
DLLEXPORT void parse_set_time_zone(const char* zone);

//! use this function instead of usleep(), as usleep() is not signal-safe on some platforms (ex: Solaris 8, 9)
DLLEXPORT int qore_usleep(int64 usecs);

//! this function will cause garbage collection to be disabled
/** @note call it before qore_init(): Qore::Option::HAVE_DETERMINISTIC_GC is set when the library is initialized
*/
DLLEXPORT void qore_disable_gc();

//! returns true if garbage collection is enabled, false if not
DLLEXPORT bool qore_is_gc_enabled();

//! platform-independent API that tells if the given path is readable by the current user
DLLEXPORT bool q_path_is_readable(const char* path);

//! tries to parse a boolean value - standard conversion or uses q_parse_bool(const char*) if it's a string
DLLEXPORT bool q_parse_bool(QoreValue n);

//! parses a string and returns a boolean (ie case-insensitive "on","true","enable*","yes" are True, the rest is interpreted as a number where 0=false, everything else=true)
DLLEXPORT bool q_parse_bool(const char* str);

//! returns the boolean value of qore library the given option name; false if the option is unknown
DLLEXPORT bool q_get_option_value(const char* opt);

//! returns the boolean value of qore library the given name of the constant for the option; false if the option constant name is unknown
DLLEXPORT bool q_get_option_constant_value(const char* opt);

//! concatenates UNIX-style permissions to perm and from mode and returns a string giving the file type
DLLEXPORT const char* q_mode_to_perm(mode_t mode, QoreString& perm);

//! returns the current working directory in the given string; -1 is returned if an error occurred, 0 = OK
int q_getcwd(QoreString& cwd);

//! returns true if the given string is an absolute path on UNIX systems
DLLEXPORT bool q_absolute_path_unix(const char* path);

//! returns true if the given string is an absolute path on Windows systems
DLLEXPORT bool q_absolute_path_windows(const char* path);

//! returns true if the given string is an absolute path on the current platform
DLLEXPORT bool q_absolute_path(const char* path);

//! normalizes the given path for the current platform in place (makes absolute, removes "." and "..")
DLLEXPORT void q_normalize_path(QoreString& path, const char* cwd = 0);

//! normalizes the given path and resolves any symlinks
/** @since %Qore 3.0 a path containing a NUL character fails: \c REALPATH-ERROR is raised in \a xsink if given,
    otherwise \c errno is set to \c EINVAL
*/
DLLEXPORT int q_realpath(const QoreString& path, QoreString& rv, ExceptionSink* xsink = 0);

//! checks that a string has no NUL character, raising the given exception if it has one
/** A string passed to an operating system or C library call taking a <tt>const char*</tt> (a path, a host name, a
    command, an environment variable name, ...) is NUL-terminated, so a string with a NUL character would be cut at
    the NUL character and name something else than the string names, after any check made on the whole string.  Code
    passing a string with a length to such a call must check it with this function (or q_check_path() for paths)
    first, before any @ref QoreSandboxManager "sandbox" check.

    The exception raised has the given error code, \c EINVAL as its argument, and a description like:
    <tt>hostname "evil.example\x00.trusted.example" contains a NUL character at byte offset 12; hostnames cannot
    contain NUL characters</tt>; the string is shown escaped, with at most its first 64 characters.  This is the
    description for every caller of this function, also for sandboxed code; only a path checked with q_check_path()
    gets a description without the string for restricted code (see there).

    @param str the string, which need not be NUL-terminated
    @param len the byte length of the string
    @param what what the string is, in the singular, for the description (ex: \c "hostname")
    @param what_plural what the string is, in the plural, for the description (ex: \c "hostnames")
    @param err the error code of the exception to raise, normally the error code of the API being called
    @param xsink the exception is raised here if the string contains a NUL character

    @return 0 if the string has no NUL character, -1 if it has one and an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int q_check_no_nul(const char* str, size_t len, const char* what, const char* what_plural, const char* err,
        ExceptionSink* xsink);

//! checks that a string has no NUL character, setting \c errno to \c EINVAL if it has one
/** For APIs that report errors with a return value and \c errno instead of an exception

    @param str the string, which need not be NUL-terminated
    @param len the byte length of the string

    @return 0 if the string has no NUL character, -1 if it has one, in which case \c errno is set to \c EINVAL

    @see q_check_no_nul(const char*, size_t, const char*, const char*, const char*, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT int q_check_no_nul(const char* str, size_t len);

//! checks that a string can be used as a filesystem path, raising the given exception if not
/** An operating system path is a NUL-terminated string, so a string with a NUL character cannot be a path; it
    would be cut at the NUL character and name a different file than the one the string names.  Code that passes a
    string with a length (a QoreString, a std::string, a value read from serialized data) to an operating system
    call taking a <tt>const char*</tt> path must check it with this function first, before any
    @ref QoreSandboxManager "sandbox" check, so that the sandbox and the operating system never see a path cut at a
    NUL character.

    The exception raised has the given error code and \c EINVAL as its argument.  Its description shows the path
    (escaped, at most 64 characters) and the byte offset of the NUL character, as q_check_no_nul() does, unless the
    calling code is sandboxed, acts for sandboxed code or is restricted from external information
    (\c PO_NO_EXTERNAL_INFO), or the messages are restricted: then the description is
    <tt>path contains a NUL character; paths cannot contain NUL characters</tt>, without the path and the offset, as
    the messages about paths for such code name no host directories that the code did not give.

    @param path the path, which need not be NUL-terminated
    @param len the byte length of the path
    @param err the error code of the exception to raise, normally the error code of the API being called
    @param xsink the exception is raised here if the path contains a NUL character

    @return 0 if the string can be a path, -1 if it contains a NUL character and an exception was raised

    @par Example:
    @code{.cpp}
if (q_check_path(path->c_str(), path->size(), "FILE-OPEN2-ERROR", xsink)) {
    return QoreValue();
}
    @endcode

    @since %Qore 3.0
*/
DLLEXPORT int q_check_path(const char* path, size_t len, const char* err, ExceptionSink* xsink);

//! checks that a string can be used as a filesystem path, raising the given exception if not
/** @param path the path to check
    @param err the error code of the exception to raise, normally the error code of the API being called
    @param xsink the exception is raised here if the path contains a NUL character

    @return 0 if the string can be a path, -1 if it contains a NUL character and an exception was raised

    @see q_check_path(const char*, size_t, const char*, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT int q_check_path(const QoreString& path, const char* err, ExceptionSink* xsink);

//! checks that a string can be used as a filesystem path, setting \c errno to \c EINVAL if not
/** For APIs that report errors with a return value and \c errno instead of an exception

    @param path the path to check

    @return 0 if the string can be a path, -1 if it contains a NUL character, in which case \c errno is set to
    \c EINVAL

    @see q_check_path(const char*, size_t, const char*, ExceptionSink*)

    @since %Qore 3.0
*/
DLLEXPORT int q_check_path(const QoreString& path);

//! finds a memory sequence in a larger memory sequence
/** @return a pointer to the first occurrence of \a little in \a big, or nullptr if there is none; an empty
    \a little is found at the start of \a big on every platform

    @since %Qore 3.0 an empty \a little is found at the start of \a big on every platform
*/
DLLEXPORT void* q_memmem(const void* big, size_t big_len, const void* little, size_t little_len);

//! finds a memory sequence in a larger memory sequence searching from the end of the sequence
/** @return a pointer to the last occurrence of \a little in \a big, or nullptr if there is none; the last
    occurrence of an empty \a little is at the end of \a big (<tt>big + big_len</tt>)

    @note returns <tt>void*</tt> for compatibility with memmem() and q_memmem() signatures

    @since Qore 0.9.1
    @since %Qore 3.0 the last occurrence of an empty \a little is at the end of \a big
*/
DLLEXPORT void* q_memrmem(const void* big, size_t big_len, const void* little, size_t little_len);

//! performs environment variable substitution on the string argument
/** return 0 for OK, -1 if an error occurred (mismatched parens, etc)

    @since %Qore 0.8.13
 */
DLLEXPORT int q_env_subst(QoreString& str);

//! converts a string to a double in a locale-independent way
/** Converts the longest prefix of \a str that forms a valid floating-point number, exactly as
    \c strtod() does in the classic locale, and returns 0.0 when there is no such prefix; empty,
    whitespace-only and non-numeric input therefore convert to 0.0.  Leading classic-locale
    whitespace is skipped, trailing characters are ignored, and the hexadecimal, \c inf and \c nan
    forms accepted by \c strtod() are accepted here as well.  The decimal point is always \c '.'
    regardless of any locale an embedding application or module has installed.

    @param str the string to convert; may be @c nullptr, which converts to 0.0

    @return the converted value, or 0.0 if no conversion could be performed

    @since %Qore 0.8.13
 */
DLLEXPORT double q_strtod(const char* str);

//! appends a floating-point value to a string as \c printf() formats it with \c "%.*g" in the C locale
/** The decimal point is always \c '.', whatever locale an embedding application or a module has installed with
    \c setlocale(), so the result can be written to a wire format such as JSON, YAML or XML (qore#8421); the value is
    formatted with \c std::to_chars(), which does not depend on the locale, and no locale is changed.

    A NaN is written as \c "nan" or \c "-nan" by its sign bit and an infinity as \c "inf" or \c "-inf", as
    \c printf() writes them in the C locale of glibc.

    @param str the string to append to
    @param f the value to format
    @param precision the most significant digits, as the precision of \c "%.*g": 0 means 1, and a negative value
    means 6

    @return \a str

    @see QORE_HAS_CONCAT_FLOAT_G

    @since %Qore 3.0
 */
DLLEXPORT QoreString& q_concat_float_g(QoreString& str, double f, int precision);

//! defined if q_concat_float_g() is available
#define QORE_HAS_CONCAT_FLOAT_G 1

//! returns true if the Qore library has been initialized
/** @since %Qore 0.9.5
 */
DLLEXPORT bool q_libqore_initalized();

//! returns true if the Qore library has been shut down
/** @since %Qore 0.8.13
 */
DLLEXPORT bool q_libqore_shutdown();

//! returns true if the Qore library is exiting without a shutdown
/** A thread of another runtime that has registered with q_register_foreign_thread() can rely on this check only as a
    hint: exit() sets the flag when it begins, with the same lock that refuses registrations until it has decided how
    to end the process, and it counts a thread that registered before then, in which case it ends the process with
    \c _Exit(), runs no static destructors, and accepts registrations again; otherwise they stay refused (qore#8294)

    @since %Qore 0.9.5
 */
DLLEXPORT bool q_libqore_exiting();

//! retrieves a hash of all thread local variables and their values for the given stack frame in the current thread's QoreProgram object
/** @param frame the stack frame starting from 0 (the current frame)
    @param xsink for Qore-language exceptions

    @return a hash of local variables and their values; if the frame does not exist, an empty hash is returned; if a Qore-language exception is thrown, then nullptr is returned

    @note the current thread must be a valid Qore thread with a current QoreProgram context or the results are undefined (i.e. expect a crash)

    @since %Qore 0.8.13
*/
DLLEXPORT QoreHashNode* q_get_thread_local_vars(int frame, ExceptionSink* xsink);

//! sets the value of the given thread-local variable (which may be a closure-bound variable as well) in the current stack frame for the current thread's QoreProgram object
/** @param frame the stack frame where 0 is the current (highest) stack frame
    @param name the name of the variable
    @param val the value to assign; the value will be referenced for the assignment if one is made
    @param xsink for Qore-language exceptions

    @return 0 = OK or -1 = a Qore-language exception occurred making the assignment (ex: incompatible types) or 1 = variable not found or inaccessible stack frame (no exception thrown)

    @note pure local variables (i.e. not closure bound and not subject to the reference operator) are not stored with type information at runtime; type information is only enforced at parse / compile time, therefore it's possible to set local variables with invalid values that contradict their declarations with this function

    @since %Qore 0.8.13
 */
DLLEXPORT int q_set_thread_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink);

/** @deprecated Since %Qore 3.0, use
    @ref q_get_data(const QoreValue&,const char*&,size_t&,std::string&) "q_get_data() with caller-owned string_storage".
    This overload shares one thread-local buffer for inline strings. Use separate storage for each result
    whose bytes you need at the same time.
*/
//! returns the pointer and size for string or binary data (return 0); no change for other data (return -1)
/** @warning the bytes of a short string held inline in \a data (a string of up to 6 bytes stored in the value itself,
    with no string object) are copied into a single thread-local buffer, which the next call of this function in the
    same thread overwrites: \a ptr may be used only until then.  A caller that needs the bytes of more than one value
    at a time (for example two arguments of a function, or the frames of a message that are all read before they are
    used) must use q_get_data(const QoreValue&, const char*&, size_t&, std::string&) with storage of its own for each
    value (qore#8219)
*/
DLLEXPORT int q_get_data(const QoreValue& data, const char*& ptr, size_t& len);

//! returns the pointer and size for string or binary data (return 0); no change for other data (return -1)
/** The bytes of a short string held inline in \a data are copied into \a string_storage, which then backs \a ptr;
    \a ptr stays valid as long as \a data and \a string_storage are alive and unchanged.  Use a separate storage
    string for each value whose bytes are used at the same time (qore#8219)
*/
DLLEXPORT int q_get_data(const QoreValue& data, const char*& ptr, size_t& len, std::string& string_storage);

//! returns a list<string> of parse option strings for the given bitfield; a Qore-language exception is raised for invalid values
/** @since %Qore 0.9
*/
DLLEXPORT QoreListNode* parse_option_bitfield_to_string_list(int64 i, ExceptionSink* xsink);

//! returns a list<string> of domain strings for the given bitfield; a Qore-language exception is raised for invalid values
/** @since %Qore 0.9
*/
DLLEXPORT QoreListNode* domain_bitfield_to_string_list(int64 i, ExceptionSink* xsink);

//! returns the "or nothing" type for the given type
/** @since %Qore 0.9
*/
DLLEXPORT const QoreTypeInfo* get_or_nothing_type_check(const QoreTypeInfo* typeInfo);

//! returns the pseudo-class for the given type
/** @since %Qore 0.9
*/
DLLEXPORT const QoreClass* qore_pseudo_get_class(qore_type_t t);

//! returns the pseudo-class for the given type
/** @since %Qore 0.9
*/
DLLEXPORT const QoreClass* qore_pseudo_get_class(const QoreTypeInfo* t);

//! returns the caller's Program context, if any
/** @since %Qore 0.9
*/
DLLEXPORT QoreProgram* qore_get_call_program_context();

//! sets a module option for the given module
/** @param mod the module name
    @param opt the option name
    @param val the option value; must be already referenced for the assignment

    @since %Qore 0.9
*/
DLLEXPORT void qore_set_module_option(std::string mod, std::string opt, QoreValue val);

//! get module option for the given module
/** @param mod the module name
    @param opt the option name

    @return the referenced option value; if a value is returned here, it must be dereferenced

    @since %Qore 0.9
*/
DLLEXPORT QoreValue qore_get_module_option(std::string mod, std::string opt);

//! sets a value in the application registry (requires QDOM_PROCESS)
/** The application registry is a simple key-value store that allows privileged code to publish data
    (such as expression maps) that can be read by any code, including sandboxed modules.

    Writing requires the PROCESS functional domain; reading via qore_get_app_registry() has no
    domain restriction, making it safe for use by library modules executed in sandboxed contexts.
    The Qore functions set_app_registry() and get_app_registry() refuse sandboxed code: the registry holds data and
    callbacks of the host, so the code of a sandboxed Program does not get its values, while library module code that
    serves such code does (qore#6749).

    @param key the registry key
    @param val the value to store; must be already referenced for the assignment; NOTHING removes the key

    @since %Qore 3.0
*/
DLLEXPORT void qore_set_app_registry(std::string key, QoreValue val);

//! gets a value from the application registry (no domain restriction)
/** For the C++ code of the library and of modules, which is responsible for what it returns to its callers; the Qore
    function get_app_registry() returns no value to the code of a sandboxed Program (qore#6749)

    @param key the registry key

    @return the referenced value; if a value is returned here, it must be dereferenced

    @since %Qore 3.0
*/
DLLEXPORT QoreValue qore_get_app_registry(std::string key);

// try to remove noise in insignificant digits from a number string
/** finds the decimal point and attempts to remove noise and round the number if found

    @param str the number string to round
    @param round_threshold_1 the number of consecutive trailing 0 or 9 digits that will be rounded in string output
    @param round_threshold_2 the number of consecutive trailing 0 or 9 digits that will be rounded in string output if there are trailing non-0/9 digits

    @since %Qore 0.9.4
*/
DLLEXPORT void qore_apply_rounding_heuristic(QoreString& str, int round_threshold_1, int round_threshold_2);

//! returns the default thread stack size
/** @since %Qore 0.9.5 a public API
*/
DLLEXPORT size_t q_thread_get_stack_size();

//! returns the thread stack size for the current thread
/** @since %Qore 1.0.8
*/
DLLEXPORT size_t q_thread_get_this_stack_size();

//! sets the default thread stack size or throws an exception on error
/** @since %Qore 0.9.5 a public API
*/
DLLEXPORT size_t q_thread_set_stack_size(size_t size, ExceptionSink* xsink);

//! Returns the number of bytes left in the current thread stack
/** @since %Qore 0.9.5
*/
DLLEXPORT size_t q_thread_stack_remaining();

//! Returns the number of bytes used in the current thread stack
/** @since %Qore 0.9.5
*/
DLLEXPORT size_t q_thread_stack_used();

//! Checks if the current thread's stack has exceeded its limit
/** Code that calls itself for each list, hash or object in a value must call this function for each of them: it also
    checks if a limit of the sandbox that governs the thread has been reached.  No other check is needed for that.

    @param xsink the exception is raised here: \c STACK-LIMIT-EXCEEDED, or that of the limit (\c SANDBOX-TIMEOUT,
    \c SANDBOX-MEMORY-LIMIT, \c PROGRAM-INTERRUPTED)

    @return 0 if OK, -1 if an exception was raised

    @note the stack is not checked if the Qore library was not compiled with stack management support

    @since %Qore 3.0
*/
DLLEXPORT int q_check_stack(ExceptionSink* xsink);

//! Sets the thread stack limit on the primary thread
/** Enforces the default stack size for new threads as the maximum stack size of the primary thread; equivalent to
    q_enforce_stack_size_on_primary_thread() with the default thread stack size and no protected stack

    @since %Qore 1.19
*/
DLLEXPORT void q_enforce_thread_size_on_primary_thread();

//! Sets the stack limit of the primary thread when another runtime, such as a JVM, enforces a maximum stack size on it
/** The stack limit of the primary thread is derived from the real start of its stack where it can be determined, so
    that the primary thread's stack guard lies above the end of the stack that the thread can use: the smaller of
    the real stack size and  max_size, less  protected_size.

    @param max_size the maximum stack size that the runtime enforces on the primary thread; 0 for no maximum, in
    which case the real stack size is used
    @param protected_size the number of bytes at the end of the primary thread's stack that the thread cannot use,
    such as stack zones that the runtime protects

    @note this function does nothing if the Qore library was not compiled with stack management support

    @since %Qore 3.0
*/
DLLEXPORT void q_enforce_stack_size_on_primary_thread(size_t max_size, size_t protected_size);

//! Returns true if there is an active %Qore exception in the current thread
/** @since %Qore 2.0
*/
DLLEXPORT bool q_active_exception();

//! Returns a description of functional domains for error messages
/** Each domain is given by the name of its \c DOM_* constant with the parse option that restricts it, or that it
    requires, ex: <tt>PROCESS_CONTROL (restricted by PO_NO_PROCESS_CONTROL), NETWORK (restricted by
    PO_NO_NETWORK)</tt>, as in the messages of libqore that refuse a call for its functional domains

    @param dom the functional domain bits (\c QDOM_*)

    @return the description; empty if \a dom has no domain bits

    @since %Qore 3.0
*/
DLLEXPORT std::string q_describe_functional_domains(int64 dom);

//! Add the given module to the module blacklist
/** @param name the name of the module
    @param msg the message that will be included in any exception when the module is attempted to be loaded

    @return 0 = module added, -1 = module already loaded or its load is in progress (in any thread), cannot be
    blacklisted, -2 = module already in blacklist

    @since %Qore 2.1
*/
DLLEXPORT int q_add_module_to_blacklist(const char* name, const char* msg);

#endif // _QORE_QORELIB_H
