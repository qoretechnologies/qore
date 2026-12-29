/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAOT.h

    Public C API for embedding AOT-compiled Qore modules (`.qoa`
    archives and stand-alone `.qo` objects produced by `qcc`) into a
    C or C++ host application.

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

#ifndef _QORE_QOREAOT_PUBLIC_H
#define _QORE_QOREAOT_PUBLIC_H

/** @file QoreAOT.h
    Public C ABI for integrating AOT-compiled Qore modules into a
    C or C++ host.  Together with <tt>qcc -a</tt>, this gives a host
    a minimal recipe:

        // 1. Initialize libqore once at startup.
        qore_init(QL_GPL, "UTF-8", true);

        // 2. Create a fresh QoreProgram.
        QoreProgram* pgm = qore_create_program(
            PO_NEW_STYLE | PO_STRICT_ARGS);

        // 3. Register every <tt>.qoa</tt> linked into the host.
        qore_qoa_register_all(pgm);

        // 4. Drive Qore functions by name (optional).
        qore_run_callable(pgm, "start_main_loop", NULL);

        // 5. Tear down.
        qore_destroy_program(pgm);
        qore_cleanup();

    The C ABI keeps the host independent of the C++ layout of <tt>QoreProgram</tt>.
    Compiled modules require an AOT runtime identity that matches the host's libqore.
    Hosts can also use the C++ <tt>QoreProgram</tt> API described in
    @ref embedding_page "Embedding Qore Code".

    AOT artifact registration.
*/

#include <stdint.h>

#include <qore/common.h>

#ifdef __cplusplus
class QoreProgram;
class QoreListNode;
#else
typedef struct QoreProgram QoreProgram;
typedef struct QoreListNode QoreListNode;
#endif

#ifdef __cplusplus
extern "C" {
#endif

//! Create a fresh QoreProgram with the given parse options.
/** Thin C wrapper around <tt>new QoreProgram(parse_options)</tt>.  The
    returned handle is opaque — hosts should treat it as a <tt>void*</tt>
    passed back to <tt>qore_destroy_program</tt> / <tt>qore_run_callable</tt> /
    <tt>qore_qoa_register_all</tt>.

    @param parse_options bit-OR of <tt>PO_*</tt> parse option flags (low
            64 bits).  Typical: <tt>PO_NEW_STYLE | PO_STRICT_ARGS</tt> for a
            modern-Qore program.  Use 0 for the defaults.
    @return a new QoreProgram, or NULL if libqore has not been
            initialized (i.e. <tt>qore_init</tt> was never called) or if the
            options have %modern with a compatibility option that it does not
            allow (an artifact compiled before %Qore 3.0's rule; it must be
            rebuilt), with the reason in <tt>qore_last_error()</tt>.  The
            caller owns the returned pointer and must call
            <tt>qore_destroy_program</tt> exactly once.
 */
DLLEXPORT QoreProgram* qore_create_program(int64_t parse_options);

//! Create a fresh QoreProgram with the full 128-bit parse options
/** Like @ref qore_create_program(), but also takes the high 64 bits, which hold the extended parse options that
    <tt>qore_create_program()</tt> cannot express.  <tt>qcc</tt> link mode uses it to create the Program with the parse options its
    <tt>.qo</tt> inputs were compiled with.

    @param parse_options_lo the low 64 bits of the parse options (the <tt>PO_*</tt> flags)
    @param parse_options_hi the high 64 bits of the parse options (the extended options)
    @return a new QoreProgram, or NULL if libqore has not been initialized or if the options have %modern with a
            compatibility option that it does not allow (see @ref qore_create_program()), with the reason in
            <tt>qore_last_error()</tt>; the caller owns the returned pointer and must call
            <tt>qore_destroy_program</tt> exactly once

    @since %Qore 3.0
 */
DLLEXPORT QoreProgram* qore_create_program_ext(int64_t parse_options_lo, int64_t parse_options_hi);

//! Destroy a QoreProgram created by <tt>qore_create_program</tt>.
/** Blocks until all threads running in the program have terminated
    and then frees the program.  Safe to pass NULL (no-op).  Any
    exception raised during teardown is reported to stderr; there is
    no return value to surface it since a host that has torn down
    its program has nowhere useful to route an error.

    @param pgm a QoreProgram handle, or NULL.
*/
DLLEXPORT void qore_destroy_program(QoreProgram* pgm);

//! Forward declaration for the AOT function descriptor carried by a
//! <tt>.qo</tt>-produced glue object.  Full layout lives in
//! <tt>qore/intern/QoreAOT.h</tt>; public hosts only need it as an opaque
//! pointer type passed straight through to <tt>qore_aot_script_register</tt>.
struct QoreAOTFunc;

//! Register a script-context <tt>.qo</tt>'s contents into a QoreProgram.
/** Called by the glue object that <tt>qcc -o OUTPUT</tt> emits for a
    script-style application.  Deserializes the
    given metadata blob into the target program's namespace tree
    (classes, typedefs, hashdecls, enums, constants, globals,
    functions, methods — public AND non-public), then wires
    pre-compiled function pointers via the supplied descriptor array.

    Unlike <tt>qore_qoa_register_all</tt> (module archive), this is
    NOT a module registration: no entry is added to the module map,
    no shadow program is created, no <tt>&#37;requires</tt> bookkeeping runs.
    The contents land directly on @p tpgm as if they had been parsed
    from source.

    The <tt>&#37;module-cmd</tt> directives recorded in @p metadata are
    replayed in @p tpgm as its own directives, as when they are parsed in
    it from source: the replay is not subject to the check that refuses a
    module command from sandboxed code to another Program
    (@ref Qore::Program::issueModuleCmd() "Program::issueModuleCmd()").  A
    host must therefore not call this function (or
    qore_aot_script_end_batch()) on behalf of sandboxed code, nor with a
    @p metadata blob or a @p tpgm that sandboxed code chose.

    It loads code into @p tpgm as a parse does, but makes none of the checks of a parse: a host calls it (and
    qore_aot_script_end_batch()) before any thread runs code in @p tpgm, as a compiled script registers its code into
    its own Program before it runs; it must not be called while other threads run code in @p tpgm or parse code in
    it.

    Hosts calling this from a custom <tt>main()</tt> typically:
    @code{.cpp}
    QoreProgram* pgm = qore_create_program(PO_NEW_STYLE | PO_STRICT_ARGS);
    extern const QoreAOTFunc my_script_funcs[];
    extern const int my_script_num_funcs;
    extern const unsigned char my_script_metadata[];
    extern const int my_script_metadata_len;
    qore_aot_script_register(pgm, my_script_metadata,
        my_script_metadata_len, "my_script", my_script_funcs,
        my_script_num_funcs);
    @endcode

    An object compiled by a qcc whose libqore has another AOT runtime identity than the libqore that runs it (as
    its image records) is refused before anything of it is registered: the error
    <tt>AOT-RUNTIME-MISMATCH</tt>, naming both identities, is printed to stderr, the function returns 14, and an active
    batch on @p tpgm then fails in <tt>qore_aot_script_end_batch()</tt> before anything of the batch runs.  The
    per-object register functions that \c qcc emits return nothing, so a host that registers objects without a batch
    sees a refusal only on stderr (the refused object registers nothing); register them in a batch to have it fail.

    @param tpgm the target program (created e.g. via qore_create_program)
    @param metadata serialized <tt>QoreAOTBinary</tt> blob; blobs embedded in the same binary image as @p functions
        must remain immutable and that image must stay mapped while the registered code is in use. Other
        buffers are copied as needed and may be released after registration (after end_batch in batch mode).
    @param metadata_len byte length of @p metadata
    @param label label for diagnostic messages (source path or name)
    @param functions array of pre-compiled function descriptors
    @param num_functions entries in @p functions
    @return 0 on success; non-zero on deserialization / registration
            failure.  Error details are printed to stderr.
*/
DLLEXPORT int qore_aot_script_register(QoreProgram* tpgm,
        const unsigned char* metadata, int metadata_len,
        const char* label,
        const struct QoreAOTFunc* functions, int num_functions);

//! Begin a batch of deferred script registrations on @p tpgm for
//! order-independent artifact registration.
/**
    Between <tt>qore_aot_script_begin_batch(pgm)</tt> and
    <tt>qore_aot_script_end_batch(pgm)</tt>, every call to
    <tt>qore_aot_script_register(pgm, …)</tt> only stashes the blob and its
    function table. No metadata is deserialized yet, and no
    function-pointer registration or init-expression execution runs.

    <tt>qore_aot_script_end_batch(pgm)</tt> flushes the batch: replays all
    serialized <tt>&#37;module-cmd</tt> directives first, deserializes every
    blob's declaration shells, runs one cross-blob resolution pass
    (so inheritance between classes from different blobs resolves
    regardless of register call order), then registers pre-compiled
    function pointers and runs init expressions for every accumulated
    blob.

    Use when the host wants <b>order-independent registration</b> of
    a set of <tt>.qo</tt>s — e.g. when several <tt>.qo</tt>s may inherit from or
    reference types in their siblings, and the host would rather
    not maintain a topological call order.

    Without begin/end_batch, each <tt>qore_aot_script_register</tt> call
    is self-contained: phase 1 + phase 2 + registration + init run
    immediately.  That mode works but requires the host to call
    register fns in dependency order (matching Qore's module load
    order).

    Multiple begin calls without an intervening end replace the
    prior batch (with a warning) — a host error but non-fatal.
    A program destroyed mid-batch cleans up via the normal
    AbstractQoreProgramExternalData teardown.

    @param tpgm the target QoreProgram (must not be null).
 */
DLLEXPORT void qore_aot_script_begin_batch(QoreProgram* tpgm);

//! Flush a batch of deferred script registrations.
//! See <tt>qore_aot_script_begin_batch</tt> for the semantics.
//!
//! @return 0 on success (including the no-batch-active case),
//!         non-zero if resolution or registration fails.  Errors
//!         are printed to stderr.
DLLEXPORT int qore_aot_script_end_batch(QoreProgram* tpgm);

//! The generated function of a script object that registers its code in a program.
typedef void (*qore_aot_script_register_t)(QoreProgram* pgm);

//! Runs an executable linked from script objects, from the command line to the exit status.
/** The <tt>main()</tt> that <tt>qcc</tt> generates for an executable built from several sources or linked from
    <tt>.qo</tt> objects calls this function and nothing else.  It treats the process as an executable compiled from
    a single script is treated: it reads the options of the executable, gives the remaining arguments to the program
    in \c ARGV, initializes the library, registers the objects as one batch, runs the program, and cleans the library
    up.  It must not be called in a process that has already initialized the library.

    @param argc the number of command-line arguments
    @param argv the command-line arguments
    @param parse_options_lo the low 64 bits of the parse options of the program
    @param parse_options_hi the high 64 bits of the parse options of the program
    @param register_fns the registration functions of the objects, in link order
    @param num_register_fns the number of registration functions
    @param label the path of the source that starts the program, for <tt>get_script_name()</tt> and the related
            functions; may be NULL
    @param exec_class the class to create to run the program (<tt>%exec-class</tt>), or NULL to call @p entry
    @param entry the function to call without arguments if @p exec_class is NULL

    @return the exit status of the process: 0 on success (the value returned by the entry function is ignored), 2 if
            the program could not be loaded, 3 if it ended with an unhandled exception; as for a script run with
            <tt>qore</tt>, <tt>exit()</tt> and <tt>set_return_value()</tt> give other values

    @since %Qore 3.0
*/
DLLEXPORT int qore_aot_run_script_objects(int argc, char** argv, int64_t parse_options_lo, int64_t parse_options_hi,
        const qore_aot_script_register_t* register_fns, int num_register_fns, const char* label,
        const char* exec_class, const char* entry);

//! Call a Qore function by name.
/** Looks up @a fn_name at the program's top-level namespace and
    invokes it with @a args (which may be NULL for a zero-arg call).
    The function's return value is discarded.  Any exception raised
    during execution is reported to stderr via the standard
    @ref ExceptionSink::handleExceptions "ExceptionSink::handleExceptions()" path.

    This is the minimum useful callable to drive a loaded
    <tt>.qoa</tt>-backed program — sufficient for the typical host pattern
    of "register modules, call one entry function, let Qore take
    over."  Hosts that need richer interop (return values, structured
    errors, multiple calls from the same thread) should use the C++
    <tt>QoreProgram</tt> API directly.

    @param pgm a non-NULL QoreProgram created by <tt>qore_create_program</tt>.
    @param fn_name the fully-qualified function name as it appears in
            the Qore source (e.g., <tt>"start_main_loop"</tt> or
            <tt>"My::Namespace::init"</tt>).
    @param args zero-arg invocation if NULL, else a QoreListNode
            whose elements become positional arguments.  Ownership
            is not transferred.
    @return 0 on success; non-zero if the function raised an
            exception, was not found, or the program handle is
            invalid.  Exception details go to stderr.
*/
DLLEXPORT int qore_run_callable(QoreProgram* pgm, const char* fn_name,
        const QoreListNode* args);

//! Parse a Qore source file into a program.
/** Thin C wrapper around @ref QoreProgram::parse "QoreProgram::parse(FILE*, label, xsink)".
    The file is read and parsed but not committed — call
    <tt>qore_parse_commit</tt> when the final source has been staged.
    Multiple <tt>qore_parse_source_*</tt> calls may be chained before a
    single <tt>qore_parse_commit</tt>.
    @param pgm a non-NULL QoreProgram.
    @param path filesystem path to a Qore source file.
    @param label diagnostic label for error messages; if NULL the
            path is used.
    @return 0 on success; non-zero on parse error (consult
            <tt>qore_last_error</tt> for details).
 */
DLLEXPORT int qore_parse_source_file(QoreProgram* pgm, const char* path,
        const char* label);

//! Parse a Qore source buffer into a program.
/** Thin C wrapper around @ref QoreProgram::parse "QoreProgram::parse(source, label, xsink)".
    Use when the host already has source in memory (embedded scripts,
    REPL input, etc.).  Same staging semantics as
    <tt>qore_parse_source_file</tt>: multiple parses can be chained before
    <tt>qore_parse_commit</tt>.
    @param pgm a non-NULL QoreProgram.
    @param source pointer to a NUL-terminated Qore source string.
    @param label diagnostic label for error messages; if NULL a
            generic label is used.
    @return 0 on success; non-zero on parse error.
 */
DLLEXPORT int qore_parse_source_string(QoreProgram* pgm,
        const char* source, const char* label);

//! Commit all staged parses into the program.
/** Resolves and validates every namespace, class, and function
    staged by prior <tt>qore_parse_source_*</tt> calls, making them
    runnable.  Must be called before <tt>qore_run_callable</tt> can
    dispatch to newly-parsed functions.
    @param pgm a non-NULL QoreProgram.
    @return 0 on success; non-zero on parse-commit error.
 */
DLLEXPORT int qore_parse_commit(QoreProgram* pgm);

//! Retrieve the last parse / runtime error message for a program.
/** Captures the exception text produced by the most recent
    <tt>qore_parse_source_*</tt> / <tt>qore_parse_commit</tt> / <tt>qore_run_callable</tt>
    call on @p pgm from the caller's thread.  Valid until the next
    call that produces an error, the program is destroyed, or the
    thread exits.  Returns NULL if no error has been recorded.

    The returned C string is owned by libqore; callers must NOT
    free it and must NOT hold it across another libqore call on
    the same thread.
    @param pgm a non-NULL QoreProgram.
    @return a C string describing the last error, or NULL if none.
 */
DLLEXPORT const char* qore_last_error(QoreProgram* pgm);

#ifdef __cplusplus
}
#endif

#endif  // _QORE_QOREAOT_PUBLIC_H
