/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ModuleManager.h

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

#ifndef _QORE_MODULEMANAGER_H

#define _QORE_MODULEMANAGER_H

#include <qore/QoreThreadLock.h>
#include <qore/QoreString.h>
#include <qore/QoreParseOptions.h>

#include <vector>

/** @file ModuleManager.h
    provides definitions required to load qore modules
 */

//! the major number of the Qore module API implemented
#define QORE_MODULE_API_MAJOR 2
//! the minor number of the Qore module API implemented
/** A binary module carries the inline code and the layouts of the public headers that it was compiled with, and Qore
    loads only a module whose module API it supports (qore_mod_api_list).  Any change to inline code or to an
    exported or inline-visible type or function in the public headers (include/qore, outside include/qore/intern) that
    a module built with the previous headers would get wrong must increment this number, so that such modules are
    refused with an API mismatch error instead of failing at run time; see design/module-api-version.md.

    @since %Qore 3.0: 2.1, which covers all public ABI changes made during %Qore 3.0 development after module API 2.0
    was introduced; modules built with the 2.0 headers are refused
    @since %Qore 3.0: 2.2, which adds the source-compatible callback invocation slots for lexical semantics in
    ResolvedCallReferenceNode; modules built with the 2.1 headers are refused
    @since %Qore 3.0: 2.3, which adds QoreModuleInfo::cmd_caller_aware, QoreModuleCommandRestrictions and
    QoreModuleCommandContext (a module command handler judges the code that issues a command), and has no
    ModuleManager::registerAOTStaticModule(): a statically linked AOT module registers with the register function that
    qcc emits for it, with its metadata record; modules built with the 2.2 headers are refused; additive in 2.3
    (no layout change for modules built with the earlier 2.3 headers): AbstractQoreProgramExternalDataEx (#6786)
    with its feature macro _QORE_HAS_PROGRAM_EXTERNAL_DATA_EX (#6786), and
    qore_check_process_wide_registration() with its feature macro QORE_HAVE_CHECK_PROCESS_WIDE_REGISTRATION (#6743),
    QoreNumberNode::getDecimalString() (#6837), qore_get_caller_program_id() and qore_get_caller_program() with
    their feature macro QORE_HAVE_CALLER_PROGRAM (#6852), qore_get_builtin_call_site_program() with its feature macro
    _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM (#7028), qore_program_get_creator_sandbox() with its feature macro
    _QORE_HAS_PROGRAM_CREATOR_SANDBOX (#7028), the feature macro _QORE_HAS_LENT_STATE_SERIALIZATION of the rule
    that withholds the non-public state of lent objects from code restricted from a lent domain (#7983),
    QoreHttpClientObject::setHttpFieldsAtTopLevel() and getHttpFieldsAtTopLevel() (#6761), QoreSandboxManager::setIsolationDomain(), getIsolationDomain() and
    qore_caller_isolation_domain() with their feature macro QORE_HAVE_ISOLATION_DOMAINS (#6536; the state of the
    isolation domain is in the private implementation, so the layout of QoreSandboxManager is unchanged), and
    QoreObject::setInternalMemberValue() and QoreObject::getReferencedInternalMemberValue() (#6839),
    qore_dbi_method_list::registerOption() with option flags, QDBI_OPT_SENSITIVE and their feature macro
    QORE_HAVE_DBI_SENSITIVE_OPTIONS (#7070), DBI_CAP_SENSITIVE_DBNAME and its feature macro
    QORE_HAVE_DBI_SENSITIVE_DBNAME (#7275), QDBI_OPT_DESTINATION, DBI_CAP_DESTINATION_OPTIONS and their feature macro
    QORE_HAVE_DBI_DESTINATION_OPTIONS (#8343), QoreValue::resolveIndirectRef() (#7231),
    QoreHttpClientObject::getProxyURL(int) (#7236), qore_set_module_cleanup_handover_grace(),
    qore_get_module_cleanup_handover_grace() and qore_cleanup_left_library() with their feature macro
    _QORE_HAS_MODULE_CLEANUP_HANDOVER_GRACE (#7239), the ssl_trust_store member of
    HttpClientConnectionManagerBase::Options (#7248; a member added to a structure of the unreleased 2.3 API), the
    enforcement level of sandboxes (QoreSandboxEnforcementLevel, QoreSandboxManager::setEnforcementLevel(),
    getEnforcementLevel(), isEnforcementLevelFixed() and qore_caller_tenant_isolated()) with its feature macro
    QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL (#6842), qore_caller_owns_object(), qore_check_caller_owns_object() and
    qore_check_caller_deletes_object() with their feature macro QORE_HAVE_SANDBOX_OBJECT_OWNER_CHECK (#7102, #6842),
    and qore_transfer_object_to_caller() with its feature macro QORE_HAVE_SANDBOX_OBJECT_TRANSFER (#6842),
    qore_check_process_wide_registration_of() with its feature macro QORE_HAVE_CHECK_PROCESS_WIDE_REGISTRATION_OF and
    qore_register_sandbox_class_descriptor() with its feature macro QORE_HAVE_SANDBOX_CLASS_DESCRIPTOR, and
    qore_class_set_private_data_value_free() and qore_class_set_private_data_visitor() with their feature macro
    QORE_HAVE_PRIVATE_DATA_VALUE_CHECK (#7745);
    changed in 2.3 (never in a released module API): qore_type_get_code_param_types() and
    qore_type_get_type_arguments() have forms that copy the types to a type_vec_t that the caller gives and return a
    bool (#6419), with their feature macros _QORE_HAS_CODE_PARAM_TYPES_BY_REF and _QORE_HAS_TYPE_ARGUMENTS_BY_REF;
    the earlier one-argument forms, which return a pointer to a vector that lives as long as the type (for a
    parameterized hashdecl type: as long as the concrete hashdecl), are deprecated and still exported, so modules
    built with the earlier 2.3 headers load and run (#6936); SocketPollOperationBase::getReferencedSocketObject() is
    exported instead of inline, and the classes of qore/SocketPollOperation.h (SocketPollSocketOperationBase and its
    subclasses) have the base class SocketPollOperationMembers, which keeps the socket and goal of their objects (#6839)
    @since %Qore 3.0: 2.4, which keeps opaque registrations across value transfers and releases them when
    a module's inline holder code takes a raw node (#6049); additive in 2.4 (no layout change for modules built with
    the earlier 2.4 headers): QoreCallContext and QoreCallContextHelper with their feature macro
    _QORE_HAS_CALL_CONTEXT (#8158; new opaque classes in the new header qore/QoreCallContext.h);
    qore_get_startup_environment() and qore_get_startup_environment_value() with their feature macro
    _QORE_HAS_STARTUP_ENVIRONMENT, the read-only copy of the environment at library initialization (#8215);
    QORE_MODULE_ISOLATED_DEPENDENCIES and qore_module_dependencies_isolated() with their feature macro
    _QORE_HAS_MODULE_ISOLATED_DEPENDENCIES, the isolation of the library dependencies of a module (#8402);
    TypedHashDecl::createRuntime(), addRuntimeMember(), sealRuntime(), isRuntime(), getRuntimeCount() and getProgramRuntimeCount() (#8764) with their feature macro
    _QORE_HAS_RUNTIME_HASHDECL, the hashdecls created at runtime from field metadata (#2152);
    the host attestation API with its feature macro _QORE_HAS_HOST_ATTESTATION (QoreAttestationReason,
    qore_check_call_chain_trusted(), qore_check_host_attestation(), qore_get_host_attestation() and the new class
    QoreForeignRuntimeFrameHelper, whose constructor and destructor are exported) and the new header
    qore/QoreEmbedding.h with qore_embedder_mark_thread_clean() and its feature macro
    _QORE_HAS_EMBEDDER_MARK_THREAD_CLEAN, for applications that embed the library (#8257);
    QoreExternalProgramHold, whose constructor and destructor are exported, with its feature macro
    _QORE_HAS_EXTERNAL_PROGRAM_HOLD, which holds a Program against its deletion without entering it (#8856);
    the restriction classes of uncontrolled APIs (QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS,
    qore_uncontrolled_api_refused_options(), qore_program_refuses_uncontrolled_apis(),
    qore_caller_uncontrolled_api_restricted_classes(), qore_class_uncontrolled_api_refused_classes(),
    qore_variant_uncontrolled_api_refused_classes(), QoreCallerRestrictionSnapshot,
    qore_module_declare_enforced_domains(), qore_module_get_enforced_domains(), QoreModuleEnforcementScope,
    QoreModuleCommandRestrictions::getCallerRestrictions(int64), QoreClass::setEnforcedDomains() and
    QoreClass::getEnforcedDomains()) with their feature macro QORE_HAVE_UNCONTROLLED_API_ENFORCEMENT, and
    qore_sandbox_refuses_uncontrolled_api_classes() and QoreModuleCommandContext::getSandboxRestrictedClasses() (a
    member added to a class that only %Qore creates) with their feature macro
    QORE_HAVE_SANDBOX_UNCONTROLLED_API_CLASSES, and the option name QORE_OPT_UNCONTROLLED_API_RESTRICTION_CLASSES
    (#7832);
    the three overloads of qore_program_find_decl_namespace() (for a class, a typed hash and an enum), and
    TypedHashDecl::getProgramDepRef() with its feature macro _QORE_HAS_TYPED_HASH_DECL_PROGRAM_DEP_REF, for reflection
    of declarations whose Program can be deleted in another thread (#8591);
    QoreString::needsEncodingConversion() with its feature macro _QORE_HAS_STRING_NEEDS_ENCODING_CONVERSION, which the
    inline TempEncodingHelper now calls for a string already in the encoding asked for (other than UTF-8), so that a
    string in a generic Unicode encoding that starts with a byte order mark is converted to its own encoding as by
    QoreString::convertEncoding() (#8722): a module built with these headers needs a library that exports the new
    function, even an earlier unreleased 2.4 build, and a module built with the earlier headers keeps using such a
    string as it is until it is rebuilt;
    QoreEnumMember::getIdentity() and the identity field it reads, which grows the layout of QoreEnumMember (#8633; no
    feature macro): earlier 2.4 libraries, whose members do not have the field, are incompatible with a module built
    with these headers that calls getIdentity(); a module built with the earlier headers is not affected;
    QoreDeclarationValuesForCheck, whose constructor, destructor and methods are exported, with its feature macro
    QORE_HAVE_DECLARATION_VALUES_FOR_CHECK, and qore_register_sandbox_held_class_descriptor() with its feature macro
    QORE_HAVE_SANDBOX_HELD_CLASS_DESCRIPTOR, which hold the Program of a declaration that a reflection object designates
    while a registration check reads it; qore_register_sandbox_class_descriptor() keeps its 2.4 signature, and the
    checks refuse the objects of a class registered with it (#6948);
    qore_call_reference_set_values_visitor() with its feature macro QORE_HAVE_CALL_REFERENCE_VALUE_CHECK, with which a
    module names the values that its call references hold for the registration checks;
    QoreCheckedValueHolder, whose method check() is exported, with its feature macro _QORE_HAS_CHECKED_VALUE_HOLDER,
    which reads an element of a list or a member of a hash with a check of its type (#9759);
    qore_sandbox_member_ids() with its feature macro QORE_HAVE_SANDBOX_MEMBER_IDS, which gives a module a number for
    each sandbox that governs the calling code;
    qore_program_lost_sandbox() with its feature macro _QORE_HAS_PROGRAM_LOST_SANDBOX, which tells if a
    Program lost its own sandbox manager or its creator's;
    limitMaxResponseBodySize() and getMaxResponseBodySizeLimit() of QoreHttpClientObject and QoreFtpClient, which lower
    the highest value that the maximum size of a response can have (#10305; no feature macro)
*/
#define QORE_MODULE_API_MINOR 4

#define QORE_MODULE_COMPAT_API_MAJOR QORE_MODULE_API_MAJOR  //!< the major number of the earliest recommended Qore module API
#define QORE_MODULE_COMPAT_API_MINOR QORE_MODULE_API_MINOR  //!< the minor number of the earliest recommended Qore module API

//! Revision of the module descriptor protocol of AOT Qore modules.
/** This is separate from the binary module API: ordinary C/C++ modules do not
    use it.  It versions how an AOT module describes itself to the loader, not
    the compatibility of its generated code: since revision 2 every AOT module
    also records the AOT runtime identity of the libqore that compiled it
    (QoreModuleInfo::aot_runtime_identity), and the loader refuses a module
    whose identity differs from its own.  The identity is derived automatically
    from the libqore sources that define the generated-code contract, so it
    changes by itself when that contract can change; this revision only needs
    to be incremented when the descriptor protocol itself changes.

    @since %Qore 3.0: revision 2 adds the AOT runtime identity
*/
#define QORE_AOT_MODULE_ABI_VERSION 2

//! element of qore_mod_api_list;
struct qore_mod_api_compat_s {
   unsigned char major;
   unsigned char minor;
};

//! list of module APIs this library supports
DLLEXPORT extern const qore_mod_api_compat_s* qore_mod_api_list;

//! number of elements in qore_mod_api_list;
DLLEXPORT extern const unsigned qore_mod_api_list_len;

class QoreNamespace;
class QoreStringNode;
class QoreListNode;
class ExceptionSink;
class QoreProgram;
struct QorePluginModuleHandle;

//! Context passed to the module init callback
/** @since %Qore 3.0 (module API 2.0)
*/
struct QoreModuleInitContext {
    //! path to the module itself
    std::string path;
    //! opaque plugin-registration handle; valid only during module init
    const QorePluginModuleHandle* plugin_module_handle = nullptr;
};

//! signature of the module constructor/initialization function
/** @since %Qore 3.0 (module API 2.0): changed from returning QoreStringNode* to void with ExceptionSink
*/
typedef void (*qore_module_init_t)(QoreModuleInitContext& ctx, ExceptionSink& xsink);

//! signature of the module namespace change/delta function
/** @since %Qore 3.0 (module API 2.0): added ExceptionSink parameter
*/
typedef void (*qore_module_ns_init_t)(QoreNamespace* root_ns, QoreNamespace* qore_ns, ExceptionSink& xsink);

//! signature of the module destructor function
typedef void (*qore_module_delete_t)();

//! signature of the module parse command function
typedef void (*qore_module_parse_cmd_t)(const QoreString& cmd, ExceptionSink* xsink);

enum mod_op_e { MOD_OP_NONE, MOD_OP_EQ, MOD_OP_GT,
		MOD_OP_GE, MOD_OP_LT, MOD_OP_LE };

typedef std::vector<std::string> strvec_t;

//! Qore module info
/** @since %Qore 0.9.5
    @since %Qore 3.0 (module API 2.0): removed init_info field; init callback signature changed
*/
struct QoreModuleInfo {
    QoreString name;
    QoreString version;
    QoreString desc;
    QoreString author;
    QoreString url;
    int api_major = -1;
    int api_minor = -1;
    //! module initialization function
    qore_module_init_t init = nullptr;
    //! namespace initialization function
    qore_module_ns_init_t ns_init = nullptr;
    //! module deletion/cleanup function
    qore_module_delete_t del = nullptr;
    //! parse command function (optional)
    qore_module_parse_cmd_t parse_cmd = nullptr;

    //! module license type
    qore_license_t license = QL_MIT;
    //! module license string
    QoreString license_str;

    //! list of binary modules that this binary module depends on
    strvec_t dependencies;

    //! list of optional child modules declared by this module with the %try-child-module parse directive
    /** Child modules are loaded after this module has been completely loaded, initialized, and published; a
        child module that is not installed is ignored, while a child module that is installed but cannot be
        loaded raises an exception.  Unlike \a dependencies, child modules are not required by this module and
        are not loaded before its initialization function runs.

        @since %Qore 3.0
    */
    strvec_t child_modules;

    //! extra information to appear in the module info hash
    QoreHashNode* info = nullptr;

    //! true if this is an AOT-compiled Qore module loaded as a binary module
    bool is_aot = false;

    //! native generated-code ABI revision for an AOT-compiled Qore module
    unsigned aot_abi_version = 0;

    //! the AOT runtime identity of the libqore that compiled an AOT-compiled Qore module
    /** Empty for ordinary binary modules and for AOT modules compiled before the identity was recorded.

        @since %Qore 3.0
    */
    std::string aot_runtime_identity;

    //! the namespace of the module with static storage duration, if any
    /** A module that keeps its namespace in a variable with static storage duration sets this in its description
        function.  When the module is deleted during qore_cleanup(), after its \a del function has run, the namespace
        is purged with QoreNamespace::purge(), so that its constants, classes and other Qore values are released
        before the types are freed instead of by the C++ static destructor of the namespace.  Other module-owned
        Qore state (static Programs, objects, call references) is released by the \a del function.  See
        @ref qore_module_teardown.

        @since %Qore 3.0 (check @ref QORE_HAS_MODULE_NS_PURGE)
    */
    QoreNamespace* ns = nullptr;

    //! set to true if the module's parse command handler honors the restrictions of the code that issues a command
    /** The handler of a module that sets this checks QoreModuleCommandContext::get() for every command that executes
        code, changes a classpath or search path, touches the filesystem or the network, or changes state shared by
        all Programs, and refuses it when the issuing code is not allowed to do that.

        A module that does not set it is not given a command issued by restricted code: the command is refused with
        \c PARSE-COMMAND-ERROR for a \c %module-cmd directive, and with \c RUNTIME-COMMAND-ERROR for a command issued
        at run time or replayed from a compiled program.  Code that is not restricted can issue commands to every
        module.

        @warning the module API version is validated only after the description function has filled in the struct; a
        library that implements module API 2.2 or earlier creates a struct without this field, so a module that such a
        library may load (by an explicit path, or by a file name without the API suffix) sets it only if
        is_module_api_supported(QORE_MODULE_API_MAJOR, QORE_MODULE_API_MINOR) is true; the library then refuses the module for its API version without the
        write

        @see QoreModuleCommandContext

        @since %Qore 3.0 (module API 2.3)
    */
    bool cmd_caller_aware = false;
};

//! defined if QoreModuleInfo::ns and QoreNamespace::purge() are available
/** @since %Qore 3.0
*/
#define QORE_HAS_MODULE_NS_PURGE 1

//! Module description function
typedef void (*qore_binary_module_desc_t)(QoreModuleInfo& mod_info);

class QoreProgram;
class ExceptionSink;

//! The restrictions of the code that issued a module command
/** A module command (a \c %module-cmd directive, Program::issueModuleCmd(), QoreProgram::issueModuleCmd(),
    ModuleManager::issueRuntimeCmd(), or a command recorded in a compiled program and replayed when it is loaded) is
    handled by the parse command function of a binary module (QoreModuleInfo::parse_cmd), which runs in the Program
    that the command applies to: getProgram() there is the target of the command, and its parse options say nothing
    about the code that issued it.  A handler decides what a command may do from an object of this class, which Qore
    fills in from the issuing code before it switches to the target Program (see QoreModuleCommandContext).

    The restrictions are those of the code that issued the command, with the restrictions that it inherits from its
    callers: the effective run-time parse options (including a \c %push-parse-options block), whether a sandbox governs
    it, and, for a command replayed from a compiled program, also the parse options that program is declared with.
    Code of a library module (a module from the module path, not one that the code loading it chose by a path of its
    own) has no parse options: only the sandbox that governs it restricts it, as module code is everywhere in %Qore.  They only grow within a command: a command that a handler
    issues itself has at least the restrictions of the command it is handling.

    An object of this class is a plain value: a handler that hands the restrictions to another thread passes a copy
    (QoreModuleCommandContext::copy()), since the context that QoreModuleCommandContext::get() returns is valid only
    while the handler runs.

    @see QoreModuleCommandContext
    @see QoreModuleInfo::cmd_caller_aware

    @since %Qore 3.0 (module API 2.3)
*/
class QoreModuleCommandRestrictions {
public:
    //! creates unrestricted restrictions
    DLLEXPORT QoreModuleCommandRestrictions();

    //! creates restrictions from parse options and the sandbox state of the issuing code
    /** @param po the parse options of the issuing code; only the options that restrict a functional domain are kept
        (see getRestrictingOptions())
        @param sandboxed true if a sandbox governs the issuing code
    */
    DLLEXPORT QoreModuleCommandRestrictions(const QoreParseOptions& po, bool sandboxed);

    DLLEXPORT QoreModuleCommandRestrictions(const QoreModuleCommandRestrictions& old);
    DLLEXPORT QoreModuleCommandRestrictions& operator=(const QoreModuleCommandRestrictions& old);
    DLLEXPORT virtual ~QoreModuleCommandRestrictions();

    //! returns the parse options of the issuing code that restrict a functional domain
    DLLEXPORT QoreParseOptions getParseOptions() const;

    //! returns true if a sandbox governs the issuing code, or the issuing code runs in a sandboxed Program
    /** A sandbox that a host attaches to trusted code only for its interrupts or limits, and that allows uncontrolled
        APIs (QoreSandboxManager::setUncontrolledApiPolicy()), does not make the code that it governs sandboxed here;
        a Program that sandboxed code created with no sandbox of its own stays sandboxed
    */
    DLLEXPORT bool isSandboxed() const;

    //! returns true if the issuing code is sandboxed or has a restricting parse option
    DLLEXPORT bool isRestricted() const;

    //! returns true if the issuing code has any of the options in \a mask
    DLLEXPORT bool hasAny(const QoreParseOptions& mask) const;

    //! checks that the issuing code may do what a command does, and raises an exception if it may not
    /** Raises the exception in \a xsink, so it must be called on a thread that Qore knows (the thread of the
        handler, or one started with the Qore thread API); another thread asks with hasAny() and isSandboxed() on a
        copy of the restrictions and reports the refusal itself.

        @param mask the restricting parse options (such as \c PO_NO_UNCONTROLLED_APIS) that forbid the action
        @param sandboxed_denied true if the action is also forbidden for sandboxed code
        @param err the exception code to raise (a module's own, such as \c "PYTHON-PARSE-COMMAND-ERROR")
        @param what the action, for the exception description (such as \c "exec")
        @param xsink the exception sink

        @return 0 if the action is allowed, -1 if an exception was raised
    */
    DLLEXPORT int check(const QoreParseOptions& mask, bool sandboxed_denied, const char* err, const char* what,
        ExceptionSink* xsink) const;

    //! returns the parse options that restrict a functional domain
    /** all domain restrictions except the options that grant something and the domain that marks the Program of a
        module
    */
    DLLEXPORT static QoreParseOptions getRestrictingOptions();

    //! returns the restrictions of the code that is calling the module function that is running
    /** For a module function or method (not a module command) that decides what its caller may do: it gives the
        restrictions that a module command issued by the same code would have in its QoreModuleCommandContext.  They
        are the restricting parse options that apply to the calling code and whether a sandbox governs it
        (isSandboxed()).  Code of a library module (a module found in a module directory, not one that the code
        loading it chose by a path of its own) has no parse options, only the sandbox that governs it, as module code
        has everywhere in %Qore: the parse options of the Program of such a module are only what it inherited from
        the code that loaded it (for example \c PO_NO_FILESYSTEM from a \c %no-filesystem loader), so a module that
        judges its caller by getProgram()->getParseOptions() or QoreReflectionCaller refuses library module code that
        a sandbox allows.  Inside a module command handler the restrictions are those of the command, as in
        QoreModuleCommandContext::get().

        Call it on a thread that Qore knows, from the module function, before the function hands work to another
        thread (pass a copy of the result).

        @since %Qore 3.0 (module API 2.3)
    */
    DLLEXPORT static QoreModuleCommandRestrictions getCallerRestrictions();

    //! returns the restrictions of the code that is calling the module function that is running, for an uncontrolled
    //! API whose runtime enforces the given restriction classes (qore#7832)
    /** As getCallerRestrictions(), which is this function with \a enforced_domains 0, and with
        \c PO_NO_UNCONTROLLED_APIS added if the calling code is restricted from a class of
        @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that is not in \a enforced_domains: a module that refuses an
        uncontrolled operation to callers with \c PO_NO_UNCONTROLLED_APIS (hasAny()) refuses it to them as well.  The
        restriction classes are those of the parse options and those that a sandbox that governs the calling code
        restricts (its file-system policy: \c FILESYSTEM, its network policy: \c NETWORK; see
        qore_sandbox_refuses_uncontrolled_api_classes()).

        @param enforced_domains the restriction classes that the module's runtime enforces (see
        qore_module_get_enforced_domains())

        @since %Qore 3.0 (module API 2.4)
    */
    DLLEXPORT static QoreModuleCommandRestrictions getCallerRestrictions(int64 enforced_domains);

protected:
    //! the restricting parse options of the issuing code
    QoreParseOptions po;
    //! true if a sandbox governs the issuing code
    bool sandboxed;
};

//! The context of the module command that the parse command function of a binary module is handling
/** Valid only while the handler runs, on the thread that runs it; see QoreModuleCommandRestrictions.

    @code{.cpp}
static void my_module_parse_cmd(const QoreString& cmd, ExceptionSink* xsink) {
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    assert(ctx);
    if (cmd == "exec") {
        // a command that runs code: not for sandboxed code, nor for code that forbids uncontrolled APIs
        if (ctx->check(PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC, true, "MY-COMMAND-ERROR", "exec", xsink)) {
            return;
        }
        ...
    }
}
    @endcode

    @since %Qore 3.0 (module API 2.3)
*/
class QoreModuleCommandContext : public QoreModuleCommandRestrictions {
public:
    //! how the command reached the handler
    enum Origin {
        MC_PARSE = 0,    //!< a \c %module-cmd directive
        MC_RUNTIME = 1,  //!< Program::issueModuleCmd(), QoreProgram::issueModuleCmd() or ModuleManager::issueRuntimeCmd()
        MC_REPLAY = 2,   //!< a command recorded in a compiled program, replayed when the program is loaded
    };

    //! returns the context of the command that the calling thread's handler is handling, or nullptr
    DLLEXPORT static const QoreModuleCommandContext* get();

    //! returns how the command reached the handler
    DLLEXPORT Origin getOrigin() const;

    //! returns the Program that the issuing code runs in; the Program of a command may be its own issuer
    /** For identity only: to decide what the command may do, use the restrictions
    */
    DLLEXPORT const QoreProgram* getIssuerProgram() const;

    //! returns the Program that the command applies to; the same as getProgram() in the handler
    DLLEXPORT const QoreProgram* getTargetProgram() const;

    //! returns a copy of the restrictions that can be kept or given to another thread
    DLLEXPORT QoreModuleCommandRestrictions copy() const;

    //! returns the restriction classes (bits of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) that the sandboxes
    //! that govern the issuing code restrict (qore#7832)
    /** A sandbox that allows uncontrolled APIs but restricts file-system or network access restricts the issuer from
        these classes; %Qore adds \c PO_NO_UNCONTROLLED_APIS to the restrictions of the command if the module does
        not enforce one of them, so a handler that refuses uncontrolled commands by \c PO_NO_UNCONTROLLED_APIS needs
        nothing more.  A command that a handler issues while it handles a command keeps them.

        @since %Qore 3.0 (module API 2.4)
    */
    DLLEXPORT int64 getSandboxRestrictedClasses() const;

    DLLEXPORT virtual ~QoreModuleCommandContext();

    //! not for module use: Qore creates the context
    DLLLOCAL QoreModuleCommandContext(Origin origin, const QoreProgram* issuer, const QoreProgram* target,
        const QoreParseOptions& po, bool sandboxed, int64 sandbox_classes);

    QoreModuleCommandContext(const QoreModuleCommandContext&) = delete;
    QoreModuleCommandContext& operator=(const QoreModuleCommandContext&) = delete;

private:
    Origin origin;
    const QoreProgram* issuer;
    const QoreProgram* target;
    //! the restriction classes that the sandboxes that govern the issuer restrict
    int64 sandbox_classes;
};

//! Declares the restriction classes that the runtime of the binary module being initialized enforces (qore#7832)
/** An uncontrolled API (a builtin of the @ref QDOM_UNCONTROLLED_API functional domain) is refused to code restricted
    from a class of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS (for example \c PO_NO_FILESYSTEM) exactly as
    \c PO_NO_UNCONTROLLED_APIS refuses it, unless the module declares that its runtime enforces that class itself (with
    a QoreCallerRestrictionSnapshot and the checks of the code that enters it).

    Call it once from the module's init function (QoreModuleInfo::init), before the function creates any class,
    function or method: the declaration becomes the default of the builtin classes and builtin function variants that
    the init function creates on its thread (not those of a module that it loads, which has a frame of its own, nor the
    classes created with QoreBuiltinClass(QoreProgram*, ...), nor anything created after the init function returns:
    see QoreModuleEnforcementScope and QoreClass::setEnforcedDomains()).  A module that declares must not create
    another module's builtins from its init function: they would take its declaration.  A module that never calls it
    enforces nothing: it fails closed.

    @param domains the restriction classes that the module enforces: bits of
    @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS only; 0 is allowed (and is the default)
    @param xsink \c MODULE-ENFORCEMENT-ERROR is raised if the function is called outside a binary module's init
    function, twice, after the init function created a builtin, or with bits outside the classes

    @return 0 for success, -1 if an exception was raised

    @since %Qore 3.0 (module API 2.4)
*/
DLLEXPORT int qore_module_declare_enforced_domains(int64 domains, ExceptionSink* xsink);

//! Returns the restriction classes that a loaded binary module declared that its runtime enforces (qore#7832)
/** @param module_name the name of the module (its feature name)

    @return the classes (see qore_module_declare_enforced_domains()), or 0 if the module declared none, is not loaded or
    is not a binary module

    @since %Qore 3.0 (module API 2.4)
*/
DLLEXPORT int64 qore_module_get_enforced_domains(const char* module_name);

//! Applies the declaration of a loaded binary module to the builtins created while the object exists (qore#7832)
/** The default declared with qore_module_declare_enforced_domains() reaches only the builtins that the module's init
    function creates.  A module that creates the builtins of its own API later (a deferred initialization, for example
    one that a callback of a foreign runtime runs) creates them in this scope, on the thread that creates them.

    Builtin classes created with QoreBuiltinClass(QoreProgram*, ...) are not given the declaration; nor is anything
    created in a module initialization that runs in the scope (which has a frame of its own), nor what is created in
    another module context than the one in which the scope was created (a user module that the code in the scope
    loads, for example).  A module that declared nothing has no declaration to apply: it does not create a scope.

    @par Example:
    @code{.cpp}
ExceptionSink xsink;
QoreModuleEnforcementScope scope("mymodule", &xsink);
// the builtins of the module's API created here enforce what "mymodule" declared; with an exception raised, they
// enforce nothing (fail closed)
    @endcode

    @since %Qore 3.0 (module API 2.4)
*/
class QoreModuleEnforcementScope {
public:
    //! Applies the declaration of the binary module \a module_name on the current thread
    /** @param module_name the name of a loaded binary module
        @param xsink \c MODULE-ENFORCEMENT-ERROR is raised if the module is not a loaded binary module or declared
        nothing; the scope then applies 0 (the builtins created in it enforce nothing)
    */
    DLLEXPORT QoreModuleEnforcementScope(const char* module_name, ExceptionSink* xsink);

    //! Restores the default that applied before the object was created
    DLLEXPORT ~QoreModuleEnforcementScope();

    //! Returns the restriction classes that the scope applies
    DLLEXPORT int64 getEnforcedDomains() const;

private:
    int64 enforced;
    int64 old_enforced;
    void* old_frame;
    const char* old_context;
    bool active;

    QoreModuleEnforcementScope(const QoreModuleEnforcementScope&) = delete;
    QoreModuleEnforcementScope& operator=(const QoreModuleEnforcementScope&) = delete;
};

//! manages the loading of Qore modules from feature or path names.  Also manages adding module changes into QoreProgram objects.
/** in the case that a QoreProgram object is created before a module is loaded externally
    (either through another QoreProgram object or through a direct call to the appropriate
    ModuleManager function), if the QoreProgram object then requests the feature, the
    ModuleManager will load in all namespace (class, constant, etc) changes into the
    QoreProgram object.
    All members and methods are static; there will always only be one of these...
*/
class ModuleManager {
public:
    ModuleManager(const ModuleManager&) = delete;
    ModuleManager& operator=(const ModuleManager&) = delete;

    //! to add a single directory to the QORE_MODULE_DIR list
    /** A directory added before the library initialization function qore_init() holds library code; one added
        afterwards is searched for modules but does not.  The call is ignored for code that a sandbox governs or whose
        parse options restrict a functional domain.

        @param dir the directory path to add to the list
    */
    DLLEXPORT static void addModuleDir(const char* dir);

    //! no longer supported - removed for security reasons
    /** this function will abort() in debug builds, does nothing in production builds
        @since qore 0.8.4 support for auto module directories was removed
    */
    DLLEXPORT static void addAutoModuleDir(const char* dir);

    //! to add a list of directories separated by ':' characters to the QORE_MODULE_DIR list
    /** see addModuleDir()

        @param strlist a list of directories separated by ':' characters to add to the QORE_MODULE_DIR list
    */
    DLLEXPORT static void addModuleDirList(const char* strlist);

    //! no longer supported - removed for security reasons
    /** this function will abort() in debug builds, does nothing in production builds
        @since qore 0.8.4 support for auto module directories was removed
    */
    DLLEXPORT static void addAutoModuleDirList(const char* strlist);

    //! retuns a list of module information hashes, caller owns the list reference returned
    DLLEXPORT static QoreListNode* getModuleList();

    //! retuns a hash of module information hashes, caller owns the list reference returned
    DLLEXPORT static QoreHashNode* getModuleHash();

    //! loads the named module at run time, returns -1 if an exception was raised, 0 for OK
    /** If the feature is already loaded, then the function returns immediately without raising an error.
        The feature's namespace changes are added to the QoreProgram object if the feature is loaded.

        @param name can be either a feature name or the full path to the module file
        @param xsink if any errors are encountered loading the module, then a Qore-language "LOAD-MODULE-ERROR" exception is raised here

        @return -1 if an exception was raised, 0 for OK
    */
    DLLEXPORT static int runTimeLoadModule(const char* name, ExceptionSink* xsink);

    //! loads the named module at run time, returns -1 if an exception was raised, 0 for OK
    /** If the feature is already loaded, then the function returns immediately without raising an error.
        The feature's namespace changes are added to the QoreProgram object if the feature is loaded.

        @param name can be either a feature name or the full path to the module file
        @param pgm the QoreProgram object in which to include all module additions (namespaces, classes, constants, etc) immediately
        @param xsink if any errors are encountered loading the module, then a Qore-language "LOAD-MODULE-ERROR" exception is raised here

        @return -1 if an exception was raised, 0 for OK
    */
    DLLEXPORT static int runTimeLoadModule(const char* name, QoreProgram* pgm, ExceptionSink* xsink);

    //! Loads the module at runtime, returns -1 if an exception was raised, 0 for OK
    /** If the feature is already loaded, then the function loads the namespace additions into the target program, if
        any.

        @param xsink if any errors are encountered loading the module, then a Qore-language "LOAD-MODULE-ERROR"
        exception is raised here
        @param name can be either a feature name or the full path to the module file
        @param pgm the QoreProgram object in which to include all module additions (namespaces, classes, constants,
        etc) immediately
        @param mod_desc_func the module description function; this is for cases when an existing binary code registers
        a %Qore module at runtime; this argument is only used if the module to be loaded is a binary module that has
        not yet been loaded, otherwise it is ignored

        @since %Qore 0.9.5
    */
    DLLEXPORT static int runTimeLoadModule(ExceptionSink* xsink, const char* name, QoreProgram* pgm = nullptr,
        qore_binary_module_desc_t mod_desc_func = nullptr);

    //! loads the named module at parse time (or before run time, even if parsing is not active), returns a non-0 QoreStringNode pointer if an error occured, caller owns the QoreStringNode pointer's reference count returned if non-0
    /** if the feature is already loaded, then the function returns immediately without raising an error
        The feature's namespace changes are added to the QoreProgram object if the feature is loaded and the pgm argument is non-zero.
        @param name can be either a feature name or the full path to the module file
        @param pgm the QoreProgram object in which to include all module additions (namespaces, classes, constants, etc) immediately
    */
    DLLEXPORT static QoreStringNode* parseLoadModule(const char* name, QoreProgram* pgm = nullptr);

    //! registers the given user module from the module source given as an argument
    DLLEXPORT void registerUserModuleFromSource(const char* name, const char* src, QoreProgram* pgm, ExceptionSink* xsink);

    //! adds the standard module directories to the module path (only necessary if the module paths are set up manually, otherwise these paths are added automatically when qore_init() is called)
    DLLEXPORT static void addStandardModulePaths();

    //! Issues a module command for the given module
    /** If the module was not already loaded in the given QoreProgram, it will be loaded for this call

        @param mname the module to issue the command in
        @param pgm the QoreProgram for the module and command
        @param cmd the command to issue
        @param xsink if any errors are encountered, a Qore-language exception is raised here

        @return -1 if a Qore-language exception was raised, 0 for OK

        @since %Qore 2.0
    */
    DLLEXPORT int issueRuntimeCmd(const char* mname, QoreProgram* pgm, const QoreString& cmd, ExceptionSink* xsink);

    //! Returns the owning QoreProgram for the named user module, or nullptr.
    /** User (.qm) modules are parsed and run inside a dedicated QoreProgram; that
        Program is the canonical home for the module's classes / constants / functions
        and is the same instance for every consumer Program that loads the module.
        Binary modules don't have an owning Program and return nullptr.

        @param name the module name (e.g. "QUnit", "SqlUtil")
        @return the module's owning QoreProgram, or nullptr if the module is not
                loaded, is not a user module, or cannot be resolved

        @since %Qore 3.0
    */
    DLLEXPORT static QoreProgram* findUserModuleProgram(const char* name);

    //! Sets the parse option mask applied to every user module loaded from now on
    /** A user module (source or AOT) inherits the restrictions of the Program that loads it.  The mask strips the
        restrictions in \a strip from what the module inherits and adds the restrictions in \a add.  For example, stripping
        @ref PO_NO_THREAD_CONTROL and @ref PO_NO_THREAD_CLASSES lets code that may not use threads load trusted
        modules that do.  Call it before loading the modules it should apply to; it replaces the previous mask.  Use
        addModuleParseOptionMask() for modules that are loaded already.

        @param strip the restrictions that modules do not inherit
        @param add the restrictions added to the parse options of modules
        @param xsink raises \c MODULE-PARSE-OPTION-MASK-ERROR if a mask contains an option that is not a
        restriction (an explicitly-allowed, language, style or module option), or an option in both masks

        @return 0 for OK, -1 if an exception was raised

        @note this C++ API is not restricted; the %Qore API (set_module_parse_option_mask()) requires code that may
        control the process and is neither sandboxed nor acting for sandboxed code

        @since %Qore 3.0
    */
    DLLEXPORT static int setModuleParseOptionMask(const QoreParseOptions& strip, const QoreParseOptions& add,
            ExceptionSink* xsink);

    //! Returns every restriction that a module parse option mask may strip or add
    /** Explicitly-allowed (positive), language, style and module options cannot be masked.  A host that grants its
        trusted modules all functionality loads them with runTimeLoadModuleMasked() and this mask as \a strip

        @since %Qore 3.0
    */
    DLLEXPORT static QoreParseOptions getMaskableParseOptions();

    //! Returns the parse option mask applied to every user module loaded from now on
    /** @param strip set to the restrictions that modules do not inherit
        @param add set to the restrictions added to the parse options of modules

        @since %Qore 3.0
    */
    DLLEXPORT static void getModuleParseOptionMask(QoreParseOptions& strip, QoreParseOptions& add);

    //! Loads a module with a parse option mask, in addition to the mask that applies to every module
    /** The mask applies to the module and to the modules it loads while it is loaded; a module that is loaded
        already gets the mask with addModuleParseOptionMask()

        @param xsink for exceptions loading the module and for \c MODULE-PARSE-OPTION-MASK-ERROR (see
        setModuleParseOptionMask())
        @param name the name or path of the module
        @param pgm the Program to load the module into, or nullptr for the current Program
        @param strip the restrictions that the module does not inherit
        @param add the restrictions added to the module's parse options

        @return 0 for OK, -1 if an exception was raised

        @since %Qore 3.0
    */
    DLLEXPORT static int runTimeLoadModuleMasked(ExceptionSink* xsink, const char* name, QoreProgram* pgm,
            const QoreParseOptions& strip, const QoreParseOptions& add);

    //! Adds a parse option mask to a loaded module
    /** The restrictions in \a strip are removed from the parse options of the module's Program, with which its code
        runs, and those in \a add are added to them.  Restrictions stripped earlier are not restored.  A binary module
        has no Program; its mask is only recorded.

        @param name the name of the loaded module
        @param strip the restrictions to strip
        @param add the restrictions to add
        @param xsink raises \c MODULE-PARSE-OPTION-MASK-ERROR for an invalid mask (see setModuleParseOptionMask())
        or a module that is not loaded

        @return 0 for OK, -1 if an exception was raised

        @since %Qore 3.0
    */
    DLLEXPORT static int addModuleParseOptionMask(const char* name, const QoreParseOptions& strip,
            const QoreParseOptions& add, ExceptionSink* xsink);

    //! Returns the parse option mask of a loaded module
    /** @param name the name of the loaded module
        @param strip set to the restrictions the module does not inherit
        @param add set to the restrictions added to the module's parse options
        @param xsink raises \c MODULE-PARSE-OPTION-MASK-ERROR if the module is not loaded

        @return 0 for OK, -1 if an exception was raised

        @since %Qore 3.0
    */
    DLLEXPORT static int getModuleParseOptionMask(const char* name, QoreParseOptions& strip, QoreParseOptions& add,
            ExceptionSink* xsink);

    // not exported in the public API
    DLLLOCAL ModuleManager();
};

//! the global ModuleManager object
DLLEXPORT extern ModuleManager MM;

//! RAII helper marking that the current thread is inside a module load.
/** Module loading does not serialize on a process-global lock: each module is initialized by one
    thread while other threads that need it wait for that thread, and a wait that would close a
    cycle between threads raises \c CIRCULAR-MODULE-DEPENDENCY instead of deadlocking.  This
    helper acquires no lock.  It records, per thread, how deeply the thread is nested in module
    loads; libqore's own module-loading paths construct it, and a binary module may construct it
    around code that loads modules.

    Its purpose is the debug-build check paired with QoreModuleInnerLockHelper: a module-private
    lock must never be held across the <i>start</i> of a module load, because the thread that
    loads the module can need that same lock (for example to import Java classes through the
    module) while the holder waits for the load.  A thread that holds a lock marked with
    QoreModuleInnerLockHelper when it enters its outermost module load trips the assertion in
    this helper's constructor.  Taking a marked lock during a module load, inside this helper's
    scope, is legal.

    In non-debug builds this has no effect beyond the depth counter.

    @since %Qore 3.0
*/
class QoreModuleLoadLockHelper {
public:
    //! Marks the current thread as inside a module load; in debug builds, asserts that no module-inner lock is held when the outermost load starts
    DLLEXPORT QoreModuleLoadLockHelper();

    //! Marks the end of the module load started by the constructor
    DLLEXPORT ~QoreModuleLoadLockHelper();

    QoreModuleLoadLockHelper(const QoreModuleLoadLockHelper&) = delete;
    QoreModuleLoadLockHelper& operator=(const QoreModuleLoadLockHelper&) = delete;
};

//! RAII helper marking that the current thread holds a module-private lock that must not be held across a module load.
/** Modules use this to mark a private lock that code running inside a module load can take.
    Starting a module load while such a lock is held - whether directly or by triggering a module
    load anywhere in libqore - can deadlock against the thread loading the module, and in debug
    builds QoreModuleLoadLockHelper asserts that this does not happen.

    A marked lock taken while the thread is already inside a module load (within a
    QoreModuleLoadLockHelper scope) is allowed.

    In non-debug builds this is inert.

    @since %Qore 3.0
*/
class QoreModuleInnerLockHelper {
public:
    //! Marks a module-inner lock as held by the current thread
    DLLEXPORT QoreModuleInnerLockHelper();

    //! Marks a module-inner lock as released by the current thread
    DLLEXPORT ~QoreModuleInnerLockHelper();

    QoreModuleInnerLockHelper(const QoreModuleInnerLockHelper&) = delete;
    QoreModuleInnerLockHelper& operator=(const QoreModuleInnerLockHelper&) = delete;
};

static inline bool is_module_api_supported(int major, int minor) {
    for (unsigned i = 0; i < qore_mod_api_list_len; ++i)
        if (qore_mod_api_list[i].major == major && qore_mod_api_list[i].minor == minor)
        return true;
    return false;
}

//! The type of the ELF note of a binary module that holds its module flags (\c QORE_MODULE_FLAG_*), with the name \c "Qore"
/** @see QORE_MODULE_ISOLATED_DEPENDENCIES

    @since %Qore 3.0
*/
#define QORE_MODULE_FLAGS_NOTE_TYPE 0x464d4151
//! The module flag of a binary module whose library dependencies are isolated from those of other modules
/** @see QORE_MODULE_ISOLATED_DEPENDENCIES

    @since %Qore 3.0
*/
#define QORE_MODULE_FLAG_ISOLATED_DEPENDENCIES 1

//! @cond PRIVATE
#define QORE_MODULE_NOTE_STR2(x) #x
#define QORE_MODULE_NOTE_STR(x) QORE_MODULE_NOTE_STR2(x)
//! @endcond

//! Declares that a binary module is loaded with its library dependencies isolated from those of other modules
/** Put it once at file scope in one source file of the module, followed by a semicolon:
    @code{.cpp}
QORE_MODULE_ISOLATED_DEPENDENCIES;
    @endcode

    A binary module is otherwise loaded into the global symbol scope of the process (\c RTLD_GLOBAL), and the
    libraries that it depends on with it: when two modules depend on different versions of one library whose symbols
    are not versioned (two \c libprotobuf versions, for example, one of them loaded for another library), the dynamic
    linker binds the symbols of each version to the definitions of the version loaded first, and each version runs the
    other's code on its own data.

    The macro puts an ELF note (name \c "Qore", type QORE_MODULE_FLAGS_NOTE_TYPE, description the flag
    QORE_MODULE_FLAG_ISOLATED_DEPENDENCIES) in the module, which Qore reads before it maps the module.  On Linux with
    glibc, Qore opens such a module with \c RTLD_LOCAL|RTLD_DEEPBIND: the module and the libraries loaded for it bind
    to the definitions of their own dependencies first, and none of them is added to the global scope, so neither
    the libraries loaded for other modules bind to them nor they to those.  The module's own symbols are then not
    visible to other modules through the global scope: a module that publishes a C++ API to other modules (see
    qore/QoreModuleCppApi.h) is reached through its own handle and works isolated; one whose symbols other modules
    link against does not.

    It is not done, and the module is loaded as any other, where it cannot work: on other platforms (on macOS, dyld
    binds the libraries of a module with two-level namespaces, but coalesces the weak definitions of C++ - inline
    functions with static data, template static members - across all images of the process, which \c RTLD_LOCAL does
    not prevent, so two versions of a C++ library still share some of their code there), with another C library than
    glibc, and in a process in which the memory allocation functions (\c malloc(), \c operator \c new and their
    kin) are interposed (by a sanitizer or a preloaded allocator), as the module would allocate from the C library
    and free with the interposed allocator, in a process whose executable has copy relocations of the data of shared
    libraries (an executable not built with \c -fPIC that reads data of the Qore library, such as \c QCS_DEFAULT,
    has a copy of it, which the module would not see) or that takes the address of a function of the Qore library
    through a PLT entry (an executable that is not position-independent), and when the module file is already mapped
    in the process.
    See @ref module_isolated_dependencies for the details.  The module can find out with qore_module_dependencies_isolated(), and
    should refuse a conflict that it can detect (such as two versions of its library in the process) when it was not
    isolated.

    The macro expands to a declaration that defines nothing where the object files are not ELF.

    @since %Qore 3.0
*/
#if defined(__ELF__)
#define QORE_MODULE_ISOLATED_DEPENDENCIES __asm__( \
    ".pushsection .note.qore.module,\"a\",%note\n" \
    ".balign 4\n" \
    ".long 5\n" \
    ".long 4\n" \
    ".long " QORE_MODULE_NOTE_STR(QORE_MODULE_FLAGS_NOTE_TYPE) "\n" \
    ".asciz \"Qore\"\n" \
    ".balign 4\n" \
    ".long " QORE_MODULE_NOTE_STR(QORE_MODULE_FLAG_ISOLATED_DEPENDENCIES) "\n" \
    ".popsection\n")
#else
// a declaration, which C before C23 accepts as well as C++ (unlike static_assert), and which defines nothing
#define QORE_MODULE_ISOLATED_DEPENDENCIES extern int qore_module_isolated_dependencies_not_elf
#endif

//! Returns true if the binary module that contains the given address was loaded with its dependencies isolated
/** @param addr the address of a function or of data in the module (ex: of a static function of its own)

    @return true if the module declared QORE_MODULE_ISOLATED_DEPENDENCIES and Qore loaded it with its library
    dependencies isolated, false if not (always on platforms where it is not done)

    @since %Qore 3.0
*/
DLLEXPORT bool qore_module_dependencies_isolated(const void* addr);

//! defined if QORE_MODULE_ISOLATED_DEPENDENCIES and qore_module_dependencies_isolated() are available (qore#8402)
#define _QORE_HAS_MODULE_ISOLATED_DEPENDENCIES 1

#endif // _QORE_MODULEMANAGER_H
