/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreProgram.h

    Program Object Definition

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

#ifndef _QORE_QOREPROGRAM_H

#define _QORE_QOREPROGRAM_H

#include <qore/common.h>
#include <qore/AbstractPrivateData.h>
#include <qore/Restrictions.h>
#include <qore/OutputStream.h>
#include <qore/InputStream.h>

// warnings - must correspond with the string order in QoreProgram.cpp
// new warnings must also be added as constants
#define QP_WARN_NONE                     0
#define QP_WARN_WARNING_MASK_UNCHANGED   (1 << 0)   //!< when the warning mask is attempted to be changed but it's locked
#define QP_WARN_DUPLICATE_LOCAL_VARS     (1 << 1)   //!< duplicate local variable name reachable in the same scope
#define QP_WARN_UNKNOWN_WARNING          (1 << 2)   //!< when an unknown warning is encountered
#define QP_WARN_UNDECLARED_VAR           (1 << 3)   //!< when a variable is not declared
#define QP_WARN_DUPLICATE_GLOBAL_VARS    (1 << 4)   //!< when a global variable is declared more than once
#define QP_WARN_UNREACHABLE_CODE         (1 << 5)   //!< when unreachable code is encountered
#define QP_WARN_NONEXISTENT_METHOD_CALL  (1 << 6)   //!< when a non-existent method call is encountered
#define QP_WARN_INVALID_OPERATION        (1 << 7)   //!< when an expression always returns NOTHING, for example
#define QP_WARN_CALL_WITH_TYPE_ERRORS    (1 << 8)   //!< when a function or method call always returns a fixed value due to type errors
#define QP_WARN_RETURN_VALUE_IGNORED     (1 << 9)   //!< when a function or method call has no side effects and the return value is ignored
#define QP_WARN_DEPRECATED               (1 << 10)  //!< when deprecated functionality is accessed
#define QP_WARN_EXCESS_ARGS              (1 << 11)  //!< when excess arguments are given to a function that does not access them
#define QP_WARN_DUPLICATE_HASH_KEY       (1 << 12)  //!< when a hash key has been defined more than once in a literal hash
#define QP_WARN_UNREFERENCED_VARIABLE    (1 << 13)  //!< when a variable is declared but not referenced
#define QP_WARN_DUPLICATE_BLOCK_VARS     (1 << 14)  //!< when a variable is declared more than once in the same block; this would normally be an error, but for backwards-compatibility it's just a warning unless parse option 'assume-local' is set, in which case it's an error
#define QP_WARN_MODULE_ONLY              (1 << 15)  //!< when qualifiers that are only valid in modules are given when not parsing a module
#define QP_WARN_BROKEN_LOGIC_PRECEDENCE  (1 << 16)  //!< warning about expressions that are affected by broken-logic-precedence
#define QP_WARN_INVALID_CATCH            (1 << 17)  //!< when a catch block is missing a type declaration when %require-types is in effect
#define QP_WARN_AMBIGUOUS_CALL_RESOLUTION (1 << 18) //!< ambiguous call resolution at parse time
#define QP_WARN_AMBIGUOUS_OVERLOAD       (1 << 19)  //!< ambiguous overload definition or inheritance at parse time
#define QP_WARN_NONEXHAUSTIVE_SWITCH     (1 << 20)  //!< a switch over an enum value does not handle all enum members and has no default
#define QP_WARN_LANGUAGE_TRAPS           (1 << 21)  //!< a valid but surprising language construct is likely unintended
#define QP_WARN_UNASSIGNED_VARIABLE      (1 << 22)  //!< a read of a variable that is proven to have no value, or a top-level non-our variable read in another thread
#define QP_WARN_STRICT (QP_WARN_AMBIGUOUS_CALL_RESOLUTION|QP_WARN_AMBIGUOUS_OVERLOAD|QP_WARN_LANGUAGE_TRAPS) //!< strict warnings excluded from QP_WARN_ALL
#define QP_WARN_ALL (QP_WARN_WARNING_MASK_UNCHANGED|QP_WARN_DUPLICATE_LOCAL_VARS|QP_WARN_UNKNOWN_WARNING|QP_WARN_UNDECLARED_VAR|QP_WARN_DUPLICATE_GLOBAL_VARS|QP_WARN_UNREACHABLE_CODE|QP_WARN_NONEXISTENT_METHOD_CALL|QP_WARN_INVALID_OPERATION|QP_WARN_CALL_WITH_TYPE_ERRORS|QP_WARN_RETURN_VALUE_IGNORED|QP_WARN_DEPRECATED|QP_WARN_EXCESS_ARGS|QP_WARN_DUPLICATE_HASH_KEY|QP_WARN_UNREFERENCED_VARIABLE|QP_WARN_DUPLICATE_BLOCK_VARS|QP_WARN_MODULE_ONLY|QP_WARN_BROKEN_LOGIC_PRECEDENCE|QP_WARN_INVALID_CATCH|QP_WARN_NONEXHAUSTIVE_SWITCH|QP_WARN_UNASSIGNED_VARIABLE) //!< all non-strict warnings

// QP_WARN_UNASSIGNED_VARIABLE is deliberately excluded from QP_WARN_MODULES: warnings in QP_WARN_MODULES
// cause module loads under %requires and load_module() to fail (qore#10491)
#define QP_WARN_MODULES (QP_WARN_UNREACHABLE_CODE|QP_WARN_NONEXISTENT_METHOD_CALL|QP_WARN_INVALID_OPERATION|QP_WARN_CALL_WITH_TYPE_ERRORS|QP_WARN_RETURN_VALUE_IGNORED|QP_WARN_DUPLICATE_HASH_KEY|QP_WARN_DUPLICATE_BLOCK_VARS|QP_WARN_BROKEN_LOGIC_PRECEDENCE|QP_WARN_INVALID_CATCH|QP_WARN_NONEXHAUSTIVE_SWITCH)

#define QP_WARN_DEFAULT (QP_WARN_UNKNOWN_WARNING|QP_WARN_MODULES|QP_WARN_DEPRECATED|QP_WARN_UNASSIGNED_VARIABLE)

enum BreakpointPolicy : unsigned char {
   BKP_PO_NONE = 0,
   BKP_PO_ACCEPT = 1,
   BKP_PO_REJECT = 2,
};

//! list of strings of warning codes
DLLEXPORT extern const char** qore_warnings;

//! number of warning codes
DLLEXPORT extern unsigned qore_num_warnings;

//! returns the warning code corresponding to the string passed (0 if no match was made)
DLLEXPORT int get_warning_code(const char* str);

// forward references
class AbstractCallReferenceNode;
class LocalVar;
class ExceptionSink;
class QoreListNode;
class QoreNamespace;
class RootQoreNamespace;
class QoreStringNode;
class QoreHashNode;
class FunctionCallNode;
class AbstractStatement;
class UnresolvedProgramCallReferenceNode;
class Var;
class LVList;
class UserFunctionVariant;
class QoreParseTypeInfo;
class ParamList;
class AbstractQoreZoneInfo;
class qore_program_private;
class AbstractQoreProgramExternalData;
class QoreObject;
class QoreBreakpoint;
class AbstractQoreFunctionVariant;
class QoreRWLock;
class QoreExternalFunction;
class QoreExternalGlobalVar;
class QoreExternalConstant;
class QoreSandboxManager;
class QoreEnumDecl;

typedef std::list<QoreBreakpoint*> bkp_list_t;

struct QoreBreakpointList_t : public bkp_list_t {
    DLLEXPORT QoreBreakpointList_t();
    // dereferences all breakpoints and clears the list
    DLLEXPORT ~QoreBreakpointList_t();
};

//! Callback type for program cleanup (called before namespace data is cleared)
/** Used by the reflection module to break reference cycles for Type objects (issue #4816)
    @param pgm the program being destroyed

    @since %Qore 3.0
*/
typedef void (*qore_program_cleanup_callback_t)(QoreProgram* pgm);

//! Registers a callback to be called before program namespace data is cleared
/** The callback is called at most once for each Program: when the Program is torn down, and also for a Program
    whose construction failed after its private data was constructed, which is released without being returned to
    its creator (it may have no Program ID then).  A callback must therefore not assume that the Program was ever
    completely constructed, registered or used.  A construction that fails earlier, before the Program is registered
    or has copied any external data, calls no callback: no module can know of the Program then.

    @param callback the callback function to register

    @since %Qore 3.0
*/
DLLEXPORT void qore_register_program_cleanup_callback(qore_program_cleanup_callback_t callback);

//! Removes a previously-registered program cleanup callback
/** Must be called by any module that registers one and can be unloaded, otherwise the callback
    list retains a pointer into unmapped code.  Registering the same callback twice is ignored, so
    a single deregistration is always enough.

    @param callback the callback function to remove

    @since %Qore 3.0
*/
DLLEXPORT void qore_deregister_program_cleanup_callback(qore_program_cleanup_callback_t callback);

//! Calls the registered program cleanup callback for the given program
/** This should be called before dereferencing a program to break potential reference cycles.  The callbacks run at
    most once for each Program: a later call for the same Program does nothing.  Every registered callback is called,
    also when one before it throws; after the last one, the first exception thrown is rethrown.

    @param pgm the program to clean up

    @since %Qore 3.0
*/
DLLEXPORT void qore_call_program_cleanup_callback(QoreProgram* pgm);

//! supports parsing and executing Qore-language code, reference counted, dynamically-allocated only
/** This class implements a transaction and thread-safe container for qore-language code
    This class implements two-layered reference counting to address problems with circular references.
    When a program has a global variable that contains an object that references the program...
    objects now reference the dependency counter, so when the object's counter reaches zero and
    the global variable list is deleted, then the variables will in turn dereference the program
    so it can be deleted.

    @par Sandboxed Programs
    A Program created while a sandbox governs the calling thread, or while the code of a sandboxed Program is on its
    call stack, is sandboxed: its code does not count as trusted (the destructors of its classes do not get the
    cancellation deferral of trusted destructors, for example), although it has no sandbox manager of its own.  This
    holds for every constructor, so a module that creates a Program for its caller needs to do nothing for it.  A
    Program that sandboxed code parses code in becomes sandboxed then, with the classes that it already has.  A
    Program created with no sandbox governing the thread is trusted, and so is a Program that a library module's own
    initialization code creates; a library whose initialization parses code that sandboxed code supplied must parse
    it in a sandboxed Program itself.  Use setSandboxManager() to restrict what the code of a Program may do.
*/
class QoreProgram : public AbstractPrivateData {
    friend class qore_program_ops;
    friend class qore_program_private_base;
    friend class qore_program_private;
    friend class qore_debug_program_private;
    friend struct ThreadLocalProgramData;

public:
    //! creates the object
    DLLEXPORT QoreProgram();

    //! creates the object and sets the parse options
    /**
        @param parse_options the parse options mask for the QoreProgram object; it must not have %modern
        (\c PO_MODERN) with a compatibility option that %modern does not allow (ex: \c PO_BROKEN_RANGE): this
        constructor has no exception sink to refuse them; QoreProgramHelper refuses them with an \c OPTION-ERROR
        exception (since %Qore 3.0)
    */
    DLLEXPORT QoreProgram(const QoreParseOptions& parse_options);

    //! creates the object and sets legacy int64 parse options
    /** @deprecated use QoreProgram(const QoreParseOptions&) instead.
        Kept exported for binary module compatibility with modules built before
        QoreParseOptions replaced raw int64 parse-option bitfields.

        @param parse_options the legacy int64 parse options mask for the QoreProgram object; see
        QoreProgram(const QoreParseOptions&) for the options it must not have together
    */
    DLLEXPORT QoreProgram(int64 parse_options);

    //! calls a function from the function name and returns the return value
    /** if the function does not exist, an exception is added to "xsink"
        @param name the name of the function to call
        @param args the argument to the function (can be nullptr)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return the value returned by the function (if any)
    */
    DLLEXPORT QoreValue callFunction(const char* name, const QoreListNode* args, ExceptionSink* xsink);

    //! runs the program (instantiates the program class if a program class has been set) and returns the return value (if any)
    /** @note if the program is run as a class it's not possible to return a value
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @see QoreProgram::setExecClass()
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value returned by the final return statement (if any)
    */
    DLLEXPORT QoreValue run(ExceptionSink* xsink);

    //! tuns the top level code and returns any return value
    /**
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value returned by the final return statement (if any)
    */
    DLLEXPORT QoreValue runTopLevel(ExceptionSink* xsink);

    //! parses the given filename and runs the file
    /** any errors opening the file are added as Qore-language exceptions
        the default exception handler is run on any Qore-language exceptions
        raised during opening, parsing, and executing the file.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref().
        Also sets the script path.
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param filename the filename to run
    */
    DLLEXPORT void parseFileAndRun(const char* filename);

    //! parses the given file and runs the file
    /** the default exception handler is run on any Qore-language exceptions
        raised while parsing and executing the file.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param fp the filename to run
        @param name the name of the file being parsed and run
    */
    DLLEXPORT void parseAndRun(FILE *fp, const char* name);

    //! parses the given string and runs the code
    /** The default exception handler is run on any Qore-language exceptions
        raised while parsing and executing the code.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the Qore-language code to parse and run
        @param name the label of the code being parsed and run (used as the file name)
    */
    DLLEXPORT void parseAndRun(const char* str, const char* name);

    //! instantiates the class given and runs its constructor
    /** @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param classname the name of the class to instantiate
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void runClass(const char* classname, ExceptionSink* xsink);

    //! parses the given filename and runs the program by instantiating the class given
    /** Any errors opening the file are added as Qore-language exceptions.
        The default exception handler is run on any Qore-language exceptions
        raised during opening, parsing, and executing the file.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref().
        Also sets the script path.
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param filename the filename to run
        @param classname the name of the class to instantiate
    */
    DLLEXPORT void parseFileAndRunClass(const char* filename, const char* classname);

    //! parses the given file and runs the code by instantiating the class given
    /** The default exception handler is run on any Qore-language exceptions
        raised while parsing and executing the file.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param fp the filename to run
        @param name the name of the file being parsed and run
        @param classname the name of the class to instantiate
    */
    DLLEXPORT void parseAndRunClass(FILE *fp, const char* name, const char* classname);

    //! parses the given string and runs the code by instantiating the class given
    /** The default exception handler is run on any Qore-language exceptions
        raised while parsing and executing the code.
        @note any threads started by this call will continue running in the background,
        to wait for them to terminate, call QoreProgram::waitForTermination() or
        QoreProgram::waitForTerminationAndDeref()
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the Qore-language code to parse and run
        @param name the label of the code being parsed and run (used as the file name)
        @param classname the name of the class to instantiate
    */
    DLLEXPORT void parseAndRunClass(const char* str, const char* name, const char* classname);

    //! parses code from the file given and commits changes to the QoreProgram
    /**
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param fp the filename to parse
        @param name the name of the file being parsed and run
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
    */
    DLLEXPORT void parse(FILE *fp, const char* name, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! parses code from the given string and commits changes to the QoreProgram
    /**
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the code to parse
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
    */
    DLLEXPORT void parse(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! parses code from the given string and commits changes to the QoreProgram
    /**
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the code to parse
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @param source the source file name (if lstr is a label representing a section of a file for example)
        @param offset the line offset from the label to the file
    */
    DLLEXPORT void parse(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink, int warn_mask, const QoreString* source, int offset);

    //! parses code from the given string and commits changes to the QoreProgram
    /**
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the code to parse; the encoding of the string is assumed to be QCS_DEFAULT
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
    */
    DLLEXPORT void parse(const char* str, const char* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! parses code from the given string and commits changes to the QoreProgram
    /**
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param str the code to parse; the encoding of the string is assumed to be QCS_DEFAULT
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @param source the source file name (if lstr is a label representing a section of a file for example)
        @param offset the line offset from the label to the file
    */
    DLLEXPORT void parse(const char* str, const char* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink, int warn_mask, const char* source, int offset);

    //! parses code from the file given and commits changes to the QoreProgram
    /** Also sets the script path.
        @note will also commit any pending changes added with QoreProgram::parsePending()
        @param filename the filename to open and parse
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @param only_first_except if true, a parse error is not added if \a xsink has an exception already, or a
        warning, if both sinks are the same; errors that are raised while constants, regular expressions and other
        values are evaluated during the parse are always added
    */
    DLLEXPORT void parseFile(const char* filename, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL, bool only_first_except = false);

    //! parses code from the given string but does not commit changes to the QoreProgram
    /**
        @param code the code to parse; the encoding of the string is assumed to be QCS_DEFAULT
        @param label the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @see QoreProgram::parseCommit()
        @see QoreProgram::parseRollback()
    */
    DLLEXPORT void parsePending(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! parses code from the given string but does not commit changes to the QoreProgram
    /**
        @param code the code to parse; the encoding of the string is assumed to be QCS_DEFAULT
        @param label the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @param source the source file name (if lstr is a label representing a section of a file for example)
        @param offset the line offset from the label to the file

        @see QoreProgram::parseCommit()
        @see QoreProgram::parseRollback()
    */
    DLLEXPORT void parsePending(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* warn_sink, int warn_mask, const char* source, int offset);

    //! parses code from the given string but does not commit changes to the QoreProgram
    /**
        @param str the code to parse
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)

        @see QoreProgram::parseCommit()
        @see QoreProgram::parseRollback()
    */
    DLLEXPORT void parsePending(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! parses code from the given string but does not commit changes to the QoreProgram
    /**
        @param str the code to parse
        @param lstr the label of the code being parsed to be used as a file name
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param warn_sink if a warning is raised, the warning information will be added here (0 = no warnings)
        @param warn_mask the warning mask to set (-1 sets all possible warnings)
        @param source the source file name (if lstr is a label representing a section of a file for example)
        @param offset the line offset from the label to the file

        @see QoreProgram::parseCommit()
        @see QoreProgram::parseRollback()
    */
    DLLEXPORT void parsePending(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* warn_sink, int warn_mask, const QoreString* source, int offset);

    //! commits pending changes to the program
    /** A Qore-language \c PROGRAM-ERROR exception is raised and nothing is committed if code with functional-domain
        restrictions that this Program does not have is on the call stack, or if the restrictions of the calling code
        could not be resolved (since Qore 3.0)

        @see QoreProgram::parsePending()
        @see QoreProgram::parseRollback()
    */
    DLLEXPORT void parseCommit(ExceptionSink* xsink, ExceptionSink* warn_sink = 0, int warn_mask = QP_WARN_ALL);

    //! rolls back changes to the program object that were added with QoreProgram::parsePending()
    /** When used with PO_ALLOW_REPARSE, this method performs an atomic rollback of only the pending parse
        transaction, preserving all previously committed program state. This enables REPL-style interactive
        programming where parse errors don't destroy the Program object.

        Without PO_ALLOW_REPARSE, only the pending changes are removed as well, but the Program cannot be used at
        runtime after its pending code has been rolled back until new code has been parsed and committed in it.

        If no code is pending, all code that has been committed remains as it is.

        A Qore-language exception could be raised if the parse lock could not be acquired (Program has running threads)

        A Qore-language \c PROGRAM-ERROR exception is raised and nothing is rolled back if code with functional-domain
        restrictions that this Program does not have is on the call stack, or if the restrictions of the calling code
        could not be resolved (since Qore 3.0)

        @see QoreProgram::parsePending()
        @see QoreProgram::parseCommit()

        @since Qore 3.0 provides atomic rollback preserving committed state when used with PO_ALLOW_REPARSE
    */
    DLLEXPORT int parseRollback(ExceptionSink* xsink);

    //! returns true if the given function exists as a user function, false if not
    DLLEXPORT bool existsFunction(const char* name);

    //! dereferences the object without clearing it; its last reference releases the Program's own dependency reference
    /** the Program leaves the registry of Programs (see resolveProgramId()) as its reference count reaches zero, and
        it is destroyed once it has been cleared and nothing depends on it any more (see depRef()).  Clearing a Program
        (waitForTerminationAndDeref(), deref(ExceptionSink*)) deletes its code and its namespaces, so that only what
        outlives it keeps it allocated (closures, call references, imported functions and objects held elsewhere, for
        example); the code and the namespaces of a Program that was never cleared keep it allocated, so that the
        declarations in them (see TypedHashDecl::getProgram(), TypedHashDecl::getProgramDepRef(),
        QoreNamespace::getProgram()) never refer to a freed Program; such a Program is never destroyed.  This method
        runs no code of the Program and raises no exception

        @note For the final owning release of a Program, use waitForTerminationAndDeref(ExceptionSink*) if execution
        may continue, or deref(ExceptionSink*) when already stopped, instead of this method.  Both consume that
        reference, so it must not be released again (with this method or any other).  A dependency reference (depRef(),
        TypedHashDecl::getProgramDepRef()) is released with depDeref(), not with this method

        @note A Program whose last reference is released with this method without being cleared stays allocated, with
        its namespaces and its data, for the rest of the process: its data's destructors never run, its exit hooks
        still registered run only during global exit-hook processing (qore_cleanup() or ~QoreProgramHelper()), and
        qore_cleanup() neither clears nor frees it
        (it clears only the Programs that still have references).  This holds for each such Program; nothing reports
        it

        @since %Qore 3.0 the Program leaves the registry with its last reference, and is destroyed with its last
        dependency; the namespaces of a Program that was not cleared keep it allocated
    */
    DLLEXPORT virtual void deref();

    //! dereferences the object; its last reference clears it (deletes its code) and releases its dependency reference
    /** the Program is destroyed once nothing depends on it any more (see deref())

        do not use this function if the program may be running, use QoreProgram::waitForTerminationAndDeref() instead

        This function consumes the caller's reference: it must not be released again with deref()

        @param xsink if an error occurs, the Qore-language exception information will be added here
        @see QoreProgram::waitForTerminationAndDeref()
    */
    DLLEXPORT virtual void deref(ExceptionSink* xsink);

    //! references "this" and returns a non-const pointer to itself
    DLLEXPORT QoreProgram* programRefSelf() const;

    //! locks parse options so they may not be changed
    DLLEXPORT void lockOptions();

    //! sets the name of the application class to be executed (instantiated) instead of top-level code
    /** normally parse option PO_NO_TOP_LEVEL_STATEMENTS should be set as well
        @note the string passed here will copied
        @param ecn the name of the class to be executed as the program class
        @see QoreProgram::parseSetParseOptions()
    */
    DLLEXPORT void setExecClass(const char* ecn = 0);

    //! adds the parse options given to the parse option mask
    DLLEXPORT void parseSetParseOptions(const QoreParseOptions& po);

    //! disables the parse options given to the parse option mask
    DLLEXPORT void parseDisableParseOptions(const QoreParseOptions& po);

    //! this call blocks until the program's last thread terminates
    DLLEXPORT void waitForTermination();

    //! this call blocks until the program's last thread terminates, and then calls QoreProgram::deref(ExceptionSink*)
    /** This function consumes the caller's reference, as deref(ExceptionSink*) does: it must not be released again
        with deref()

        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void waitForTerminationAndDeref(ExceptionSink* xsink);

    //! returns a pointer to the "Qore" namespace
    DLLEXPORT QoreNamespace* getQoreNS() const;

    //! returns a pointer to the root namespace
    DLLEXPORT RootQoreNamespace* getRootNS() const;

    //! sets the warning mask
    /**
        @param wm the new warning mask
        @return 0 for success, -1 for error
    */
    DLLEXPORT int setWarningMask(int wm);

    //! enables a warning by its code
    /**
        @param code the warning code to enable
        @return 0 for success, -1 for error
    */
    DLLEXPORT int enableWarning(int code);

    //! disables a warning by its code
    /**
        @param code the warning code to disable
        @return 0 for success, -1 for error
    */
    DLLEXPORT int disableWarning(int code);

    //! returns the parse options currently set for this program
    DLLEXPORT QoreParseOptions getParseOptions() const;

    //! returns the low 64 bits of the parse options currently set for this program
    /** @deprecated use getParseOptions() instead.
        Kept exported for binary module compatibility with modules built before
        QoreParseOptions replaced raw int64 parse-option bitfields.

        @return the legacy int64 parse option bitfield
    */
    DLLEXPORT int64 getParseOptions64() const;

    //! sets the parse options and adds Qore-language exception information if an error occurs
    /**
        @param po the parse options to add to the parse option mask
        @throw PROGRAM-OPTION-ERROR the mask contains a system-owned option
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void setParseOptions(const QoreParseOptions& po, ExceptionSink* xsink);

    //! turns off the parse options given in the passed mask and adds Qore-language exception information if an error occurs
    /**
        @param po the parse options to subtract from the parse option mask
        @throw PROGRAM-OPTION-ERROR the mask contains a system-owned option
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void disableParseOptions(const QoreParseOptions& po, ExceptionSink* xsink);

    //! replaces the parse options in the program with those given by the argument; adds Qore-language exception information if an error occurs
    /** An exception will be raised if the calling program does not have PO_NO_CHILD_PO_RESTRICTIONS set
        @param po the replacement parse option mask
        @throw PROGRAM-OPTION-ERROR the replacement would change a system-owned option
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void replaceParseOptions(const QoreParseOptions& po, ExceptionSink* xsink);

    //! returns a list of all user functions in this program
    /**
        @return a list of all user functions in this program; returns 0 only if the Program is being destroyed, otherwise returns an empty list
    */
    DLLEXPORT QoreListNode* getUserFunctionList();

    //! returns true if the warning code is set
    DLLEXPORT bool checkWarning(int code) const;

    //! returns the warning mask
    DLLEXPORT int getWarningMask() const;

    //! returns true if the given feature is present in the program object
    DLLEXPORT bool checkFeature(const char* f) const;

    //! returns a list of features in the program object
    DLLEXPORT QoreListNode* getFeatureList() const;

    //! returns the script file name, if known (0 if not)
    /** @return the script file name, if known (0 if not)
    */
    DLLEXPORT QoreStringNode* getScriptName() const;

    //! returns the script path (directory and name), if known (0 if not)
    /** @return the script path (directory and name), if known (0 if not)
    */
    DLLEXPORT QoreStringNode* getScriptPath() const;

    //! returns the script directory, if known (0 if not)
    /** @return the script directory, if known (0 if not)
    */
    DLLEXPORT QoreStringNode* getScriptDir() const;

    //! sets the script path
    /** @param path the directory and filename of the script (set to 0 to clear)
    */
    DLLEXPORT void setScriptPath(const char* path);

    //! returns the value of the global variable given (do not include the "$" symbol), the caller owns the reference count returned
    /** @param var the variable name to return (do not include the "$" symbol)
        @param found returns true if the variable exists, false if not
        @return the value of the global variable given; if a non-zero pointer is returned, the caller owns the reference count returned

        The process-information variables (\c Qore::ARGV, \c Qore::QORE_ARGV and \c Qore::ENV) are external
        information: if the code that calls the library is restricted from it (see qore_caller_restricts_domain())
        and this Program is not, they are returned as they are in a Program restricted from external information:
        empty (since %Qore 3.0)
    */
    DLLEXPORT QoreValue getGlobalVariableValue(const char* var, bool &found) const;

    //! returns the value of the global variable given (do not include the "$" symbol), the caller owns the reference count returned
    /** @param var the variable name to return (do not include the "$" symbol)
        @param found returns true if the variable exists, false if not
        @return the value of the global variable given; if a non-zero pointer is returned, the caller owns the reference count returned

        The process-information variables (\c Qore::ARGV, \c Qore::QORE_ARGV and \c Qore::ENV) are external
        information: if the code that calls the library is restricted from it (see qore_caller_restricts_domain())
        and this Program is not, they are returned as they are in a Program restricted from external information:
        empty (since %Qore 3.0)
    */
    DLLEXPORT QoreValue getGlobalVariableVal(const char* var, bool &found) const;

    //! returns true if the calling code may not be given the value of the global variable of this Program
    /** For code that reads the value of a variable that it found in the Program by other means than
        getGlobalVariableValue(), which applies this check itself: the process-information variables
        (\c Qore::ARGV, \c Qore::QORE_ARGV and \c Qore::ENV) are external information, so code that is restricted
        from it (see qore_caller_restricts_domain()) gets them as they are in a Program restricted from external
        information, unless this Program is restricted from it itself (and its variables were emptied).

        @warning call it before switching to the Program's context (QoreExternalProgramContextHelper): the calling
        code that decides is found on the current thread's call stack, and once the thread runs in this Program, it is
        this Program's, so the function would give the value to any caller

        @param var the global variable of this Program (see findGlobalVar())
        @param rv set to the value that the calling code gets instead (with a reference that the caller owns) if the
        function returns true

        @return true if the calling code may not be given the value of the variable; it gets \a rv instead

        @since %Qore 3.0
    */
    DLLEXPORT bool withholdGlobalVarValue(const QoreExternalGlobalVar* var, QoreValue& rv) const;

    // retrieves the time zone setting for the program
    DLLEXPORT const AbstractQoreZoneInfo *currentTZ() const;

    // sets the program's time zone
    DLLEXPORT void setTZ(const AbstractQoreZoneInfo *n_TZ);

    //! manually add the feature to the program
    /** useful for use with %module-cmd when manually merging in namespace changes to the program
        @param name the name of the feature to add to the QoreProgram's feature list
    */
    DLLEXPORT void addFeature(const char* name);

    //! sets the time zone during parsing
    /** @param zone can be either a region name (ex: 'Europe/Prague') or a UTC offset in the format SDD[:DD[:DD]] where S is + or - and D is an integer 0 - 9; the ':' characters are optional

        @note do not call this function if there are any running threads; a crash could result
    */
    DLLEXPORT void parseSetTimeZone(const char* zone);

    //! defines a parse-time variable; call only at parse time (or before parsing)
    /** @param str the name of the variable
        @param val the value of the variable; may be 0; if non-0, then the QoreProgram object assumes ownership of the reference

        @note if this function is called at runtime it could cause a crash
    */
    DLLEXPORT void parseDefine(const char* str, QoreValue val);

    //! defines a parse-time variable; call only at parse time (or before parsing)
    /** @param str the name of the variable
        @param val a string value that will be parsed and converted to a qore value

        @note if this function is called at runtime it could cause a crash
    */
    DLLEXPORT void parseDefine(const char* str, const char* val);

    // @deprecated use parseCmdLineDefines(ExceptionSink& xs, ExceptionSink& ws, int w, const std::map<std::string, std::string>& defmap) instead
    DLLEXPORT void parseCmdLineDefines(const std::map<std::string, std::string> defmap, ExceptionSink& xs, ExceptionSink& ws, int w);

    //! defines parse-time variables
    /** @param xs exception sink for errors
        @param ws exception sink for warnings
        @param w warning mask
        @param defmap a map of variable names to values
    */
    DLLEXPORT void parseCmdLineDefines(ExceptionSink& xs, ExceptionSink& ws, int w, const std::map<std::string, std::string>& defmap);

    //! sets a pointer to external data in the Program
    /** @param owner a unique string identifying the owner of the data; for modules this should be the module name
        @param pud the external data

        @since %Qore 0.8.13
    */
    DLLEXPORT void setExternalData(const char* owner, AbstractQoreProgramExternalData* pud);

    //! retrieves the external data pointer
    /** @param owner a unique string identifying the owner of the data; for modules this should be the module name

        @return the data if set otherwise nullptr is returned

        @since %Qore 0.8.13
    */
    DLLEXPORT AbstractQoreProgramExternalData* getExternalData(const char* owner) const;

    //! removes a pointer to external data in the Program; does not dereference the data
    /** @param owner a unique string identifying the owner of the data; for modules this should be the module name

        @return the data removed, or nullptr if no data was set for \a owner

        @note while a child Program created from this Program copies the external data (see
        AbstractQoreProgramExternalData::copy()), this call waits until the copies have been made, so that the data
        stays valid while it is copied; it must therefore not be called while holding a lock that a copy() of the
        Program's external data takes, nor from such a copy()

        @since %Qore 0.9.5
    */
    DLLEXPORT AbstractQoreProgramExternalData* removeExternalData(const char* owner);

    //! saves an object in the Program's object cache, holding a strong reference to it
    /** Gives a deterministic lifetime to objects created from languages without deterministic
        garbage collection (e.g. jni, python): the object is held with a strong reference until the
        Program is destroyed, at which point its destructor runs while the Program is still valid.
        Saving the same object more than once has no additional effect.

        @param obj the object to save in the Program's object cache

        @since %Qore 3.0
    */
    DLLEXPORT void saveObject(QoreObject* obj);

    //! retrieves a hash of global variables and their values
    /** @return a hash of global variable information; keys are namespace-justified global variable names, values are the values

        The process-information variables (\c Qore::ARGV, \c Qore::QORE_ARGV and \c Qore::ENV) are external
        information: if the code that calls the library is restricted from it (see qore_caller_restricts_domain())
        and this Program is not, their values are as they are in a Program restricted from external information:
        empty (since %Qore 3.0)

        @since %Qore 0.8.13
    */
    DLLEXPORT QoreHashNode* getGlobalVars() const;

    //! sets the value of the given global variable
    /** @param name the name of the variable
        @param val the value to assign; the value must be already referenced for the assignment and will be dereferenced if the assignment fails
        @param xsink for Qore-language exceptions

        @return 0 for OK, -1 if an exception was raised

        @since %Qore 0.8.13
    */
    DLLEXPORT int setGlobalVarValue(const char* name, QoreValue val, ExceptionSink* xsink);

    // finds a function or class method variant if possible
    /** @param name the function or class method name; may also be namespace-justified
        @param params a list of string parameters giving the types to match
        @param xsink any errors finding the code are stored as Qore-language exceptions here; possible errors are as follows:
        - \c FIND-CALL-ERROR: \a name cannot be resolved, invalid parameter (member of \a params has a non-string value, string cannot be resolved to a valid type)
        - \c INVALID-FUNCTION-ACCESS: the resolved code is not accessible in the current QoreProgram's context

        @since %Qore 0.8.13
    */
    DLLEXPORT const AbstractQoreFunctionVariant* runtimeFindCall(const char* name, const QoreListNode* params, ExceptionSink* xsink) const;

    // finds all variants of a function or class method and returns a list of the results
    /** @param name the function or class method name; may also be namespace-justified
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return a list of hashes or nullptr if the name cannot be resolved; when matched, each hash element has the following keys:
        - \c desc: a string description of the call which includes the name and the full text call signature
        - \c params: a QoreListNode object that gives the params in a format that can be used by runtimeFindCall()

        @note the caller owns the reference count returned for non-nullptr values

        @since %Qore 0.8.13
    */
    DLLEXPORT QoreListNode* runtimeFindCallVariants(const char* name, ExceptionSink* xsink) const;

    //! returns a list of threads active in this Program object
    /** @return a list of threads active in this Program object

        @since %Qore 0.8.13
    */
    DLLEXPORT QoreListNode* getThreadList() const;

    //! returns the number of threads currently active in this Program object
    /** @return the number of threads currently active in this Program object

        @since %Qore 3.0
    */
    DLLEXPORT unsigned getThreadCount() const;

    //! Waits for activity in this Program to finish, without polling
    /** @param xsink receives cancellation or self-wait errors
        @param timeout_ms negative means unlimited, zero means check only
        @param tid zero waits for all activity including parsing; otherwise waits for this thread to leave
        @return true when idle, false on timeout or error
        @note This waits for Program activity, not the thread's final TLS cleanup.
        @since %Qore 3.0
    */
    DLLEXPORT bool waitForThreads(ExceptionSink* xsink, int64 timeout_ms = -1, int tid = 0) const;

    //! Requests cooperative cancellation of a thread belonging to this Program
    /** @param tid target thread ID @param reason optional cancellation reason
        @param xsink receives invalid ID or self-cancellation errors
        @return true if a request was delivered; false if the thread is no longer active here
        @since %Qore 3.0
    */
    DLLEXPORT bool cancelThread(int tid, const char* reason, ExceptionSink* xsink) const;

    //! Requests cancellation of active and starting threads until this Program next becomes idle
    /** @param xsink receives self-cancellation errors @param reason optional explanation
        @return number of registered threads receiving a request
        @since %Qore 3.0
    */
    DLLEXPORT unsigned cancelThreads(ExceptionSink* xsink, const char* reason = nullptr) const;

    //! search for the given class in the program; can be a simple class name or a namespace-prefixed path (ex: "NamespaceName::ClassName")
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreClass* findClass(const char* path, ExceptionSink* xsink) const;

    //! returns a list of all classes that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT class_vec_t findAllClassesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! returns a list of all typed hashes (hashdecls) that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT hashdecl_vec_t findAllHashDeclsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! returns a list of all functions that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT func_vec_t findAllFunctionsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! returns a list of all functions that match the pattern, each with the namespace it was found in
    /** @since %Qore 3.0
    */
    DLLEXPORT func_ns_vec_t findAllFunctionsRegexNs(const QoreString& pattern, int re_opts, ExceptionSink* xsink)
            const;

    //! returns a list of all namespaces that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT ns_vec_t findAllNamespacesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! returns a list of all global variables that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT gvar_vec_t findAllGlobalVarsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! returns a list of all namespace constants that match the pattern
    /** @since %Qore 0.9
    */
    DLLEXPORT const_vec_t findAllNamespaceConstantsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const;

    //! search for the given function in the program; can be a simple function name or a namespace-prefixed path (ex: "NamespaceName::function_name")
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalFunction* findFunction(const char* path) const;

    //! search for the given function in the program and return the namespace it was found in
    /** @param path a simple function name or a namespace-prefixed path (ex: "NamespaceName::function_name")
        @param pns set to the namespace that holds the function, or nullptr if it is not found

        @since %Qore 3.0
    */
    DLLEXPORT const QoreExternalFunction* findFunction(const char* path, const QoreNamespace*& pns) const;

    //! search for the given typed hash (hashdecl) in the program; can be a simple function name or a namespace-prefixed path (ex: "NamespaceName::TypedHashName")
    /** @since %Qore 0.9
    */
    DLLEXPORT const TypedHashDecl* findHashDecl(const char* path, const QoreNamespace*& pns) const;

    //! search for the given enum in the program; can be a simple enum name or a namespace-prefixed path (ex: "NamespaceName::EnumName")
    /** @since %Qore 3.0
    */
    DLLEXPORT const QoreEnumDecl* findEnum(const char* path, const QoreNamespace*& pns) const;

    //! search for the given namespace in the program; can be a simple namespace name or a namespace-prefixed path (ex: "NamespaceName::Namespace")
    /** @note this function is safe to call during module initialization for the current Program (as returned by
        getProgram())

        @since %Qore 0.9
    */
    DLLEXPORT QoreNamespace* findNamespace(const QoreString& path);

    //! search for the given namespace in the program; can be a simple namespace name or a namespace-prefixed path (ex: "NamespaceName::Namespace")
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreNamespace* findNamespace(const QoreString& path) const;

    //! search for the given global variable in the program; can be a simple function name or a namespace-prefixed path (ex: "NamespaceName::global_var")
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalGlobalVar* findGlobalVar(const char* path, const QoreNamespace*& pns) const;

    //! search for the given namespace constant in the program; can be a simple function name or a namespace-prefixed path (ex: "NamespaceName::MyConstant")
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalConstant* findNamespaceConstant(const char* path, const QoreNamespace*& pns) const;

    //! incremements the weak reference count for the program object
    /** @since %Qore 0.9
    */
    DLLEXPORT void depRef();

    //! dereferences a weak reference for the program object
    /** @since %Qore 0.9 public
    */
    DLLEXPORT void depDeref();

    //! returns the thread-local data for the current thread and the Program object
    /** The thread-local data (as used by save_thread_data() and get_thread_data()) is shared by a family of Program
        objects: a Program created without a parent, its root, and every Program created from the root or from one of
        its members.  Each thread has one hash in each family it uses the data of; this call creates it if the thread
        has none in the family yet.

        The hash is freed when the thread ends or when the family's root is destroyed, whichever comes first.  Once the
        root's teardown has started, data that a thread saves in the family is freed by the end of the teardown, and a
        member of the family that is still alive when the teardown ends becomes the root of a family of its own, in
        which each thread's data starts empty.

        @return the thread-local data for the current thread in the Program object's family; never nullptr if the
        thread is registered.  The caller does not get a reference: the pointer is valid until the thread ends or the
        family's root is destroyed, so it must not be kept across a call that can destroy the root.  The hash has no
        other reference, so the caller can change it.

        @since %Qore 0.9

        @note the data of a thread is freed when the family's root is destroyed even if the thread is still alive, so
        the data of a thread that has left every Program of the family does not outlive the family

        @note when the thread-local data is released (Qore::delete_all_thread_data(), the end of a task of a thread
        pool), the values that the destructors run by the release save with Qore::save_thread_data() are freed while
        nothing can be saved, so that the release ends; changes made through this hash are not refused, so a module
        must not save thread-local data here from code that runs when thread-local data is released
    */
    DLLEXPORT QoreHashNode* getThreadData();

    //! sets the execution mode for this program
    //! @param mode the execution mode to set
    //! @param user_requested true if the user explicitly requested this mode (e.g. via --exec-mode)
    DLLEXPORT void setExecMode(qore_exec_mode_t mode, bool user_requested = false);

    //! gets the current execution mode for this program
    DLLEXPORT qore_exec_mode_t getExecMode() const;

    //! sets the LLVM optimization level used when JIT-compiling this Program's functions
    /** Overrides the process-wide default for functions belonging to this %Program only; the
        process-wide default is used by any %Program that does not set its own level.

        @param level the optimization level to use: 0 (no optimization) to 3 (most aggressive), or
        -1 to clear the override and fall back to the process-wide default

        @return 0 if the level was set, -1 if @a level is out of range (the level is unchanged)

        @note The level is read when a function is compiled, so changing it affects functions
        compiled afterwards; already-compiled functions keep the code they were compiled with.

        @see QoreProgram::getJitOptimizationLevel()

        @since %Qore 3.0
    */
    DLLEXPORT int setJitOptimizationLevel(int level);

    //! returns the LLVM optimization level used when JIT-compiling this Program's functions
    /** @return the level set with QoreProgram::setJitOptimizationLevel(), or the process-wide
        default if this %Program has no override

        @since %Qore 3.0
    */
    DLLEXPORT int getJitOptimizationLevel() const;

    //! enables or disables IR dump before execution
    DLLEXPORT void setIRDump(bool dump);

    //! returns true if IR dump is enabled
    DLLEXPORT bool getIRDump() const;

    //! enables or disables IR fallback warnings to stderr
    DLLEXPORT void setIRFallbackWarn(bool warn);

    //! returns true if IR fallback warnings are enabled
    DLLEXPORT bool getIRFallbackWarn() const;

    //! enables or disables IR fallback reporting (counts by category at exit)
    DLLEXPORT void setIRFallbackReport(bool report);

    //! returns true if IR fallback reporting is enabled
    DLLEXPORT bool getIRFallbackReport() const;

    //! records an IR fallback event for later reporting
    DLLEXPORT void recordIRFallback(const char* reason) const;

    //! prints the IR fallback report to stderr (called at program exit)
    DLLEXPORT void printIRFallbackReport() const;

    //! issues a module command for the given module; the module is loaded into the current %Program object if it is not already present
    /** @param module the module name; must be in the default character encoding (normally UTF-8)
        @param cmd the command string to execute to be parsed by the module (normally UTF-8)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return -1 if an error occurred (in which case the error information is in \a xsink), 0 if not

        @note command errors can result in other module- and command-specific exceptions being thrown; see
        documentation for the module and command in question for more details

        @since %Qore 0.9.5
    */
    DLLEXPORT int issueModuleCmd(const char* module, const char* cmd, ExceptionSink* xsink);

    //! Creates a child Program; \a parent_po are the parent's options as the caller read them for its checks, which the
    //! child inherits (issue #6176); if nullptr, the constructor reads them
    /** A failure to copy the parent's external data is raised in \a xsink (issue #6786): the Program then has none
        of the parent's external data, and the caller must delete it without using it; with \a xsink nullptr, the
        exception is reported as unhandled

        The constructor does not check whether the parent has code that is not committed or is rolling it back at that
        moment: the caller must make sure that it does not (as Program::constructor() does).
    */
    DLLLOCAL QoreProgram(QoreProgram* pgm, const QoreParseOptions& po, bool ec = false, const char* ecn = nullptr,
            const QoreParseOptions* parent_po = nullptr, ExceptionSink* xsink = nullptr);

    

    
    
    
    // TODO: implement !
    /** returns the value of the local variable given (do not include the "$" symbol), the caller owns the reference count returned
        The variable is related to current frame. This function can be executed only when program is stopped

        @param var the variable name to return (do not include the "$" symbol)
        @param found returns true if the variable exists, false if not
        @return the value of the global variable given; if a non-zero pointer is returned, the caller owns the reference count returned
    */
    DLLEXPORT QoreValue getLocalVariableVal(const char* var, bool &found) const;

    /** Assign @ref QoreBreakpoint instance to @ref QoreProgram. If breakpoint has been assigned to an program then is unassigned in the first step.
    */
    DLLEXPORT void assignBreakpoint(QoreBreakpoint *bkpt, ExceptionSink *xsink);

    /** delete all breakpoints from instance
    */
    DLLEXPORT void deleteAllBreakpoints();

    /** get list of breakpoint assigned to program.
    */
    DLLEXPORT void getBreakpoints(QoreBreakpointList_t &bkptList);

    /** get list of breakpoint assigned to statement.
    */
    DLLEXPORT void getStatementBreakpoints(const AbstractStatement* statement, QoreBreakpointList_t &bkptList);

    /** find statement related to particular line in a source file
    */
    DLLEXPORT AbstractStatement* findStatement(const char* fileName, int line) const;

    /** find statement related to particular function
    */
    DLLEXPORT AbstractStatement* findFunctionStatement(const char* functionName, const QoreListNode* params, ExceptionSink* xsink) const;

    //! get the statement id
    /**
        @param statement MUST be statement of this Program instance!
        @return the statement id which consist of pointer to both program and statement instances
    */
    DLLEXPORT unsigned long getStatementId(const AbstractStatement* statement) const;

    //! get the statement from statement id
    /**
        @param statementId created by @ref QoreProgram::getStatementId

        @return the original statement or null if statement cannot be resolved
    */
    DLLEXPORT AbstractStatement* resolveStatementId(unsigned long statementId) const;

    //! get list of files which appears in a statement
    /**
        @return hash where the key is file name and value is hash where the key value is label and the value is label's section offset in the file
    */
    DLLEXPORT QoreHashNode* getSourceFileNames(ExceptionSink* xsink) const;
    //! get list of labels which appears in a statement
    /**
        @return hash where the key is label name and value is hash where the key is file and the value is label's section offset in the file
    */
    DLLEXPORT QoreHashNode* getSourceLabels(ExceptionSink* xsink) const;

    //! get the program id
    /**
        @return the program id, unique in the process and never reused; see qore_program_id_t

        @since %Qore 3.0 the id has the type qore_program_id_t (64 bits); it was \c unsigned
    */
    DLLEXPORT qore_program_id_t getProgramId() const;

    //! get the program from program id
    /**
        @param programId provided by @ref QoreProgram::getProgramId

        @return the original program or null if program cannot be resolved; no reference is taken: the Program can
        be used only while the caller holds a reference to it

        @since %Qore 3.0 the id has the type qore_program_id_t (64 bits); it was \c unsigned; a Program whose last
        reference has been released is not resolved
    */
    DLLEXPORT static QoreProgram* resolveProgramId(qore_program_id_t programId);

    //! does nothing; ProgramControl objects are not registered
    /** @deprecated since %Qore 3.0: ProgramControl objects are not cached; see getQoreObject()
    */
    DLLEXPORT void registerQoreObject(QoreObject *o, ExceptionSink* xsink) const;

    //! does nothing; ProgramControl objects are not registered
    /** @deprecated since %Qore 3.0: ProgramControl objects are not cached; see getQoreObject()
    */
    DLLEXPORT void unregisterQoreObject(QoreObject *o, ExceptionSink* xsink) const;

    //! returns nullptr; ProgramControl objects are not registered
    /** @deprecated since %Qore 3.0: ProgramControl objects are not cached; see getQoreObject()
    */
    DLLEXPORT QoreObject* findQoreObject() const;

    //! returns a new ProgramControl object for the given Program, or nullptr if the Program has no references
    /** @param pgm a Program that is running the calling thread's code or that the caller holds a reference to

        @return a new ProgramControl object, which holds its own reference to the Program, or nullptr if the last
        reference of the Program has been released

        @since %Qore 3.0 a new object is returned for each call; a cached object could be returned while it was being
        destroyed
    */
    DLLEXPORT static QoreObject* getQoreObject(QoreProgram* pgm);

    //! returns new ProgramControl objects for all Programs that have references
    DLLEXPORT static QoreListNode* getAllQoreObjects(ExceptionSink* xsink);

    //! check if program can provide debugging stuff
    DLLEXPORT bool checkAllowDebugging(ExceptionSink* xsink);

    //! sets the sandbox manager for this program
    /** Each of the standard descriptors 0, 1 and 2 that the process has closed is reopened on the null device before
        \a sm is set, so that no descriptor that sandboxed code creates takes the number of a standard stream.  This
        variant reports no error for a descriptor that cannot be reopened: the Program's code is then also governed by
        a manager that denies every filesystem, network and uncontrolled API access, so that it cannot create the
        descriptors that a policy governs.  Use setSandboxManager(QoreSandboxManager*, ExceptionSink*) to get the
        error instead.

        @param sm the sandbox manager to set; the program takes a strong reference
        (calls ref()), and releases it when the program is destroyed or a new
        sandbox manager is set

        @throw std::bad_alloc the manager that the library uses for code whose policy cannot be resolved could not be
        created when the first Program in the process is sandboxed, or could not be combined with \a sm; nothing is
        changed

        @since %Qore 3.0
    */
    DLLEXPORT void setSandboxManager(QoreSandboxManager* sm);

    //! sets the sandbox manager for this program, reporting errors in an ExceptionSink
    /** As setSandboxManager(QoreSandboxManager*), except that a standard descriptor (0, 1 or 2) that the process has
        closed and that cannot be reopened on the null device is reported (\c SANDBOX-STANDARD-DESCRIPTOR-ERROR), as is
        a failure to allocate memory; the Program then gets no manager.  Throws no C++ exception

        @param sm the sandbox manager to set (the program takes a strong reference), or nullptr to remove it
        @param xsink an error is raised here

        @return 0 if the manager was set, -1 if not (with an exception raised in \a xsink)

        @since %Qore 3.0
    */
    DLLEXPORT int setSandboxManager(QoreSandboxManager* sm, ExceptionSink* xsink);

protected:
    //! the destructor is private in order to prohibit the object from being allocated on the stack
    /** the destructor is run when the last dependency reference is released (see depRef() and depDeref()), not when
        the reference count reaches 0: the Program's own dependency reference is released with its last reference
        (see deref()), and the destructor runs once nothing else depends on the Program; a Program whose last
        reference was released with deref() without being cleared is never destroyed, as its namespaces keep a
        dependency reference to it
    */
    DLLLOCAL virtual ~QoreProgram();

private:
    //! private implementation
    qore_program_private* priv;

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL QoreProgram(const QoreProgram&);

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL QoreProgram& operator=(const QoreProgram&);
};

//! safely manages QoreProgram objects; note the the destructor will block until all background threads in the qore library terminate and until the current QoreProgram terminates
/** not useful in embedded code due to the fact that the destructor blocks until all background threads in the entire qore library terminate

    The destructor waits for the threads of the library without a bound, and for the foreign threads (see
    q_register_foreign_thread()) that run in the Program at most 10 seconds, as exit() waits for the threads that are
    ending; a foreign thread that is still in the Program then is not interrupted, and the Program is left as it is to
    it until the process ends (since %Qore 3.0: qore#6904)
 */
class QoreProgramHelper {
private:
   QoreProgram* pgm;
   ExceptionSink& xsink;

public:
   //! creates the QoreProgram object: DEPRECATED: use QoreProgramHelper(int64, ExceptionSink&) instead
   DLLEXPORT QoreProgramHelper(ExceptionSink& xs);

   //! creates the QoreProgram object and sets the parse options
   DLLEXPORT QoreProgramHelper(const QoreParseOptions& parse_options, ExceptionSink& xs);

   //! waits until all background threads in the Qore library have terminated and until the QoreProgram object is done executing and then dereferences the object
   /** The reference is released with QoreProgram::waitForTerminationAndDeref(), which clears the Program; the
       QoreProgram object is deleted once nothing else depends on it (see QoreProgram::deref())
    */
   DLLEXPORT ~QoreProgramHelper();

   //! returns the QoreProgram object being managed
   DLLEXPORT QoreProgram* operator->();

   //! returns the QoreProgram object being managed
   DLLEXPORT QoreProgram* operator*();
};

//! allows for the parse lock for the current program to be acquired by binary modules
/** @since %Qore 0.8.13
 */
class CurrentProgramRuntimeExternalParseContextHelper {
public:
    //! acquires the parse lock; if already acquired by another thread, then this call blocks until the lock can be acquired
    DLLEXPORT CurrentProgramRuntimeExternalParseContextHelper();

    //! releases the parse lock for the current program
    DLLEXPORT ~CurrentProgramRuntimeExternalParseContextHelper();

    //! returns true if the object is valid (lock acquired), false if not (program already deleted)
    DLLEXPORT operator bool() const;

private:
    bool valid = true;

    // not implemented
    CurrentProgramRuntimeExternalParseContextHelper(const CurrentProgramRuntimeExternalParseContextHelper&) = delete;
    void* operator new(size_t) = delete;
};

//! allows for the parse lock for the current program to be acquired by binary modules
/** @since %Qore 1.0.13
 */
class ProgramRuntimeExternalParseContextHelper {
public:
    //! acquires the parse lock; if already acquired by another thread, then this call blocks until the lock can be acquired
    DLLEXPORT ProgramRuntimeExternalParseContextHelper(QoreProgram* pgm);

    //! releases the parse lock for the current program
    DLLEXPORT ~ProgramRuntimeExternalParseContextHelper();

    //! returns true if the object is valid (lock acquired), false if not (program already deleted)
    DLLEXPORT operator bool() const;

private:
    QoreProgram* pgm;

    // not implemented
    ProgramRuntimeExternalParseContextHelper(const ProgramRuntimeExternalParseContextHelper&) = delete;
    void* operator new(size_t) = delete;
};

//! allows for external modules to set the current Program context explicitly
/** This helper switches the current Program (as returned by getProgram()), for example to look up the Program's
    data or definitions, and with it the thread's local data (its top-level local variables and closure-bound
    variables): to the thread's data in the Program if the thread is in the Program (it holds the Program's thread
    count through an entry that is still active), otherwise to none; if the Program is current already, the thread's
    data is left as it is.  It never creates the thread's data in the Program and never runs the Program's thread
    initialization code; the destructor restores the current Program and the data that the switch replaced
    (qore#6537).

    It is not an entry into the Program: it does not run the Program's thread entry handler, take its thread count,
    or switch the provenance of the code running or the caller record that sandbox resolution uses; an entry is
    still needed to run code of the Program.

    The caller must hold a reference to the Program for the lifetime of the helper.  If the Program is deleted while
    it is current through this helper and the thread is not in it, an entry into it raises an exception (while the
    thread is in the Program, its deletion waits for the thread to leave it).  The constructor takes locks of the
    Program briefly when it switches to a Program other than the current one.  Helpers can be nested to any depth;
    a helper nested more than 32 levels deep allocates memory, and its constructor can throw \c std::bad_alloc, which
    leaves the thread as it was.  Nested helpers must be destroyed in the reverse order of their construction.

    @note this helper only replaces the current Program; it does not record the Program that it replaces for sandbox
    resolution.  While it is active, the code that called the module is hidden from the sandbox: objects and call
    references created under it do not get that code's sandbox as their provenance, and sandbox checks made under it
    do not see that code.  Code that creates values for a caller that can be sandboxed in another Program must keep
    that caller visible, for example by creating the values in a call made into the other Program (as with
    QoreProgram::callFunction()) rather than under this helper (issue #6149).

    @warning Code that runs code of a Program (calls a function, method, closure or call reference of the Program, or
    runs code that can call back into it) must enter the Program with QoreExternalProgramContextHelper (or a full
    context entry), also under this helper.  The entry creates the thread's data in the Program if the thread has
    none there, and runs the Program's thread initialization code then, as a first entry from another Program does.
    A debug build of the library asserts on an entry into the current Program that the thread's data is the
    Program's, and a variable that would be created in another Program's data raises a
    \c PROGRAM-THREAD-LOCAL-ERROR exception (qore#6185)

    @since %Qore 0.8.13
 */
class QoreProgramContextHelper {
public:
    //! sets the current Program context
    DLLEXPORT QoreProgramContextHelper(QoreProgram* pgm);
    //! restores the previous Program context
    DLLEXPORT ~QoreProgramContextHelper();

private:
    QoreProgram* old_pgm;

    // not implemented
    QoreProgramContextHelper(const QoreProgramContextHelper&) = delete;
    void* operator new(size_t) = delete;
};

//! an abstract class for program-specific external data
/** This class can be used by binary modules to store custom data in a QoreProgram object

    @see
    - QoreProgram::getExternalData()
    - QoreProgram::setExternalData()
    - AbstractQoreProgramExternalDataEx for data whose callbacks report errors in an ExceptionSink; new code should
      use it

    @note a C++ exception that copy(), init() or doDeref() lets escape is converted to a %Qore exception (as a
    safety net only; they must not throw): from copy() or init(), it fails the creation of the child Program

    @since %Qore 0.8.13
 */
class AbstractQoreProgramExternalData {
public:
    //! Destroys the object
    /** The base class implementation is empty
     */
    DLLEXPORT virtual ~AbstractQoreProgramExternalData();

    //! For reference-counted classes, returns the same object with the reference count incremented
    /** This function is called for external data when a new program object is created that inherits the configuration
        of the parent.

        The call is made after the child program has been completely set up.

        @param pgm the new (child) QoreProgram object after setup

        @return the data of the child Program, or nullptr if the child does not inherit this data

        @note
        - this function is called without the lock of the parent Program (or of the child): it can take the module's
          own locks and call the %Qore API, including the API of the parent Program, while other threads of the
          parent use the module; the data stays valid during the call: QoreProgram::removeExternalData() on the
          parent waits until the copies have been made
        - it can be called in several threads at the same time for the same object, once for each child Program
          created from the parent, so it must only read this object, or synchronize its changes itself
        - before %Qore 3.0, it was called with the parent Program's lock held, which deadlocked with a thread of the
          module that took the module's lock before the Program's
    */
    virtual AbstractQoreProgramExternalData* copy(QoreProgram* pgm) const = 0;

    //! Called after copy() on the new object
    /** The base class implementation is empty

        @since %Qore 1.0
     */
    virtual void init();

    //! For non-reference counted classes, deletes the object immediately
    virtual void doDeref() = 0;
};

//! an abstract class for program-specific external data whose callbacks report errors in an ExceptionSink
/** A binary module derives its Program data from this class instead of AbstractQoreProgramExternalData directly to
    report the errors of its copy(), init() and doDeref() callbacks as %Qore exceptions; %Qore detects the class at
    run time (with \c dynamic_cast), so data derived from AbstractQoreProgramExternalData alone keeps working
    unchanged.

    - copy(QoreProgram*, ExceptionSink*): an exception raised in the sink fails the creation of the child Program
      with that exception: \c Program::constructor() raises it, and
      \c ProgramControl::createEvalProgram() returns no Program; the copies of the data of other modules that were
      already made are then released with doDeref(ExceptionSink*) (or doDeref()) without init() having been called on
      them, and no init() is called at all.  A copy returned together with an exception is released at once.  A
      return value of \c nullptr with no exception means that the child does not inherit the data, as before.
    - init(ExceptionSink*): called on each copy once all copies have been made; an exception raised in the sink fails
      the creation of the child Program in the same way, and releases all copies.
    - doDeref(ExceptionSink*): an exception raised in the sink is reported to the code that deletes the Program, as
      an exception of the deletion (ex: of \c delete or of the end of the scope of the Program object); the data of
      the other modules is still released.

    @note
    - the callbacks must raise their errors in the sink and must never let a C++ exception escape; the conversion of
      an \c AbstractException that %Qore makes for the legacy callbacks of AbstractQoreProgramExternalData is only a
      safety net for modules that have not been changed yet
    - a module must accept the release of a copy whose init() never ran (when another module's copy() or init()
      fails)
    - the legacy callbacks copy(QoreProgram*), init() and doDeref() are \c final here and call the new ones with a
      local ExceptionSink, whose exceptions are reported as unhandled exceptions; code that still calls them (ex: a
      module releasing the data that it removed with QoreProgram::removeExternalData() with doDeref()) should call
      the new ones instead
    - a class that overrides only the new copy() or doDeref() hides the legacy overloads for calls made through its
      own type; add <tt>using AbstractQoreProgramExternalDataEx::copy;</tt> (and \c doDeref) to the class to call
      them through it

    @code{.cpp}
class MyModProgramData : public AbstractQoreProgramExternalDataEx {
public:
    AbstractQoreProgramExternalData* copy(QoreProgram* child, ExceptionSink* xsink) const override {
        if (!mymod_can_copy()) {
            xsink->raiseException("MYMOD-ERROR", "cannot copy the data of the module to the child Program");
            return nullptr;
        }
        return new MyModProgramData(child);
    }

    void doDeref(ExceptionSink* xsink) override {
        if (mymod_release(xsink)) {
            // the error is in xsink; the data is deleted anyway
        }
        delete this;
    }
};
    @endcode

    @see @ref module_program_external_data

    @since %Qore 3.0
*/
class AbstractQoreProgramExternalDataEx : public AbstractQoreProgramExternalData {
public:
    //! Destroys the object
    /** The base class implementation is empty
     */
    DLLEXPORT virtual ~AbstractQoreProgramExternalDataEx();

    //! Returns the data of a new child Program, or raises an exception in \a xsink to fail the child's creation
    /** Called on the data of the parent when a child Program that inherits it is created, after the child Program
        has been completely set up; the same conditions apply as for AbstractQoreProgramExternalData::copy()

        @param pgm the new (child) QoreProgram object after setup
        @param xsink for errors: an exception raised here fails the creation of the child Program with the exception

        @return the data of the child Program, or nullptr if the child does not inherit this data; a value returned
        with an exception in \a xsink is released with doDeref(ExceptionSink*)

        @note must not let a C++ exception escape
    */
    virtual AbstractQoreProgramExternalData* copy(QoreProgram* pgm, ExceptionSink* xsink) const = 0;

    //! Called on each copy made by copy(QoreProgram*, ExceptionSink*) once the copies of all data have been made
    /** The base class implementation is empty

        @param xsink for errors: an exception raised here fails the creation of the child Program with the
        exception, and all copies of the child are released

        @note must not let a C++ exception escape
     */
    DLLEXPORT virtual void init(ExceptionSink* xsink);

    //! Releases the data; for non-reference counted classes, deletes the object immediately
    /** Called when the Program that holds the data is deleted, and when the creation of a child Program fails for a
        copy made for it (whose init() then possibly never ran)

        @param xsink for errors: an exception raised here is reported to the code that deletes the Program

        @note must not let a C++ exception escape
     */
    virtual void doDeref(ExceptionSink* xsink) = 0;

    //! Calls copy(QoreProgram*, ExceptionSink*) with a local ExceptionSink
    /** An exception is reported as an unhandled exception; a copy made together with it is released, and \c nullptr
        returned
     */
    DLLEXPORT AbstractQoreProgramExternalData* copy(QoreProgram* pgm) const final;

    //! Calls init(ExceptionSink*) with a local ExceptionSink, whose exception is reported as an unhandled exception
    DLLEXPORT void init() final;

    //! Calls doDeref(ExceptionSink*) with a local ExceptionSink, whose exception is reported as an unhandled exception
    DLLEXPORT void doDeref() final;
};

//! the Qore library provides AbstractQoreProgramExternalDataEx, whose callbacks report errors in an ExceptionSink
/** @since %Qore 3.0
*/
#define _QORE_HAS_PROGRAM_EXTERNAL_DATA_EX 1

typedef std::list<AbstractStatement*> AbstractStatementList_t;
typedef std::list<int> TidList_t;

//! Class implementing breakpoint for debugging
/** Breakpoint is assigned to one or more statements. When such a statement is executed then
 *  breakpoint is probed using @ref checkBreak and program is potentially interrupted and
 *  callback @ref QoreDebugProgram is triggered. The instance must be assigned to a @ref QoreProgram
 */
class QoreBreakpoint : public AbstractPrivateData {
    friend class qore_breakpoint_ops;
private:
    //! the Program of the breakpoint, which references the breakpoint; written with the Program's breakpoint lock
    std::atomic<qore_program_private*> pgm;
    AbstractStatementList_t statementList;
    typedef std::map<int/*tid*/, int/*count*/> TidMap_t;
    TidMap_t tidMap;
    //! protects the list of all breakpoints; a breakpoint leaves it as its reference count reaches zero
    DLLLOCAL static QoreRWLock& lck_breakpoint; // to protect breakpoint manipulation
    //! all breakpoints, for resolveBreakpointId(); the list holds no references
    DLLLOCAL static bkp_list_t& breakpointList;
    static unsigned breakpointIdCounter;   // to generate breakpointId
    unsigned breakpointId;

    //! returns the Program of the breakpoint
    DLLLOCAL qore_program_private* getPgm() const {
        return pgm.load(std::memory_order_acquire);
    }

    friend class qore_program_private;
    friend class AbstractStatement;

protected:
    DLLLOCAL virtual ~QoreBreakpoint();
    //! check if program flow should be interrupted
    DLLLOCAL virtual bool checkBreak() const;

public:
    //! dereferences the breakpoint; it leaves the list of all breakpoints and is deleted with its last reference
    DLLEXPORT virtual void deref(ExceptionSink* xsink);

    //! dereferences the breakpoint; it leaves the list of all breakpoints and is deleted with its last reference
    DLLEXPORT virtual void deref();

    bool enabled;
    /** Defines policy how thread list is evaluated. In the case of ACCEPT policy are considered all TIDs in list.
        In case of REJECT policy are considered all TIDs not in the list.
    */
    BreakpointPolicy policy;

    DLLEXPORT QoreBreakpoint();

    //! creates a new breakpoint with the enabled state, policy and thread IDs of the given one
    /** The new breakpoint has its own ID and is not assigned to a Program or to statements

        @since %Qore 3.0 the copy has its own ID and is not assigned; it had the ID and the Program of the original,
        but was not assigned to the Program
    */
    DLLEXPORT QoreBreakpoint(const QoreBreakpoint& other);

    /** Copy all props but object reference
    */
    DLLEXPORT QoreBreakpoint& operator=(const QoreBreakpoint& other);
    /** Assign @ref QoreProgram to breakpoint.

        @param new_pgm QoreProgram to be assigned, when NULL then unassigns Program and deletes all statement references
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void assignProgram(QoreProgram *new_pgm, ExceptionSink* xsink);
    //! returns the Program of the breakpoint, or nullptr if it is not assigned, without a reference
    DLLEXPORT QoreProgram* getProgram() const;

        /** Assign breakpoint to a statement.
    */
    DLLEXPORT void assignStatement(AbstractStatement* statement, ExceptionSink* xsink);
    /** Unassign breakpoint from statement
    */
    DLLEXPORT void unassignStatement(AbstractStatement* statement, ExceptionSink* xsink);
    /** Get list of statements
    */
    DLLEXPORT void getStatements(AbstractStatementList_t &statList, ExceptionSink* xsink);
    /** Get list of statement ids
    */
    DLLEXPORT QoreListNode* getStatementIds(ExceptionSink* xsink);
    /** Resolve statement from statement id
    */
    DLLEXPORT AbstractStatement* resolveStatementId(unsigned long statementId, ExceptionSink* xsink) const;
    /** Get list of the thread IDs
    */
    DLLEXPORT void getThreadIds(TidList_t &tidList, ExceptionSink* xsink);
    /** Set list of the thread IDs
    */
    DLLEXPORT void setThreadIds(TidList_t tidList, ExceptionSink* xsink);
    /** Add thread ID to the list
    */
    DLLEXPORT void addThreadId(int tid, ExceptionSink* xsink);
    /** Remove thread ID from the list
    */
    DLLEXPORT void removeThreadId(int tid, ExceptionSink* xsink);
    /** Check if thread is ID in list
    */
    DLLEXPORT bool isThreadId(int tid, ExceptionSink* xsink);
    /** Clear list of the thread IDs
    */
    DLLEXPORT void clearThreadIds(ExceptionSink* xsink);

    //! get the breakpoint id
    /**
        @return the breakpoint id which is unique number
    */
    DLLEXPORT unsigned getBreakpointId() const;

    //! get the breakpoint from breakpoint id
    /**
        @param breakpointId provided by @ref getBreakpointId

        @return the original breakpoint or null if object cannot be resolved; no reference is taken: the breakpoint
        can be used only while the caller holds a reference to it
    */
    DLLEXPORT static QoreBreakpoint* resolveBreakpointId(unsigned breakpointId);

    
    //! does nothing; Breakpoint objects are not cached
    /** @deprecated since %Qore 3.0: see getQoreObject()
    */
    DLLEXPORT void setQoreObject(QoreObject* n_qo);

    //! returns a new Breakpoint object for this breakpoint, which holds its own reference to it
    /** The caller must hold a reference to the breakpoint.

        @since %Qore 3.0 a new object is returned for each call; a cached object could be returned while it was being
        destroyed
    */
    DLLEXPORT QoreObject* getQoreObject();
};

//! allows a program to be used and guarantees that it will stay valid until the destructor is run if successfully acquired in the constructor
/** This is a runtime entry into the Program: it switches the current Program and the thread's local data of the
    Program, records the calling Program for sandbox resolution, keeps the Program from being torn down while the
    thread is in it (it takes the Program's thread count unless the thread already keeps the Program from being torn
    down), and runs the Program's thread entry handler and thread initialization code as needed.  Code that runs code
    of another Program must enter it with this helper (or a full context entry); QoreProgramContextHelper is not an
    entry (qore#6185).

    An entry made for code that may not read external information (see Qore::PO_NO_EXTERNAL_INFO) into another
    Program (one without Qore::PO_NO_EXTERNAL_INFO, or one with it and without a temporary directory of its own) is
    recorded as a lent Program call, as a call of a method of the Program's Program object that runs its code is:
    while the entry lasts, the code of the Program answers the questions of external information as the code that
    entered it would.  The record is decided in the context of the code that makes the entry, before the entry; if the
    record cannot be made (no memory could be allocated), the process ends, so no entry is made without it
    (qore#8670).

    @since %Qore 0.9
*/
class QoreExternalProgramContextHelper {
public:
    //! try to attach to the given program, if not possible, then a Qore-language exception is thrown
    DLLEXPORT QoreExternalProgramContextHelper(ExceptionSink* xsink, QoreProgram* pgm);

    //! destroys the object and releases the program to be destroyed if it was successfully acquired in the constructor
    DLLEXPORT ~QoreExternalProgramContextHelper();

private:
    class QoreExternalProgramContextPriv* priv;
};

//! the Qore library provides QoreExternalProgramHold
#define _QORE_HAS_EXTERNAL_PROGRAM_HOLD 1

//! holds a Program against its deletion without entering it, until the destructor runs
/** A Program frees its namespaces, classes, functions, constants and global variables when it is deleted, also while
    an object of a module still refers to them: a reference to the Program (QoreProgram::ref()) keeps only the
    Program object itself.  Native code that reads such data of a Program must therefore keep the Program from being
    deleted while it reads it.  QoreExternalProgramContextHelper does so by entering the Program, which also makes it
    the thread's current Program; this helper does so without entering it, for checks that must still be made in the
    context of the calling code (for example its restrictions, see Qore::PO_NO_EXTERNAL_INFO), before the code enters
    the Program with QoreExternalProgramContextHelper.

    While the hold lasts, the thread is counted in the Program, so that a deletion of the Program by another thread
    waits for the hold to be released; the thread's current Program, its call context, runtime parse options and
    sandbox are unchanged.  A thread that runs in the Program already, or that is deleting it, needs no hold, and none
    is taken.  The hold can be taken while the thread is in the Program, and QoreExternalProgramContextHelper can be
    used while the hold lasts.

    If the Program cannot be held, an exception is raised in \a xsink and nothing is held:
    - \c PROGRAM-ERROR: the Program's deletion has started (or it has been deleted), it is the Program of a module
      and the modules are being deleted at the end of the process, or the thread could not be counted in it (no
      memory could be allocated, or its teardown by another thread has started)

    The helper does not report whether it holds the Program: as with QoreExternalProgramContextHelper, the caller
    checks \a xsink, which must therefore hold no exception when the helper is created.  If the helper's own state
    cannot be allocated, std::bad_alloc is thrown by the constructor.

    A thread that is deleting the Program (whose destructors run) is not refused and takes no hold: the Program's data
    is then being destroyed by the thread itself, and code that runs in its destructors must not rely on the
    declarations that they read still existing.

    The hold must be taken by a %Qore thread (see is_valid_qore_thread()), as for QoreExternalProgramContextHelper: it
    counts the thread in the Program, and an exception raised in \a xsink reads the thread's %Qore data, which a thread
    that is not a %Qore thread does not have.

    If the thread deletes the Program while it holds it, the deletion is completed when the hold is released; the
    exceptions raised then (by the destructors of the Program's objects) are raised in \a xsink, which must therefore
    outlive the hold.

    @par Example:
    @code{.cpp}
// the checks that read the variable's declaration run in the calling code's context
QoreExternalProgramHold hold(xsink, pgm);
if (*xsink) {
    return QoreValue();
}
if (check_access(var, xsink)) {
    return QoreValue();
}
QoreExternalProgramContextHelper tch(xsink, pgm);
if (*xsink) {
    return QoreValue();
}
return var->getReferencedValue();
    @endcode

    @since %Qore 3.0 (qore#8856)
*/
class QoreExternalProgramHold {
public:
    //! holds the given Program; if it cannot be held, an exception is raised in \a xsink
    /** @param xsink the exception sink for the exception raised if the Program cannot be held, and for the
        exceptions of a deletion of the Program by the current thread that is completed when the hold is released;
        must not be null, must hold no exception and must outlive the hold
        @param pgm the Program to hold; the caller must keep the QoreProgram object allocated while the helper exists,
        with a strong reference (QoreProgram::ref()) or a weak one (QoreProgram::depRef(), as reflection objects keep
        the Program of their declarations); if null, \c PROGRAM-ERROR is raised

        @pre the current thread is a %Qore thread (is_valid_qore_thread())
    */
    DLLEXPORT QoreExternalProgramHold(ExceptionSink* xsink, QoreProgram* pgm);

    //! releases the Program if it was held
    DLLEXPORT ~QoreExternalProgramHold();

private:
    class QoreExternalProgramHoldPriv* priv;

    QoreExternalProgramHold(const QoreExternalProgramHold&) = delete;
    QoreExternalProgramHold& operator=(const QoreExternalProgramHold&) = delete;
};

//! the Qore library provides qore_program_thread_entry_pending()
#define _QORE_HAS_PROGRAM_THREAD_ENTRY_PENDING 1

//! returns true if a call into the given Program must enter it although it is the thread's current Program
/** A module that calls code of a Program from C++ enters the Program with QoreExternalProgramContextHelper.  When the
    Program is the thread's current one, the entry can be skipped, but only if the thread has also entered the
    Program: the current Program is also set without an entry while a Program is parsed, or while its metadata is
    looked up, and by a module's own QoreProgramContextHelper, and a call made then must enter it, so that the
    Program's thread entry handler runs (see Qore::Program::setThreadEntryHandler()) and the thread's local data in
    the Program is set up.  A thread that is not a Qore thread must be registered before it calls into a Program
    (getProgram(), used in the example, requires it); without Qore thread data it has entered no Program.

    @param pgm the Program to call into

    @return true if \a pgm has thread entry handlers and is not the Program that the thread has entered; false if
    \a pgm is null

    @par Example
    @code{.cpp}
// skip the entry only for a call within the Program that the thread has entered
QoreProgram* pgm = obj->getProgram();
std::unique_ptr<QoreExternalProgramContextHelper> pch;
if (pgm != getProgram() || qore_program_thread_entry_pending(pgm)) {
    pch.reset(new QoreExternalProgramContextHelper(xsink, pgm));
    if (*xsink) {
        return QoreValue();
    }
}
    @endcode

    @since %Qore 3.0
*/
DLLEXPORT bool qore_program_thread_entry_pending(const QoreProgram* pgm);

//! allows the program call context to be set by external modules
/** @since %Qore 0.9.4
*/
class QoreExternalProgramCallContextHelper {
public:
    //! sets the call context to the given program
    DLLEXPORT QoreExternalProgramCallContextHelper(QoreProgram* pgm);

    //! resets the call context to the original state
    DLLEXPORT ~QoreExternalProgramCallContextHelper();

private:
    class QoreExternalProgramCallContextHelperPriv* priv;
};

//! Allows binary code to set the current object and class context
class QoreObjectContextHelper {
public:
    DLLEXPORT QoreObjectContextHelper(QoreObject* obj, QoreClass* cls);
    DLLEXPORT ~QoreObjectContextHelper();

private:
    class qore_object_context_helper* priv;

    DLLLOCAL QoreObjectContextHelper(const QoreObjectContextHelper&) = delete;
    DLLLOCAL QoreObjectContextHelper& operator=(const QoreObjectContextHelper&) = delete;
    DLLLOCAL void* operator new(size_t) = delete;
};

#endif  // _QORE_QOREPROGRAM_H
