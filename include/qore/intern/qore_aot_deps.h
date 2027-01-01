/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_aot_deps.h

    AOT incremental build dependency tracking.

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
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
    IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORE_AOT_DEPS_H
#define _QORE_INTERN_QORE_AOT_DEPS_H

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QoreParseOptions;

class QoreProgramLocation;
class QoreProgram;
class QoreClass;
class QoreNamespace;
class QoreTypeInfo;
class TypedHashDecl;
class QoreMethod;
class ExceptionSink;

enum class QoreAOTSourceSymbolKind : unsigned char {
    Class,
    HashDecl,
    Function,
    Global,
    Typedef,
};

using QoreAOTSourceSymbolMap = std::unordered_map<std::string, std::unordered_set<std::string>>;
using QoreAOTSourceDependencyMap = std::unordered_map<std::string, std::unordered_set<std::string>>;

struct QoreAOTBodyContractDependency {
    std::string qore_path;
    std::string provider_source_file;
    std::string body_contract_hash;
};

using QoreAOTBodyContractDependencyMap =
    std::unordered_map<std::string, QoreAOTBodyContractDependency>;

struct QoreAOTSourceSymbolManifest {
    QoreAOTSourceSymbolMap classes;
    QoreAOTSourceSymbolMap hashdecls;
    QoreAOTSourceSymbolMap functions;
    QoreAOTSourceSymbolMap globals;
    QoreAOTSourceSymbolMap typedefs;

    bool empty() const {
        return classes.empty() && hashdecls.empty() && functions.empty() && globals.empty() && typedefs.empty();
    }
};

//! AOT incremental-dependency sink for the single-file compiler.
/** During a `qcc -c -L <dir>` compile, references to declarations that the
    compiler folds or resolves by name (compile-time constants, enum members,
    …) leave NO trace in the emitted `.qo` — a folded `Sibling::CONST` becomes a
    literal, with no symbol, string, or metadata path to recover the dependency
    from after the fact.  To emit a correct build dependency file we must record
    those references AT RESOLUTION TIME, before folding erases them.

    The mechanism is a thread-local sink: when active (set around the target
    parse+commit in QoreAOT::compileScriptFile), declaration-value resolution
    paths report the source file of each referenced declaration into it.  When
    inactive (the default for every normal program), the hook is a single null
    pointer check — no overhead. */

//! Set (or clear, with nullptr) the active dependency sink for the current
//! thread.  The caller owns the set and must clear the sink before it is
//! destroyed (use an RAII guard).
DLLLOCAL void qore_aot_set_dep_sink(std::unordered_set<std::string>* sink);

//! Set (or clear) the active per-consumer dependency map for batch compilation.
DLLLOCAL void qore_aot_set_dep_map(QoreAOTSourceDependencyMap* dependencies);

//! Set (or clear) the active body-contract import sink for the current thread.
DLLLOCAL void qore_aot_set_body_contract_dep_sink(
        QoreAOTBodyContractDependencyMap* dependencies);

//! Return the active body-contract import sink, or nullptr when inactive.
DLLLOCAL const QoreAOTBodyContractDependencyMap*
    qore_aot_get_body_contract_dep_sink();

//! Marks this process as the AOT compiler; call before qore_init()
/** Code parsed in the compiler runs in other processes.  Where a builtin constant's value depends on the state of
    the running library, a Program created afterwards gives the constant's parse define the value registered for
    code compiled ahead of time rather than the compiler's own value; see ConstantEntry::getParseDefineValue().
*/
DLLEXPORT void qore_aot_set_compiler_process();

//! Reports the exceptions in \a sink, the parse errors (or warnings if \a warnings) of code that the compiler
//! compiles, as diagnostics in the form that QORE_DIAG_FORMAT / QORE_CODE_FRAMES select (by default one line each on
//! stderr), and clears it (issue #6555)
DLLEXPORT void qore_aot_report_parse_diagnostics(ExceptionSink& sink, bool warnings);

//! makes the Program collect its parse diagnostics and keep those of all of its parse actions together, for the
//! reports of the AOT compiler in the forms of QORE_DIAG_FORMAT and QORE_CODE_FRAMES (issue #6555)
DLLEXPORT void qore_set_program_parse_diagnostics_accumulated(QoreProgram& pgm);

//! calls qore_set_program_parse_diagnostics_accumulated() for a Program that the AOT compiler creates to compile
//! code, if its diagnostics are reported in the form of QORE_DIAG_FORMAT or QORE_CODE_FRAMES (issue #6555)
DLLEXPORT void qore_aot_prepare_compile_program(QoreProgram& pgm);

//! Loads the modules given with qcc -l into the Program that compiles the code, before its code is parsed; the
//! parse errors and warnings of a module are reported as diagnostics (issues #6584, #6585)
/** @return true if all were loaded, false with \a error set if not
*/
DLLEXPORT bool qore_aot_load_required_modules(QoreProgram* pgm, const std::vector<std::string>& require_modules,
    std::string& error);

//! Prints the parse diagnostics of the compiled code collected in JSON form (QORE_DIAG_FORMAT=json) as one JSON
//! array to \a out (stdout if nullptr); nothing in the other forms or if they have been printed already (issue #6555)
DLLEXPORT void qore_aot_flush_parse_diagnostics(FILE* out = nullptr);

//! Returns true if qore_aot_set_compiler_process() was called in this process
DLLLOCAL bool qore_aot_is_compiler_process();

//! Set (or clear) the active sibling-source parse flag for the current thread.
//! Returns the previous value so callers can restore it.
DLLLOCAL bool qore_aot_set_source_parse_active(bool active);

//! Returns true while a single-file AOT compile is parsing/committing source
//! with sibling `.qo` metadata preloaded.
DLLEXPORT bool qore_aot_source_parse_active();

enum class QoreAOTClassUse { Construct, StaticMember };

//! On a failed lookup, raise the pending exception for this class or member path during AOT source parsing.
/** Returns true if an exception is already set or was raised here. Otherwise the caller reports its usual error.
*/
DLLLOCAL bool qore_aot_defer_class_use(const char* path, ExceptionSink* xsink,
    QoreAOTClassUse use = QoreAOTClassUse::Construct);

//! Returns false with the description of the conflict in \a error if the parse options have %modern and a compatibility
//! option that it does not allow (issue #5682)
/** For the paths that create a Program from options given together: qcc --parse-option, AOT artifacts and their
    entry points, and QoreProgramHelper; such options are refused, as by Program::constructor().  The bare C++
    QoreProgram constructors have no exception sink: callers must not give them such options
*/
DLLEXPORT bool qore_check_modern_parse_options(const QoreParseOptions& po, std::string& error);

//! Returns the parse options that an AOT executable records for code compiled in a Program created with \a base
/** The options of the Program at the end of the parse (\a final) with the options given for it (the command line),
    except the compatibility options that %modern does not allow: one that the Program no longer has was disabled or
    reset by the code's own %modern (issue #6382), and must not be added back
*/
DLLEXPORT QoreParseOptions qore_aot_merge_parse_options(const QoreParseOptions& final, const QoreParseOptions& base);

//! Set the active build-group source-symbol manifest for the current thread.
/** The manifest lets standalone source compiles prefer declarations provided by
    the current build group over same-name symbols from already-loaded modules
    or stubs.  Matching symbols are deferred into the emitted `.qo` instead of
    being bound to the wrong loaded declaration. */
DLLLOCAL const QoreAOTSourceSymbolManifest* qore_aot_set_source_symbol_manifest(
        const QoreAOTSourceSymbolManifest* manifest);

//! Allow preloaded source symbols to satisfy source-symbol manifest matches.
/** This is only enabled around parse-time constant initialization, where the
    initializer must evaluate the real provider if it is already available.
    Ordinary source parsing keeps deferring matching build-group symbols so
    source-deferred call semantics are preserved. */
DLLLOCAL bool qore_aot_set_allow_preloaded_source_symbols(bool allow);

//! Returns true when @p qore_path should be deferred to another source object
//! in the active build group instead of resolving against currently-loaded
//! declarations.
DLLLOCAL bool qore_aot_should_defer_source_symbol(const QoreProgramLocation* loc,
        const char* qore_path, QoreAOTSourceSymbolKind kind);

//! Returns the canonical manifest path for a deferred source symbol.
/** Returns an empty string when @p qore_path should not be deferred.  This uses
    the same matching rules as qore_aot_should_defer_source_symbol(), but gives
    callers the fully qualified manifest key so serialized AOT objects do not
    lose namespace context when a source reference was written relatively. */
DLLLOCAL std::string qore_aot_get_deferred_source_symbol_path(const QoreProgramLocation* loc,
        const char* qore_path, QoreAOTSourceSymbolKind kind);

//! Returns @p qore_path without the root anchor ("::"), the form manifest keys are compared in.
DLLLOCAL std::string qore_aot_clean_source_symbol_path(const char* qore_path);

//! Returns the name with which compiled code finds a function of another source at run time
/** @param written the function name as the source writes it
    @param deferred_path the path that qore_aot_get_deferred_source_symbol_path() returned for it

    @return the path; "::name" for a function outside of a namespace that is written with the "::", as the name alone
    finds a builtin function with that name first (see qore_aot_get_function_identity_name())
*/
DLLLOCAL std::string qore_aot_get_deferred_source_function_name(const char* written,
        const std::string& deferred_path);

//! Record a deferred source function or method import with exact provider provenance when available.
DLLLOCAL void qore_aot_record_source_parse_call_import(QoreProgram* pgm,
        const QoreProgramLocation* loc, const char* qore_path, bool method,
        const QoreMethod* resolved_method = nullptr);

//! Record a cross-source class import for a class resolved during AOT source parsing.
/** Batch compilation can resolve a class before a per-source `.qo` is emitted.
    Serialized expressions such as constructor defaults still require the class
    provider when that `.qo` is later preloaded independently. */
DLLLOCAL void qore_aot_record_resolved_source_parse_class_import(QoreProgram* pgm,
        const QoreProgramLocation* loc, const QoreClass* resolved_class);

struct ClassNs;
class ConstantEntry;

//! Returns the path that the symbol index publishes for a constant of a namespace or class
/** @param ptr the namespace or class that holds the constant
    @param name the name of the constant
*/
DLLLOCAL std::string qore_aot_constant_symbol_path(const ClassNs& ptr, const char* name);

//! Records that the AOT source parse of \a consumer_loc folded the value of a constant of another source file
/** The symbol index of the compiled object then imports the constant with the hashes it had, so linking it with a
    provider whose value has changed is refused as stale, as it is for a changed function or class (qore#5798).
    No-op unless an AOT source parse is active, or if the constant is a system constant or is declared in the same
    source file.

    @param consumer_loc the location of the reference
    @param ce the constant
    @param ptr the namespace or class that holds the constant
*/
DLLLOCAL void qore_aot_record_folded_constant_import(const QoreProgramLocation* consumer_loc,
        const ConstantEntry* ce, const ClassNs& ptr);

//! Record the source file of a referenced declaration into the active sink.
/** No-op if no sink is active, the location is null, or the file is synthetic
    (e.g. "<builtin>").  Cheap (one thread-local load) on the inactive path. */
DLLLOCAL void qore_aot_note_referenced_decl(const QoreProgramLocation* provider_loc,
        const QoreProgramLocation* consumer_loc = nullptr);

//! Record a source file directly into the active AOT dependency sink.
/** Used for transitive body-summary provenance deserialized from sibling
    objects, where no live declaration location is available. */
DLLLOCAL void qore_aot_note_dependency_file(const char* provider_file,
        const char* consumer_file = nullptr);

//! Record one exact imported body contract in the active AOT object sink.
DLLLOCAL void qore_aot_note_body_contract(const char* qore_path,
        const char* provider_file, const char* body_contract_hash);

//! Record a source-parse type import for the active single-file AOT compile.
/** This is a narrow wrapper around Program-private import tracking for modules
    that need to report a link-time class/hashdecl dependency without including
    parser-private headers. */
DLLEXPORT void qore_aot_record_source_parse_type_import(QoreProgram* pgm, const QoreProgramLocation* loc,
        const char* qore_path, const char* type_path, bool hashdecl, bool or_nothing);

//! Finds a class for reflection APIs, using parse-commit visibility when active.
DLLEXPORT const QoreClass* qore_reflection_find_class(QoreProgram* pgm, const char* path, ExceptionSink* xsink,
        const QoreProgramLocation* loc);

//! References a class pointer (handle) for a reflection object that keeps it, as an object holds its class
/** Released with qore_class_deref_handle().  The handle and the class definition stay valid while the reference is
    held, also after the Program that declared the class or the object that the handle was taken from is gone.
*/
DLLEXPORT void qore_class_ref_handle(const QoreClass& qc);

//! Releases a reference taken with qore_class_ref_handle()
/** The last reference can delete the handle and the class definition; the values of the class that the handle still
    holds are released then, and the exceptions of their destructors go to \a xsink, or are reported if it is null.
*/
DLLEXPORT void qore_class_deref_handle(const QoreClass& qc, ExceptionSink* xsink = nullptr);

//! Finds a hashdecl for reflection APIs, using parse-commit visibility when active.
DLLEXPORT const TypedHashDecl* qore_reflection_find_hashdecl(QoreProgram* pgm, const char* path,
        const QoreNamespace*& ns);

//! Resolves a type string for reflection APIs in the given program context.
DLLEXPORT const QoreTypeInfo* qore_reflection_get_type_from_string(QoreProgram* pgm, const char* str,
        ExceptionSink& xsink);

//! AOT module-dependency sink for the module compiler.
/** When compiling a `.qm`/split-module to a `.qmod`, qcc's `--depfile` records
    the module's own source files but NOT the dependency `.qmod` files it loaded
    for the %requires closure.  A dependent therefore is not rebuilt when only a
    dependency `.qmod` changes (e.g. a dependency's version bump).

    When a sink is set for the current thread, the module compiler records the
    resolved on-disk file of every module loaded into the compile program, so
    qcc can list them as Make prerequisites.  No-op (one thread-local load) when
    no sink is active. The caller owns the vector and must clear the sink (pass
    nullptr) before it is destroyed.

    Exported (unlike the sinks above, which are libqore-internal) because qcc —
    a separate binary linking libqore — sets it around its module-compile calls. */
DLLEXPORT void qore_aot_set_module_dep_sink(std::vector<std::string>* sink);

//! AOT module-dependency sink for the compile of an AOT module (.qmod), with everything the module depends on
/** As qore_aot_set_module_dep_sink(), but the files recorded are:
    - the files that %include directives of the module opened;
    - the files of the modules the module requires, directly or not: a module also sees the declarations of the
      modules its dependencies re-export, and the types of their own dependencies, so the depfile of a module whose
      dependencies are listed as their sources (--depfile-module-deps=source) must list them all, or neither an
      incremental build nor the module loader finds the module out of date when one of them changes;
    - the files that %include directives of those modules opened, for those loaded from their sources;
    - the candidate files of the modules of the module's failed %try-module directives.

    See design/aot-linked-module-sources.md. */
DLLEXPORT void qore_aot_set_module_closure_dep_sink(std::vector<std::string>* sink);

//! Sink for the paths where the modules of the failed %try-module directives of an AOT module compile could be
//! installed, but are not (qore#6145)
/** qcc writes them beside the depfile of an AOT module (<depfile>.optional), so that a build rebuilds the module
    when one of the modules becomes available: the module was compiled without it, and the module loader refuses
    such a module as out of date (AOT-MODULE-STALE).  No-op (one thread-local load) when no sink is active. The
    caller owns the vector and must clear the sink (pass nullptr) before it is destroyed.
*/
DLLEXPORT void qore_aot_set_optional_module_candidate_sink(std::vector<std::string>* sink);

//! Makes modules unavailable in this process: a request for one of them fails, as when it is not installed (qore#7005)
/** For qcc --without-module: a %try-module directive for such a module fails, so the code compiled takes the branch
    for the module being unavailable, and the module is recorded among the unavailable optional modules of the
    artifact, as on a system without the module; the artifact is an optional-module variant of the module (see
    design/aot-optional-module-variants.md).  Called before any module is loaded, and not changed afterwards.

    @param names the feature names of the modules
*/
DLLEXPORT void qore_aot_set_unavailable_modules(const std::vector<std::string>& names);

//! Returns true if the module with the given feature name was made unavailable (qore_aot_set_unavailable_modules())
DLLLOCAL bool qore_aot_module_unavailable(const char* name);

//! Sets the names of the modules that were compiled into the executable that this process runs
/** Set once, before the executable loads a module or starts a thread; the module manager refuses to load these modules
    (see qore_aot_module_contained())
*/
DLLLOCAL void qore_aot_set_contained_modules(const std::vector<std::string>& names);

//! Returns true if the module with the given feature name was compiled into the executable that this process runs
DLLLOCAL bool qore_aot_module_contained(const char* name);

#endif
