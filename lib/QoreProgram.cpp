/*
    QoreProgram.cpp

    Program QoreObject Definition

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
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/Restrictions.h>
#include <qore/QoreCounter.h>
#include <qore/QoreSandboxManager.h>
#include <qore/ParseOptionMap.h>
#include <chrono>
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreClassList.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/DoWhileStatement.h"
#include "qore/intern/ExpressionStatement.h"
#include "qore/intern/ForEachStatement.h"
#include "qore/intern/ForStatement.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/IfStatement.h"
#include "qore/intern/QoreClosureParseNode.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/QoreAssignmentOperatorNode.h"
#include "qore/intern/QoreQuestionMarkOperatorNode.h"
#include "qore/intern/ReturnStatement.h"
#include "qore/intern/ScopedObjectCallNode.h"
#include "qore/intern/SwitchStatement.h"
#include "qore/intern/CaseNodeWithOperator.h"
#include "qore/intern/ThrowStatement.h"
#include "qore/intern/WhileStatement.h"
#include "qore/intern/VarRefNode.h"
#include "qore/intern/QC_Breakpoint.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreDir.h"
#include "qore/intern/QoreSerializable.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreSandboxProvenance.h"

#include <string>
#include <set>
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QorePendingClassIntern.h"
#include "qore/intern/QoreDiagnosticOutput.h"
#include <typeinfo>
#include <utility>
#include <vector>

extern bool threads_initialized;
#include <algorithm>
#include <functional>
#include <memory>
#include <condition_variable>
#include <new>
#include <map>
#include <optional>
#include <exception>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<ParseOptionMaps> pomaps_storage;
ParseOptionMaps& pomaps = pomaps_storage.value;

// the insertions into the value sets of the parse options are not under way when fork() copies the process
// (issue #6177; see SyncParseOptions)
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_parse_options_values_mutex_storage;
std::mutex& qore_parse_options_values_mutex = qore_parse_options_values_mutex_storage.value;
static QoreNeverDestroyed<QoreForkStdMutex> parse_options_values_fork_handler(qore_parse_options_values_mutex,
    QFLR_LEAF, "parse_options_values");

std::atomic<bool> qore_no_external_info_used{false};

// Optional callback invoked before program data is cleared (issue #4816)
// Can be used by modules to perform cleanup before namespace data is freed
// More than one module needs this notification, so it is a list; a single slot meant whichever
// module registered last silently disabled every other one.  Function-local statics avoid any
// dependency on static initialization order, since modules can register from their own init.
//
// The lock and the list are allocated once and deliberately never destroyed.  Programs are torn
// down from static destructors and atexit handlers while exit() runs, and objects with static
// storage duration are destroyed in reverse order of construction.  A module registers its
// callback from its module init function, which runs after the module's own static objects have
// already been registered for destruction, so a destructible container here would be destroyed
// first and then read by the very teardown it exists to serve: the read sees a freed buffer, the
// size still looks non-empty because the vector's members are untouched, and the call jumps to
// whatever now occupies that heap memory.  Immortal objects keep the list usable for the entire
// life of the process, which is what the previous single function-pointer slot got for free.
static QoreThreadLock& program_cleanup_lock() {
    static QoreThreadLock* l = new QoreThreadLock;
    return *l;
}

// the cleanup callback list can be used in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> program_cleanup_fork_handler(program_cleanup_lock(), QFLR_LEAF,
    "program_cleanup");

typedef std::vector<qore_program_cleanup_callback_t> program_cleanup_callback_list_t;

//! the registered callbacks; replaced, never changed, by a registration, so that a call takes the list with a reference
//! and needs no memory (it is made in the release of a Program whose construction failed, qore#8772)
static std::shared_ptr<const program_cleanup_callback_list_t>& program_cleanup_callbacks() {
    static std::shared_ptr<const program_cleanup_callback_list_t>* l
        = new std::shared_ptr<const program_cleanup_callback_list_t>(new program_cleanup_callback_list_t);
    return *l;
}

void qore_register_program_cleanup_callback(qore_program_cleanup_callback_t callback) {
    assert(callback);
    AutoLocker al(program_cleanup_lock());
    std::shared_ptr<const program_cleanup_callback_list_t>& l = program_cleanup_callbacks();
    // registering twice would both grow the list without bound and call the module back twice per
    // Program, so repeat registrations (ex: a module loaded again) are ignored
    if (std::find(l->begin(), l->end(), callback) == l->end()) {
        std::shared_ptr<program_cleanup_callback_list_t> nl = std::make_shared<program_cleanup_callback_list_t>(*l);
        nl->push_back(callback);
        l = std::move(nl);
    }
}

void qore_deregister_program_cleanup_callback(qore_program_cleanup_callback_t callback) {
    assert(callback);
    AutoLocker al(program_cleanup_lock());
    std::shared_ptr<const program_cleanup_callback_list_t>& l = program_cleanup_callbacks();
    program_cleanup_callback_list_t::const_iterator i = std::find(l->begin(), l->end(), callback);
    if (i != l->end()) {
        std::shared_ptr<program_cleanup_callback_list_t> nl = std::make_shared<program_cleanup_callback_list_t>(*l);
        nl->erase(nl->begin() + (i - l->begin()));
        l = std::move(nl);
    }
}

void qore_call_program_cleanup_callback(QoreProgram* pgm) {
    assert(pgm);
    // teardown reaches this from more than one place; the callbacks must run once per Program
    if (!qore_program_private::get(*pgm)->takeCleanupCallbackFlag()) {
        return;
    }
    // the list is taken with a reference and called outside the lock: a callback runs module code that must not be
    // serialized against registration, and must not be able to deadlock against it
    std::shared_ptr<const program_cleanup_callback_list_t> l;
    {
        AutoLocker al(program_cleanup_lock());
        l = program_cleanup_callbacks();
    }
    // each callback is called, also when one before it throws; the first exception is rethrown afterwards
    std::exception_ptr first;
    for (qore_program_cleanup_callback_t callback : *l) {
        try {
            callback(pgm);
        } catch (...) {
            if (!first) {
                first = std::current_exception();
            }
        }
    }
    if (first) {
        std::rethrow_exception(first);
    }
}

// note the number and order of the warnings has to correspond to those in QoreProgram.h
static const char* qore_warnings_l[] = {
    "warning-mask-unchanged",
    "duplicate-local-vars",
    "unknown-warning",
    "undeclared-var",
    "duplicate-global-vars",
    "unreachable-code",
    "non-existent-method-call",
    "invalid-operation",
    "call-with-type-errors",
    "return-value-ignored",
    "deprecated",
    "excess-args",
    "duplicate-hash-key",
    "unreferenced-variable",
    "duplicate-block-vars",
    "module-only",
    "broken-logic-precedence",
    "invalid-catch",
    "ambiguous-call-resolution",
    "ambiguous-overload",
    "non-exhaustive-switch",
    "language-traps",
    "unassigned-variable",
};
#define NUM_WARNINGS (sizeof(qore_warnings_l)/sizeof(const char* ))

void ParseOptionMaps::doMap(int64 code, const char* desc, const char* dom) {
    assert(pomap.find(code) == pomap.end());
    assert(pormap.find(desc) == pormap.end());
    pomap[code] = desc;
    pormap[desc] = code;

    if (dom) {
        assert(dommap.find(code) == dommap.end());
        assert(domrmap.find(desc) == domrmap.end());
        dommap[code] = dom;
        domrmap[dom] = code;
    }
}

namespace {
//! the parse options making up QORE_IR_REQUIRED_PARSE_OPTIONS, with the directives that set and clear them
struct IrRequiredParseOption {
    int64 code;
    const char* name;
    const char* directive;
};

constexpr IrRequiredParseOption ir_required_parse_options[] = {
    {PO_ALLOW_BARE_REFS, "PO_ALLOW_BARE_REFS", "%allow-bare-refs; cleared by %require-dollar and %old-style"},
    {PO_ASSUME_LOCAL, "PO_ASSUME_LOCAL", "%assume-local; cleared by %assume-global and %old-style"},
    {PO_REQUIRE_TYPES, "PO_REQUIRE_TYPES", "%require-types"},
    {PO_STRICT_ARGS, "PO_STRICT_ARGS", "%strict-args; cleared by %loose-args"},
    {PO_STRONG_ENCAPSULATION, "PO_STRONG_ENCAPSULATION", "%strong-encapsulation"},
};

constexpr int64 ir_required_parse_option_union() {
    int64 rv = 0;
    for (const IrRequiredParseOption& i : ir_required_parse_options) {
        rv |= i.code;
    }
    return rv;
}

// the description must name every required option
static_assert(ir_required_parse_option_union() == QORE_IR_REQUIRED_PARSE_OPTIONS,
    "ir_required_parse_options does not match QORE_IR_REQUIRED_PARSE_OPTIONS");
}

std::string qore_describe_missing_ir_parse_options(const QoreParseOptions& po) {
    std::string rv;
    for (const IrRequiredParseOption& i : ir_required_parse_options) {
        if ((po & QoreParseOptions(i.code)) == QoreParseOptions(i.code)) {
            continue;
        }
        if (!rv.empty()) {
            rv += ", ";
        }
        rv += i.name;
        rv += " (";
        rv += i.directive;
        rv += ")";
    }
    assert(rv.empty() == qore_parse_options_support_ir(po));
    return rv;
}

namespace {
//! a functional domain as named in a \c [dom=...] attribute list and a module's \c domains key
/** The names are those of the \c DOM_* constants and of the reflection API (getDomainStringList()); qore#5843
*/
struct SourceDomainName {
    const char* name;
    int64 dom;
    //! the parse option that restricts the domain, or that is required for an "allow" domain
    const char* po_name;
    //! true for domains that require a PO_ALLOW_* option instead of being restricted by a PO_NO_* option
    bool allow;
};

constexpr SourceDomainName source_domain_names[] = {
    {"DEFAULT", QDOM_DEFAULT, "PO_DEFAULT", false},
    {"PROCESS_CONTROL", QDOM_PROCESS, "PO_NO_PROCESS_CONTROL", false},
    {"NETWORK", QDOM_NETWORK, "PO_NO_NETWORK", false},
    {"EXTERNAL_PROCESS", QDOM_EXTERNAL_PROCESS, "PO_NO_EXTERNAL_PROCESS", false},
    {"FILESYSTEM", QDOM_FILESYSTEM, "PO_NO_FILESYSTEM", false},
    {"THREAD_CLASS", QDOM_THREAD_CLASS, "PO_NO_THREAD_CLASSES", false},
    {"THREAD_CONTROL", QDOM_THREAD_CONTROL, "PO_NO_THREAD_CONTROL", false},
    {"DATABASE", QDOM_DATABASE, "PO_NO_DATABASE", false},
    {"GUI", QDOM_GUI, "PO_NO_GUI", false},
    {"TERMINAL_IO", QDOM_TERMINAL_IO, "PO_NO_TERMINAL_IO", false},
    {"EXTERNAL_INFO", QDOM_EXTERNAL_INFO, "PO_NO_EXTERNAL_INFO", false},
    {"THREAD_INFO", QDOM_THREAD_INFO, "PO_NO_THREAD_INFO", false},
    {"LOCALE_CONTROL", QDOM_LOCALE_CONTROL, "PO_NO_LOCALE_CONTROL", false},
    {"MODULE", QDOM_MODULES, "PO_NO_MODULES", false},
    {"IN_MODULE", QDOM_IN_MODULE, "PO_IN_MODULE", false},
    {"EMBEDDED_LOGIC", QDOM_EMBEDDED_LOGIC, "PO_NO_EMBEDDED_LOGIC", false},
    {"REFLECTION", QDOM_REFLECTION, "PO_NO_REFLECTION", false},
    {"UNCONTROLLED_API", QDOM_UNCONTROLLED_API, "PO_NO_UNCONTROLLED_APIS", false},
    {"INJECTION", QDOM_INJECTION, "PO_ALLOW_INJECTION", true},
    {"DEBUGGER", QDOM_DEBUGGER, "PO_ALLOW_DEBUGGER", true},
};

//! other names accepted for a domain in Qore source: the names that qpp uses
constexpr SourceDomainName source_domain_aliases[] = {
    {"PROCESS", QDOM_PROCESS, "PO_NO_PROCESS_CONTROL", false},
    {"MODULES", QDOM_MODULES, "PO_NO_MODULES", false},
};

constexpr int64 source_domain_union() {
    int64 rv = 0;
    for (const SourceDomainName& i : source_domain_names) {
        rv |= i.dom;
    }
    return rv;
}

// every functional domain can be declared in Qore source
static_assert(source_domain_union() == QDOM_ALL, "source_domain_names does not match QDOM_ALL");
}

int64 qore_get_source_domain(const char* name) {
    assert(name);
    for (const SourceDomainName& i : source_domain_names) {
        if (!qore_ascii_strcasecmp(i.name, name)) {
            return i.dom;
        }
    }
    for (const SourceDomainName& i : source_domain_aliases) {
        if (!qore_ascii_strcasecmp(i.name, name)) {
            return i.dom;
        }
    }
    return -1;
}

std::string qore_get_source_domain_names(int64 dom) {
    std::string rv;
    for (const SourceDomainName& i : source_domain_names) {
        if (!i.dom || (dom & i.dom) != i.dom) {
            continue;
        }
        if (!rv.empty()) {
            rv += ',';
        }
        rv += i.name;
    }
    return rv;
}

std::string q_describe_functional_domains(int64 dom) {
    return qore_describe_source_domains(dom);
}

std::string qore_describe_source_domains(int64 dom) {
    std::string rv;
    for (const SourceDomainName& i : source_domain_names) {
        if (!i.dom || (dom & i.dom) != i.dom) {
            continue;
        }
        if (!rv.empty()) {
            rv += ", ";
        }
        rv += i.name;
        rv += i.allow ? " (requires " : " (restricted by ";
        rv += i.po_name;
        rv += ')';
    }
    return rv;
}

int64 qore_parse_options_denied_domains(const QoreParseOptions& po, int64 domain) {
    QoreParseOptions dom(domain);
    QoreParseOptions allow = dom & QoreParseOptions::POSITIVE_OPTIONS;
    return ((dom & ~QoreParseOptions::POSITIVE_OPTIONS & po) | (allow & ~po)).getLo();
}

ParseOptionMaps::ParseOptionMaps() {
    doMap(PO_NO_GLOBAL_VARS, "PO_NO_GLOBAL_VARS");
    doMap(PO_NO_SUBROUTINE_DEFS, "PO_NO_SUBROUTINE_DEFS");
    doMap(PO_NO_THREAD_CONTROL, "PO_NO_THREAD_CONTROL", "THREAD_CONTROL");
    doMap(PO_NO_THREAD_CLASSES, "PO_NO_THREAD_CLASSES", "THREAD_CLASS");
    doMap(PO_NO_TOP_LEVEL_STATEMENTS, "PO_NO_TOP_LEVEL_STATEMENTS");
    doMap(PO_ALLOW_REPARSE, "PO_ALLOW_REPARSE");
    doMap(PO_BROKEN_NARROWED_TYPES, "PO_BROKEN_NARROWED_TYPES");
    doMap(PO_NO_TYPEDEF, "PO_NO_TYPEDEF");
    doMap(PO_NO_ENUM, "PO_NO_ENUM", "ENUM");
    doMap(PO_NO_INHERIT_SYSTEM_CLASSES, "PO_NO_INHERIT_SYSTEM_CLASSES");
    doMap(PO_NO_INHERIT_USER_CLASSES, "PO_NO_INHERIT_USER_CLASSES");
    doMap(PO_NO_CHILD_PO_RESTRICTIONS, "PO_NO_CHILD_PO_RESTRICTIONS");
    doMap(PO_NO_EXTERNAL_PROCESS, "PO_NO_EXTERNAL_PROCESS", "EXTERNAL_PROCESS");
    doMap(PO_REQUIRE_OUR, "PO_REQUIRE_OUR");
    doMap(PO_NO_PROCESS_CONTROL, "PO_NO_PROCESS_CONTROL", "PROCESS_CONTROL");
    doMap(PO_NO_NETWORK, "PO_NO_NETWORK", "NETWORK");
    doMap(PO_NO_FILESYSTEM, "PO_NO_FILESYSTEM", "FILESYSTEM");
    doMap(PO_LOCK_WARNINGS, "PO_LOCK_WARNINGS");
    doMap(PO_NO_DATABASE, "PO_NO_DATABASE", "DATABASE");
    doMap(PO_NO_GUI, "PO_NO_GUI", "GUI");
    doMap(PO_NO_TERMINAL_IO, "PO_NO_TERMINAL_IO", "TERMINAL_IO");
    doMap(PO_REQUIRE_TYPES, "PO_REQUIRE_TYPES");
    doMap(PO_NO_EXTERNAL_INFO, "PO_NO_EXTERNAL_INFO", "EXTERNAL_INFO");
    doMap(PO_NO_THREAD_INFO, "PO_NO_THREAD_INFO", "THREAD_INFO");
    doMap(PO_NO_LOCALE_CONTROL, "PO_NO_LOCALE_CONTROL", "LOCALE_CONTROL");
    doMap(PO_REQUIRE_PROTOTYPES, "PO_REQUIRE_PROTOTYPES");
    doMap(PO_STRICT_ARGS, "PO_STRICT_ARGS");
    doMap(PO_ASSUME_LOCAL, "PO_ASSUME_LOCAL");
    doMap(PO_NO_MODULES, "PO_NO_MODULES", "MODULE");
    doMap(PO_NO_INHERIT_USER_FUNC_VARIANTS, "PO_NO_INHERIT_USER_FUNC_VARIANTS");
    doMap(PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS, "PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS");
    doMap(PO_NO_INHERIT_GLOBAL_VARS, "PO_NO_INHERIT_GLOBAL_VARS");
    doMap(PO_IN_MODULE, "PO_IN_MODULE");
    doMap(PO_NO_EMBEDDED_LOGIC, "PO_NO_EMBEDDED_LOGIC", "EMBEDDED_LOGIC");
    doMap(PO_STRICT_BOOLEAN_EVAL, "PO_STRICT_BOOLEAN_EVAL");
    doMap(PO_DEFAULT, "PO_DEFAULT");
    doMap(PO_ALLOW_BARE_REFS, "PO_ALLOW_BARE_REFS");
    doMap(PO_NO_THREADS, "PO_NO_THREADS");
    doMap(PO_NO_EXTERNAL_ACCESS, "PO_NO_EXTERNAL_ACCESS");
    doMap(PO_NO_IO, "PO_NO_IO");
    doMap(PO_LOCKDOWN, "PO_LOCKDOWN");
    doMap(PO_NEW_STYLE, "PO_NEW_STYLE");
    doMap(PO_ALLOW_INJECTION, "PO_ALLOW_INJECTION", "INJECTION");
    doMap(PO_NO_INHERIT_SYSTEM_CONSTANTS, "PO_NO_INHERIT_SYSTEM_CONSTANTS");
    doMap(PO_NO_INHERIT_USER_CONSTANTS, "PO_NO_INHERIT_USER_CONSTANTS");
    doMap(PO_BROKEN_LIST_PARSING, "PO_BROKEN_LIST_PARSING");
    doMap(PO_BROKEN_LOGIC_PRECEDENCE, "PO_BROKEN_LOGIC_PRECEDENCE");
    doMap(PO_BROKEN_INT_ASSIGNMENTS, "PO_BROKEN_INT_ASSIGNMENTS");
    doMap(PO_BROKEN_OPERATORS, "PO_BROKEN_OPERATORS");
    doMap(PO_BROKEN_LOOP_STATEMENT, "PO_BROKEN_LOOP_STATEMENT");
    doMap(PO_STRONG_ENCAPSULATION, "PO_STRONG_ENCAPSULATION");
    doMap(PO_BROKEN_REFERENCES, "PO_BROKEN_REFERENCES");
    doMap(PO_NO_UNCONTROLLED_APIS, "PO_NO_UNCONTROLLED_APIS", "UNCONTROLLED_API");
    // 46
    doMap(PO_NO_DEBUGGING, "PO_NO_DEBUGGING");
    // 47
    doMap(PO_NO_INHERIT_USER_HASHDECLS, "PO_NO_INHERIT_USER_HASHDECLS");
    // 48
    doMap(PO_NO_INHERIT_SYSTEM_HASHDECLS, "PO_NO_INHERIT_SYSTEM_HASHDECLS");
    // 49
    doMap(PO_ALLOW_WEAK_REFERENCES, "PO_ALLOW_WEAK_REFERENCES");
    // 51
    doMap(PO_ALLOW_DEBUGGER, "PO_ALLOW_DEBUGGER", "DEBUGGER");
    // 52
    doMap(PO_ALLOW_STATEMENT_NO_EFFECT, "PO_ALLOW_STATEMENT_NO_EFFECT");
    // 53
    doMap(PO_NO_REFLECTION, "PO_NO_REFLECTION", "REFLECTION");
    // 54
    doMap(PO_NO_TRANSIENT, "PO_NO_TRANSIENT");
    // 55
    doMap(PO_BROKEN_SPRINTF, "PO_BROKEN_SPRINTF");
    // 56
    doMap(PO_BROKEN_CAST, "PO_BROKEN_CAST");
    // 57
    doMap(PO_ALLOW_RETURNS, "PO_ALLOW_RETURNS");
    // 58
    doMap(PO_BROKEN_NAMESPACE_RESOLUTION, "PO_BROKEN_NAMESPACE_RESOLUTION");
    // 59
    doMap(PO_BROKEN_RANGE, "PO_BROKEN_RANGE");
    // 60
    doMap(PO_NO_INHERIT_PROGRAM_DATA, "PO_NO_INHERIT_PROGRAM_DATA");
    // 61
    doMap(PO_BROKEN_VARARGS, "PO_BROKEN_ELLIPSES");
    // 62
    doMap(PO_BROKEN_LIST_RANGE, "PO_BROKEN_LIST_RANGE");
    // 63
    doMap(PO_ENABLE_DEBUG, "PO_ENABLE_DEBUG");

#ifdef DEBUG
    // every bit of the 64-bit parse options has a name, so that a list of the names of the options of a Program
    // (Program::getParseOptionStringList()) and its parse defines cover all of them (qore#7878)
    for (unsigned bit = 0; bit < 64; ++bit) {
        assert(pomap.find(static_cast<int64>(uint64_t(1) << bit)) != pomap.end());
    }
#endif
}

// program serialization magic
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> ps_magic_storage("QOREPROG");
DLLLOCAL std::string& ps_magic = ps_magic_storage.value;

// program serialization constants
typedef unsigned char ps_code_t;
constexpr ps_code_t PSC_VERSION           = 1;
constexpr ps_code_t PSC_PARSE_WARN_OPTS   = 2;
constexpr ps_code_t PSC_PARSE_MODULES     = 3;
constexpr ps_code_t PSC_PGM_EXEC_STRINGS  = 4;
constexpr ps_code_t PSC_DEFINE_MAP        = 5;

// program serialization values
typedef unsigned char ps_char_t;
constexpr ps_char_t PSV_VERSION = 0;

QoreHashNode* ParseOptionMaps::getCodeToStringMap() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(stringTypeInfo), nullptr);

    QoreString key;
    for (auto& i : pomap) {
        key.clear();
        key.sprintf(QLLD, i.first);
        h->setKeyValue(key.c_str(), new QoreStringNode(i.second), nullptr);
    }

    return h.release();
}

QoreHashNode* ParseOptionMaps::getStringToCodeMap() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);

    for (auto& i : pormap) {
        ph->setKeyValueIntern(i.first, i.second);
    }

    return h.release();
}

QoreHashNode* ParseOptionMaps::getDomainToStringMap() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(stringTypeInfo), nullptr);

    QoreString key;
    for (auto& i : dommap) {
        key.clear();
        key.sprintf(QLLD, i.first);
        h->setKeyValue(key.c_str(), new QoreStringNode(i.second), nullptr);
    }

    return h.release();
}

QoreHashNode* ParseOptionMaps::getStringToDomainMap() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);

    for (auto& i : domrmap) {
        ph->setKeyValueIntern(i.first, i.second);
    }

    return h.release();
}

QoreListNode* parse_option_bitfield_to_string_list(int64 i, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);

    for (int p = 0; p < 64; ++p) {
        int64 v = (i & (1ll << p));
        if (v) {
            ParseOptionMaps::pomap_t::const_iterator pi = pomaps.pomap.find(v);
            if (pi == pomaps.pomap.end()) {
                xsink->raiseException("PARSE-OPTION-ERROR", "bit position %d (value: " QLLD ") is set in the value "
                    "but is not a valid parse option bit", p, v);
                return nullptr;
            }

            rv->push(new QoreStringNode(pi->second), xsink);
        }
    }

    return rv.release();
}

QoreListNode* domain_bitfield_to_string_list(int64 i, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);

    for (int p = 0; p < 64; ++p) {
        int64 v = (i & (1ll << p));
        if (v) {
            ParseOptionMaps::pomap_t::const_iterator pi = pomaps.dommap.find(v);
            if (pi == pomaps.dommap.end()) {
                xsink->raiseException("DOMAIN-ERROR", "bit position %d (value: " QLLD ") is set in the value but is "
                    "not a valid domain bit", p, v);
                return nullptr;
            }

            rv->push(new QoreStringNode(pi->second), xsink);
        }
    }

    return rv.release();
}

//public symbols
const char** qore_warnings = qore_warnings_l;
unsigned qore_num_warnings = NUM_WARNINGS;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::set<QoreProgram*>> qore_program_private_qore_program_set_storage;
qore_program_private::qore_program_set_t& qore_program_private::qore_program_set
    = qore_program_private_qore_program_set_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<qore_program_id_t, QoreProgram*>>
    qore_program_private_programid_to_program_map_storage;
qore_program_private::programid_to_program_map_t& qore_program_private::programid_to_program_map
    = qore_program_private_programid_to_program_map_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreRWLock> qore_program_private_lck_programMap_storage;
QoreRWLock& qore_program_private::lck_programMap = qore_program_private_lck_programMap_storage.value;
qore_program_id_t qore_program_private::programIdCounter = 1;

namespace {
//! the lock of the graph of parse lock waits (qore#5693); taken after a Program's plock, never before one
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> parse_wait_lock_storage;
QoreThreadLock& parse_wait_lock = parse_wait_lock_storage.value;
//! the graph of parse lock waits: the Program whose parse lock each thread waits for, by TID; under parse_wait_lock
/** An entry is set and cleared by its own thread in qore_program_private::waitForParseLock(), which the Program's
    caller keeps alive while it runs
*/
qore_program_private* parse_waits[MAX_QORE_THREADS];
}

namespace {
//! The entry of a waiting thread in the graph of parse lock waits; removed at the latest when it goes out of scope
/** Added and removed with the Program's plock and parse_wait_lock held; the destructor runs with plock held (see
    qore_program_private::waitForParseLock()), so that no exception can leave the entry of a thread that no longer
    waits in the graph
*/
class ParseWaitEntry {
public:
    ParseWaitEntry(qore_program_private* pp, int tid) : pp(pp), tid(tid) {
    }

    ~ParseWaitEntry() {
        if (added) {
            AutoLocker al(parse_wait_lock);
            removeIntern();
        }
    }

    //! adds the entry; parse_wait_lock is held
    void addIntern() {
        assert(!added && !parse_waits[tid]);
        parse_waits[tid] = pp;
        ++pp->parse_lock_waiters;
        added = true;
    }

    //! removes the entry if it was added; parse_wait_lock is held
    void removeIntern() {
        if (added) {
            assert(parse_waits[tid] == pp);
            parse_waits[tid] = nullptr;
            assert(pp->parse_lock_waiters);
            --pp->parse_lock_waiters;
            added = false;
        }
    }

    bool isAdded() const {
        return added;
    }

private:
    qore_program_private* pp;
    int tid;
    bool added = false;
};
}

//! raises the exception for a parse lock wait that would close a cycle of waits
static void raise_parse_wait_cycle(ExceptionSink* xsink, int owner, int tid) {
    xsink->raiseException("PROGRAM-ERROR", "cannot wait for the parse lock of the Program, which is held by TID %d: "
        "that thread waits, directly or through other threads, for a parse lock that this thread (TID %d) holds, so "
        "the wait would never end", owner, tid);
}

int qore_program_private::waitForParseLock(int tid, ExceptionSink* xsink) {
    // a thread unknown to Qore cannot be registered, nor be part of a cycle that a registered thread sees
    ParseWaitEntry entry(this, tid);
    if (tid >= 0 && tid < MAX_QORE_THREADS) {
        bool refuse = false;
        {
            AutoLocker al(parse_wait_lock);
            // the cycle is complete only once its last wait is registered, so the thread that would close it sees it
            if (parseWaitClosesCycleIntern(tid)) {
                if (xsink) {
                    refuse = true;
                } else {
                    // a wait without an exception sink cannot be refused: its entry is added in this critical
                    // section, so the waits of the cycle that can be refused see the cycle when they check it before
                    // they block, and those that are blocked already are woken to check it (see below)
                    wakeParseWaitCycleIntern(tid);
                }
            }
            if (!refuse) {
                entry.addIntern();
            }
        }
        // the exception is raised without the lock of the graph: it reads the locations of the call stack, which
        // locks the Programs of the stack
        if (refuse) {
            raise_parse_wait_cycle(xsink, parse_tid, tid);
            return -1;
        }
    }

    //! what the check made before each block needs
    struct CycleCheck {
        qore_program_private* pp;
        int tid;
        ParseWaitEntry* entry;
        bool cycle;
    } check = {this, tid, &entry, false};
    // called with plock held after the wait is registered for a wakeup and before the thread blocks: a wait without
    // an exception sink that closes a cycle later either is seen here or wakes this one (see
    // QoreCondition::waitWithInterrupt()); a wait that sees the cycle leaves the graph in the same critical section,
    // so that the other waits of the cycle find it broken and only this one is refused
    auto before_block = [] (void* arg) -> int {
        CycleCheck* c = static_cast<CycleCheck*>(arg);
        AutoLocker al(parse_wait_lock);
        if (!c->pp->parseWaitClosesCycleIntern(c->tid)) {
            return 0;
        }
        c->entry->removeIntern();
        c->cycle = true;
        return 1;
    };

    int rc = 0;
    while (parse_tid != -1 && parse_tid != tid && !ptid) {
        ++thread_waiting;
        if (xsink) {
            // a cancellation point; see "Condition waits" in design/cooperative-cancellation.md
            if (qore_condition_ops(pcond).waitWithInterrupt(plock, xsink, "parse lock wait", entry.isAdded() ? +before_block : nullptr,
                    &check) == QORE_COND_RESULT_INTERRUPTED) {
                rc = -1;
            }
        } else {
            pcond.wait(plock);
        }
        --thread_waiting;
        if (check.cycle) {
            raise_parse_wait_cycle(xsink, parse_tid, tid);
            rc = -1;
        }
        if (rc) {
            break;
        }
    }
    return rc;
}

void qore_program_private::wakeParseWaitCycleIntern(int tid) const {
    // the chain is a cycle back to this thread (see parseWaitClosesCycleIntern()); each thread in it but this one
    // waits.  Waking never blocks (see QoreThreadList::wakeCondWaiter()); a wait that is not registered for a wakeup
    // (it has no exception sink, or waits while cancellation is deferred) is not woken
    int owner = parse_tid;
    for (unsigned i = 0; i < MAX_QORE_THREADS && owner != tid; ++i) {
        assert(owner >= 0 && owner < MAX_QORE_THREADS && parse_waits[owner]);
        thread_list.wakeCondWaiter(owner, true);
        owner = parse_waits[owner]->parse_tid;
    }
}

#ifdef DEBUG
bool qore_program_private::dbgParseWaitRegistered(int tid) {
    AutoLocker al(parse_wait_lock);
    return tid >= 0 && tid < MAX_QORE_THREADS && parse_waits[tid];
}
#endif

void qore_program_private::setParseTidWithWaitersIntern(int tid) {
    AutoLocker al(parse_wait_lock);
    parse_tid = tid;
}

bool qore_program_private::parseWaitClosesCycleIntern(int tid) const {
    // the owner of this Program's lock is stable under plock; that of each Program in the chain is stable under
    // parse_wait_lock, as a thread waits for it (see setParseTidIntern()).  The chain is followed at most once
    // through every thread: a cycle that does not include this thread (closed by waits without an exception sink,
    // which are not refused) ends it as well
    int owner = parse_tid;
    for (unsigned i = 0; i < MAX_QORE_THREADS; ++i) {
        if (owner == tid) {
            return true;
        }
        if (owner < 0 || owner >= MAX_QORE_THREADS) {
            return false;
        }
        const qore_program_private* next = parse_waits[owner];
        if (!next) {
            return false;
        }
        owner = next->parse_tid;
    }
    return false;
}

void qore_program_private::clearRemainingPrograms() {
    // the Programs are cleared one at a time, oldest first, and the registry is scanned again after each one: a
    // Program that an older one holds (a child Program in a global variable of its parent, for example) is cleared
    // when the older one releases it, as when its owner deletes the older one, so the objects of the child that the
    // parent holds are destroyed while the child still has its data; a Program that a destructor creates while the
    // Programs are cleared is cleared as well (its ID is higher than any cleared before it).  The IDs of the Programs
    // are never reused, so each one is cleared once
    ExceptionSink xsink;
    qore_program_id_t last_id = 0;
    while (true) {
        QoreProgram* p = nullptr;
        {
            QoreAutoRWReadLocker al(&lck_programMap);
            for (QoreProgram* i : qore_program_set) {
                // a Program without references is skipped: no reference can be taken to it; it has been cleared if
                // its last reference was released with an exception sink (see clear()), and otherwise it is never
                // cleared: its namespaces keep it allocated (see QoreProgram::deref(), qore#8902); its references
                // cannot drop to zero meanwhile, as that needs the write lock (see derefUnregister())
                qore_program_id_t id = i->priv->programId;
                if (id > last_id && i->reference_count() > 0 && (!p || id < p->priv->programId)) {
                    p = i;
                }
            }
            if (!p) {
                break;
            }
            // a reference of its own while it is cleared: no reference of the owner is released
            p->ref();
        }
        last_id = p->priv->programId;
        printd(5, "qore_program_private::clearRemainingPrograms() clearing pgm: %p pgmid: " QLLD "\n", p,
            (int64)last_id);
        p->priv->waitForTerminationAndClear(&xsink);
        // the owner's references keep the Program; if the Program has lost them while it was cleared, it is released
        // here as by any other last reference
        p->deref(&xsink);
        // each Program's exceptions are reported with it
        xsink.handleExceptions();
    }
}

#ifdef DEBUG
namespace {
//! the destructions of Programs, for dbgWaitProgramDestroyed(); a leaf lock, taken with the registry lock held
struct QoreProgramDestroyedGate {
    std::mutex m;
    std::condition_variable cv;
    uint64_t gen = 0;
    //! ranks after lck_programMap (QFLR_LEAF) because ~qore_program_private() calls dbgProgramDestroyed() under it
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_DEBUG_REGISTRIES, "program_destroyed_gate", QFLM_ACQUIRE, {&cv}};
};

// never destroyed: Programs are destroyed while static objects are destroyed (no function-local init guard)
static QoreNeverDestroyed<QoreProgramDestroyedGate> program_destroyed_gate_storage;

QoreProgramDestroyedGate& program_destroyed_gate() {
    return program_destroyed_gate_storage.value;
}
}

void qore_program_private::dbgProgramDestroyed() {
    QoreProgramDestroyedGate& g = program_destroyed_gate();
    std::lock_guard<std::mutex> lg(g.m);
    ++g.gen;
    g.cv.notify_all();
}

std::mutex& qore_program_private::dbgGetDestroyedGateMutex() {
    return program_destroyed_gate().m;
}

bool qore_program_private::dbgWaitProgramDestroyed(qore_program_id_t id, int64 timeout_ms) {
    QoreProgramDestroyedGate& g = program_destroyed_gate();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        uint64_t gen;
        {
            std::lock_guard<std::mutex> lg(g.m);
            gen = g.gen;
        }
        // the registry lock is not taken with the gate's lock held
        if (!dbgIsLiveProgram(id)) {
            return true;
        }
        std::unique_lock<std::mutex> l(g.m);
        if (!g.cv.wait_until(l, deadline, [&g, gen]() { return g.gen != gen; })) {
            return false;
        }
    }
}

bool qore_program_private::dbgIsLiveProgram(qore_program_id_t id) {
    QoreAutoRWReadLocker al(&lck_programMap);
    for (QoreProgram* p : qore_program_set) {
        if (p->priv->programId == id) {
            return true;
        }
    }
    return false;
}

size_t qore_program_private::dbgGetLiveProgramCount() {
    QoreAutoRWReadLocker al(&lck_programMap);
    return qore_program_set.size();
}
#endif

void qore_queue_private::fixupOutputAfterFork() {
    // the first use of the queue in this process: the handlers of the locks of objects have released theirs already.  A
    // queue that a thread of the parent was changing is given up; the captured output belongs to the parent, so the queue
    // of the child is deleted then instead of being in an error state
    if (renew()) {
        err.clear();
        setLenIntern(Queue_Deleted);
    }
}

void qore_program_private::fixupAfterFork(int tid, ThreadProgramData* tpd) {
    // Captured output belongs to the parent. Reset the copied mutex for destruction, and repair the queue
    // before the thread hub (which can share it) or the owner's Queue destructor can use its child copy.
    if (Queue* queue = output_queue.load(std::memory_order_acquire)) {
        inherited_output = true;
        new (&output_lock) std::mutex();
        qore_queue_private::get(*queue)->fixupOutputAfterFork();
    }
    plock.reinitAfterFork(&ma_recursive);
    qore_condition_ops(pcond).reinitAfterFork();
    // a thread of the parent that created or destroyed a variant of the Program's code can have held it; the list
    // that it protects is consistent, as it is changed under the stripe lock as well (see recordLock())
    new (&user_variant_lock) std::mutex();
    // a leaf lock held briefly by the changes and checks of the parse options; a thread of the parent can have held it
    new (&po_mutex) std::mutex();
    // the leaf lock of the data breakpoints (qore#5565)
    data_watches.fixupAfterFork();
    // the copies of the external data made by the parent's other threads do not go on in the child, and its waiters
    // do not exist there
    ext_copy_count = getOwnExtDataCopies();
    ext_copy_waiting = 0;
    qore_condition_ops(ext_copy_cond).reinitAfterFork();
    // the thread counts keep only the forking thread; the containers of the Program's threads are consistent here, as
    // fork() waited for every change of them in progress (see qore_program_private_base::thread_container_shards),
    // and they are changed without the stripe lock, as only this thread exists
    unsigned own = 0;
    ptid_map_t::iterator i = tidmap.find(tid);
    if (i != tidmap.end()) {
        own = i->second;
    }
    tidmap.clear();
    foreign_tids.clear();
    if (own) {
        tidmap[tid] = own;
        if (q_thread_is_foreign()) {
            foreign_tids.insert(tid);
        }
    }
    thread_count = own;
    thread_waiting = 0;
    // the fast entries of the parent's other threads do not exist in the child (their records are not in the child's
    // registry, see QoreFastEntryRegistryForkHandler), nor do the threads that waited for them; the forking thread's
    // adopted entry is counted in its share above (erased without allocating)
    for (std::set<int>::iterator fi = fast_adopted.begin(); fi != fast_adopted.end();) {
        if (*fi == tid) {
            ++fi;
        } else {
            fi = fast_adopted.erase(fi);
        }
    }
    fast_watchers = 0;
    // the holds of the parent's other threads, which do not exist in the child
    compile_holds = 0;
    // the background threads of the parent other than the forking thread do not exist in the child; a Program forked
    // while it was being constructed, after it was registered, has no hub yet
    if (thread_hub) {
        thread_hub->forkChild(tid, ++activity_gen, !own);
    }
    if (parse_tid != tid) {
        // a thread of the parent was parsing; the parse does not go on in the child, nor does its commit
        parse_count = 0;
        parse_tid = -1;
        commit_entry_restricted = false;
        commit_restricted_caller = false;
        commit_initializing = false;
        rollback_in_progress = false;
    }
    // the other threads of the parent do not exist in the child, whose TIDs can be given to other threads
    // (erased without allocating)
    for (std::set<int>::iterator i = parse_tids.begin(); i != parse_tids.end();) {
        if (*i == tid) {
            ++i;
        } else {
            i = parse_tids.erase(i);
        }
    }
    // the threads that waited for the parse lock do not exist in the child (see fixupAllAfterFork())
    parse_lock_waiters = 0;
    // new fast entries are made again unless one of the reasons that remain in the child closes them
    updateFastClosedIntern();
    tlock.reinitAfterFork();
    qore_condition_ops(tcond).reinitAfterFork();
    twaiting = 0;
    // the private-data visitors of the parent's other threads do not exist in the child (qore#10067)
    values_visitors = 0;
    qore_condition_ops(values_cond).reinitAfterFork();
    if (tclear && tclear != tid) {
        tclear = 0;
    }
    // per-Program leaf locks whose containers are mutated under the stripe lock (see recordLock(); qore#10067)
    new (&process_info_parked_lock) std::mutex();
    new (&handle_lock) std::mutex();
    module_path_lock.reinitAfterFork();
    new (&temp_dir_lock) std::mutex();
    new (&aot_without_debugging_lock) std::mutex();
    new (&dset_lock) std::mutex();
    // the Program data of the parent's other threads remains recorded in the Program, and the Program's teardown in
    // the child uses it; its lock can be held by its thread or by a thread that tore down another Program, and the
    // records that it protects are consistent, as they are changed under the stripe lock (see recordLock())
    for (auto& i : pgm_data_map) {
        if (i.first != tpd) {
            i.first->reinitLockAfterFork();
        }
    }
    tld_lock.reinitAfterFork();
    sm_lock.reinitAfterFork();
    qore_rwlock_ops(featureLock).reinitAfterFork();
    new (&runtime_metadata_lock) std::recursive_mutex();
    pwo.parse_options.reinitAfterFork();
    // a leaf lock held briefly while an expression is added, removed or looked up; the set is consistent, as it is
    // changed under the stripe lock as well (see recordLock())
    new (&exp_set_lock) std::mutex();
    ir_fallback_lock.reinitAfterFork();
    plugin_fallback_lock.reinitAfterFork();
    // the calls into the debug program in progress in the parent's other threads do not go on in the child
    qore_counter_ops(debug_program_counter).reinitAfterFork(
        static_cast<int>(QoreForkCountedHold::countOwn(&debug_program_counter)));
    qore_rwlock_ops(lck_breakpoint).reinitAfterFork();
    // the thread data of the parent's other threads remains registered; its lock can be held by its thread
    for (ThreadProgramData* i : tld_registry) {
        if (i != tpd) {
            i->reinitLockAfterFork();
        }
    }
    // the runtime namespace lock of the root namespace can be held by a vanished parent thread (for example, a thread
    // entering a class's namespace or clearing the Program); reinitialize it so writers in the child (including
    // ~qore_root_ns_private()) do not deadlock on vanished readers (qore#8155)
    if (RootNS) {
        qore_root_ns_private::get(*RootNS)->fixupAfterFork(tid);
    }
}

namespace {
//! the debug programs, for qore_program_private::fixupAllAfterFork(); protected by the Program registry lock
std::set<qore_debug_program_private*>* qore_debug_program_set = nullptr;
}

void qore_program_private::registerDebugProgram(qore_debug_program_private* dp) {
    QoreAutoRWWriteLocker al(&lck_programMap);
    if (!qore_debug_program_set) {
        qore_debug_program_set = new std::set<qore_debug_program_private*>;
    }
    qore_debug_program_set->insert(dp);
}

void qore_program_private::unregisterDebugProgram(qore_debug_program_private* dp) {
    QoreAutoRWWriteLocker al(&lck_programMap);
    assert(qore_debug_program_set);
    qore_debug_program_set->erase(dp);
}

void qore_program_private::fixupAllAfterFork(int tid, ThreadProgramData* tpd) {
    // the graph of parse lock waits: only the forking thread exists in the child, and it was not waiting; a thread of
    // the parent could hold its lock
    parse_wait_lock.reinitAfterFork();
    std::fill(std::begin(parse_waits), std::end(parse_waits), nullptr);
    // the forking thread's own Program data can be locked by another thread that tore down a Program of the thread;
    // the forking thread itself never holds the lock across fork()
    if (tpd) {
        tpd->reinitLockAfterFork();
    }
    // all instances, also those whose last reference has been released and that are being destroyed
    for (QoreProgram* p : qore_program_set) {
        qore_program_private* pp = qore_program_private::get(*p);
        pp->fixupAfterFork(tid, tpd);
    }
    // the static system namespace is not owned by a Program in qore_program_set, but newProgram() copies from it
    // under its runtime namespace read lock
    if (staticSystemNamespace) {
        qore_root_ns_private::get(*staticSystemNamespace)->fixupAfterFork(tid);
    }
    // every debug program, once, also one that is attached to no Program (issue #6404)
    if (qore_debug_program_set) {
        for (qore_debug_program_private* dp : *qore_debug_program_set) {
            dp->fixupAfterFork();
        }
    }
#ifdef DEBUG
    qore_dbg_debug_call_gap_fixup_after_fork();
#endif
}

void qore_program_private::getUserFeaturesOfProgramsWithData(strset_t& features) {
    QoreAutoRWReadLocker al(&lck_programMap);
    for (QoreProgram* p : qore_program_set) {
        qore_program_private* pp = qore_program_private::get(*p);
        // only the teardown thread runs Qore code now, so ns_vars, which is set when the data is cleared, can be read
        // unlocked
        if (pp->ns_vars) {
            continue;
        }
        QoreSafeRWReadLocker rl(pp->featureLock);
        features.insert(pp->userFeatureList.begin(), pp->userFeatureList.end());
    }
}

namespace {
//! the fork handler of the Program registry: the Programs are made consistent in the child (see
//! qore_program_private::fixupAfterFork())
class QoreProgramRegistryForkHandler : public QoreForkHandler {
public:
    QoreProgramRegistryForkHandler() : QoreForkHandler(QFLR_LEAF, "program_registry") {
    }

    void prepare() noexcept override {
        qore_program_private::getProgramMapLock().wrlock();
    }

    void parent() noexcept override {
        qore_program_private::getProgramMapLock().unlock();
    }

    void child() noexcept override {
        ThreadProgramData* tpd = get_thread_program_data_if_any();
        qore_program_private::fixupAllAfterFork(qore_fork_get_tid(), tpd);
        qore_rwlock_ops(qore_program_private::getProgramMapLock()).reinitAfterFork();
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<QoreProgramRegistryForkHandler> program_registry_fork_handler;

//! the fork handler of the stripe locks of the Programs' thread containers, which are leaf locks never held together
//! (see qore_program_private_base::thread_container_shards and QoreForkHandlers.h)
/** Registered after the Program registry's handler, so that its child handler runs before the registry's, which
    makes the Programs consistent in the child (fixupAllAfterFork())
*/
class ProgramThreadContainersForkHandler : public QoreForkHandler {
public:
    static constexpr unsigned count = 1u << qore_program_private_base::ThreadContainerShardBits;

    ProgramThreadContainersForkHandler() : QoreForkHandler(QFLR_LEAF, "program_thread_containers") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (auto& shard : qore_program_private_base::thread_container_shards) {
                shard.lock.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (unsigned i = count; i; --i) {
                qore_program_private_base::thread_container_shards[i - 1].lock.unlock();
            }
        }
    }

    void child() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            // acquired by this thread in prepare(): plain mutexes, which this thread releases in the child
            for (unsigned i = count; i; --i) {
                qore_program_private_base::thread_container_shards[i - 1].lock.unlock();
            }
            return;
        }
        // not acquired before fork(): a lock can be held by a thread that does not exist in the child
        for (auto& shard : qore_program_private_base::thread_container_shards) {
            new (&shard.lock) std::mutex();
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<ProgramThreadContainersForkHandler> program_thread_containers_fork_handler;
}

// never destroyed: code run at exit can use it (qore#8518)
static QoreNeverDestroyed<qore_program_private_base::ThreadContainerShard[
    1u << qore_program_private_base::ThreadContainerShardBits]> thread_container_shards_storage;
qore_program_private_base::ThreadContainerShard
    (&qore_program_private_base::thread_container_shards)[1u << ThreadContainerShardBits]
    = thread_container_shards_storage.value;

void qore_set_program_parse_diagnostics_accumulated(QoreProgram& pgm) {
    qore_program_private::get(pgm)->setParseDiagnosticsAccumulated();
}

bool qore_get_exception_parse_diagnostic(const QoreException& e, QoreDiagnostic& diag) {
    if (!e.diagnostic_pgm_id || e.diagnostic_index < 0) {
        return false;
    }
    QoreProgram* pgm = qore_program_private::getReferencedProgram(e.diagnostic_pgm_id);
    if (!pgm) {
        return false;
    }
    bool rv = false;
    {
        qore_program_private* pp = qore_program_private::get(*pgm);
        if (pp->accumulate_diagnostics && e.diagnostic_gen == pp->diagnostics_gen
                && static_cast<size_t>(e.diagnostic_index) < pp->diagnostics.size()) {
            diag = pp->diagnostics[e.diagnostic_index];
            rv = true;
        }
    }
    ExceptionSink xsink;
    pgm->deref(&xsink);
    xsink.clear();
    return rv;
}

QoreStringNode* qore_get_caller_temp_dir() {
    // the borrower's Program for a host Program called for code restricted from external information (qore#7678)
    QoreProgram* pgm = qore_get_information_calling_program();
    return pgm ? qore_program_private::get(*pgm)->getTempDir() : nullptr;
}

qore_program_private::CallerCreationRestrictions qore_program_private::getCallerCreationRestrictions() {
    CallerCreationRestrictions cr;
    if (qore_caller_program_creation_restrictions(cr.restrictions, cr.lock)) {
        // the calling code cannot be resolved: the Program has every restriction (fails closed)
        cr.restrictions = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
            & ~QoreParseOptions(PO_IN_MODULE);
        cr.positive = QoreParseOptions();
        cr.lock = true;
        cr.restrict_positive = true;
        cr.failed = true;
        return cr;
    }
    // during a lent Program call, positive/allow options (PO_ALLOW_DEBUGGER, PO_ALLOW_INJECTION,
    // ALLOW_OPAQUE_REFERENCES, etc.) are granted only if every borrower in the lent-call chain allows them
    // (failing closed if a borrower is unknown or a lent record could not be pushed; qore#9559)
    QoreParseOptions lent_positive;
    bool lent_info = false;
    bool lent_full_lock = true;
    bool lent_lacks_debugger = false;
    if (qore_lent_call_positive_options(lent_positive, lent_info, lent_full_lock, lent_lacks_debugger)) {
        cr.positive = lent_positive;
        cr.restrict_positive = true;
        // a chain whose records are all debugger-only records restricts only the debugger: the Program cannot get
        // the options that make it hold the DEBUGGER domain, and its other options are not locked (qore#8782)
        if (lent_full_lock) {
            cr.lock = true;
        } else if (lent_lacks_debugger) {
            cr.debugger_lock = true;
        }
        // not in a call whose only records are debugger-only, which restricts the debugger, not external information
        // (qore#8782)
        if (lent_info) {
            cr.restrictions |= QoreParseOptions(PO_NO_EXTERNAL_INFO);
        }
    }
    return cr;
}

thread_local constinit const qore_program_private::CallerCreationRestrictions*
    qore_program_private::precomputed_cr = nullptr;

int qore_program_private::checkCallerParseRestrictions(ExceptionSink* xsink) {
    // each parse, commit and rollback for the calling code counts as a call of user code
    if (check_user_call(xsink)) {
        return -1;
    }
    QoreParseOptions restrictions;
    bool lock;
    if (qore_caller_program_creation_restrictions(restrictions, lock)) {
        xsink->raiseException("PROGRAM-ERROR", "the restrictions of the calling code could not be resolved, so no code "
            "can be parsed in the Program for it");
        return -1;
    }
    if (!restrictions) {
        return 0;
    }
    // the Program of a library module that its header trusts with uncontrolled APIs is relieved of the restriction
    // classes of uncontrolled APIs that it has; code that restricted code has parsed in it would get that relief, so
    // the classes of the calling code count as PO_NO_UNCONTROLLED_APIS, which such a Program does not have
    // (qore#7832)
    if ((module_trusted_dom & QDOM_UNCONTROLLED_API)
            && (restrictions.getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)) {
        restrictions |= QoreParseOptions(PO_NO_UNCONTROLLED_APIS);
    }
    {
        // the check and the lock are one step with the changes of the options that are checked against the lock: the
        // write lock before po_mutex (see po_mutex)
        std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
        std::lock_guard<std::mutex> po_guard(po_mutex);
        // not if the calling code has restrictions that the Program's own options lack
        if (!(restrictions & ~pwo.parse_options.loadShared())) {
            // the code parsed for the calling code runs with the options of the Program: they keep the restrictions
            // that the parse was checked against for good, as for a Program that such code creates; the Program of a
            // module that was not locked before keeps its own syntax options, as with the lock of its loader
            // (lockModuleCallerRestrictions())
            if (!po_locked && module_program.load(std::memory_order_acquire)) {
                po_module_caller_lock = true;
            }
            locked_restrictions |= restrictions;
            // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
            qore_note_program_debugger_lack();
            po_locked = true;
            return 0;
        }
    }
    // raised without po_mutex, as raising an exception takes other locks
    xsink->raiseException("PROGRAM-ERROR", "the calling code has functional-domain restrictions that the Program does "
        "not have, so no code can be parsed in the Program for it");
    return -1;
}

qore_program_private::CallerCreationRestrictions qore_program_private::takeCallerCreationRestrictions() {
    if (precomputed_cr) {
        // only this Program uses them: a Program that its construction creates resolves its own
        CallerCreationRestrictions cr = *precomputed_cr;
        precomputed_cr = nullptr;
        return cr;
    }
    return getCallerCreationRestrictions();
}

#ifdef DEBUG
namespace {
//! the point where qore_dbg_fail_next_program_construction() makes the next construction of a Program in the thread
//! fail, or -1
thread_local int64 qore_dbg_fail_program_construction_point = -1;
//! the times that the point is still to be reached before it fails
thread_local int64 qore_dbg_fail_program_construction_count = 0;
}

//! Returns true once if qore_dbg_fail_next_program_construction() armed the current construction at \a point and the
//! point is reached for the armed time, and disarms it then
static bool qore_dbg_program_construction_fails_now(int64 point) {
    if (qore_dbg_fail_program_construction_point != point || --qore_dbg_fail_program_construction_count > 0) {
        return false;
    }
    qore_dbg_fail_program_construction_point = -1;
    return true;
}

void qore_dbg_fail_next_program_construction(int64 point, int64 n) {
    qore_dbg_fail_program_construction_point = point;
    qore_dbg_fail_program_construction_count = n;
}

int64 qore_dbg_program_family_members(QoreProgram* pgm) {
    qore_program_private* root = qore_program_private::get(*pgm)->tld_root.load(std::memory_order_acquire);
    AutoLocker al(root->tld_lock);
    return static_cast<int64>(root->tld_members.size());
}
#endif

qore_program_private::qore_program_private(QoreProgram* n_pgm, const QoreParseOptions& n_parse_options,
        QoreProgram* p_pgm, const QoreParseOptions* p_parse_options, ExceptionSink* xsink,
        const CallerCreationRestrictions& cr)
        : qore_program_private_base(n_pgm, applyCallerCreationRestrictions(n_parse_options, cr), p_pgm,
            p_parse_options, cr.restrict_positive ? &cr.positive : nullptr) {
    // a Program that cannot be constructed (std::bad_alloc) leaves the registry, where it could otherwise be found
    // after it has been freed, and releases its sandbox managers, its thread hub and what the base made, whatever
    // fails: the destructor does not run; the base's destructor makes it leave the thread-local data family of its
    // parent (qore#8772)
    try {
        // a Program created while restricted code is on the call stack, by whatever code (module or library code that
        // the restricted code called, a thread or task that it started, a callback that it gave), takes and locks the
        // restrictions of that code, as a Program that the code creates itself does (qore#7860); the base has them
        // already, as the options that it was created with
        if (cr.lock) {
            assert((pwo.parse_options.loadShared() & cr.restrictions) == cr.restrictions);
            pwo.parse_options &= ~QoreParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
            locked_restrictions |= cr.restrictions;
            // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
            qore_note_program_debugger_lack();
            po_locked = true;
        }
        // a Program created in a lent call for a chain with a borrower that does not hold the DEBUGGER domain cannot
        // get the options that make it hold the domain, and does not hold it (qore#8782); the positive options that it
        // was given lack them already (qore_lent_call_positive_options())
        if (cr.debugger_lock) {
            pwo.parse_options &= ~debuggerDomainOptions();
            qore_note_program_debugger_lack();
            po_debugger_locked.store(true, std::memory_order_release);
        }
        // a Program created with no Program running is a host Program, whose code is not restricted for time zones
        // (QoreTimeZoneManager::callerRestricted())
        tz_host = !qore_thread_current_program_if_any();
        // the Program takes the temporary directory of the Program whose own code creates it, so that code given a
        // directory cannot leave it by creating a Program (qore#7656); a Program that module code creates takes none:
        // the module keeps it for all of its callers, so the directory of the caller that happened to create it would
        // be used for the others' files; neither does a module's own Program
        if (!n_parse_options.hasAny(QoreParseOptions(PO_IN_MODULE))) {
            QoreProgram* creator = qore_get_calling_program();
            if (creator && creator == qore_thread_current_program_if_any()) {
                qore_program_private* cp = qore_program_private::get(*creator);
                std::lock_guard<std::mutex> lg(cp->temp_dir_lock);
                if (cp->has_temp_dir) {
                    temp_dir = cp->temp_dir;
                    has_temp_dir = true;
                }
            }
        }
        // a Program that sandboxed code creates, or C++ code acting for it, is sandboxed (issue #5659); decided here,
        // for every Program wherever it is created, and before the Program is registered and can be found
        if (qore_caller_is_sandboxed()) {
            // the Program's code is sandboxed, and can be restricted, from now on (qore#7303)
            QoreRestrictionChangeHelper rch;
            setSandboxedFlag();
            release_creator_key = qore_release_creator_key();
            // the Program keeps the sandbox of the code that creates it, which governs its code wherever it runs,
            // also when trusted code calls it without the Program object (see creator_sandbox_manager); before the
            // Program is registered
            QoreSandboxManager* all;
            QoreSandboxManager* policy;
            qore_caller_sandbox_refs(all, policy);
            ReferenceHolder<QoreSandboxManager> creator_sm(all, nullptr);
            ReferenceHolder<QoreSandboxManager> creator_policy(policy, nullptr);
            // code that the sandboxes of different tenants govern together belongs to no tenant, and a Program that
            // it created would keep their composite for good: the Program is not created (the caller deletes it;
            // qore#7009); a Program created without an exception sink (a module's) keeps the composite, which every
            // isolation decision treats as mixed
            if (xsink && creator_sm) {
                std::string domain;
                if (QoreSandboxComposition::foldIsolationDomain(*creator_sm, domain) < 0) {
                    xsink->raiseException("SANDBOX-ISOLATION-ERROR", "code that the sandboxes of more than one "
                        "isolation domain govern together cannot create a Program");
                }
            }
            // restricted code that no restricting sandbox governs that the Program could keep (a Program restricted
            // by its flag alone): the Program is restricted for good (qore#7737)
            if ((!creator_sm || creator_sm->trustsUncontrolledApis()) && qore_caller_has_restricted_code()) {
                restricted_marked.store(true, std::memory_order_release);
            }
            if (creator_sm || creator_policy) {
                // a manager that was attached before a failure is released below
                addCreatorSandbox(*creator_sm, *creator_policy);
            }
        }
        // what the Program's code makes that stays in the process counts for the untrusted code that makes the
        // Program, also through other code that it calls; not for the code that loads a library module, whose Program
        // serves the whole process
        if (const QoreProgram* creator = qore_innermost_untrusted_program(false)) {
            qore_add_program_type_accounts(creator, creator_type_accounts);
        }
        own_type_account = std::make_shared<QoreTypeAccount>();
        // the namespaces refer to the Program (qore_root_ns_private::pgm, which the declarations in them read): they
        // hold a dependency reference, so that the Program stays allocated until del() has destroyed them, also when
        // its last reference is released without clearing it (QoreProgram::deref() without an exception sink;
        // qore#8902); if the construction throws below, releaseFailedConstructionData() deletes the namespaces
        // without releasing that reference, which is dropped with the private data that the failed construction
        // frees; no one else holds it
        assert(RootNS);
        depRef();
        registerProgram();
        // the Program's ID is known now
        thread_hub = new ProgramThreadHub(programId);
#ifdef DEBUG
        thread_hub->dbg_pgm = this;
#endif
        // every member of this object now exists, so the Program can serve as a runtime context; until
        // this point code reached from the base constructor can see the Program but must not switch
        // into it
        constructed = true;
#ifdef DEBUG
        // a test fails the construction here, after the base and the registration (qore#8772)
        if (qore_dbg_program_construction_fails_now(QDBG_PCF_REGISTERED)) {
            throw std::bad_alloc();
        }
#endif
        // the parent's external data is copied here rather than from setParent(), so that a module's
        // copy hook runs against a complete Program, as AbstractQoreProgramExternalData::copy()
        // documents; a failure is reported in xsink, and the caller deletes the Program (issue #6786)
        if (cr.failed && xsink) {
            // the caller deletes the Program, which is not used: no data of the parent is copied to it
            ext_parent = nullptr;
            xsink->raiseException("PROGRAM-ERROR", "the restrictions of the calling code could not be resolved, so "
                "no Program can be created for it");
        }
        copyExternalData(xsink);
#ifdef DEBUG
        // a test fails the construction here, after the modules' copy() and init() of the external data (qore#8772)
        if (qore_dbg_program_construction_fails_now(QDBG_PCF_EXTERNAL_DATA_COPIED)) {
            throw std::bad_alloc();
        }
#endif
        // a Program that code that is not trusted creates has no host: none of its defines was set by one (its parse
        // option defines included); the library modules that it loads have their own platform defines; code that a
        // trusted (governed) sandbox governs is the host (qore#7737)
        if (qore_caller_is_restricted_or_untrusted()) {
            for (const auto& i : dmap) {
#ifdef DEBUG
                // a test fails the construction here, as the record of a define can (qore#8772)
                if (qore_dbg_program_construction_fails_now(QDBG_PCF_SOURCE_DEFINE)) {
                    throw std::bad_alloc();
                }
#endif
                source_defines.insert(i.first);
            }
        }
    } catch (...) {
        // the order of the teardown of a Program (waitForTerminationAndClear(), del()): the registered cleanup
        // callbacks, then the external data that the Program copied from its parent, which the modules release from a
        // complete Program (still registered, with its thread hub and its sandbox), then what the derived class made,
        // then what the base made; nothing here throws, and the base's destructor makes the Program leave the
        // thread-local data family of its parent afterwards (qore#8772)
        try {
            qore_call_program_cleanup_callback(pgm);
        } catch (...) {
            // a module's error, which is not the caller's
        }
        releaseFailedConstructionExternalData();
        unregisterFailedProgram();
        if (thread_hub) {
            thread_hub->deref();
            thread_hub = nullptr;
        }
        releaseFailedConstructionData();
        // last, as in the teardown of a Program: the release of the data can run destructors
        try {
            releaseSandboxManagers(&failed_construction_xsink);
        } catch (...) {
            // the managers are taken from their slots before they are released
        }
        failed_construction_xsink.clear();
        throw;
    }
}

void qore_program_private::deleteFailedChild(QoreProgram* pgm, ExceptionSink* xsink) {
    assert(pgm->priv->extmap.empty());
    ExceptionSink del_xsink;
    pgm->waitForTerminationAndDeref(&del_xsink);
    xsink->assimilate(del_xsink);
}

void qore_program_private_base::storeOwnParseOptions(const QoreParseOptions& po) {
    // made before the store, so that a record that is checked once the change can be seen is checked again (see
    // QoreRestrictionChangeHelper); only when the Program loses PO_NO_CHILD_PO_RESTRICTIONS (qore#7039)
    std::optional<QoreRestrictionChangeHelper> rch;
    if ((pwo.parse_options.loadShared() & PO_NO_CHILD_PO_RESTRICTIONS) && !(po & PO_NO_CHILD_PO_RESTRICTIONS)) {
        rch.emplace();
    }
    pwo.parse_options = po;
}

void qore_program_private::markSandboxedParse() {
    // the flag is never cleared, so a Program that is sandboxed already needs no lookup; the sandbox of the code that
    // is parsed is attached when the code is committed (see getParseCreatorSandbox())
    if (!sandboxed.load(std::memory_order_acquire) && qore_caller_is_sandboxed()) {
        // the Program's code is sandboxed from now on (qore#7303)
        QoreRestrictionChangeHelper rch;
        setSandboxedFlag();
    }
}

#ifdef DEBUG
static_assert(std::is_trivially_destructible_v<qore_program_private_base::TeardownHookPtr>);
qore_program_private_base::TeardownHookPtr qore_program_private_base::dbg_teardown_hook;
std::atomic<int> qore_program_private_base::dbg_cancel_fast_closed{-1};
std::atomic<qore_program_private_base::dbg_thread_container_hook_t>
    qore_program_private_base::dbg_thread_container_hook{nullptr};
std::atomic<qore_program_private_base::dbg_record_hook_t> qore_program_private_base::dbg_record_hook{nullptr};
#endif

thread_local constinit QoreForkCountedHold* QoreForkCountedHold::top = nullptr;

thread_local constinit const QoreDeferredCodeInitHelper* QoreDeferredCodeInitHelper::top = nullptr;

namespace {
class QoreProgramTeardownScope;

//! the innermost scope of the Programs whose data the calling thread deletes; see
//! qore_program_torn_down_by_current_thread()
/** The scopes are a stack linked through the scopes themselves (they live on the stack of the code that deletes the
    Program), and this is a plain pointer, not a container: a thread_local object with a destructor, such as a
    std::vector, is destroyed by the main thread when exit() starts, before the destructors of static objects run, and
    a static object that owns a Program (a module's, or QoreProgramHelper's) deletes it then, so it used the destroyed
    container (a heap use-after-free and "corrupted double-linked list" when a script ended normally with a Program
    held at static scope).  A pointer has no destructor and is valid for the life of the thread.
*/
thread_local const QoreProgramTeardownScope* qore_program_teardown_scope = nullptr;

//! records that the calling thread deletes a Program's data while it exists
/** Only the addresses are compared, so a Program deleted by another thread is never dereferenced
*/
class QoreProgramTeardownScope {
public:
    QoreProgramTeardownScope(const QoreProgram* pgm) : pgm(pgm), prev(qore_program_teardown_scope) {
        qore_program_teardown_scope = this;
        counted = qore_thread_program_teardown_enter();
    }

    ~QoreProgramTeardownScope() {
        if (counted) {
            qore_thread_program_teardown_leave();
        }
        assert(qore_program_teardown_scope == this);
        qore_program_teardown_scope = prev;
    }

    //! returns true if the calling thread is deleting the data of \a p in an enclosing scope
    static bool contains(const QoreProgram* p) {
        for (const QoreProgramTeardownScope* i = qore_program_teardown_scope; i; i = i->prev) {
            if (i->pgm == p) {
                return true;
            }
        }
        return false;
    }

    //! returns the Program with the ID \a id if the calling thread is deleting its data in an enclosing scope
    /** The Programs of the thread's own scopes are allocated while the scopes exist
    */
    static QoreProgram* find(qore_program_id_t id) {
        for (const QoreProgramTeardownScope* i = qore_program_teardown_scope; i; i = i->prev) {
            if (i->pgm->getProgramId() == id) {
                return const_cast<QoreProgram*>(i->pgm);
            }
        }
        return nullptr;
    }

    QoreProgramTeardownScope(const QoreProgramTeardownScope&) = delete;
    QoreProgramTeardownScope& operator=(const QoreProgramTeardownScope&) = delete;

private:
    //! the Program whose data is deleted
    const QoreProgram* pgm;
    //! the enclosing scope of the thread, or nullptr
    const QoreProgramTeardownScope* prev;
    //! the thread's data records the teardown (see qore_reference_program_needs_entry())
    bool counted;
};
}

bool qore_program_torn_down_by_current_thread(const QoreProgram* pgm) {
    return QoreProgramTeardownScope::contains(pgm);
}

QoreProgram* qore_get_program_torn_down_by_current_thread(qore_program_id_t id) {
    return QoreProgramTeardownScope::find(id);
}

QoreProgram* qore_program_private::getReferencedProgram(const QoreProgram* p, qore_program_id_t id) {
    QoreAutoRWReadLocker al(&lck_programMap);
    programid_to_program_map_t::const_iterator i = programid_to_program_map.find(id);
    if (i == programid_to_program_map.end() || i->second != p) {
        return nullptr;
    }
    // a registered Program has references (see derefUnregister())
    return i->second->optRef() ? i->second : nullptr;
}

int QoreDeclaringProgramHelper::raiseDeleted(qore_program_id_t id, ExceptionSink* xsink) {
    if (xsink && !qore_refuse_deleted_module_program(id, xsink)) {
        xsink->raiseException("PROGRAM-ERROR", "the Program that declared the member initializer has already been "
            "deleted and therefore its code cannot be executed");
    }
    return -1;
}

int QoreDeclaringProgramHelper::enter(QoreProgram* p, qore_program_id_t id, std::atomic<bool>& module_lifetime,
        ExceptionSink* xsink) {
    assert(p);
    // the current Program, which the thread is in, and a Program that the thread deletes (which runs the code of its
    // declarations while it deletes their data, destructors for example) are allocated: their ID tells them from a
    // later Program at the same address
    int ctid;
    if (!qore_reference_program_needs_entry(p, ctid)) {
        return p->getProgramId() == id ? 0 : raiseDeleted(id, xsink);
    }
    // a module's Program stays allocated while any code can run (module lifetime), as for a call of a module's
    // function from another Program (see QoreSourceProgramHolder::setVariant())
    if (module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active()) {
        return 0;
    }
    QoreProgram* rp = qore_program_private::getReferencedProgram(p, id);
    if (!rp) {
        return raiseDeleted(id, xsink);
    }
    if (qore_program_has_module_lifetime(rp)) {
        module_lifetime.store(true, std::memory_order_release);
    }
    return enterReferenced(rp, xsink);
}

int QoreDeclaringProgramHelper::enterReferenced(QoreProgram* p, ExceptionSink* xsink) {
    assert(p);
    if (pgm) {
        // the helper holds another Program already
        if (!next) {
            next.reset(new QoreDeclaringProgramHelper);
        }
        return next->enterReferenced(p, xsink);
    }
    int ctid = q_gettid();
    if (!qore_program_private::get(*p)->enterWithoutContext(ctid)) {
        const qore_program_id_t id = p->getProgramId();
        // releasing the last reference deletes the Program, which needs a sink for its destructors
        ExceptionSink local_xsink;
        p->deref(xsink ? xsink : &local_xsink);
        return raiseDeleted(id, xsink);
    }
    pgm = p;
    tid = ctid;
    leave_xsink = xsink;
    return 0;
}

void QoreDeclaringProgramHelper::leave() {
    assert(pgm);
    QoreProgram* p = pgm;
    pgm = nullptr;
    // leaving the Program can release it, if it was deleted meanwhile, as can releasing the reference; the
    // destructors run then need a sink
    ExceptionSink local_xsink;
    ExceptionSink* xsink = leave_xsink ? leave_xsink : &local_xsink;
    qore_program_private::decThreadCount(*p, tid, xsink);
    p->deref(xsink);
}

bool qore_program_private::runWithRegisteredPrograms(
        const std::vector<std::pair<const QoreProgram*, qore_program_id_t>>& pgms, const std::function<bool()>& f) {
    QoreAutoRWReadLocker al(&lck_programMap);
    for (const auto& p : pgms) {
        programid_to_program_map_t::const_iterator i = programid_to_program_map.find(p.second);
        if (i == programid_to_program_map.end() || i->second != p.first) {
            return false;
        }
    }
    return f();
}

void qore_program_private::registerProgram() {
    QoreAutoRWWriteLocker al(&qore_program_private::lck_programMap);
    assert(qore_program_set.find(pgm) == qore_program_set.end());
    programId = programIdCounter++;
    qore_program_set.insert(pgm);
    // a new Program has its first reference
    programid_to_program_map.insert(programid_to_program_map_t::value_type(programId, pgm));
    printd(5, "qore_program_private::registerProgram() this: %p pgm: %p, pgmid: " QLLD "\n", this, pgm, (int64)programId);
}

bool qore_program_private::setOutput(QoreProgram* caller, Queue* queue, ExceptionSink* xsink) {
    if (!caller || caller == pgm || creator_ids.empty() || creator_ids.front() != caller->getProgramId()
            || qore_get_calling_program() == pgm) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "only the Program that created this Program can set its output");
        return false;
    }
    if (queue->getMax() >= 0) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "the output queue must be unbounded");
        return false;
    }
    Queue* expected = nullptr;
    if (!output_queue.compare_exchange_strong(expected, queue)) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "the Program already has an output destination");
        return false;
    }
    return true;
}

bool qore_program_private::checkInheritedOutput(size_t len, ExceptionSink* xsink) const {
    if (!inherited_output) {
        return false;
    }
    if (len && !*xsink) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "a forked child cannot write to its parent's output queue");
    }
    return true;
}

bool qore_program_inherited_output(int fd, size_t len, ExceptionSink* xsink) {
    if (!xsink || (fd != 1 && fd != 2)) {
        return false;
    }
    QoreProgram* caller = qore_get_calling_program();
    return caller && qore_program_private::get(*caller)->checkInheritedOutput(len, xsink);
}

bool qore_program_private::writeOutput(int fd, const void* data, size_t len, ExceptionSink* xsink) {
    Queue* queue = output_queue.load(std::memory_order_acquire);
    if (!queue) {
        return false;
    }
    if (!len || !data || *xsink || checkInheritedOutput(len, xsink)) {
        return true;
    }
    // A slow consumer cannot block a writer holding a File lock. Limit both the allocation and the backlog.
    if (len > 65536) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "a single output write exceeds 65536 bytes");
        return true;
    }
    SimpleRefHolder<QoreStringNode> text(new QoreStringNode(static_cast<const char*>(data), len, QCS_UTF8));
    if (!qore_string_encoding_valid(**text)) {
        xsink->raiseException("PROGRAM-OUTPUT-ERROR", "expected UTF-8 output");
        return true;
    }
    ReferenceHolder<QoreHashNode> msg(new QoreHashNode(autoTypeInfo), xsink);
    msg->setKeyValue("program_id", static_cast<int64>(getProgramId()), xsink);
    msg->setKeyValue("stream", new QoreStringNode(fd == 1 ? "stdout" : "stderr"), xsink);
    msg->setKeyValue("text", text.release(), xsink);
    if (!*xsink) {
        std::lock_guard<std::mutex> lock(output_lock);
        if (queue->size() >= 256) {
            xsink->raiseException("PROGRAM-OUTPUT-ERROR", "the output queue has 256 or more pending messages");
        } else {
            // Do not expose the owner's queue error or fall back to a process descriptor.
            ExceptionSink err;
            if (qore_queue_ops(queue).tryPush(&err, msg.release(), true) != QoreQueue::QTP_PUSHED) {
                err.clear();
                xsink->raiseException("PROGRAM-OUTPUT-ERROR", "the output queue is unavailable");
            }
        }
    }
    return true;
}

bool qore_program_output(int fd, const void* data, size_t len, ExceptionSink* xsink) {
    if (!xsink || (fd != 1 && fd != 2)) {
        return false;
    }
    // A library's code serves the calling Program, including on its background threads.
    QoreProgram* caller = qore_get_calling_program();
    return caller && qore_program_private::get(*caller)->writeOutput(fd, data, len, xsink);
}

void qore_program_private::unregisterFailedProgram() {
    QoreAutoRWWriteLocker al(&qore_program_private::lck_programMap);
    qore_program_set.erase(pgm);
    programid_to_program_map_t::iterator pi = programid_to_program_map.find(programId);
    if (pi != programid_to_program_map.end() && pi->second == pgm) {
        programid_to_program_map.erase(pi);
    }
}

qore_program_private::~qore_program_private() {
    // each user variant of the Program's code holds a dependency reference to it until it unregisters
    assert(!user_variants);
    // the namespaces hold a dependency reference until del() destroys them (qore#8902)
    assert(!RootNS);
    // the old values of process-information variables emptied after the Program's data were released
    {
        ExceptionSink xsink;
        if (Queue* queue = output_queue.exchange(nullptr)) {
            queue->deref(&xsink);
        }
        releaseParkedProcessInfo(&xsink);
        xsink.handleExceptions();
    }
    printd(5, "qore_program_private::~qore_program_private() this: %p pgm: %p, pgmid: " QLLD "\n", this, pgm, (int64)programId);
    detachFromDebugProgram(nullptr);
    // wait till all debug calls are finished, no new calls possible as dpgm->removeProgram() set dpmg to NULL
    qore_counter_ops(debug_program_counter).waitForZero();
    // the sandbox managers that the Program still holds (a Program is destroyed only once it has been cleared, as
    // its namespaces keep it allocated until then; qore#8902)
    releaseSandboxManagers(nullptr);
    // and the pending classes scoped to it (qore#7703)
    qore_program_release_pending_classes(this);
    deleteAllBreakpoints();
    // a hook that was not run is never run
    qore_drop_exit_hooks(pgm);
    QoreAutoRWWriteLocker al(&qore_program_private::lck_programMap);
    qore_program_set_t::iterator i = qore_program_set.find(pgm);
    assert(i != qore_program_set.end());
    qore_program_set.erase(i);
#ifdef DEBUG
    dbgProgramDestroyed();
#endif
    // a Program left the registry when its last reference was released (see derefUnregister()), as its namespaces
    // keep it allocated until it has been cleared (qore#8902); the registry is checked all the same
    programid_to_program_map_t::iterator pi = programid_to_program_map.find(programId);
    if (pi != programid_to_program_map.end()) {
        assert(pi->second == pgm);
        programid_to_program_map.erase(pi);
    }
    printd(5, "qore_program_private::~qore_program_private() this: %p pgm: %p, pgmid: " QLLD " removed\n", this, pgm, (int64)programId);

    statementByFileIndex.clear();
    statementIds.clear();
    for (auto& i : aot_closure_debug_blocks) {
        delete i.second;
    }
    aot_closure_debug_blocks.clear();
    aot_debug_statements.clear();
    reverseStatementIds.clear();
    statementByLabelIndex.clear();

    // threads that have left the Program and have not published FINISHED yet keep the hub
    if (thread_hub) {
        thread_hub->deref();
        thread_hub = nullptr;
    }

    assert(!parseSink);
    assert(!warnSink);
    assert(!pendingParseSink);
    assert(pgm_data_map.empty());
    assert(tld_registry.empty());
    assert(tld_members.empty());
    assert(!tld_parent_root);
    assert(!exec_class_rv);
    assert(!exec_class_inst);
    assert(!dpgm.load(std::memory_order_relaxed));
}

static void set_diagnostic_span_hash(QoreHashNode& h, const QoreDiagnosticSpan& span) {
    auto ph = qore_hash_private::get(h);
    ph->setKeyValueIntern("file", span.file.empty() ? QoreValue() : QoreValue(new QoreStringNode(span.file)));
    ph->setKeyValueIntern("source", span.source.empty() ? QoreValue() : QoreValue(new QoreStringNode(span.source)));
    ph->setKeyValueIntern("startLine", (int64)span.start_line);
    ph->setKeyValueIntern("endLine", (int64)span.end_line);
    ph->setKeyValueIntern("startColumn", (int64)span.start_column);
    ph->setKeyValueIntern("endColumn", (int64)span.end_column);
}

static QoreListNode* make_diagnostic_related_location_list(
        const std::vector<QoreDiagnosticRelatedLocation>& related_locations) {
    ReferenceHolder<QoreListNode> list(
        new QoreListNode(hashdeclParseDiagnosticRelatedLocationInfo->getTypeInfo()), nullptr);
    for (const auto& related : related_locations) {
        ReferenceHolder<QoreHashNode> h(
            new QoreHashNode(hashdeclParseDiagnosticRelatedLocationInfo, nullptr), nullptr);
        set_diagnostic_span_hash(**h, related.span);
        auto ph = qore_hash_private::get(**h);
        ph->setKeyValueIntern("role", new QoreStringNode(related.role));
        ph->setKeyValueIntern("message", related.message.empty()
            ? QoreValue() : QoreValue(new QoreStringNode(related.message)));
        list->push(h.release(), nullptr);
    }
    return list.release();
}

static QoreListNode* make_diagnostic_fix_list(const std::vector<QoreDiagnosticFix>& fixes) {
    ReferenceHolder<QoreListNode> list(new QoreListNode(hashdeclParseDiagnosticFixInfo->getTypeInfo()), nullptr);
    for (const auto& fix : fixes) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclParseDiagnosticFixInfo, nullptr), nullptr);
        auto ph = qore_hash_private::get(**h);
        ph->setKeyValueIntern("title", new QoreStringNode(fix.title));
        ph->setKeyValueIntern("applicability", new QoreStringNode(fix.applicability));
        ReferenceHolder<QoreListNode> edits(
            new QoreListNode(hashdeclParseDiagnosticEditInfo->getTypeInfo()), nullptr);
        for (const auto& edit : fix.edits) {
            ReferenceHolder<QoreHashNode> eh(new QoreHashNode(hashdeclParseDiagnosticEditInfo, nullptr), nullptr);
            set_diagnostic_span_hash(**eh, edit.span);
            qore_hash_private::get(**eh)->setKeyValueIntern("replacement", new QoreStringNode(edit.replacement));
            edits->push(eh.release(), nullptr);
        }
        ph->setKeyValueIntern("edits", edits.release());
        list->push(h.release(), nullptr);
    }
    return list.release();
}

void qore_program_private::collectModuleLoadErrors(const QoreProgramLocation& loc, ExceptionSink& xsink) {
    if (!collect_diagnostics) {
        return;
    }
    for (QoreException* e = qore_es_private::get(xsink)->head; e; e = e->next) {
        QoreStringValueHelper err(e->err);
        QoreStringValueHelper desc(e->desc);
        diagnostics.push_back(QoreDiagnostic(true, err->c_str(), -1, loc, desc->c_str()));
        markDiagnostic(*e);
    }
}

void qore_program_private::addExceptionDiagnostics(ExceptionSink* xsink) {
    if (!collect_diagnostics || !xsink || !*xsink) {
        return;
    }
    for (QoreException* e = qore_es_private::get(*xsink)->head; e; e = e->next) {
        if (e->diagnostic_pgm_id == programId) {
            continue;
        }
        QoreStringValueHelper err(e->err);
        QoreStringValueHelper desc(e->desc);
        // an exception without a source location (raised by builtin code) has no file
        diagnostics.emplace_back(err->c_str(), e->isBuiltin() ? std::string() : e->file, e->source, *e,
            desc->c_str());
        markDiagnostic(*e);
    }
}

int64 qore_program_private::skipPendingStatements(QoreProgram& pgm, ExceptionSink* xsink) {
    if (lockParsing(pgm, xsink)) {
        return -1;
    }
    // the parse lock is released also if an exception leaves
    ON_BLOCK_EXIT([&pgm, xsink] () {
        qore_program_private::unlockParsing(pgm, xsink);
    });
    // without PO_ALLOW_REPARSE, a run executes all of the statements
    if (!(pgm.priv->pwo.parse_options & PO_ALLOW_REPARSE)) {
        return 0;
    }
    return pgm.priv->sb.skipUnexecuted();
}

void qore_add_parse_exception_diagnostics(QoreProgram& pgm, ExceptionSink& xsink) {
    qore_program_private::get(pgm)->addExceptionDiagnostics(&xsink);
}

QoreListNode* qore_program_private::getParseDiagnosticList() const {
    ReferenceHolder<QoreListNode> l(new QoreListNode(hashdeclParseDiagnosticInfo->getTypeInfo()), nullptr);
    for (auto& d : diagnostics) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclParseDiagnosticInfo, nullptr), nullptr);
        auto ph = qore_hash_private::get(**h);
        ph->setKeyValueIntern("severity", new QoreStringNode(d.error ? "error" : "warning"));
        ph->setKeyValueIntern("code", new QoreStringNode(d.code));
        ph->setKeyValueIntern("id", new QoreStringNode(d.metadata.id));
        ph->setKeyValueIntern("warningCode", d.warn_code >= 0 ? QoreValue((int64)d.warn_code) : QoreValue());
        ph->setKeyValueIntern("file", d.file.empty() ? QoreValue() : QoreValue(new QoreStringNode(d.file)));
        ph->setKeyValueIntern("source", d.source.empty() ? QoreValue() : QoreValue(new QoreStringNode(d.source)));
        ph->setKeyValueIntern("startLine", (int64)d.start_line);
        ph->setKeyValueIntern("endLine", (int64)d.end_line);
        ph->setKeyValueIntern("startColumn", (int64)d.start_column);
        ph->setKeyValueIntern("endColumn", (int64)d.end_column);
        ph->setKeyValueIntern("message", new QoreStringNode(d.message));
        ph->setKeyValueIntern("hint", d.metadata.hint.empty()
            ? QoreValue() : QoreValue(new QoreStringNode(d.metadata.hint)));
        ReferenceHolder<QoreListNode> suggestions(new QoreListNode(stringTypeInfo), nullptr);
        for (const auto& suggestion : d.metadata.suggestions) {
            suggestions->push(new QoreStringNode(suggestion), nullptr);
        }
        ph->setKeyValueIntern("suggestions", suggestions.release());
        ReferenceHolder<QoreHashNode> facts(new QoreHashNode(stringTypeInfo), nullptr);
        auto fph = qore_hash_private::get(**facts);
        for (const auto& fact : d.metadata.facts) {
            fph->setKeyValueIntern(fact.first.c_str(), new QoreStringNode(fact.second));
        }
        ph->setKeyValueIntern("facts", facts.release());
        ph->setKeyValueIntern("relatedLocations",
            make_diagnostic_related_location_list(d.metadata.related_locations));
        ph->setKeyValueIntern("fixes", make_diagnostic_fix_list(d.metadata.fixes));
        l->push(h.release(), nullptr);
    }
    return l.release();
}

// appends a JSON-escaped string (without surrounding quotes) to str
static void json_escape_append(std::string& str, const std::string& s) {
    for (char c : s) {
        switch (c) {
            case '"': str += "\\\""; break;
            case '\\': str += "\\\\"; break;
            case '\b': str += "\\b"; break;
            case '\f': str += "\\f"; break;
            case '\n': str += "\\n"; break;
            case '\r': str += "\\r"; break;
            case '\t': str += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)c);
                    str += buf;
                } else {
                    str += c;
                }
        }
    }
}

static void json_string_append(std::string& str, const std::string& value) {
    str += '"';
    json_escape_append(str, value);
    str += '"';
}

static void json_nullable_string_append(std::string& str, const std::string& value) {
    if (value.empty()) {
        str += "null";
    } else {
        json_string_append(str, value);
    }
}

static void json_diagnostic_span_fields_append(std::string& str, const QoreDiagnosticSpan& span) {
    str += "\"file\":";
    json_nullable_string_append(str, span.file);
    str += ",\"source\":";
    json_nullable_string_append(str, span.source);
    str += ",\"startLine\":" + std::to_string(span.start_line);
    str += ",\"endLine\":" + std::to_string(span.end_line);
    str += ",\"startColumn\":" + std::to_string(span.start_column);
    str += ",\"endColumn\":" + std::to_string(span.end_column);
}

static void json_diagnostic_metadata_append(std::string& str, const QoreDiagnosticMetadata& metadata) {
    str += ",\"hint\":";
    json_nullable_string_append(str, metadata.hint);

    str += ",\"suggestions\":[";
    bool first = true;
    for (const auto& suggestion : metadata.suggestions) {
        if (!first) {
            str += ',';
        }
        first = false;
        json_string_append(str, suggestion);
    }
    str += ']';

    str += ",\"facts\":{";
    first = true;
    for (const auto& fact : metadata.facts) {
        if (!first) {
            str += ',';
        }
        first = false;
        json_string_append(str, fact.first);
        str += ':';
        json_string_append(str, fact.second);
    }
    str += '}';

    str += ",\"relatedLocations\":[";
    first = true;
    for (const auto& related : metadata.related_locations) {
        if (!first) {
            str += ',';
        }
        first = false;
        str += '{';
        json_diagnostic_span_fields_append(str, related.span);
        str += ",\"role\":";
        json_string_append(str, related.role);
        str += ",\"message\":";
        json_nullable_string_append(str, related.message);
        str += '}';
    }
    str += ']';

    str += ",\"fixes\":[";
    first = true;
    for (const auto& fix : metadata.fixes) {
        if (!first) {
            str += ',';
        }
        first = false;
        str += "{\"title\":";
        json_string_append(str, fix.title);
        str += ",\"applicability\":";
        json_string_append(str, fix.applicability);
        str += ",\"edits\":[";
        bool first_edit = true;
        for (const auto& edit : fix.edits) {
            if (!first_edit) {
                str += ',';
            }
            first_edit = false;
            str += '{';
            json_diagnostic_span_fields_append(str, edit.span);
            str += ",\"replacement\":";
            json_string_append(str, edit.replacement);
            str += '}';
        }
        str += "]}";
    }
    str += ']';
}

std::string qore_program_private::getParseDiagnosticsJSON() const {
    return qore_diagnostics_json(diagnostics);
}

std::string qore_diagnostics_json(const std::vector<QoreDiagnostic>& diags) {
    std::string j = "[";
    bool first = true;
    for (auto& d : diags) {
        if (!first) {
            j += ",";
        }
        first = false;
        j += "{\"severity\":\"";
        j += d.error ? "error" : "warning";
        j += "\",\"code\":\"";
        json_escape_append(j, d.code);
        j += "\",\"id\":\"";
        json_escape_append(j, d.metadata.id);
        j += "\",\"warningCode\":";
        j += (d.warn_code >= 0) ? std::to_string(d.warn_code) : std::string("null");
        j += ",\"file\":";
        if (d.file.empty()) {
            j += "null";
        } else {
            j += "\"";
            json_escape_append(j, d.file);
            j += "\"";
        }
        j += ",\"source\":";
        if (d.source.empty()) {
            j += "null";
        } else {
            j += "\"";
            json_escape_append(j, d.source);
            j += "\"";
        }
        j += ",\"startLine\":" + std::to_string(d.start_line);
        j += ",\"endLine\":" + std::to_string(d.end_line);
        j += ",\"startColumn\":" + std::to_string(d.start_column);
        j += ",\"endColumn\":" + std::to_string(d.end_column);
        j += ",\"message\":\"";
        json_escape_append(j, d.message);
        j += '"';
        json_diagnostic_metadata_append(j, d.metadata);
        j += '}';
    }
    j += "]";
    return j;
}

std::string qore_get_parse_diagnostics_json(QoreProgram& pgm) {
    return qore_program_private::get(pgm)->getParseDiagnosticsJSON();
}

// extracts 1-based line number `line` from source text into `out`; returns true if found
static bool extract_source_line(const char* src, int line, std::string& out) {
    if (!src || line < 1) {
        return false;
    }
    int cur = 1;
    const char* p = src;
    const char* line_start = src;
    while (cur < line && *p) {
        if (*p == '\n') {
            ++cur;
            line_start = p + 1;
        }
        ++p;
    }
    if (cur != line) {
        return false;
    }
    const char* line_end = line_start;
    while (*line_end && *line_end != '\n') {
        ++line_end;
    }
    out.assign(line_start, line_end - line_start);
    return true;
}

unsigned qore_render_parse_diagnostic_frames(QoreProgram& pgm, const char* source_text, FILE* os) {
    return qore_program_private::get(pgm)->renderParseDiagnosticFrames(source_text, os);
}

unsigned qore_program_private::renderParseDiagnosticFrames(const char* source_text, FILE* os) const {
    std::unordered_map<std::string, std::string> file_cache;
    return qore_render_diagnostic_frames(diagnostics,
        [source_text, &file_cache] (const QoreDiagnostic& d) -> const char* {
        if (!d.file.empty()) {
            auto it = file_cache.find(d.file);
            if (it != file_cache.end()) {
                return it->second.empty() ? source_text : it->second.c_str();
            }
            if (FILE* f = fopen(d.file.c_str(), "r")) {
                std::string txt;
                char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                    txt.append(buf, n);
                }
                fclose(f);
                auto res = file_cache.emplace(d.file, std::move(txt));
                return res.first->second.c_str();
            }
            file_cache.emplace(d.file, std::string());
        }
        return source_text;
    }, os);
}

static bool qore_is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool qore_is_ident_char(char c) {
    return qore_is_ident_start(c) || (c >= '0' && c <= '9');
}

static void qore_skip_ws_and_comments(const std::string& src, size_t& i) {
    const size_t n = src.size();
    while (i < n) {
        char c = src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++i;
        } else if (c == '#') {
            while (i < n && src[i] != '\n') {
                ++i;
            }
        } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
                ++i;
            }
            i = (i + 1 < n) ? i + 2 : n;
        } else {
            break;
        }
    }
}

bool qore_detect_module_file_name(const char* path, std::string& mod_name) {
    if (!path) {
        return false;
    }
    const size_t plen = strlen(path);
    if (plen <= 3 || strcmp(path + plen - 3, ".qm") != 0) {
        return false;
    }
    FILE* f = fopen(path, "r");
    if (!f) {
        return false;
    }
    std::string src;
    char buf[4096];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
        src.append(buf, r);
    }
    fclose(f);

    const size_t n = src.size();
    size_t i = 0;
    int brace_depth = 0;
    while (i < n) {
        char c = src[i];
        if (c == '#') {
            while (i < n && src[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
                ++i;
            }
            i = (i + 1 < n) ? i + 2 : n;
            continue;
        }
        if (c == '"' || c == '\'') {
            char q = c;
            ++i;
            while (i < n && src[i] != q) {
                if (src[i] == '\\' && i + 1 < n) {
                    i += 2;
                } else {
                    ++i;
                }
            }
            if (i < n) {
                ++i;
            }
            continue;
        }
        if (c == '{') {
            ++brace_depth;
            ++i;
            continue;
        }
        if (c == '}') {
            if (brace_depth > 0) {
                --brace_depth;
            }
            ++i;
            continue;
        }
        if (brace_depth == 0 && c == 'm' && i + 6 < n && memcmp(src.data() + i, "module", 6) == 0
                && (i == 0 || !qore_is_ident_char(src[i - 1]))
                && (src[i + 6] == ' ' || src[i + 6] == '\t' || src[i + 6] == '\r' || src[i + 6] == '\n')) {
            size_t j = i + 6;
            qore_skip_ws_and_comments(src, j);
            if (j < n && qore_is_ident_start(src[j])) {
                size_t name_start = j;
                while (j < n && qore_is_ident_char(src[j])) {
                    ++j;
                }
                std::string candidate(src, name_start, j - name_start);
                qore_skip_ws_and_comments(src, j);
                if (j < n && src[j] == '{') {
                    mod_name = std::move(candidate);
                    return true;
                }
            }
            i += 6;
            continue;
        }
        ++i;
    }
    return false;
}

void qore_parse_module_file_for_diagnostics(QoreProgram& pgm, const char* path, const char* mod_name,
        ExceptionSink* xsink, ExceptionSink* wsink, int warning_mask) {
    assert(path);
    assert(mod_name);
    assert(xsink);

    pgm.setScriptPath(path);
    if (qore_program_private::get(pgm)->applyModernSourceDefault(path, xsink)) {
        return;
    }

    std::string main_source = QoreDir::get_file_content(path);
    if (main_source.empty()) {
        // verify the file is readable (empty file is fine; unreadable file raises an error)
        FILE* f = fopen(path, "r");
        if (!f) {
            xsink->raiseErrnoException("PARSE-ERROR", errno, "cannot open '%s'", path);
            return;
        }
        fclose(f);
    }

    // Parse inside QoreUserModuleDefContextHelper without registering or running init
    {
        QoreUserModuleDefContextHelper mod_ctx(mod_name, path, &pgm, *xsink, QMRL_LOCK);
        if (*xsink) {
            return;
        }

        pgm.setWarningMask(warning_mask);
        qore_program_private::get(pgm)->parsePending(main_source, path, xsink, wsink, warning_mask);
        int commit_warn_mask = qore_program_private::getModuleFileWarningMask(&pgm);

        // If this is a separated module (ParentDir/ParentDir.qm), also parse sibling .qc/.ql files
        if (!*xsink) {
            std::string path_str(path);
            size_t slash = path_str.find_last_of("/\\");
            if (slash != std::string::npos) {
                std::string dir_str = path_str.substr(0, slash);
                std::string file_base = path_str.substr(slash + 1);
                if (file_base.size() > 3 && file_base.compare(file_base.size() - 3, 3, ".qm") == 0) {
                    std::string stem = file_base.substr(0, file_base.size() - 3);
                    size_t parent_slash = dir_str.find_last_of("/\\");
                    std::string dir_name = (parent_slash == std::string::npos)
                        ? dir_str : dir_str.substr(parent_slash + 1);
                    if (dir_name == stem) {
                        QoreDir moduleDir(xsink, QCS_DEFAULT, dir_str.c_str());
                        if (!*xsink) {
                            ReferenceHolder<QoreListNode> fileList(moduleDir.listModuleSources(xsink), xsink);
                            if (!*xsink && fileList && fileList->size() > 0) {
                                int file_warn_mask = commit_warn_mask;
                                for (size_t i = 0; i < fileList->size(); ++i) {
                                    QoreStringValueHelper fname(fileList->retrieveEntry(i));
                                    std::string fpath = dir_str + QORE_DIR_SEP_STR + fname->c_str();
                                    std::string fcode = QoreDir::get_file_content(fpath);
                                    qore_program_private::get(pgm)->parsePending(fcode, fpath.c_str(), xsink, wsink,
                                        file_warn_mask);
                                    if (*xsink) {
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!*xsink) {
            pgm.parseCommit(xsink, wsink, commit_warn_mask);
        }

        mod_ctx.close();
    }
}

unsigned qore_render_diagnostic_frames(const std::vector<QoreDiagnostic>& diags,
        const std::function<const char* (const QoreDiagnostic&)>& source_text, FILE* os) {
    unsigned errors = 0;
    for (auto& d : diags) {
        if (d.error) {
            ++errors;
        }
        const char* sev = d.error ? "error" : "warning";
        // header: file[:line[:column]]: severity[semantic-id]: message; the line and column are 1-based, as in the text
        // form of the diagnostic (file:line:column, see ExceptionSink.cpp), and an unknown line or column is left
        // out; the caret below stands at the 0-based offset of the column, which the JSON form gives (qore#9444)
        fprintf(os, "%s", d.file.empty() ? "<input>" : d.file.c_str());
        if (d.start_line >= 0) {
            fprintf(os, ":%d", d.start_line);
            if (d.start_column >= 0) {
                fprintf(os, ":%d", d.start_column + 1);
            }
        }
        fprintf(os, ": %s[%s]: %s\n", sev, d.metadata.id.c_str(), d.message.c_str());

        // code frame: the source line plus a caret line under the offending span
        std::string line;
        if (extract_source_line(source_text(d), d.start_line, line)) {
            fprintf(os, "  %s\n", line.c_str());
            if (d.start_column >= 0) {
                std::string caret("  ");
                // pad up to the start column (columns are 0-based offsets within the line)
                for (int i = 0; i < d.start_column && i < (int)line.size(); ++i) {
                    caret += (line[i] == '\t') ? '\t' : ' ';
                }
                caret += '^';
                int span = (d.end_column > d.start_column) ? (d.end_column - d.start_column - 1) : 0;
                for (int i = 0; i < span; ++i) {
                    caret += '~';
                }
                fprintf(os, "%s\n", caret.c_str());
            }
        }
        if (!d.metadata.hint.empty()) {
            fprintf(os, "  help: %s\n", d.metadata.hint.c_str());
        }
    }
    return errors;
}

const QoreProgramLocation* qore_program_private_base::getLocationIntern(const QoreProgramLocation& loc) {
    // the unique locations are protected by the stripe lock alone: a lookup that adds a location (most of them, at
    // parse time) takes one lock, and fork() waits for the change (see recordLock()); nothing else is acquired here
    std::lock_guard<std::mutex> rl(threadContainerLock());
    loc_set_t::iterator i = loc_set.lower_bound(&loc);
    if (i == loc_set.end() || ltpgm()(&loc, *i)) {
        std::unique_ptr<QoreProgramLocation> lp(new QoreProgramLocation(loc));
        pgmloc.push_back(lp.get());
        // the vector owns the location now
        const QoreProgramLocation* rv = lp.release();
        loc_set.insert(i, rv);
        return rv;
    }
    return *i;
}

void qore_program_private_base::limitExpressionIndex() noexcept {
    // the entries are freed after the locks are released: other Programs share the stripe lock, and fork() takes it
    str_set_t old_strings;
    loc_set_t old_locations;
    std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
    std::lock_guard<std::mutex> rl(threadContainerLock());
    if (str_set.size() > MaxExpressionIndexEntries || loc_set.size() > MaxExpressionIndexEntries) {
        str_set.swap(old_strings);
        loc_set.swap(old_locations);
    }
}

const QoreProgramLocation* qore_program_private_base::getLocation(int sline, int eline) {
    return getLocationIntern(QoreProgramLocation(sline, eline));
}

const char* qore_program_private_base::addRuntimeString(const char* str) {
    std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
    str_set_t::iterator i = rt_str_set.lower_bound(str);
    if (i == rt_str_set.end() || strcmp(*i, str)) {
        // fork() waits for the change (see recordLock()); the copy is freed if it cannot be stored
        std::unique_ptr<char, decltype(&free)> copy(strdup(str), &free);
        if (!copy) {
            throw std::bad_alloc();
        }
        std::lock_guard<std::mutex> rl(threadContainerLock());
        rt_str_vec.push_back(copy.get());
        copy.release();
        i = rt_str_set.insert(i, rt_str_vec.back());
    }
    return *i;
}

const QoreProgramLocation* qore_program_private_base::getRuntimeLocation(const QoreProgramLocation& loc, int sline,
        int eline) {
    QoreProgramLocation loc1(loc);
    loc1.start_line = sline;
    loc1.end_line = eline;

    // the strings that the location refers to are not rolled back either (each is interned under the runtime
    // metadata lock, as addString() interns them)
    if (loc1.getFile()) {
        loc1.setFile(addRuntimeString(loc1.getFile()));
    }
    if (loc1.getSource()) {
        loc1.setSource(addRuntimeString(loc1.getSource()));
    }

    // the runtime locations are protected by the stripe lock alone, as the locations of parsed code
    // (getLocationIntern()); fork() waits for the change (see recordLock())
    std::lock_guard<std::mutex> rl(threadContainerLock());
    loc_set_t::iterator i = rt_loc_set.lower_bound(&loc1);
    if (i != rt_loc_set.end() && !ltpgm()(&loc1, *i)) {
        return *i;
    }
    std::unique_ptr<QoreProgramLocation> lp(new QoreProgramLocation(loc1));
    rt_pgmloc.push_back(lp.get());
    // owned by rt_pgmloc from here on
    QoreProgramLocation* rv = lp.release();
    rt_loc_set.insert(i, rv);
    return rv;
}

const QoreProgramLocation* qore_program_private_base::getRuntimeLocation(int sline, int eline) {
    return getRuntimeLocation(QoreProgramLocation(sline, eline), sline, eline);
}

const QoreProgramLocation* qore_program_private_base::getLocation(int sline, int eline, int scol, int ecol) {
    return getLocationIntern(QoreProgramLocation(sline, eline, scol, ecol));
}

const QoreProgramLocation* qore_program_private_base::getLocation(const QoreProgramLocation& loc, int sline, int eline) {
    QoreProgramLocation loc1(loc);
    loc1.start_line = sline;
    loc1.end_line = eline;
    return getLocationIntern(loc1);
}

const QoreProgramLocation* qore_program_private_base::getLocation(const QoreProgramLocation& loc, int sline,
        int eline, int scol, int ecol) {
    QoreProgramLocation loc1(loc);
    loc1.start_line = sline;
    loc1.end_line = eline;
    loc1.start_column = QoreProgramLineLocation::normalizeColumn(scol);
    loc1.end_column = QoreProgramLineLocation::normalizeColumn(ecol);
    return getLocationIntern(loc1);
}

int64 qore_program_private_base::setModuleOwnDomainsIntern(int64 n_dom, bool apply) {
    module_own_dom |= n_dom;
    if (!apply) {
        return QDOM_DEFAULT;
    }
    // the trust and the change of the options are one step with the lock of restrictions for restricted code
    // (checkCallerParseRestrictions()), which takes the same write lock first (qore#7916)
    std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
    int64 removed;
    {
        std::lock_guard<std::mutex> po_guard(po_mutex);
        // the restrictions locked for restricted code (the code parsed here for restricted callers, the restrictions
        // of the Program's creator) are kept: the library's trust does not cover them, or the code parsed here before
        // would run with it (qore#7916)
        const int64 trusted = n_dom & ~locked_restrictions.getLo();
        module_trusted_dom.fetch_or(trusted, std::memory_order_release);
        // the Program's own options: the module header's restrictions are scoped options of the parsing thread,
        // which the module's code does not have (issue #6207)
        removed = trusted & pwo.parse_options.loadShared().getLo();
    }
    if (!removed) {
        return QDOM_DEFAULT;
    }
    {
        // a change for the whole Program, made while the module header's options are in effect
        SharedParseOptionsWrite spw;
        pwo.parse_options &= ~QoreParseOptions(removed);
        noteOwnOptionsChanged();
    }
    // a module Program created with the restriction inherited from the Program loading it has empty
    // process-information variables (initProcessInfoVars()); once its declared domains remove the restriction, they
    // get the values that they have in a Program created without it, as the module's code reads them for every later
    // caller, not only for the one that loaded it first (qore#6954); code restricted from external information still
    // gets them empty (withholdProcessInfo())
    if ((removed & PO_NO_EXTERNAL_INFO) && !restrictsExternalInfo()) {
        fillProcessInfoVars();
    }
    // the module's %ifdef directives see the options it has
    for (auto& i : pomaps.pomap) {
        if (i.first && (removed & i.first) == i.first) {
            dmap_t::iterator di = dmap.find(i.second);
            if (di != dmap.end()) {
                dmap.erase(di);
            }
        }
    }
    return removed;
}

QoreValue qore_program_private_base::getRestrictedProcessInfoValue(const Var* v) const {
    assert(isProcessInfoVar(v));
    return qore_get_restricted_process_info_value(v);
}

QoreValue qore_get_restricted_process_info_value(const Var* v) {
    assert(v->isProcessInfo());
    if (v->getNameStr() == "ENV") {
        return new QoreHashNode(autoTypeInfo);
    }
    return new QoreListNode(stringTypeInfo);
}

bool qore_process_info_program_holds_own_values(const QoreProgram* pgm) {
    if (!pgm) {
        return false;
    }
    const qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    return pp->processInfoCleared() && pp->restrictsExternalInfo();
}

QoreValue qore_program_private_base::getProcessInfoValue(const Var* v) const {
    assert(isProcessInfoVar(v));
    if (v == env_var) {
        return ENV ? QoreValue(ENV->copy()) : QoreValue(new QoreHashNode(autoTypeInfo));
    }
    // an application that embeds the library without a command line (qore_setup_argv() is not called) has no
    // ARGV and no QORE_ARGV: the variables, whose type is a list, get an empty list
    QoreListNode* l = v == argv_var ? ARGV : QORE_ARGV;
    return l ? QoreValue(l->copy()) : QoreValue(new QoreListNode(stringTypeInfo));
}

void qore_program_private_base::fillProcessInfoVars() {
    for (Var* v : {argv_var, qore_argv_var, env_var}) {
        if (!v) {
            continue;
        }
        ExceptionSink sink;
        QoreValue old;
        {
            LValueHelper lvh(&sink);
            // an internal write of the Program, which the running code does not make
            if (!v->getProcessInfoLValue(lvh)) {
                // the old value is held here, so that the assignment releases none under the variable's lock
                old = lvh.getReferencedValue();
                lvh.assign(getProcessInfoValue(v), "<process information>");
            }
        }
        // the old value is released without the variable's lock: its release can run the code of destructors
        parkProcessInfoValue(old);
        if (sink) {
            // no caller can take the exception: it is reported as an exception that nothing handles
            sink.handleExceptions();
        }
    }
}

bool qore_program_private_base::withholdProcessInfo() const {
    // a Program counts as restricted only once its variables were emptied: every other Program fails closed
    return !(processInfoCleared() && restrictsExternalInfo())
        && qore_caller_restricts_domain(QDOM_EXTERNAL_INFO);
}

Var* qore_program_private_base::createProcessInfoVar(const char* name, const QoreTypeInfo* typeInfo, bool is_env,
        bool no_external_info) {
    // a Program created for a debugger (ProgramControl::createEvalProgram()) inherits the variables of the Program
    // that it is created for as references; it gets variables of its own instead, with the values of those if it is
    // not restricted from external information, so that its own options decide what they hold, and emptying them
    // never changes the other Program's
    Var* replaced = nullptr;
    Var* v = qore_root_ns_private::runtimeCreateOwnVar(*RootNS, *QoreNS, name, typeInfo, true, replaced);
    if (!v) {
        return nullptr;
    }
    // its reads and writes are checked for the code that runs (qore#9153)
    v->setProcessInfo(pgm);
    ExceptionSink xsink;
    QoreValue inherited;
    if (replaced) {
        if (!no_external_info) {
            inherited = replaced->eval();
        }
        // releasing a reference releases no value
        replaced->deref(&xsink);
    }
    if (no_external_info) {
        v->setInitial(is_env ? static_cast<AbstractQoreNode*>(new QoreHashNode(autoTypeInfo))
            : static_cast<AbstractQoreNode*>(new QoreListNode(stringTypeInfo)));
    } else if (replaced) {
        if (inherited.hasNode()) {
            v->setInitial(inherited.takeNode());
        } else {
            inherited.discard(&xsink);
        }
    } else if (is_env) {
        v->setInitial(ENV->copy());
    } else if (!strcmp(name, "ARGV") ? (bool)ARGV : (bool)QORE_ARGV) {
        v->setInitial((!strcmp(name, "ARGV") ? ARGV : QORE_ARGV)->copy());
    }
    assert(!xsink);
    return v;
}

void qore_program_private_base::initProcessInfoVars(bool no_external_info) {
    argv_var = createProcessInfoVar("ARGV", listTypeInfo, false, no_external_info);
    qore_argv_var = createProcessInfoVar("QORE_ARGV", listTypeInfo, false, no_external_info);
    env_var = createProcessInfoVar("ENV", hashTypeInfo, true, no_external_info);
    // the variables are empty from the start in a Program created with the restriction
    if (no_external_info && argv_var && qore_argv_var && env_var) {
        process_info_cleared.store(1, std::memory_order_release);
    }
}

void qore_program_private_base::processInfoRestrictionChanged(ExceptionSink* xsink) {
    if (!restrictsExternalInfo()) {
        resetProcessInfoCleared();
        return;
    }
    // the generation of the flag when the emptying starts: a reset meanwhile keeps it from being set below
    uint64_t start = process_info_cleared.load(std::memory_order_acquire);
    if (start & 1) {
        return;
    }
    // the variables get the values that they have in a Program created with the restriction; until all of them are
    // empty, code restricted from external information reads them empty (withholdProcessInfo())
    bool cleared = true;
    for (Var* v : {argv_var, qore_argv_var, env_var}) {
        if (!v) {
            cleared = false;
            continue;
        }
        ExceptionSink sink;
        QoreValue old;
        {
            LValueHelper lvh(&sink);
            // an internal write of the Program, which the running code does not make
            if (v->getProcessInfoLValue(lvh)) {
                cleared = false;
            } else {
                // the old value is held here, so that the assignment releases none, under the variable's lock
                old = lvh.getReferencedValue();
                if (lvh.assign(getRestrictedProcessInfoValue(v), "<process information>")) {
                    cleared = false;
                }
            }
        }
        // the old value is released without the variable's lock: its release can run the code of destructors
        if (xsink) {
            old.discard(&sink);
            xsink->assimilate(sink);
        } else {
            parkProcessInfoValue(old);
            if (sink) {
                // no caller can take the exception: it is reported as an exception that nothing handles
                sink.handleExceptions();
            }
        }
    }
    if (cleared) {
        // set only in the generation in which the emptying started: if the restriction was removed meanwhile (and
        // possibly added again by another change, which empties the variables itself), the flag stays reset
        process_info_cleared.compare_exchange_strong(start, start | 1, std::memory_order_acq_rel);
        // a change that removed the restriction after the flag was set here resets it
        if (!restrictsExternalInfo()) {
            resetProcessInfoCleared();
        }
    }
}

void qore_program_private_base::parkProcessInfoValue(QoreValue v) const {
    // a value that holds no object runs no code when it is released
    if (!needs_scan(v)) {
        v.discard(nullptr);
        return;
    }
    std::lock_guard<std::mutex> lg(process_info_parked_lock);
    // fork() waits for the change (see recordLock())
    std::lock_guard<std::mutex> rl(threadContainerLock());
    process_info_parked.push_back(v);
}

void qore_program_private_base::releaseParkedProcessInfo(ExceptionSink* xsink) {
    std::vector<QoreValue> parked;
    {
        std::lock_guard<std::mutex> lg(process_info_parked_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        parked.swap(process_info_parked);
    }
    for (QoreValue& v : parked) {
        v.discard(xsink);
    }
}

void qore_program_private_base::setDefines() {
    for (auto& i : pomaps.pomap) {
        if ((pwo.parse_options & i.first) == i.first) {
            dmap[i.second] = true;
        }
    }
}

void qore_program_private_base::clearStrippedDefines(const QoreParseOptions& stripped) {
    for (const auto& i : pomaps.pomap) {
        if (i.first && (stripped & i.first) == i.first) {
            dmap_t::iterator di = dmap.find(i.second);
            if (di != dmap.end()) {
                di->second.discard(nullptr);
                dmap.erase(di);
            }
            source_defines.erase(i.second);
        }
    }
}

namespace {

// module API version as a formatted string for ${QORE_MODULE_VERSION}
inline std::string qore_module_api_version_str() {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d.%d", QORE_MODULE_API_MAJOR, QORE_MODULE_API_MINOR);
    return buf;
}

// Expand ${NAME} variable references in `in` into `out`.
// Returns true on success, false on error (with `err` populated with a human-readable reason).
// Supports \$ as a literal $ escape.  Recognises the predefined macros listed in the design doc;
// falls back to the process environment for anything else.  Unknown macros and unset env vars
// produce an error (no silent empty substitution — see design doc "Error cases").
bool expand_module_path_macros(const std::string& in, std::string& out, std::string& err,
        qore_program_private_base& pp) {
    out.clear();
    out.reserve(in.size());
    const char* const data = in.data();
    const size_t n = in.size();
    for (size_t i = 0; i < n; ) {
        char c = data[i];
        if (c == '\\' && i + 1 < n && data[i + 1] == '$') {
            out.push_back('$');
            i += 2;
            continue;
        }
        if (c == '$' && i + 1 < n && data[i + 1] == '{') {
            // find closing '}'
            size_t j = i + 2;
            while (j < n && data[j] != '}') {
                ++j;
            }
            if (j >= n) {
                err = "expected '}' to close variable reference";
                return false;
            }
            std::string name(data + i + 2, j - (i + 2));
            if (name.empty()) {
                err = "empty variable name in ${...}";
                return false;
            }
            // predefined macros
            const char* expansion = nullptr;
            std::string owned;
            if (name == "SCRIPT_DIR") {
                if (pp.script_dir.empty()) {
                    err = "${SCRIPT_DIR} is not available (parse input has no on-disk file)";
                    return false;
                }
                expansion = pp.script_dir.c_str();
            } else if (name == "SCRIPT_NAME") {
                if (pp.script_name.empty()) {
                    err = "${SCRIPT_NAME} is not available (parse input has no on-disk file)";
                    return false;
                }
                expansion = pp.script_name.c_str();
            } else if (name == "SCRIPT_PATH") {
                if (pp.script_path.empty()) {
                    err = "${SCRIPT_PATH} is not available (parse input has no on-disk file)";
                    return false;
                }
                expansion = pp.script_path.c_str();
            } else if (name == "PROGRAM_DIR") {
                // Per design, PROGRAM_DIR refers to the TOP-LEVEL program file's directory —
                // same as SCRIPT_DIR for the top-level program, but in a module (.qm/.qc) it
                // yields the parent program's script_dir.  We walk up via the thread-local
                // getProgram() chain isn't stable here, so approximate with script_dir —
                // this matches user intent in this case because the entrypoint directive
                // fires during the top-level parse.  (Future work: thread a parent pointer
                // through qore_program_private to distinguish the two.)
                if (pp.script_dir.empty()) {
                    err = "${PROGRAM_DIR} is not available (parse input has no on-disk file)";
                    return false;
                }
                expansion = pp.script_dir.c_str();
            } else if (name == "QORE_VERSION") {
                expansion = QORE_VERSION;
            } else if (name == "QORE_PREFIX") {
                expansion = qore_install_prefix;
            } else if (name == "QORE_MODULE_VERSION") {
                owned = qore_module_api_version_str();
                expansion = owned.c_str();
            } else {
                QoreEnvironmentValue env_val_holder(name.c_str());
                if (!env_val_holder) {
                    err = "undefined variable '";
                    err += name;
                    err += "' in path argument";
                    return false;
                }
                // the value is copied: the holder's copy of it ends with this block, before it is appended
                owned = env_val_holder.str();
                expansion = owned.c_str();
            }
            out.append(expansion);
            i = j + 1;
            continue;
        }
        if (c == '$' && i + 1 < n && data[i + 1] == '$') {
            // literal $ via $$
            out.push_back('$');
            i += 2;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return true;
}

} // anonymous namespace

int qore_program_private_base::applyModulePathDirective(bool prepend, std::string raw_path,
        const QoreProgramLocation& loc) {
    const char* directive_name = prepend ? "prepend-module-path" : "append-module-path";

    // Strip surrounding whitespace
    auto lstrip = [](std::string& s) {
        size_t i = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
            ++i;
        }
        if (i) {
            s.erase(0, i);
        }
    };
    auto rstrip = [](std::string& s) {
        while (!s.empty()) {
            char c = s.back();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                s.pop_back();
            } else {
                break;
            }
        }
    };
    lstrip(raw_path);
    rstrip(raw_path);

    // Strip surrounding double-quotes, if any — the new-style directive uses quoted paths
    if (raw_path.size() >= 2 && raw_path.front() == '"' && raw_path.back() == '"') {
        raw_path = raw_path.substr(1, raw_path.size() - 2);
    }

    if (raw_path.empty()) {
        parse_error(loc, "missing argument to %%%s", directive_name);
        return -1;
    }

    std::string expanded;
    std::string err;
    if (!expand_module_path_macros(raw_path, expanded, err, *this)) {
        parse_error(loc, "%%%s: %s", directive_name, err.c_str());
        return -1;
    }

    if (expanded.empty()) {
        parse_error(loc, "%%%s: empty path computed from variable expansion", directive_name);
        return -1;
    }

    // a directory that code that is not trusted adds is that code's choice, not one of the host's (qore#7908); not
    // one that the source of a library module adds
    const bool tenant = !qore_program_private::get(*pgm)->library_module && qore_program_code_is_untrusted(pgm);

    // another thread can search the module path for this Program or copy its lists meanwhile
    AutoLocker al(module_path_lock);
    auto& target = prepend ? prepended_module_paths : appended_module_paths;

    // silent dedup (design: "silent dedup at insert time")
    for (const std::string& existing : target) {
        if (existing == expanded) {
            return 0;
        }
    }

    // marked before it is added, so that it is never searched unmarked
    {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        if (tenant) {
            tenant_module_paths.insert(expanded);
        }
        if (prepend) {
            target.insert(target.begin(), std::move(expanded));
        } else {
            target.push_back(std::move(expanded));
        }
    }
    return 0;
}

QoreHashNode* qore_program_private::runTimeGetAllDefines() {
    AutoLocker al(plock);
#ifdef DEBUG
    QoreDbgProgramPlockGuard plock_guard;
#endif
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);

    for (auto& i : dmap) {
        ph->setKeyValueIntern(i.first.c_str(), i.second.refSelf());
    }
    return h.release();
}

void qore_program_private::doThreadInit(ExceptionSink* xsink) {
    // create/destroy temporary ExceptionSink object if necessary
    std::unique_ptr<ExceptionSink> xs;
    if (!xsink) {
        xs.reset(new ExceptionSink);
        xsink = xs.get();
    }

    // if there is any thread-initialization code, execute it here
    // the thread can enter the Program for the destructor of an object: see RObject::DestructorCodeHelper; declared
    // first, as the reference to the code can be the last one if the code sets another one
    RObject::DestructorCodeHelper dch;
    ReferenceHolder<ResolvedCallReferenceNode> ti(xsink);
    QoreThreadRuntimeParseOptions ti_po;
    {
        AutoLocker al(tlock);
        ti = thr_init ? thr_init->refRefSelf() : 0;
        if (ti) {
            ti_po = thr_init_po;
        }
    }
    if (ti) {
        // the code runs with the options of the code that set it (qore#6208)
        QoreThreadRuntimeParseOptionsHelper po_helper(&ti_po);
        ValueHolder v(ti->invoke(0, xsink), xsink);
    }
}

// returns true if the code may need a scan: a value the Program reports to the garbage collector
static bool program_code_needs_scan(const ResolvedCallReferenceNode* code) {
    return code && needs_scan(code);
}

// returns true if the handlers hold a value that needs a scan
static bool program_handlers_need_scan(const QoreThreadEntryHandlers* h) {
    return h && (program_code_needs_scan(h->on_enter) || program_code_needs_scan(h->on_exit));
}

bool qore_program_private::scanValuesNeedScanIntern() const {
    return program_code_needs_scan(thr_init)
        || program_handlers_need_scan(thread_entry_handlers.load(std::memory_order_relaxed));
}

void qore_program_private::scanValuesChangedIntern(bool removed,
        std::initializer_list<const ResolvedCallReferenceNode*> stored) {
    assert(scan_holder);
    // a value given up loses the reference that the object's recursive set may count as internal; the mark is made
    // before the value can be released, which is done after tlock (see RObject::edgesRemoved())
    if (removed && scan_registered) {
        scan_holder->edgesRemoved();
    }
    // the object scans its private data only while the Program holds a value that needs a scan
    bool need = scanValuesNeedScanIntern();
    if (need != scan_registered) {
        scan_registered = need;
        if (need) {
            scan_holder->incScanPrivateData();
        } else {
            scan_holder->decScanPrivateData();
        }
    }
    // no scan follows the new edges: the recursive sets they change must not trust their counts until one has; the
    // values are marked under tlock, while the Program still references them (see qore_dgc_value_stored())
    for (const ResolvedCallReferenceNode* code : stored) {
        if (program_code_needs_scan(code)) {
            qore_dgc_value_stored(*scan_holder, QoreValue(const_cast<ResolvedCallReferenceNode*>(code)));
        }
    }
}

void qore_program_private::setScanHolder(QoreObject& obj) {
    qore_object_private* o = qore_object_private::get(obj);
    {
        AutoLocker al(tlock);
        assert(!scan_holder);
        assert(!scan_registered);
        o->tRef();
        scan_holder = o;
        // code set before the object held the Program
        QoreThreadEntryHandlers* h = thread_entry_handlers.load(std::memory_order_relaxed);
        scanValuesChangedIntern(false, {thr_init, h ? h->on_enter : nullptr, h ? h->on_exit : nullptr});
    }
    // another thread can have deleted the object since it got the Program: a release of the Program that is still to
    // come clears the holder (qore_object_private_data_released()), one that was made before did not find it
    if (!o->checkData(CID_PROGRAM)) {
        clearScanHolder();
    }
}

void qore_program_private::clearScanHolder() {
    qore_object_private* o;
    {
        AutoLocker al(tlock);
        if (!scan_holder) {
            return;
        }
        o = scan_holder;
        if (scan_registered) {
            // the object no longer reports values that its recursive set may count as internal
            o->edgesRemoved();
            o->decScanPrivateData();
            scan_registered = false;
        }
        scan_holder = nullptr;
    }
    // the weak reference is released without the lock, as it can free the object's memory
    o->tDeref();
}

void qore_object_private_data_released(qore_classid_t key, AbstractPrivateData* pd) {
    // the object that held the Program no longer reports its code: the Program can be released or owned by others
    if (key == CID_PROGRAM) {
        qore_program_private::clearScanHolder(*static_cast<QoreProgram*>(pd));
    }
}

bool qore_program_private::scanMembers(RObject& obj, RSetHelper& rsh) {
    // the lock is only tried: a scan must not block (see design/dgc.md, "A container that a scan finds locked")
    if (tlock.trylock()) {
        rsh.containerContended(obj);
        return false;
    }
    AutoLocker al(tlock, true);

    // the values are reported only by the object that the Program counts as their holder, so that each is reported
    // once, and only while it counts them, so that every value it gives up marks the object
    if (!scan_registered || static_cast<RObject*>(scan_holder) != &obj) {
        return false;
    }

    if (thr_init && obj.scanCheck(rsh, thr_init)) {
        return true;
    }
    QoreThreadEntryHandlers* h = thread_entry_handlers.load(std::memory_order_relaxed);
    if (h) {
        if (h->on_enter && obj.scanCheck(rsh, h->on_enter)) {
            return true;
        }
        if (h->on_exit && obj.scanCheck(rsh, h->on_exit)) {
            return true;
        }
    }
    return false;
}

// returns true if there was already a thread init closure set, false if not
bool qore_program_private::setThreadInit(const ResolvedCallReferenceNode* n_thr_init, ExceptionSink* xsink) {
    // the old code is released after the lock, as releasing it can run destructors
    ReferenceHolder<ResolvedCallReferenceNode> old(xsink);
    // the options of the code that sets it, which it runs with, without the application of a call of module code,
    // as it runs for every thread that enters the Program (qore#6208); the old ones are released after the lock, as
    // their references to Programs can be the last ones
    QoreThreadRuntimeParseOptions po = n_thr_init ? QoreThreadRuntimeParseOptions::captureForThread()
        : QoreThreadRuntimeParseOptions();
    {
        AutoLocker al(tlock);
        old = thr_init;
        thr_init = n_thr_init ? n_thr_init->refRefSelf() : nullptr;
        std::swap(thr_init_po.po, po.po);
        std::swap(thr_init_po.override, po.override);
        // the init code runs for the code that set it, with its restrictions (qore#6844)
        std::swap(thr_init_po.caller_domain_restrictions, po.caller_domain_restrictions);
        std::swap(thr_init_po.lent_to_domain_restrictions, po.lent_to_domain_restrictions);
        // and with the restrictions that a Program that it creates would take for it (qore#7039)
        std::swap(thr_init_po.program_creation, po.program_creation);
        if (scan_holder) {
            scanValuesChangedIntern(program_code_needs_scan(*old), {thr_init});
        }
    }
    return (bool)old;
}

bool qore_program_private::setThreadEntryHandler(const ResolvedCallReferenceNode* on_enter,
        const ResolvedCallReferenceNode* on_exit, ExceptionSink* xsink, bool for_delete) {
    QoreThreadEntryHandlers* nh = (on_enter || on_exit) ? new QoreThreadEntryHandlers(on_enter, on_exit) : nullptr;
    QoreThreadEntryHandlers* old;
    {
        AutoLocker al(tlock);
        if (!for_delete) {
            had_thread_entry_handlers.store(nh != nullptr, std::memory_order_relaxed);
        }
        old = thread_entry_handlers.exchange(nh, std::memory_order_relaxed);
        if (scan_holder) {
            scanValuesChangedIntern(program_handlers_need_scan(old),
                {nh ? nh->on_enter : nullptr, nh ? nh->on_exit : nullptr});
        }
    }
    // threads that ran the old entry handler hold their own reference until they have run the paired exit handler;
    // releasing the handlers can run destructors, so it is done without the lock
    if (!old) {
        return false;
    }
    old->deref(xsink);
    return true;
}

void qore_program_private_base::newProgram() {
    base_object = true;
    po_locked = false;
    exec_class = false;

    // a Program created without a parent is the root of a thread-local data family; the hash of each thread is
    // created when the thread first saves data in the family (see qore_program_private::getThreadDataRef())
    tld_root.store(pgm->priv, std::memory_order_release);

    //printd(5, "qore_program_private_base::newProgram() this: %p\n", this);

    // copy global feature list to local list
    for (const auto& i : qoreFeatureList) {
        featureList.insert(i.c_str());
    }

    // the namespaces are set up in the new Program, which is only made current: no code of the Program runs here
    // (qore#6185)
    QoreProgramContextHelper pch(pgm);

    // setup namespaces
    {
        // the copies are made before the Program's private data are complete (issue #6419)
        QoreTypeOwnerProgramCopyScope copy_scope;
        qore_root_ns_private::copy(*staticSystemNamespace, pwo.parse_options, pgm, RootNS);
    }

    QoreNS = RootNS->rootGetQoreNamespace();
    assert(QoreNS);

    // setup initial defines
    // add platform defines; a string is held until it is stored, as the entry for it can fail to be created
    // (std::bad_alloc; qore#8772): since C++17, the right side of an assignment is evaluated first
    auto add_string_define = [this] (const char* name, const char* str) {
        ValueHolder v(new QoreStringNode(str), nullptr);
#ifdef DEBUG
        // a test fails the creation of the entry here (qore#8772)
        if (qore_dbg_program_construction_fails_now(QDBG_PCF_DEFINE_ENTRY)) {
            throw std::bad_alloc();
        }
#endif
        QoreValue& entry = dmap[name];
        entry = v.release();
    };
    add_string_define("QoreVersionString", qore_version_string);
    dmap["QoreVersionMajor"] = qore_version_major;
    dmap["QoreVersionMinor"] = qore_version_minor;
    dmap["QoreVersionSub"] = qore_version_sub;
    dmap["QoreVersionPatch"] = qore_version_patch;
    dmap["QoreVersionBuild"] = qore_build_number;
    dmap["QoreVersionBits"] = qore_target_bits;
    add_string_define("QorePlatformCPU", TARGET_ARCH);
    add_string_define("QorePlatformOS", TARGET_OS);

#ifdef _Q_WINDOWS
    dmap["Windows"] = true;
#else
    dmap["Unix"] = true;
#endif

    if (pwo.parse_options & PO_IN_MODULE) {
        dmap["QoreHasUserModuleLicense"] = true;
    }

    // DBI driver option information declares the options whose values are sensitive (qore#7070)
    dmap["QORE_HAVE_DBI_SENSITIVE_OPTIONS"] = true;
    // DBI drivers declare a database name that can hold credentials (qore#7275)
    dmap["QORE_HAVE_DBI_SENSITIVE_DBNAME"] = true;
    // DBI drivers can declare the options that choose the connection target (qore#8343)
    dmap["QORE_HAVE_DBI_DESTINATION_OPTIONS"] = true;
    // Program::deserialize() exists (qore#7146)
    dmap["QORE_HAS_PROGRAM_DESERIALIZE"] = true;
    // Program::serialize() and Program::serializeToData() exist (qore#7146)
    dmap["QORE_HAS_PROGRAM_SERIALIZE"] = true;
    // Serializable::serializeTrusted(), serializeTrustedToData() and deserializeTrusted() exist (qore#7146)
    dmap["QORE_HAS_SERIALIZE_TRUSTED"] = true;
    // Util::parse_to_qore_literal_value() exists (Util 3.8, which is installed with the library; qore#9695)
    dmap["QORE_HAS_PARSE_LITERAL_VALUE"] = true;

    // the built-in defines that the identity of an AOT image fixes (the version and the platform): a conditional on
    // them takes the same branch where the code is compiled and where it is loaded (qore#6351); not the options
    // below or QoreDebug, which depend on the build configuration of the library (a qmod compiled by one build of the
    // library is loaded by another of the same sources) or on the process (HAVE_SIGNAL_HANDLING)
    for (auto& i : dmap) {
        builtin_defines.insert(i.first);
    }

    // the sandbox features that Qore code can test for, named as their C++ feature macros
    dmap["QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL"] = true;
    dmap["QORE_HAVE_SANDBOX_OBJECT_OWNER_CHECK"] = true;
    dmap["QORE_HAVE_SANDBOX_OBJECT_TRANSFER"] = true;

    QoreNamespace* ns = QoreNS->findLocalNamespace("Option");
    assert(ns);
    ConstantListIterator cli(qore_ns_private::getConstantList(ns));
    while (cli.next()) {
        QoreValue v = cli.getEntry()->getParseDefineValue();
        // skip boolean options defined as False
        if (v.getType() == NT_BOOLEAN && !v.getAsBool()) {
            continue;
        }

        // held until it is stored, as above
        ValueHolder ref(v.refSelf(), nullptr);
        QoreValue& entry = dmap[cli.getName()];
        entry = ref.release();
    }

#ifdef DEBUG
    // if Qore library debugging is enabled, then set an option
    dmap["QoreDebug"] = true;
#endif
}

bool qore_program_private_base::libraryMayDefine(const char* name) const {
    if (!strcmp(name, "QoreDebug")) {
        return true;
    }
    for (const auto& i : pomaps.pomap) {
        if (i.second && !strcmp(i.second, name)) {
            return true;
        }
    }
    QoreNamespace* ns = QoreNS ? QoreNS->findLocalNamespace("Option") : nullptr;
    return ns && qore_ns_private::getConstantList(ns).inList(name);
}

// true if the creator is the code of a user module, or a Program that such code created (qore#8703)
static bool qore_program_created_by_module_code(const qore_program_private* cp) {
    return cp->isModuleCreated() || cp->module_program.load(std::memory_order_acquire)
        || cp->pwo.parse_options.load().hasAny(QoreParseOptions(PO_IN_MODULE));
}

//! The flag of the URL parse mode of a Program that marks a mode set by code that a restricting sandbox governs: the
//! mode is a floor, and the process-wide mode applies when it is stricter (qore#8827)
static constexpr int Q_URL_PARSE_MODE_FLOOR = 0x10;

//! Returns the mode (QORE_URL_PARSE_*) of a stored URL parse mode, or -1 if none is set
static int q_url_parse_mode_value(int stored) {
    return stored < 0 ? -1 : (stored & ~Q_URL_PARSE_MODE_FLOOR);
}

//! Merges the URL parse mode of a creator into the one stored for a Program: the stricter mode is kept, with the
//! floor flag of either side, so that creating a Program never makes a mode less strict, now or when the
//! process-wide mode is made stricter later (a Program whose parent or creator has a floor follows the process-wide
//! mode as that one does)
static int q_url_parse_mode_merge(int stored, int creator) {
    if (stored < 0) {
        return creator;
    }
    int mode = q_url_parse_mode_value(stored);
    int creator_mode = q_url_parse_mode_value(creator);
    return (creator_mode > mode ? creator_mode : mode) | ((stored | creator) & Q_URL_PARSE_MODE_FLOOR);
}

void qore_program_private_base::inheritUrlParseMode(const QoreProgram& creator) {
    int creator_mode = creator.priv->url_parse_mode.load(std::memory_order_acquire);
    if (creator_mode < 0) {
        return;
    }
    int stored = url_parse_mode.load(std::memory_order_acquire);
    while (true) {
        int merged = q_url_parse_mode_merge(stored, creator_mode);
        if (merged == stored || url_parse_mode.compare_exchange_weak(stored, merged, std::memory_order_acq_rel)) {
            break;
        }
    }
}

int qore_program_get_url_parse_mode(const QoreProgram* pgm) {
    int stored = qore_program_private::get(*const_cast<QoreProgram*>(pgm))->url_parse_mode
        .load(std::memory_order_acquire);
    int mode = q_url_parse_mode_value(stored);
    if (mode >= 0 && (stored & Q_URL_PARSE_MODE_FLOOR)) {
        // a mode set by code that a restricting sandbox governs is never less strict than the process-wide mode
        int global = qore_global_url_parse_mode.load(std::memory_order_acquire);
        if (global > mode) {
            return global;
        }
    }
    return mode;
}

void qore_program_set_url_parse_mode(QoreProgram* pgm, int mode, bool floor) {
    assert(mode >= -1 && mode <= QORE_URL_PARSE_STRICT);
    if (mode >= 0) {
        qore_url_parse_mode_program_set.store(true, std::memory_order_release);
    }
    qore_program_private::get(*pgm)->url_parse_mode.store(mode >= 0 && floor ? mode | Q_URL_PARSE_MODE_FLOOR : mode,
        std::memory_order_release);
}

void qore_program_private_base::setCreatorChain(const QoreProgram& creator) {
    assert(creator_ids.empty());
    // the creator chain: the creator first, then the Programs that created it
    creator_ids.reserve(creator.priv->creator_ids.size() + 1);
    creator_ids.push_back(creator.priv->getProgramId());
    creator_ids.insert(creator_ids.end(), creator.priv->creator_ids.begin(), creator.priv->creator_ids.end());
    // a Program that the code of a user module creates, or that a Program of such code creates, is kept by the module
    // for all of its callers (qore#8703)
    module_created.store(qore_program_created_by_module_code(creator.priv), std::memory_order_relaxed);
}

void qore_program_private_base::addCreatorChain(const QoreProgram& creator) {
    // the chain of the parent is set when the child is created
    assert(!creator_ids.empty());
    // a child of a Program that module code made with ProgramControl::createEvalProgram() is kept by the module as well
    // (the parent, whose chain was set, is not the module's)
    if (!module_created.load(std::memory_order_relaxed) && qore_program_created_by_module_code(creator.priv)) {
        module_created.store(true, std::memory_order_relaxed);
    }
    qore_program_id_t creator_id = creator.priv->getProgramId();
    if (!isCreatedBy(creator_id)) {
        creator_ids.push_back(creator_id);
    }
    for (qore_program_id_t id : creator.priv->creator_ids) {
        if (!isCreatedBy(id)) {
            creator_ids.push_back(id);
        }
    }
}

void qore_program_private_base::setParent(QoreProgram* p_pgm, const QoreParseOptions& n_parse_options,
        const QoreParseOptions* p_parse_options) {
    //printd(5, "qore_program_private_base::setParent() this: %p parent: %p (parent lvl: %p) this: %p (this pgm: %p) "
    //    "parent po: %lld new po: %lld parent no_child_po_restrictions: %d\n", this, p_pgm,
    //    p_pgm->priv->sb.getLVList(), this, pgm, p_pgm->priv->pwo.parse_options, n_parse_options,
    //    p_pgm->priv->pwo.parse_options & PO_NO_CHILD_PO_RESTRICTIONS);

    TZ.store(p_pgm->currentTZ(), std::memory_order_release);
    // the URL parse mode of the creator is inherited, so that code that a sandbox governs cannot leave the mode that
    // the creator has by creating a Program (qore#8827)
    url_parse_mode.store(p_pgm->priv->url_parse_mode.load(std::memory_order_acquire), std::memory_order_release);

    setCreatorChain(*p_pgm);

    // the parent's options are read once, so that the test and the steps below use the same value (issue #6078); the
    // creator's checks read them already, and the child inherits that value, not one that changed meanwhile (#6176)
    QoreParseOptions p_po = p_parse_options ? *p_parse_options : p_pgm->priv->pwo.parse_options.load();
    // PO_IN_MODULE marks the Program of a user module: a Program that the module's code creates is not module code,
    // so it does not inherit the mark, or the caller walk would look past it as module code (qore#7067)
    p_po &= ~QoreParseOptions(PO_IN_MODULE);
    // if children inherit restrictions, then set all child restrictions
    if (!(p_po & PO_NO_CHILD_PO_RESTRICTIONS)) {
        // lock child parse options
        // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
        qore_note_program_debugger_lack();
        po_locked = true;
        // turn on all restrictions in the child that are set in the parent, and make sure all options that give more
        // freedom and are off in the parent program are turned off in the child, except PO_ALLOW_REPARSE, which only
        // allows code to be parsed in the child more than once (as restrictForCreator() does for independent and
        // evaluation Programs; qore#9481); the mask must be the full-width one: the legacy PO_POSITIVE_OPTIONS cannot
        // hold extended (bits 64+) positive options, which would then pass to the child unchecked
        pwo.parse_options = (pwo.parse_options | p_po)
            & (p_po | ~QoreParseOptions::POSITIVE_OPTIONS | QoreParseOptions(PO_ALLOW_REPARSE));
        // the child keeps the restrictions of its parent and those it was created with
        locked_restrictions = pwo.parse_options & ~QoreParseOptions::POSITIVE_OPTIONS;
    } else {
        pwo.parse_options = n_parse_options;
        po_locked = !(n_parse_options & PO_NO_CHILD_PO_RESTRICTIONS);
        if (po_locked) {
            // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
            qore_note_program_debugger_lack();
            // a locked child keeps the restrictions that it was created with
            locked_restrictions = n_parse_options & ~QoreParseOptions::POSITIVE_OPTIONS;
        }
    }

    // share the thread-local data of the parent's family
    joinThreadDataFamily(p_pgm);

    {
        // keeps the parent from being cleared while its namespaces are copied; it takes no parse lock: the copy is
        // made under the parent's namespace read lock, and ProgramControl::createEvalProgram() holds the parent's
        // parse lock as well, so that no code is parsed in it meanwhile.  The parent is the current Program
        // (Program::constructor()), or a Program that the caller holds a thread count on (createEvalProgram()), so
        // its data are not cleared while they are copied, also if its deletion starts meanwhile, in which case
        // entering it fails and the exception is discarded
        ExceptionSink rah_xsink;
        ProgramRuntimeParseAccessHelper rah(&rah_xsink, p_pgm);
        rah_xsink.clear();
        // setup derived namespaces; the copies are made before the Program's private data are complete (issue #6419)
        QoreTypeOwnerProgramCopyScope copy_scope;
        qore_root_ns_private::copy(*p_pgm->priv->RootNS, n_parse_options, pgm, RootNS);
    }
    QoreNS = RootNS->rootGetQoreNamespace();

    // An explicit parent execution mode is inherited for as long as the child's parse options support it, including
    // after they change (by the child's own %modern, for example); otherwise the child selects its automatic mode from
    // its own parse options (modern -> tiered, legacy -> AST); see syncExecModeWithParseOptions()
    applyParseOptionImplications();
    inheritExecMode(p_pgm->priv);

    // copy parent feature list; this Program is not visible to other threads yet, but the parent's list gains
    // entries while a module is loaded into the parent in another thread; a feature of a binary module stands for the
    // module's namespace in this Program (a load of the module returns when the feature is present), so the features
    // are not inherited when the namespace copy above skipped the builtin namespaces (PO_NO_SYSTEM_API, see
    // QoreNamespaceList::QoreNamespaceList()): a load of a module in this Program then merges its namespace, as for a
    // module that the parent has not loaded (qore#8863).  With only some of the system options set, the copy has
    // the namespace of the module with what the options keep out left out, and the module cannot be merged over it.
    // The builtin features (sql, threads, the capabilities of the library, ...) are not module namespaces and are
    // always the child's, as for a Program without a parent (see newProgram())
    if ((n_parse_options & PO_NO_SYSTEM_API) != PO_NO_SYSTEM_API) {
        QoreSafeRWReadLocker rl(p_pgm->priv->featureLock);
        for (auto& i : p_pgm->priv->featureList) {
            assert(featureList.find(i) == featureList.end());
            featureList.insert(i);
        }
    } else {
        for (const auto& i : qoreFeatureList) {
            featureList.insert(i.c_str());
        }
    }

    // copy top-level local variables in case any are referenced in static methods in the parent program (static
    // methods are executed in the child's space)
    const LVList* lvl = p_pgm->priv->sb.getLVList();
    if (lvl)
        sb.assignLocalVars(lvl);

    // copy program defines to child program, with the record of those that the parent's host did not set
    for (auto& i : p_pgm->priv->dmap) {
        // the reference is held until it is stored, as the entry for it can fail to be created (std::bad_alloc;
        // qore#8772): since C++17, the right side of an assignment is evaluated first
        ValueHolder ref(i.second.refSelf(), nullptr);
#ifdef DEBUG
        // a test fails the creation of the entry here (qore#8772)
        if (qore_dbg_program_construction_fails_now(QDBG_PCF_DEFINE_ENTRY)) {
            throw std::bad_alloc();
        }
#endif
        QoreValue& entry = dmap[i.first];
        entry = ref.release();
    }
    source_defines = p_pgm->priv->source_defines;

    // inherit parent's %prepend-module-path / %append-module-path lists so subprograms
    // see the same module search surface their parent established (design:
    // design/qore-module-structure.md, "Module Search Path")
    // the directories that code that is not trusted added stay its choice in the child (qore#7908); read under the
    // parent's lock, as a parse in the parent can add to them meanwhile; the child is not yet shared
    {
        AutoLocker al(p_pgm->priv->module_path_lock);
        prepended_module_paths = p_pgm->priv->prepended_module_paths;
        appended_module_paths = p_pgm->priv->appended_module_paths;
        tenant_module_paths = p_pgm->priv->tenant_module_paths;
    }

    // the external data of the parent is copied after this Program is fully constructed; see
    // copyExternalData(), called from qore_program_private's constructor, which reads the parent's external data
    // under the parent's lock
    ext_parent = !(n_parse_options & PO_NO_INHERIT_PROGRAM_DATA) ? p_pgm : nullptr;
}

// see InheritAllUserCodeHelper
thread_local constinit bool q_inherit_all_user_code = false;

namespace {
//! a copy of the external data of a Program made by the current thread in copyExternalData()
/** The frames of a thread form a stack, as a copy() can create a Program itself, which copies the data of its own
    parent.  The child of a fork() counts the copies of its forking thread with them: the copies of the parent's other
    threads do not go on in the child (see qore_program_private::fixupAfterFork()).
*/
struct ExtDataCopyFrame {
    const qore_program_private_base* parent;
    ExtDataCopyFrame* prev;
};

thread_local ExtDataCopyFrame* ext_data_copy_frames = nullptr;
}

unsigned qore_program_private_base::getOwnExtDataCopies() const {
    unsigned rc = 0;
    for (const ExtDataCopyFrame* f = ext_data_copy_frames; f; f = f->prev) {
        if (f->parent == this) {
            ++rc;
        }
    }
    return rc;
}

int qore_program_private_base::copyExternalData(ExceptionSink* xsink) {
    if (!ext_parent) {
        return 0;
    }
    QoreProgram* p_pgm = ext_parent;
    ext_parent = nullptr;
    qore_program_private_base* parent = p_pgm->priv;

    // The entries are taken under the parent's lock, and copied without it: copy() runs module code, which takes
    // the module's own locks, while a thread of the module can hold one of them when it takes the Program lock (ex:
    // to parse or to look up its external data), which would deadlock with a copy made under the lock.  The entries
    // stay valid meanwhile: removeExternalData() and del() wait until no copy is in progress, and the parent is
    // referenced by the code creating the child Program.
    std::vector<extmap_t::value_type> parent_data;
    {
        AutoLocker al(parent->plock);
        if (parent->extmap.empty()) {
            return 0;
        }
        parent_data.assign(parent->extmap.begin(), parent->extmap.end());
        ++parent->ext_copy_count;
    }
    ON_BLOCK_EXIT([parent] () {
        AutoLocker al(parent->plock);
        assert(parent->ext_copy_count);
        if (!--parent->ext_copy_count && parent->ext_copy_waiting) {
            parent->ext_copy_cond.broadcast();
        }
    });
    // a copy() can create a Program itself, which copies the data of its own parent; the frame is removed before the
    // count is decremented
    ExtDataCopyFrame frame = {parent, ext_data_copy_frames};
    ext_data_copy_frames = &frame;
    ON_BLOCK_EXIT([&frame] () {
        ext_data_copy_frames = frame.prev;
    });

    // the errors of the module callbacks; the caller's sink may hold exceptions already (issue #6786)
    ExceptionSink copy_xsink;
    for (auto& i : parent_data) {
        // External data whose state belongs to the parent alone returns nullptr rather than a copy (the AOT
        // script data does: a child Program runs its own AOT load).  Storing that null would crash the
        // init() loop below, and again when the child's teardown calls doDeref() on it.
        AbstractQoreProgramExternalData* copy = qore_ext_data_copy(i.second, pgm, &copy_xsink);
        if (copy_xsink) {
            // a copy made with the exception was released already
            assert(!copy);
            break;
        }
        if (copy) {
            try {
#ifdef DEBUG
                // a test fails the store of the copy here, as its allocation can (qore#8772)
                if (qore_dbg_program_construction_fails_now(QDBG_PCF_EXTERNAL_DATA_STORE)) {
                    throw std::bad_alloc();
                }
#endif
                // the Program is registered already, so other threads can look up its external data
                AutoLocker al(plock);
                std::lock_guard<std::mutex> rl(threadContainerLock());
                extmap.insert(extmap_t::value_type(i.first, copy));
            } catch (...) {
                // the copy that could not be stored is released, in the sink made with the Program, as a sink of its
                // own needs memory; the constructor releases the others (qore#8772)
                try {
                    qore_ext_data_deref(copy, &failed_construction_xsink);
                } catch (...) {
                }
                failed_construction_xsink.clear();
                throw;
            }
        }
    }
    if (!copy_xsink) {
        for (auto& i : extmap) {
            qore_ext_data_init(i.second, &copy_xsink);
            if (copy_xsink) {
                break;
            }
        }
        if (!copy_xsink) {
            return 0;
        }
    }

    // a copy or an init() failed: the child Program is not created (fail-closed: it must not run without the data of
    // a module, issue #6786); the copies already made are released, whether init() ran on them or not
    extmap_t copies;
    {
        AutoLocker al(plock);
        // fork() waits for the change (see recordLock()); moved, as a copy needs memory and could fail with the
        // copies still in the Program
        std::lock_guard<std::mutex> rl(threadContainerLock());
        copies = std::move(extmap);
        extmap.clear();
    }
    for (auto& i : copies) {
        qore_ext_data_deref(i.second, &copy_xsink);
    }
    if (xsink) {
        xsink->assimilate(copy_xsink);
    }
    // otherwise the destructor of copy_xsink reports the exceptions as unhandled
    return -1;
}

int qore_program_private::beginParse(ExceptionSink* xsink, ParseStartGuard& guard, bool nested) {
    if (checkPendingCodeInUse(xsink)) {
        return -1;
    }
    {
        // PO_ALLOW_REPARSE is read and the mark set with the write lock of the options held, which the changes of the
        // options hold as well (see checkReparseOptionChange()); the write lock before plock
        std::lock_guard<std::recursive_mutex> wl(pwo.parse_options.writeLock());
        AutoLocker al(plock);
        // new fast entries take the locked path from before the check of the threads in the Program until the mark
        // is set: a thread that missed that is found by the check, and the others see the mark (see fastEnter())
        FastEntryWatch fast_watch(*this);
        if (!nested && checkParseIntern(xsink)) {
            return -1;
        }
        // set in the same critical section as the check that no thread runs the Program's code, so that no thread
        // enters it between them; a Program without PO_ALLOW_REPARSE makes no such check, and sets the flag when its
        // code is parsed, as before
        if (!parsing_in_progress) {
            if (pwo.parse_options & PO_ALLOW_REPARSE) {
                parsing_in_progress = true;
                guard.began = true;
            }
            // the strings and locations that exist now were not added by this parse: expressions created since the
            // last commit and code that ran meanwhile refer to them, so a rollback of the parse must not delete them
            // (issue #6354); also without PO_ALLOW_REPARSE, which the code parsed can set.  Nothing is pending here:
            // the flag is set before the first code is added, and stays set until that code is committed or rolled
            // back
            std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
            // the locations are changed under the stripe lock alone (see getLocationIntern())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            str_vec_hwm = str_vec.size();
            pgmloc_hwm = pgmloc.size();
        }
        // the threads that code of an earlier parse or of a debugger evaluation started are not this parse's
        // (issue #6243)
        clearParseTidsIntern();
    }
#ifdef DEBUG
    if (qore_dbg_parse_start_gate(pgm, xsink)) {
        return -1;
    }
#endif
    return 0;
}

qore_program_private::ParseMarks qore_program_private::holdParse() {
    std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
    std::lock_guard<std::mutex> rl(threadContainerLock());
    ParseMarks marks{str_vec_hwm, pgmloc_hwm, str_vec.size(), pgmloc.size(), commit_serial};
    str_vec_hwm = marks.held_str_vec_hwm;
    pgmloc_hwm = marks.held_pgmloc_hwm;
    return marks;
}

void qore_program_private::resumeParse(QoreParseCreatorSandbox& creator, const ParseMarks& marks) {
    // the code that is parsed from now on has the sandbox of the code that parses it; nothing changes if the sandbox is
    // still pending.  If it cannot be set, the parse fails with the exception and the code is rolled back
    if (creator.sm || creator.policy || creator.restricted || creator.mark_restricted) {
        pendCreatorSandbox(creator, parseSink);
    }
    // the parse of an expression adds no code; if code is pending, the marks are those of holdParse() or later ones
    if (!expression_mode && !code_pending) {
        // as in beginParse(); the commit has cleared the mark, so that the code that ran could enter the Program: it is
        // refused again while the rest of the code is parsed and pending.  Threads that are in the Program are not
        // looked for: the parse has started already and goes on.  The commit or the rollback of the rest clears the
        // mark, as for a parse that ran no such code
        AutoLocker al(plock);
        parsing_in_progress = true;
        std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
        std::lock_guard<std::mutex> rl(threadContainerLock());
        str_vec_hwm = str_vec.size();
        pgmloc_hwm = pgmloc.size();
        code_pending = true;
    }
    // the marks of the running parse are set again, unless there are committed strings and locations above them, or those
    // of an expression that was created after a rollback, which has no code pending
    std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
    if (commit_serial == marks.commit_serial && str_vec_hwm == marks.held_str_vec_hwm
        && pgmloc_hwm == marks.held_pgmloc_hwm) {
        str_vec_hwm = marks.str_vec_hwm;
        pgmloc_hwm = marks.pgmloc_hwm;
    }
}

TryModuleError::~TryModuleError() {
    if (var) {
        free(var);
    }
    if (ex) {
        // the parse is held, as while the module is loaded
        QoreParseResumeHelper prh(getProgram());
        ex->del(nullptr);
    }
}

void qore_program_private::addPendingCaseValue(CaseNode* c) {
    if (!commit_initializing || !c->val.needsRef()) {
        return;
    }
    switch (c->val.getType()) {
        case NT_STRING:
        case NT_NUMBER:
        case NT_DATE:
        case NT_BINARY:
            return;
        default:
            break;
    }
    assert(!c->value_pgm);
    pending_case_values.push_back(c);
    c->value_pgm = this;
}

void qore_program_private::removePendingCaseValue(const CaseNode* c) {
    std::vector<CaseNode*>::iterator i = std::find(pending_case_values.begin(), pending_case_values.end(), c);
    assert(i != pending_case_values.end());
    if (i != pending_case_values.end()) {
        pending_case_values.erase(i);
    }
}

void qore_program_private::commitPendingCaseValues() {
    for (CaseNode* c : pending_case_values) {
        c->value_pgm = nullptr;
    }
    pending_case_values.clear();
}

void qore_program_private::releasePendingCaseValues(ExceptionSink* xsink) {
    std::vector<QoreValue> values;
    // no allocation can fail once values are taken: each case has at most two
    values.reserve(pending_case_values.size() * 2);
    for (CaseNode* c : pending_case_values) {
        c->value_pgm = nullptr;
        c->takeValues(values);
    }
    pending_case_values.clear();
    for (QoreValue& v : values) {
        v.discard(xsink);
    }
}

void qore_program_private::addPendingModuleError(QoreHashNode* h) {
    pending_module_errors.push_back(h);
    h->ref();
}

void qore_program_private::forgetPendingModuleErrors(ExceptionSink* xsink) {
    std::vector<QoreHashNode*> hashes;
    hashes.swap(pending_module_errors);
    for (QoreHashNode* h : hashes) {
        h->deref(xsink);
    }
}

void qore_program_private::releasePendingModuleErrors(ExceptionSink* xsink) {
    std::vector<QoreHashNode*> hashes;
    hashes.swap(pending_module_errors);
    for (QoreHashNode* h : hashes) {
        // not the static clear(), which is for a hash with one reference: the statement holds the hash too
        qore_hash_private::get(*h)->clear(xsink);
        h->deref(xsink);
    }
}

void qore_program_private::internParseRollback(ExceptionSink* xsink) {
    // the code that the rollback runs changes no pending code
    RollbackInProgressHelper riph(*this);
    // code that runs while the Program is parsed must not run the code of the parse (the value of an enum member
    // cannot use user code, qore#9207); should code of the parse be run and submitted to the background JIT compiler
    // before the parse is committed, the lowering would read the functions that the rollback deletes: the Program's
    // compiles are drained, and none is accepted until the code of the parse is deleted (qore#9159).  The helper that
    // accepts compiles again is made first, so that they are accepted again also if the drain raises an exception
    struct BgCompileRollbackHelper {
        QoreProgram* pgm;
        ~BgCompileRollbackHelper() {
            QoreJIT::instance().endBgCompileRollback(pgm);
        }
    } bg_rollback{pgm};
    QoreJIT::instance().drainBgCompileForRollback(pgm);
    // the code that sandboxed code parsed is gone, and so is the reason to attach its sandbox
    dropPendingCreatorSandbox();
    bool atomic_rollback = static_cast<bool>(pwo.parse_options & PO_ALLOW_REPARSE);
    // delete pending changes to namespaces: only what the failed parse added is removed, also without
    // PO_ALLOW_REPARSE, as the namespaces hold what the Program had before the parse, including the classes and
    // other symbols inherited from its parent when it was created, which a new parse must still find
    {
        // the declarations that the rollback removes name each other's types without references: they are destroyed
        // together, as a deleted Program's are; the tombstones of those that do not make the types built on them mortal
        // are made while all of them are alive (issue #6419)
        std::vector<QoreTypeOwner*> owners;
        qore_root_ns_private::get(*RootNS)->getRollbackTypeOwners(owners);
        QoreTypeOwnerBatch type_owner_batch(owners);
        qore_root_ns_private::get(*RootNS)->parseRollback(xsink);
    }

    // no parse is in progress and no code is pending: the statements, strings and locations that the Program holds are
    // those of committed code, also of code whose commit runs the code that rolls back, and of expressions, all of
    // which remain; only the declarations that a module command added were removed above
    if (!code_pending && !parsing_in_progress) {
        return;
    }

    // delete pending statements
    sb.parseRollback();
    native_parse_info = committed_native_parse_info;

    // free temporary data structures; the strings are protected by the runtime metadata lock, as code that is
    // deserialized lazily adds to them (issue #6354), and the structure of the strings and locations is changed under
    // the stripe lock, taken after it (see recordLock()): the entries are removed under it, and what they point to is
    // freed outside of it
    {
        std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
        // With PO_ALLOW_REPARSE, we do atomic rollback: only delete the items that the failed parse added (above the
        // high water marks, see beginParse()), preserving committed state for continued use. Without
        // PO_ALLOW_REPARSE, the program is considered unusable after rollback anyway, so we just clear the vectors
        // without freeing (the memory will be cleaned up when the Program is destroyed). This preserves backward
        // compatibility where error messages could still reference parse locations from failed parses.
        bool atomic = static_cast<bool>(pwo.parse_options & PO_ALLOW_REPARSE);
        std::vector<char*> strings;
        std::vector<QoreProgramLocation*> locations;
        {
            std::lock_guard<std::mutex> rl(threadContainerLock());
            str_set.clear();
            loc_set.clear();
            if (atomic) {
                // the pending strings and locations (those added after the high water marks) are taken out of the
                // Program: both are copied before either is removed, so that a failed allocation leaves the Program
                // owning all of them
                strings.insert(strings.end(), str_vec.begin() + str_vec_hwm, str_vec.end());
                locations.insert(locations.end(), pgmloc.begin() + pgmloc_hwm, pgmloc.end());
                str_vec.resize(str_vec_hwm);
                pgmloc.resize(pgmloc_hwm);
            }
        }
        for (char* str : strings) {
            free(str);
        }
        for (QoreProgramLocation* l : locations) {
            delete l;
        }
    }
    // Note: without PO_ALLOW_REPARSE, we don't clear str_vec/pgmloc - the memory will be freed
    // when the Program object is destroyed. This is intentional to avoid use-after-free when
    // error messages reference parse locations from the failed parse.

    // issue #2907 delete & clear statement index maps when doing a parse rollback
    for (auto& i : statementByFileIndex) {
        delete i.second;
    }
    statementByFileIndex.clear();

    for (auto& i : statementByLabelIndex) {
        delete i.second;
    }
    statementByLabelIndex.clear();

    // nor do the statements of the parse that the rollback did not delete wait for a commit
    {
        std::lock_guard<std::mutex> lg(dset_lock);
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        deferred_switch_map_t::iterator i = deferred_switches.lower_bound({commit_serial, 0});
        while (i != deferred_switches.end()) {
            // the statement can exist longer than the Program
            i->second->forgetCommit();
            i = deferred_switches.erase(i);
        }
    }

    // no code is pending any more (qore#9230)
    code_pending = false;
    // with PO_ALLOW_REPARSE, the Program is back in its committed state, so it can be used at runtime again; without
    // it, it cannot be parsed again
    if (atomic_rollback) {
        parsing_in_progress = false;
    }
    {
        AutoLocker al(plock);
        clearParseTidsIntern();
    }
}

//! the Programs that are left allocated at the end of the process; never destroyed, so they stay reachable
static std::set<QoreProgram*>* left_programs = nullptr;
static std::mutex* left_programs_lock = new std::mutex;
// a leaf lock: its holders only change or read the set
static QoreNeverDestroyed<QoreForkStdMutex> left_programs_fork_handler(*left_programs_lock, QFLR_LEAF, "left_programs");

void qore_program_private::leaveAllocated() {
    std::lock_guard<std::mutex> al(*left_programs_lock);
    if (!left_programs) {
        left_programs = new std::set<QoreProgram*>;
    }
    // the reference is taken once per Program
    if (left_programs->insert(pgm).second) {
        depRef();
    }
}

bool qore_program_private::hasLeftPrograms() {
    std::lock_guard<std::mutex> al(*left_programs_lock);
    return left_programs && !left_programs->empty();
}

void qore_program_private::waitForTerminationAndClear(ExceptionSink* xsink) {
    // the code of the Program's classes that runs while it is deleted (its exit hooks, the cleanup callback and the
    // destructors run when its data is deleted) runs in it although its last reference may have been released (see
    // qore_class_private::getSourceProgramForCall()); the Program stays allocated until this function returns
    QoreProgramTeardownScope teardown_scope(pgm);

    // when the last reference is released by a deletion, the objects of the Program and those that its code releases
    // are deleted here, while its code can run, and not by a deletion loop that goes on after this function
    // (qore#10306)
    RObject::DestructorCodeHelper dch(true);

    // the exit hooks enter the Program: a parse state that keeps threads out of it is discarded first if no thread
    // runs in it, otherwise once its threads have ended, below (qore#6795)
    discardPendingParse(xsink, true);

    // the exit hooks that the Program registered can stop the threads waited for below
    qore_run_exit_hooks(pgm);

    // detach itself from debug
    detachFromDebugProgram(xsink);

    // this is probably not necessary, as the next waiting for thread
    // termination will wait for the same threads as well
    debug_program_counter.waitForZero(xsink, 0);

    // we only clear the internal data structures once
    bool clr = false;
    bool need_cleanup = false;
    bool leave = false;
    {
        AutoLocker al(plock);
        // wait for all threads to terminate
        waitForAllThreadsToTerminateIntern();
        // a foreign thread that runs in the Program at the end of the process is not waited for, and the data
        // that it uses is not destroyed (see leaveForeignThreads())
        leave = foreignThreadsLeftIntern() && !ptid
            && (getOtherForeignThreadCountIntern() > 0 || leaveForeignThreadsInModuleCode());
        if (leave) {
            // the Program is kept allocated for the thread
            leaveAllocated();
        } else if (!ptid) {
            // no foreign thread can enter the Program from now on (see canEnterIntern()): the decision above is
            // final, and is made before any of the Program's data is destroyed
            foreign_teardown_tid = foreignThreadsLeftIntern() || foreign_wait_deadline_us ? q_gettid() : 0;
            if (foreign_teardown_tid) {
                // the lookup now refuses the other foreign threads: the checks of method calls cached for classes of
                // this Program are not found from now on (runtimeMethodCheckCacheable(), qore#8451)
                qore_bump_method_dispatch_epoch();
            }
            need_cleanup = true;
        }
    }

    if (need_cleanup) {
        // the background JIT compiles of the Program's code read its data, which is deleted from here on: they are
        // drained (and no more are accepted) first (issue #8319).  This is done without the Program's lock: a compile
        // does not take it, while the threads that enter the Program meanwhile do; they are waited for again below
        QoreJIT::instance().waitForBgCompileQueue(pgm);

        AutoLocker al(plock);
        // threads could enter the Program while its compiles were drained
        waitForAllThreadsToTerminateIntern();
        // the constants are cleared only after the variables, below: the destructors that releasing the variables
        // runs can read them (qore#8590)
    }

    if (leave) {
        printd(5, "qore_program_private::waitForTerminationAndClear() leaving pgm: %p: a foreign thread runs in it\n",
            pgm);
        return;
    }

    // Call the cleanup callback OUTSIDE plock and BEFORE ptid is set.
    // The callback (e.g., async I/O cancelByProgram) cancels pending
    // operations and delivers results via call_dispatcher workers that
    // call evalMethod → incThreadCount.  incThreadCount takes plock, so
    // the callback must not hold plock.  ptid must not be set yet,
    // otherwise workers on other threads fail with PROGRAM-ERROR.
    if (need_cleanup) {
#ifdef DEBUG
        if (dbg_teardown_hook_t hook = dbg_teardown_hook.load()) {
            hook(pgm, DbgTeardownPoint::BeforeCleanupCallback);
        }
#endif
        qore_call_program_cleanup_callback(pgm);
#ifdef DEBUG
        if (dbg_teardown_hook_t hook = dbg_teardown_hook.load()) {
            hook(pgm, DbgTeardownPoint::AfterCleanupCallback);
        }
#endif
    }

    if (need_cleanup) {
        // the classes of the Program are marked before the Program, whose mark refuses the lookups of their methods
        // made by other threads: the IR inline method cache leaves such calls to the lookup (qore#8466); the
        // namespace tree is intact until the threads in the Program have left it
        if (RootNS) {
            // classes can be added to the committed namespaces at run time (by modules), under their write lock
            qore_root_ns_private::RuntimeNamespaceReadLocker rnl(qore_root_ns_private::get(*RootNS));
            qore_ns_private::get(*RootNS)->markSourceClosed(pgm);
        }
        AutoLocker al(plock);
        // no fast entry is made into the Program from now on: new ones take the locked path, which refuses them once
        // the Program is marked, and the wait below waits for those made before (see fastEnter())
        fast_torn_down = true;
        updateFastClosedIntern();
        // mark the program so that only code from this thread can run during data destruction
        ptid = q_gettid();
        // the checks of method calls cached for classes of this Program are not found from now on, as the lookup now
        // fails for other threads (runtimeMethodCheckCacheable(), qore#8451)
        qore_bump_method_dispatch_epoch();
        // the fast paths that run the code of its variants without entering it take the call path from now on,
        // which refuses the calls of other threads and of other Programs (qore#5822)
        markUserVariantsDeleted();
#ifdef DEBUG
        if (dbg_teardown_hook_t hook = dbg_teardown_hook.load()) {
            hook(pgm, DbgTeardownPoint::BeforeFinalWait);
        }
#endif
        // threads could enter the Program while the cleanup callback ran (ptid was not set yet): wait for them to
        // leave it, as its data is destroyed below; no other thread can enter it now
        waitForAllThreadsToTerminateIntern();
        clr = true;
    }

    // the release of the Program's values has one bound, whose passes all of its loops count: the code of a Program
    // that stores new values in too many passes of the deletion cannot store more (see QoreReleaseBound,
    // qore#9751); and all the governed code that the deletion runs shares one budget of each limit of the Program's
    // sandboxes, so that a deletion that runs many destructors, each of them within the limit, ends in time as well;
    // the code of other Programs that it runs is not under it (see QoreProgramDeletionBudgetScope)
    QoreReleaseBound release_bound(QoreReleaseBound::RB_PROGRAM_DELETION);
    QoreReleaseBoundScope release_bound_scope(clr ? &release_bound : nullptr);
    QoreProgramDeletionBudgetScope deletion_budget(clr ? this : nullptr);

    if (clr) {
        // only this thread can run code in the Program now, and its code, its constants and its variables are intact:
        // the objects of the Program's own classes that its constants hold are deleted now, so that their destructors
        // run before any of its data is released (#6791)
        if (!ns_const) {
            collectOwnedConstantObjects();
        }
        deleteOwnedConstantObjects(xsink);
        // the objects that only the constants hold are destroyed now too, while the variables have their values, as
        // when the constants were released before them; the constants themselves are released after the variables,
        // whose destructors can read them (qore#8590)
        if (!ns_const) {
            while (deleteConstantOnlyObjects(xsink)) {
            }
        }
    }

    if (clr) {
        // the destructors run below enter the Program, which a parse state left until now would refuse (qore#6795)
        discardPendingParse(xsink, false);

        // purge thread resources before clearing pgm
        purge_pgm_thread_resources(pgm, xsink);

        //printd(5, "qore_program_private::waitForTerminationAndClear() this: %p pgm: %p clr: %d\n", this, pgm, clr);

#ifdef HAVE_SIGNAL_HANDLING
        // issue #5766: the signal handlers of this Program are removed before any of its data is destroyed: a handler
        // is code that runs in the Program, and its closure can hold the last reference to an object (a server that
        // the handler stops, for example), whose destructor runs user code; released after the data below, the
        // object was destroyed in a Program whose data had been deleted, and its destructor raised PROGRAM-ERROR.
        // The Program's threads have ended and no thread can enter it any more; a callback that is still finishing in
        // the signal thread (it has left the Program, but its handler is in progress) is waited for, and its handler
        // is handed over to this thread and released here, as the signal thread cannot enter the Program any more.
        // The code that runs below sets no handler (see QoreSignalManager::setHandler()), so none is left when the
        // Program is deleted.
        QSM.removeProgramHandlers({pgm}, xsink);
#endif

        // Discard the exec-class instance now that all threads have terminated.
        // This must happen before clearLocalVars()/clearNamespaceData() because the
        // instance's destructor may run user code that references globals or namespace data.
        replaceExecClassValue(exec_class_inst, QoreValue(), xsink);

        // the old values of emptied process-information variables (processInfoRestrictionChanged())
        releaseParkedProcessInfo(xsink);

        // the del closures of the local modules that a compiled script embeds run while the data of the Program
        // exists, as the del closure of a source module that a script loads does (qore#6015)
        runAOTScriptDelClosures();

        // release objects captured from languages without deterministic GC (jni, python) while the
        // program is still valid (data not yet cleared, ptid == tid), so their destructors run in a
        // valid program context instead of failing against a half-destroyed program
        clearSavedObjects(xsink);

        // break any cycle held up by an opaque reference ('@=') for the same reason and at the
        // same point: the collector cannot see those edges, so nothing else will ever release
        // them, and deleting the targets runs user destructors that need a program that is still
        // valid (data not yet cleared, ptid == tid).  This bounds the leak an opaque reference can
        // cause to the lifetime of the Program that created it.
        clearOpaqueTargets(xsink);

        // the values that library classes keep in the per-Program cache of the Program can hold objects of its
        // classes, given by its code (a default value of a field, for example): they are released while the
        // Program's code can still run, as its data is (qore#6843)
        qore_program_cache_release_values(pgm, xsink);

        // issue #3521: clear local variables first
        clearLocalVars(xsink);

        // delete all global variables, etc
        clearNamespaceData(xsink);

        // when the process ends with this Program, the objects that only the application registry or the module options
        // hold are released while their destructors can still run (qore#9830): after the variables, whose
        // destructors can read these entries, and before the constants, which the destructors run here can read
        if (endsProcess()) {
            qore_release_stored_objects(xsink);
        }

        // an object that a switch case and a variable held is held only by the case now: it is deleted while its
        // destructor can still read the constants, and before clearConstants() deletes the initializers that are kept
        // for compiled code, which can contain such a switch statement in a closure
        if (!ns_const && hasCaseValues()) {
            while (deleteConstantOnlyObjects(xsink)) {
            }
        }

        // the constants are cleared after the variables, whose destructors can read them, also through a reference
        // to a constant compiled into the code (qore#8590); the values are released outside the lock, as releasing
        // one can run a destructor. Keep the entries and their names until thread data is released too: its
        // destructors can read a constant through a compiled reference or resolve it for the first time (#9826).
        std::optional<ConstantReleaseList> constants;
        if (!ns_const) {
            constants.emplace(xsink, &const_release_list);
            {
                AutoLocker al(plock);
#ifdef DEBUG
                QoreDbgProgramPlockGuard plock_guard;
#endif
                qore_root_ns_private::clearConstants(*RootNS, *constants);
                ns_const = true;
            }
            constants->releaseValues();
        }

        // clear thread init code reference if any
        setThreadInit(nullptr, xsink);

        // clear the thread entry and exit handlers: they ran for the destructors run above, which are the last code
        // that runs in the Program on behalf of other threads' data
        setThreadEntryHandler(nullptr, nullptr, xsink, true);

        // no thread can start in the Program anymore: the lifecycle subscriptions are closed once the threads that
        // have left it have published their FINISHED events
        thread_hub->close(xsink);

        // free the thread-local data of every thread in this Program's family if it is a root; this is where the
        // data of the tearing-down thread used to be cleared, so that destructors run above can still use it
        freeFamilyThreadData(false, xsink);

        clearProgramThreadData(xsink);

        // the values of the switch cases, also those with an object that the data released since then held too; before
        // the entries of the constants are deleted, which a destructor run here can read
        releaseCaseValues(xsink);
        constants.reset();

        {
            AutoLocker al(plock);
            ptid = -1;
        }

        // now clear the original map
        {
            AutoLocker al(tlock);
            {
                std::lock_guard<std::mutex> cl(threadContainerLock());
                pgm_data_map.clear();
            }
            tclear = 0;

            if (twaiting)
                tcond.broadcast();
        }
        // merge pending parse exceptions into the passed exception sink, if any
        if (pendingParseSink) {
            xsink->assimilate(pendingParseSink);
            pendingParseSink = nullptr;
        }

        // clear any exec-class return value
        replaceExecClassValue(exec_class_rv, QoreValue(), xsink);

        // delete code; the Program keeps its sandbox managers until everything that can hold the last reference to an
        // object is gone: a destructor that runs here can ask for the sandboxes of the Program
        // method call can be repeated
        forgetPendingModuleErrors(xsink);
        sb.del();
        //printd(5, "QoreProgram::~QoreProgram() this: %p deleting root ns %p\n", this, RootNS);

        // clear expressions; they are deleted with the lock released, as their deletion can run code
        q_exp_set_t exps;
        {
            std::lock_guard<std::mutex> el(exp_set_lock);
            std::lock_guard<std::mutex> rl(threadContainerLock());
            exps.swap(exp_set);
        }
        for (auto& i : exps) {
            delete i;
        }

        del(xsink);

        // the sandbox managers go last: the destructors run above find the sandboxes of the Program, and so does a
        // module that asks while the data that it keeps in the Program is released (qore#7028); stack walks find them
        // also from now on (qore#9396)
        releaseSandboxManagers(xsink, true);

        // release parse caches now that the program is cleared; their structure is changed under the stripe lock
        // (see recordLock())
        {
            std::lock_guard<std::mutex> rl(threadContainerLock());
            str_set.clear();
            loc_set.clear();
            str_vec.clear();
            str_vec.shrink_to_fit();
            pgmloc.clear();
            pgmloc.shrink_to_fit();
            statementIds.clear();
            statementIds.shrink_to_fit();
            reverseStatementIds.clear();

            // deque-backed arena: clearing destroys LocalVars in-place;
            // no manual delete loop needed.
            local_var_list.clear();
        }

        // Deferred AOT module initialization is scoped to this Program. Release
        // the per-Program markers together with the parse data so repeated
        // short-lived Program imports cannot retain module-name allocations.
        std::unordered_set<std::string>().swap(merged_aot_modules);
        std::unordered_set<std::string>().swap(initializing_aot_modules);
        std::unordered_set<std::string>().swap(initialized_aot_modules);

        // clear program location
        //update_runtime_location(&loc_builtin);
    }
}

namespace {
//! collects the objects of the Program's own classes in a value of a constant, also in its lists and hashes, that
//! something else holds too: they are deleted before the Program's variables are released (#6791)
/** The objects that only the constants hold are found by QoreConstantOnlyObjectFinder, which follows every holder of
    an object; its own reference count cannot tell whether only a constant holds it, as a list, hash or closure that
    holds it can be held by a variable too (qore#8590)
*/
class QoreOwnedConstantObjectCollector {
public:
    QoreOwnedConstantObjectCollector(const QoreProgram* pgm, std::vector<QoreObject*>& objs)
            : pgm(pgm), objs(objs) {
    }

    //! visits a value and the values in it, each before the values that it holds, in their order
    /** without recursion, as the containers can be nested to any depth
    */
    void visit(QoreValue v) {
        assert(todo.empty());
        push(v);
        while (!todo.empty()) {
            AbstractQoreNode* n = todo.back();
            todo.pop_back();
            switch (n->getType()) {
                case NT_OBJECT: {
                    QoreObject* o = static_cast<QoreObject*>(n);
                    if (o->reference_count() > 1 && o->isValid()
                            && qore_class_private::get(*o->getClass())->ownedByProgram(pgm)
                            && seen.insert(o).second) {
                        objs.push_back(o);
                    }
                    break;
                }
                case NT_LIST: {
                    const QoreListNode* l = static_cast<const QoreListNode*>(n);
                    if (!seen.insert(l).second) {
                        break;
                    }
                    const size_t first = todo.size();
                    ConstListIterator i(l);
                    while (i.next()) {
                        push(i.getValue());
                    }
                    std::reverse(todo.begin() + first, todo.end());
                    break;
                }
                case NT_HASH: {
                    const QoreHashNode* h = static_cast<const QoreHashNode*>(n);
                    if (!seen.insert(h).second) {
                        break;
                    }
                    const size_t first = todo.size();
                    ConstHashIterator i(h);
                    while (i.next()) {
                        push(i.get());
                    }
                    std::reverse(todo.begin() + first, todo.end());
                    break;
                }
                default:
                    break;
            }
        }
    }

private:
    const QoreProgram* pgm;
    //! the objects of the Program's own classes that something else holds too
    std::vector<QoreObject*>& objs;
    //! the containers and objects visited, which constant values can share
    std::unordered_set<const void*> seen;
    //! the nodes still to be visited, the next one last
    std::vector<AbstractQoreNode*> todo;

    //! adds a value to the nodes still to be visited; a value of another type holds nothing to visit
    void push(QoreValue v) {
        // the type is the node's own, so that the node of each case is never null (see
        // QoreConstantOnlyObjectFinder::push())
        AbstractQoreNode* n = v.getInternalNode();
        if (!n) {
            return;
        }
        switch (n->getType()) {
            case NT_OBJECT:
            case NT_LIST:
            case NT_HASH:
                todo.push_back(n);
                break;
            default:
                break;
        }
    }
};
}

namespace {
//! finds the objects that only the values of a Program's constants hold, at its teardown (qore#8590)
/** The values of the constants are visited as a graph: the lists, hashes and closures in them, the captured variables
    of the closures and the objects that they hold (not the members of the objects).  Each node counts the references
    that the constants and the visited nodes hold to it; a node with more references than that is held by something
    else too (a variable, a thread, an object's member), and so is every node that it holds.  An object that is not
    held from outside this way is held only by the constants: it would be destroyed when they are released, and it is
    deleted before the Program's variables are released, as the constants were before qore#8590, so that its destructor
    sees the values of the global and static class variables.

    The receiver of a closure is not visited: the closure holds it with a weak reference, so its reference count does
    not count it.  A pseudo-method call reference (\\l.size()) holds its value, which is visited
    (qore_get_call_reference_scan_node(), as for the scan of recursive references; qore#8792).

    The constants and the containers that they hold do not change while the objects are deleted: a constant is not an
    lvalue, and an lvalue that takes a copy of a constant's list or hash shares it (its reference count is more than
    one), so that a write to it copies it first; a destructor can therefore only add references to an object that
    they hold, which its reference count shows.  The captured variables of the closures can change: a destructor can
    move an object out of one into a variable, which leaves its reference count as it was.  The nodes that a captured
    variable holds, directly or through other nodes, are therefore marked as changeable, and are deleted only while
    no destructor has run since they were found (qore_program_private::deleteConstantOnlyObjects(), qore#8792).
*/
class QoreConstantOnlyObjectFinder {
public:
    //! an object that only the constants hold
    struct Found {
        QoreObject* obj;
        //! its reference count when it was found
        int refs;
        //! true if a captured variable holds it, directly or through other nodes (see the class)
        bool changeable;
    };

    //! visits the value of a constant, which holds one reference of it
    /** The values that it holds are visited after it, in their order, without recursion, as the containers and the
        closures can be nested to any depth
    */
    void visitConstant(QoreValue v) {
        assert(todo.empty());
        push(v, NoParent);
        while (!todo.empty()) {
            Todo t = todo.back();
            todo.pop_back();
            visit(t);
        }
    }

    //! adds the objects that only the constants hold to \a objs, with their reference counts, in the order in which
    //! they were visited
    void get(std::vector<Found>& objs) {
        for (Node& n : nodes) {
            n.external = n.refs > n.held;
        }
        // a node that an outside holder holds keeps the nodes that it holds, and a changeable node makes the nodes
        // that it holds changeable; repeated until nothing changes, as an edge can lead to a node visited before its
        // source
        bool changed;
        do {
            changed = false;
            for (const std::pair<size_t, size_t>& e : edges) {
                Node& from = nodes[e.first];
                Node& to = nodes[e.second];
                if (from.external && !to.external) {
                    to.external = true;
                    changed = true;
                }
                if (from.changeable && !to.changeable) {
                    to.changeable = true;
                    changed = true;
                }
            }
        } while (changed);
        for (const Node& n : nodes) {
            if (n.obj && !n.external) {
                objs.push_back({n.obj, n.refs, n.changeable});
            }
        }
    }

private:
    static constexpr size_t NoParent = static_cast<size_t>(-1);

    struct Node {
        //! the object, or nullptr for a container or a captured variable
        QoreObject* obj;
        //! the reference count of the node
        int refs;
        //! the references that the constants and the visited nodes hold to it
        int held = 0;
        //! true if something other than the constants holds it, directly or through the nodes that hold it
        bool external = false;
        //! true if a captured variable holds it, directly or through other nodes
        bool changeable = false;

        Node(QoreObject* obj, int refs) : obj(obj), refs(refs) {
        }
    };

    //! the nodes, in the order of their first visit
    std::vector<Node> nodes;
    //! the references between the nodes: (holder, held)
    std::vector<std::pair<size_t, size_t>> edges;
    //! the index of each node visited
    std::unordered_map<const void*, size_t> index;

    //! records a reference from \a parent (NoParent: a constant) to \a p; returns true if \a p is visited first
    bool addRef(const void* p, QoreObject* obj, int refs, size_t parent, size_t& i) {
        std::pair<std::unordered_map<const void*, size_t>::iterator, bool> r = index.insert({p, nodes.size()});
        bool first = r.second;
        if (first) {
            nodes.emplace_back(obj, refs);
        }
        i = r.first->second;
        if (parent != NoParent) {
            edges.emplace_back(parent, i);
        }
        ++nodes[i].held;
        return first;
    }

    //! a node still to be visited: a value or a captured variable, and the node that holds it
    struct Todo {
        AbstractQoreNode* node;
        ClosureVarValue* cvv;
        size_t parent;
    };

    //! the nodes still to be visited, the next one last
    std::vector<Todo> todo;

    //! adds a value to the nodes still to be visited; a value of another type holds nothing to visit
    void push(QoreValue v, size_t parent) {
        // the type is the node's own, so that the node of each case is never null: the type of the value does not
        // show the compiler that get<T>() returns a node, as the type of an enum value is that of its base value,
        // which it does not see, and get<T>() returns nullptr for a base value that is not a node (qore#8898); an
        // enum's base value is never a container, an object or a closure, so such a value is skipped here as before
        AbstractQoreNode* n = v.getInternalNode();
        if (!n) {
            return;
        }
        switch (n->getType()) {
            case NT_OBJECT:
            case NT_LIST:
            case NT_HASH:
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                todo.push_back({n, nullptr, parent});
                break;
            default:
                break;
        }
    }

    void visit(const Todo& t) {
        size_t i;
        if (t.cvv) {
            if (addRef(t.cvv, nullptr, t.cvv->references.load(), t.parent, i)) {
                nodes[i].changeable = true;
                push(t.cvv->val.getValue(), i);
            }
            return;
        }
        AbstractQoreNode* n = t.node;
        const size_t first = todo.size();
        switch (n->getType()) {
            case NT_OBJECT: {
                QoreObject* o = static_cast<QoreObject*>(n);
                // an object being destroyed is not deleted again: its deletion would fail and leave it as it is, and
                // the caller would find it again forever
                if (o->isCurrent()) {
                    addRef(o, o, o->reference_count(), t.parent, i);
                }
                break;
            }
            case NT_LIST: {
                const QoreListNode* l = static_cast<const QoreListNode*>(n);
                if (addRef(l, nullptr, l->reference_count(), t.parent, i)) {
                    ConstListIterator li(l);
                    while (li.next()) {
                        push(li.getValue(), i);
                    }
                }
                break;
            }
            case NT_HASH: {
                const QoreHashNode* h = static_cast<const QoreHashNode*>(n);
                if (addRef(h, nullptr, h->reference_count(), t.parent, i)) {
                    ConstHashIterator hi(h);
                    while (hi.next()) {
                        push(hi.get(), i);
                    }
                }
                break;
            }
            case NT_FUNCREF: {
                // a call reference that holds a value: a pseudo-method call reference, or a callback bound to a
                // sandbox (qore#8792)
                if (const AbstractQoreNode* held = qore_get_call_reference_scan_node(n)) {
                    if (addRef(n, nullptr, n->reference_count(), t.parent, i)) {
                        push(const_cast<AbstractQoreNode*>(held), i);
                    }
                }
                break;
            }
            case NT_RUNTIME_CLOSURE: {
                const QoreClosureBase* c = static_cast<const QoreClosureBase*>(n);
                if (addRef(c, nullptr, c->reference_count(), t.parent, i)) {
                    if (cvv_vec_t* cvec = c->getCvec()) {
                        for (ClosureVarValue* cvv : *cvec) {
                            todo.push_back({nullptr, cvv, i});
                        }
                    }
                }
                break;
            }
            default:
                break;
        }
        // the first of the nodes added is visited next
        std::reverse(todo.begin() + first, todo.end());
    }
};
}

#ifdef DEBUG
//! the rounds of deleteConstantOnlyObjects() that found an object (qore_dbg_program_constant_only_rounds())
static std::atomic<int64> dbg_constant_only_rounds{0};

int64 qore_dbg_program_constant_only_rounds() {
    return dbg_constant_only_rounds.load();
}
#endif

bool qore_program_private::deleteConstantOnlyObjects(ExceptionSink* xsink) {
    // the objects with their reference counts when they were found
    std::vector<QoreConstantOnlyObjectFinder::Found> objs;
    {
        // the values are visited without references, as in collectOwnedConstantObjects()
        std::vector<QoreValue> vals;
        qore_root_ns_private::collectConstantValues(*RootNS, vals);
        // a switch case holds its value as a constant does: once, and never changed; its code is deleted when no
        // destructor can run any more
        collectCaseValues(vals);
        // a captured variable of a closure can hold a list or hash that a weak reference in another Program designates:
        // it is not changed until the objects found are referenced (qore#9670); copies would change the reference
        // counts.  The case values are collected before, as that takes a lock
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        QoreConstantOnlyObjectFinder f;
        for (QoreValue v : vals) {
            f.visitConstant(v);
        }
        f.get(objs);
        // the references are taken once nothing can fail; the constants hold the objects until then
        for (const QoreConstantOnlyObjectFinder::Found& i : objs) {
            i.obj->ref();
        }
    }
    if (objs.empty()) {
        return false;
    }
#ifdef DEBUG
    ++dbg_constant_only_rounds;
#endif
    // the destructors that the thread has started: while it is unchanged, no code has run since the objects were
    // found, so the graph is as it was then
    const uint64_t dtor_runs = qore_thread_destructor_runs();
    bool deleted = false;
    for (const QoreConstantOnlyObjectFinder::Found& i : objs) {
        QoreObject* o = i.obj;
        // the destructor of an object deleted before can have deleted it, or stored it somewhere else, such as in a
        // variable (one more reference than it had when it was found, besides the one taken above): it is left to the
        // next call, which finds it again if only the constants still hold it; the count of an object that a
        // captured variable holds does not tell it, as a destructor can move the object out of the variable: such an
        // object is deleted only while no destructor of the call has run, which deletes all of them in one call when
        // their deletions run no code (qore#8792)
        if (o->isCurrent() && (i.changeable ? qore_thread_destructor_runs() == dtor_runs
                : o->reference_count() <= i.refs + 1)) {
            o->doDelete(xsink);
            deleted = true;
        }
        o->deref(xsink);
    }
    // the first object is always deleted, as no code runs before it: each call that finds an object deletes at least
    // one, which is not found again
    return deleted;
}

void qore_program_private::collectOwnedConstantObjects() {
    // the values are visited without references: only this thread runs code in the Program, and the constants are
    // not cleared meanwhile
    std::vector<QoreValue> vals;
    qore_root_ns_private::collectConstantValues(*RootNS, vals);
    std::vector<QoreObject*> objs;
    // as in deleteConstantOnlyObjects()
    QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
    QoreOwnedConstantObjectCollector c(pgm, objs);
    for (QoreValue v : vals) {
        c.visit(v);
    }
    // the references are taken only once nothing can fail (no allocation follows), so that none is lost if an
    // allocation above fails; the constants keep the objects meanwhile
    for (QoreObject* o : objs) {
        o->ref();
    }
    assert(owned_constant_objects.empty());
    owned_constant_objects.swap(objs);
}

void qore_program_private::deleteOwnedConstantObjects(ExceptionSink* xsink) {
    std::vector<QoreObject*> objs;
    objs.swap(owned_constant_objects);
    for (QoreObject* o : objs) {
        // another holder can have released it meanwhile, or deleted it
        if (o->isValid()) {
            o->doDelete(xsink);
        }
        o->deref(xsink);
    }
}

void qore_program_private::discardPendingParse(ExceptionSink* xsink, bool idle_only) {
    // the usual case: the Program is not in the parse state; nothing is left to discard once the Program has been
    // cleared (RootNS is deleted then)
    if (!parsing_in_progress || !RootNS) {
        return;
    }
    // the code that the rollback runs, such as the destructors of pending values, runs under the parse lock, as for
    // Program::parseRollback(); the lock is not waited for: a thread that holds it parses the Program
    ExceptionSink lock_xsink;
    ProgramRuntimeParseContextHelper pch(&lock_xsink, pgm, true);
    if (lock_xsink) {
        lock_xsink.clear();
        return;
    }
    {
        AutoLocker al(plock);
        // a parse count above one: the current thread held the parse lock already, and parses the Program
        if (!parsing_in_progress || parse_count > 1 || (idle_only && (thread_count || otherFastEntryIntern(-1)))) {
            return;
        }
    }
    internParseRollback(xsink);
    // without PO_ALLOW_REPARSE, the rollback leaves the state set (the Program cannot be parsed again); the code run
    // by the deletion of the Program can enter it now
    AutoLocker al(plock);
    parsing_in_progress = false;
}

//! Lowers the variant to IR at commit if the committing Program defined it and it has no code compiled ahead of time
/** @param pgm the committing Program
    @param raise_on_failure true to raise a parse exception if the variant cannot be lowered (the code of a script or
    of a Program that the embedder created), false to leave it on the AST tier and report the failure only as an IR
    fallback (QORE_IR_TRACE_FALLBACK), which is what the code parsed in a module's context does, as the module's own
    code, which is lowered on its first call (qore#5719)
*/
static void eagerlyCompileVariant(const QoreProgram* pgm, const AbstractQoreFunctionVariant* variant, const char* name,
        qore_exec_mode_t exec_mode, bool raise_on_failure) {
    UserVariantBase* uvb = const_cast<AbstractQoreFunctionVariant*>(variant)->getUserVariantBase();
    // the code of another Program (a function imported from a module, a function of a parent Program) is lowered by
    // the Program that defined it, when that Program is committed; code compiled ahead of time runs its native code
    if (!uvb || uvb->pgm != pgm || !uvb->hasBody() || uvb->hasCachedAOT()) {
        return;
    }
    // code that is still pending, which code run by this commit parsed, is lowered by the commit that initializes it
    if (!uvb->getStatementBlock()->isParseInitialized()) {
        return;
    }
    if (raise_on_failure) {
        uvb->eagerlyCompileForExecMode(name, exec_mode);
    } else {
        // lowers the variant once and puts it on the IR tier if it was lowered; a failure is recorded as an IR
        // fallback, and the variant stays on the AST tier.  Unlike eagerlyCompileForExecMode(), it does not promote a
        // variant whose lowering was already done without promoting it (a batch callee's), which cannot happen here:
        // no code of the Program has run on the IR tier before its commit
        uvb->forceIRLowering(name, false, true);
    }
}

//! Lowers the code that the committing Program defined to IR when its execution mode runs IR (ir, jit and tiered)
/** Native (LLVM) compilation is never done here; see the call site for why.

    The code is the code that the Program defined, which is decided by the Program of each variant and the source
    Program of each class, not by the module that the code came from: a Program that imports a module never lowers
    the module's code (its commit would otherwise lower every module tree that it imports, ex: the
    DataProvider/Util/ConnectionProvider stacks).  A user module's Program does not lower its code here either: its
    code is lowered on its first call (see the AST tier of UserVariantBase::evalTiered(); qore#5719), so that loading a
    module costs no lowering of the code that never runs.

    The code parsed in a module's context that a Program other than the module's defined (a Program that the
    module's initialization or constant initializers create and parse) is the module's code too: its lowering failures
    are not raised, as before qore#5719, when it was lowered only once it was called often enough.

    @param pgm the committing Program
    @param raise_on_failure see eagerlyCompileVariant()
*/
static void eagerlyCompileAllFunctions(const QoreProgram* pgm, qore_ns_private* ns, qore_exec_mode_t exec_mode,
        bool raise_on_failure) {
    // Walk functions in this namespace
    for (auto i = ns->func_list.begin(), e = ns->func_list.end(); i != e; ++i) {
        FunctionEntry* fe = i->second;
        QoreFunction* func = fe->getFunction();
        if (!func) {
            continue;
        }

        // Iterate through all variants of the function
        QoreFunctionIterator vit(*func);
        while (vit.next()) {
            eagerlyCompileVariant(pgm, vit.getVariant(), func->getName(), exec_mode,
                raise_on_failure && !func->getModuleName());
        }
    }

    // Eagerly compile the methods of the user classes that this Program declared (the source Program of a class that
    // a module declared is the module's Program, also when another Program imports it).  The HttpServerHttp3Stress
    // timeout problem was investigated extensively (9-second CPU vs 120-second wall-clock) and
    // determined to be caused by lock contention in the polling loop itself, not method compilation
    // overhead. Eager compilation of class methods improves performance for methods that reach
    // threshold-based warmup, but does not resolve architectural bottlenecks in polling/concurrency.
    // Builtin/system classes (sys == true) have no Qore bytecode to lower.
    ClassListIterator cli(ns->classList);
    while (cli.next()) {
        QoreClass* qc = cli.get();
        if (!qc) {
            continue;
        }
        qore_class_private* qcp = qore_class_private::get(*qc);
        if (qcp->sys || !qcp->declaredBy(pgm)) {
            continue;
        }
        const bool raise_class_failure = raise_on_failure && !qcp->getModuleName();

        // Non-static methods
        for (auto& kv : qcp->hm) {
            QoreMethod* m = kv.second;
            qore_method_private* mp = qore_method_private::get(*m);
            MethodFunctionBase* mfb = mp->getFunction();
            QoreFunctionIterator vit(*mfb);
            while (vit.next()) {
                eagerlyCompileVariant(pgm, vit.getVariant(), m->getName(), exec_mode, raise_class_failure);
            }
        }

        // Static methods
        for (auto& kv : qcp->shm) {
            QoreMethod* m = kv.second;
            qore_method_private* mp = qore_method_private::get(*m);
            MethodFunctionBase* mfb = mp->getFunction();
            QoreFunctionIterator vit(*mfb);
            while (vit.next()) {
                eagerlyCompileVariant(pgm, vit.getVariant(), m->getName(), exec_mode, raise_class_failure);
            }
        }
    }

    // Recursively compile functions in child namespaces, skipping namespaces
    // imported from modules — their functions/methods belong to the module, not
    // the program's own code; the module's Program lowers them when it is committed
    for (auto ni = ns->nsl.nsmap.begin(), ne = ns->nsl.nsmap.end(); ni != ne; ++ni) {
        QoreNamespace* child_ns = ni->second;
        if (child_ns) {
            qore_ns_private* child_priv = qore_ns_private::get(*child_ns);
            if (child_priv->imported) {
                continue;
            }
            eagerlyCompileAllFunctions(pgm, child_priv, exec_mode, raise_on_failure);
        }
    }
}

// called when the program's ref count = 0 (but the dc count may not go to 0 yet)
void qore_program_private::clear(ExceptionSink* xsink) {
    waitForTerminationAndClear(xsink);
    depDeref();
}

int qore_program_private::internParseCommit(bool standard_parse) {
    QORE_TRACE("qore_program_private::internParseCommit()");
    printd(5, "qore_program_private::internParseCommit() pgm: %p isEvent: %d standard_parse: %d parsing_done: %d\n", pgm, parseSink->isEvent(), standard_parse, parsing_done);

    // if a parse exception has occurred, then back out all new
    // changes to the QoreProgram atomically
    int rc;
    if (standard_parse) {
        // code that another commit runs can parse and commit code in the Program (with PO_ALLOW_REPARSE): the other
        // commit goes on when this one ends, with the restrictions that it set (written with the parse lock held)
        const bool outer_commit_restricted = commit_entry_restricted;
        const bool outer_restricted_caller = commit_restricted_caller;

        // In REPL mode (PO_ALLOW_REPARSE), parsing_done may already be set
        assert(!parsing_done || (pwo.parse_options & PO_ALLOW_REPARSE));

        // if the first stage of parsing has already failed,
        // then don't go forward
        if (!parseSink->isEvent()) {
            // the top-level code and the namespaces are not in a class (classes set their own context): the Program can
            // be parsed while a method runs (ex: in Program::parse()), and the method's class is then the thread's class
            ClassOnlySubstitutionHelper class_helper(nullptr);
            // the functional operators decide which operands are statements of their own when all the code has been
            // initialized (qore#6288)
            QoreElementScopeParseHelper element_scope_helper;

            // the missing return checks of the code wait until all of the code is initialized, as they analyze the
            // code that it calls (issue #5940)
            QoreMissingReturnCheckHelper mrch(missing_return_checks);
            ThreadTopLevelVarCheckHelper ttlh(*this);

            // code that runs from here on cannot parse in the Program; see commit_initializing
            struct CommitInitializingHelper {
                bool& flag;
                const bool old;
                ~CommitInitializingHelper() {
                    flag = old;
                }
            } cih{commit_initializing, commit_initializing};
            commit_initializing = true;

            // initialize new statements second (for "our" and "my" declarations)
            // also initializes namespaces, constants, etc
            sb.parseInit();

            // do the initial parse phase
            qore_root_ns_private::get(*RootNS)->parseInit();

            if (!parseSink->isEvent()) {
                missing_return_checks.run(pgm);
                runThreadTopLevelVarChecks();
            }

            printd(5, "QoreProgram::internParseCommit() this: %p RootNS: %p\n", pgm, RootNS);
        }

        if (parseSink->isEvent()) {
            internParseRollback(parseSink);
            requires_exception = false;
            rc = -1;
        } else if (commitPendingCreatorSandbox(parseSink)) {
            // the code that sandboxed code parsed is not committed without its sandbox
            internParseRollback(parseSink);
            requires_exception = false;
            rc = -1;
        } else { // otherwise commit them
            // the serial is incremented first, so that a thread that enters the Program finds the code committed
            const uint64_t pending_serial = commit_serial++;
            // the code that the commit runs can enter the Program, other threads cannot until the commit has finished
            // (issue #6243); both flags are changed in one critical section of plock, which incThreadCount() takes
            {
                AutoLocker al(plock);
                commit_entry_restricted = true;
                parsing_in_progress = false;
            }
            // the pending code is committed now (a rollback clears the flag otherwise); code that the commit runs can
            // add pending code again with PO_ALLOW_REPARSE (qore#9230)
            code_pending = false;
            commitPendingCaseValues();
            // the statements still hold the hashes: nothing is released here
            forgetPendingModuleErrors(parseSink);
            // restores the restrictions of the commit whose code runs this one, or lifts them if there is none, when
            // the commit ends, also with an exception
            class CommitEntryRestrictionHelper {
            public:
                CommitEntryRestrictionHelper(qore_program_private& pp, bool restricted, bool restricted_caller)
                        : pp(pp), restricted(restricted), restricted_caller(restricted_caller) {
                }
                ~CommitEntryRestrictionHelper() {
                    AutoLocker al(pp.plock);
                    pp.commit_entry_restricted = restricted;
                    pp.restoreCommitRestrictedCaller(restricted_caller);
                    pp.clearParseTidsIntern();
                }
            private:
                qore_program_private& pp;
                bool restricted;
                bool restricted_caller;
            } cerh(*this, outer_commit_restricted, outer_restricted_caller);
#ifdef DEBUG
            qore_dbg_parse_commit_gate(pgm, 0);
#endif
            parsing_done = true;

            // the commit starts: the statements, strings and locations that the Program holds now are committed.  Code
            // that the commit runs below can parse more code in the Program with PO_ALLOW_REPARSE: a rollback of it
            // removes only what it added, and what it leaves pending is initialized and committed by a later commit
            sb.parseCommit(pgm);
            committed_native_parse_info = native_parse_info;
            {
                // Runtime initialization can admit threads that materialize AOT metadata.
                std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
                std::lock_guard<std::mutex> rl(threadContainerLock());
                str_vec_hwm = str_vec.size();
                pgmloc_hwm = pgmloc.size();
            }

            // merge pending namespace additions and run namespace-level runtime init
            ++parse_commit_in_progress;
            try {
                qore_root_ns_private::parseCommit(*RootNS);
            } catch (...) {
                --parse_commit_in_progress;
                throw;
            }
            --parse_commit_in_progress;

            // the top-level local variables that are committed can be instantiated by threads now (issue #6462)
            sb.setLocalVarsCommitted();

#ifdef DEBUG
            qore_dbg_parse_commit_gate(pgm, 1);
#endif
            initDeferredCode();
            assert(dset.empty());
            // the case values that can use the constants, before any code is compiled
            commitDeferredSwitches(pending_serial);

            {
                // Runtime initialization can admit threads that materialize AOT metadata.
                std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
                std::lock_guard<std::mutex> rl(threadContainerLock());
                str_set.clear();
                loc_set.clear();
            }

            // After directives and extension-based defaults are known, choose
            // the execution mode: an inherited explicit mode if the final parse options support it (they may have
            // been restored without a sync, see restoreParseOptions()), otherwise the implicit mode; modern code
            // defaults to tiered, which also validates the %modern IR-lowerability guarantee below.
            syncExecModeWithParseOptions();

            // Eagerly compile all functions if --exec-mode=ir, --exec-mode=jit, or --exec-mode=tiered was specified.
            // Gate on PO_MODERN: `ensureIrExecMode` in parseCommit runs
            // right after this and will downgrade non-%modern programs to
            // QEM_AST.  Without the gate, every attemptIRLowering call
            // records a spurious `lowering: ...` fallback (e.g. `break`
            // under PO_BROKEN_LOOP_STATEMENT is legal in AST but fails
            // IR lowering) before the exec-mode is downgraded.
            if ((exec_mode == QEM_IR || exec_mode == QEM_JIT || exec_mode == QEM_TIERED)
                    && standard_parse
                    && qore_parse_options_support_ir(pwo.parse_options)) {
                // Eagerly lower the program's own functions to IR (cheap, no LLVM)
                // so they run as IR from the first call.  Native (LLVM) compilation
                // is NOT done here: it happens on demand at runtime when a function
                // is first called (--exec-mode=jit) or once it gets hot (tiered),
                // via the execution-count promotion path.  Compiling everything up
                // front floods the background compile queue and stalls program
                // teardown, so it is intentionally avoided (see eagerlyCompileForExecMode).
                // The code of a user module is not lowered here but on its first call (see the AST tier of
                // UserVariantBase::evalTiered(); qore#5719), so that loading a module does not lower the code that
                // never runs; so the compiler (qcc) does not lower it at commit either, and the code it generates does
                // not change
                if (!qore_program_is_module_inline(pgm)) {
                    qore_root_ns_private* root_ns_priv = qore_root_ns_private::get(*RootNS);
                    eagerlyCompileAllFunctions(pgm, root_ns_priv, exec_mode, true);
                }
            }

            rc = 0;
        }
    } else {
        parsing_in_progress = false;
        assert(!*parseSink);

        // str_set and loc_set are kept: they find the strings and locations that the Program holds, so that the next
        // expression uses those that are there already and does not add its own for the same label and positions
        // (qore#10015).  What they refer to is deleted only by a rollback of code and with the Program, and both clear
        // them first; the next commit of code clears them as well, and so does the end of an expression that leaves
        // them too large (see limitExpressionIndex())
        rc = 0;
    }

    return rc;
}

void qore_program_private::addStatement(AbstractStatement* s, const QoreNativeParseInfo& info) {
    if (expression_mode) {
        if (new_expression) {
            parse_error(*s->loc, "invalid expression; only a single expression can be parsed");
            delete s;
            return;
        }
        ReturnStatement* exp = dynamic_cast<ReturnStatement*>(s);
        if (!exp) {
            parse_error(*s->loc, "invalid expression; check expression syntax");
            delete s;
            return;
        }

        std::unique_ptr<StatementBlock> block(new StatementBlock(0, 0));
        block->addStatement(exp);
        block->native_parse_info = info;

        // initialize expression
        QoreParseContext parse_context;
        {
            QoreElementScopeParseHelper element_scope_helper;
            block->parseInit(parse_context);
        }
        // an expression is never committed: it runs the checks that a commit runs for the classes it instantiates,
        // so "new C()" of a class with abstract methods is refused as in any other code, and no check is left for
        // the Program's next commit
        qore_root_ns_private::get(*RootNS)->parseCheckDeferredAbstractNew();

        new_expression = block.get();
        {
            // other threads delete and run the expressions of the Program while this thread parses one (qore#6493)
            std::lock_guard<std::mutex> el(exp_set_lock);
            assert(exp_set.find(new_expression) == exp_set.end());
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            exp_set.insert(block.release());
        }
        return;
    }

    // see if top level statements are allowed
    if (pwo.parse_options & PO_NO_TOP_LEVEL_STATEMENTS && !s->isDeclaration()) {
        parse_error(*s->loc, "illegal top-level statement (conflicts with parse option NO_TOP_LEVEL_STATEMENTS)");
        delete s;
    } else {
        sb.addStatement(s);
        sb.native_parse_info.merge(info);
        recordNativeParseInfo(info);
    }
}

int qore_program_private::liftImportSystemOptions(const QoreParseOptions& options, ExceptionSink* xsink) {
    // the checks and the change are one step: the write lock of the options is held throughout, as in
    // disableParseOptions(), and po_mutex only in changeIfNotLocked(), so that no exception is raised under it
    std::lock_guard<std::recursive_mutex> lg(pwo.parse_options.writeLock());
    QoreParseOptions current = pwo.parse_options.loadShared();
    // definitions imported already, in the order in which importSystemApi() imports them
    if ((options & PO_NO_INHERIT_SYSTEM_CLASSES) && !(current & PO_NO_INHERIT_SYSTEM_CLASSES)) {
        xsink->raiseException("IMPORT-SYSTEM-CLASSES-ERROR", "cannot import system classes in a Program container "
            "where system classes have already been imported");
        return -1;
    }
    if ((options & PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS) && !(current & PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS)) {
        xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system functions in a Program container "
            "where system functions have already been imported");
        return -1;
    }
    if ((options & PO_NO_INHERIT_SYSTEM_CONSTANTS) && !(current & PO_NO_INHERIT_SYSTEM_CONSTANTS)) {
        xsink->raiseException("IMPORT-SYSTEM-CONSTANTS-ERROR", "cannot import system constants in a Program "
            "container where system constants have already been imported");
        return -1;
    }
    if ((options & PO_NO_INHERIT_SYSTEM_HASHDECLS) && !(current & PO_NO_INHERIT_SYSTEM_HASHDECLS)) {
        xsink->raiseException("IMPORT-SYSTEM-CLASSES-ERROR", "cannot import system hashdecls in a Program container "
            "where system hashdecls have already been imported");
        return -1;
    }
    // lifting an option that keeps system definitions from the Program removes a restriction, which the lock
    // refuses as for Program::disableParseOptions() (qore#8325); a change of the Program's own options, also when the
    // thread parses code of the Program with scoped options: the frame's code sees it, as a change of
    // Program::setParseOptions() (qore#8080)
    SharedParseOptionsWrite spw;
    if (changeIfNotLocked(options, false)) {
        xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "parse options have been locked on this program object");
        return -1;
    }
    return 0;
}

// the options that keep the definitions from the Program were lifted before (liftImportSystemOptions()); they are not
// checked here, as Program::setParseOptions() may set them again in another thread meanwhile, which does not keep the
// definitions from being imported
namespace {
//! The Program that a run-time import of the system API runs for, in this thread (see
//! qore_import_is_own_module_definition())
thread_local const qore_program_private* import_target_pgm = nullptr;

class QoreImportTargetHelper {
public:
    QoreImportTargetHelper(const qore_program_private* pgm) : prev(import_target_pgm) {
        import_target_pgm = pgm;
    }

    ~QoreImportTargetHelper() {
        import_target_pgm = prev;
    }

    QoreImportTargetHelper(const QoreImportTargetHelper&) = delete;
    QoreImportTargetHelper& operator=(const QoreImportTargetHelper&) = delete;

private:
    const qore_program_private* prev;
};
}

// the module name equality and the committed feature are defensive: a definition of a binary module is in the root
// namespace of a Program only if the Program merged the module, which commits its feature (only the Program's own load
// does, an inherited or imported feature is never committed), and a name that differs from the importing Program's own
// module would be another module's definition, which is a real conflict; no state is reachable where a test could tell
// either condition from the other (qore#8863)
bool qore_import_is_own_module_definition(const char* source_module, const char* target_module) {
    return source_module && target_module && !strcmp(source_module, target_module) && import_target_pgm
        && import_target_pgm->hasCommittedFeature(source_module);
}

void qore_program_private::runtimeImportSystemClassesIntern(const qore_program_private& spgm, ExceptionSink* xsink) {
    QoreImportTargetHelper ith(this);
    assert(&spgm != pgm->priv);
    qore_root_ns_private::runtimeImportSystemClasses(*RootNS, *spgm.RootNS, xsink);
}

void qore_program_private::runtimeImportSystemHashDeclsIntern(const qore_program_private& spgm, ExceptionSink* xsink) {
    QoreImportTargetHelper ith(this);
    assert(&spgm != pgm->priv);
    qore_root_ns_private::runtimeImportSystemHashDecls(*RootNS, *spgm.RootNS, xsink);
}

void qore_program_private::runtimeImportSystemConstantsIntern(const qore_program_private& spgm, ExceptionSink* xsink) {
    QoreImportTargetHelper ith(this);
    assert(&spgm != pgm->priv);
    qore_root_ns_private::runtimeImportSystemConstants(*RootNS, *spgm.RootNS, xsink);
}

void qore_program_private::runtimeImportSystemFunctionsIntern(const qore_program_private& spgm, ExceptionSink* xsink) {
    QoreImportTargetHelper ith(this);
    assert(&spgm != pgm->priv);
    qore_root_ns_private::runtimeImportSystemFunctions(*RootNS, *spgm.RootNS, xsink);
}

// Every runtime import of the system API below writes this Program's committed namespace and reads the calling
// Program's.  The target's parse lock excludes other writers to it; RuntimeNamespaceMergeLocker excludes runtime
// readers of the target - which could otherwise resolve a name against a half-copied namespace or a half-rebuilt
// index - and runtime writers of the source, such as a module being loaded into the calling Program by another
// thread, whose containers the copy iterates.
void qore_program_private::runtimeImportSystemClasses(ExceptionSink* xsink) {
    // must acquire current program before setting program context below
    const QoreProgram* spgm = getProgram();
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink || liftImportSystemOptions(QoreParseOptions(PO_NO_INHERIT_SYSTEM_CLASSES), xsink)) {
        return;
    }
    RuntimeNamespaceMergeLocker rnml(*RootNS, *spgm->priv->RootNS);

    runtimeImportSystemClassesIntern(*spgm->priv, xsink);
    // issue #3461: must rebuild all indexes here or symbols will appear missing
    qore_root_ns_private::get(*RootNS)->rebuildAllIndexes();
}

void qore_program_private::runtimeImportSystemHashDecls(ExceptionSink* xsink) {
    // must acquire current program before setting program context below
    const QoreProgram* spgm = getProgram();
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink || liftImportSystemOptions(QoreParseOptions(PO_NO_INHERIT_SYSTEM_HASHDECLS), xsink)) {
        return;
    }
    RuntimeNamespaceMergeLocker rnml(*RootNS, *spgm->priv->RootNS);

    runtimeImportSystemHashDeclsIntern(*spgm->priv, xsink);
    // Resolve cross-namespace parent hashdecl pointers after import
    qore_root_ns_private* rpriv = qore_root_ns_private::get(*RootNS);
    rpriv->resolveExternalParentHashDeclsRecursive(rpriv);
    // issue #3461: must rebuild all indexes here or symbols will appear missing
    rpriv->rebuildAllIndexes();
}

void qore_program_private::runtimeImportSystemConstants(ExceptionSink* xsink) {
    // must acquire current program before setting program context below
    const QoreProgram* spgm = getProgram();
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink || liftImportSystemOptions(QoreParseOptions(PO_NO_INHERIT_SYSTEM_CONSTANTS), xsink)) {
        return;
    }
    RuntimeNamespaceMergeLocker rnml(*RootNS, *spgm->priv->RootNS);

    runtimeImportSystemConstantsIntern(*spgm->priv, xsink);
    // issue #3461: must rebuild all indexes here or symbols will appear missing
    qore_root_ns_private::get(*RootNS)->rebuildAllIndexes();
}

void qore_program_private::runtimeImportSystemFunctions(ExceptionSink* xsink) {
    // must acquire current program before setting program context below
    const QoreProgram* spgm = getProgram();
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink || liftImportSystemOptions(QoreParseOptions(PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS), xsink)) {
        return;
    }
    RuntimeNamespaceMergeLocker rnml(*RootNS, *spgm->priv->RootNS);

    runtimeImportSystemFunctionsIntern(*spgm->priv, xsink);
    // issue #3461: must rebuild all indexes here or symbols will appear missing
    qore_root_ns_private::get(*RootNS)->rebuildAllIndexes();
}

void qore_program_private::runtimeImportSystemApi(ExceptionSink* xsink) {
    // must acquire current program before setting program context below
    const QoreProgram* spgm = getProgram();
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    // every option is checked and lifted before anything is imported (qore#8325)
    if (*xsink || liftImportSystemOptions(QoreParseOptions(PO_NO_INHERIT_SYSTEM_CLASSES
            | PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS | PO_NO_INHERIT_SYSTEM_CONSTANTS | PO_NO_INHERIT_SYSTEM_HASHDECLS),
            xsink)) {
        return;
    }
    RuntimeNamespaceMergeLocker rnml(*RootNS, *spgm->priv->RootNS);

    runtimeImportSystemClassesIntern(*spgm->priv, xsink);
    if (*xsink) {
        return;
    }
    runtimeImportSystemFunctionsIntern(*spgm->priv, xsink);
    if (*xsink) {
        return;
    }
    runtimeImportSystemConstantsIntern(*spgm->priv, xsink);
    if (*xsink) {
        return;
    }
    runtimeImportSystemHashDeclsIntern(*spgm->priv, xsink);
    if (*xsink) {
        return;
    }
    // merge builtin module / feature list; both lists are shared with other threads, so the source's is copied
    // under its own lock and then added under this Program's
    for (const auto& i : spgm->priv->copyFeatureList()) {
        addFeature(i.c_str());
    }
    // issue #3461: must rebuild all indexes here or symbols will appear missing
    qore_root_ns_private::get(*RootNS)->rebuildAllIndexes();
}

//! Raises an exception if the thread cannot import declarations of the source Program now; called before the lookup
/** Another thread than the one that holds the parse lock does not wait here until the code is committed.  What it finds
    while code is pending could be removed by a rollback at any time, so it can import nothing.

    @param pp the source Program
    @param path the declaration to import
    @param err the exception code of the import
*/
static int qore_check_import_source(const qore_program_private& pp, const char* path, const char* err,
        ExceptionSink* xsink) {
    if (!pp.code_pending || pp.parsingLocked()) {
        return 0;
    }
    xsink->raiseException(err, "cannot import \"%s\" while the source Program has code that is not committed, in a "
        "thread that does not hold its parse", qore_msg_text(path).c_str());
    return -1;
}

void qore_program_private::importClass(ExceptionSink* xsink, qore_program_private& from_pgm, const char* path,
        const char* new_name, bool inject, q_setpub_t set_pub, bool reexport) {
    if (&from_pgm == this) {
        xsink->raiseException("CLASS-IMPORT-ERROR", "cannot import class \"%s\" with the same source and target " \
            "Program objects", qore_msg_text(path).c_str());
        return;
    }

    if (inject && !(pwo.parse_options & PO_ALLOW_INJECTION)) {
        xsink->raiseException("CLASS-IMPORT-ERROR", "cannot import class \"%s\" with the injection flag set in a " \
            "Program object without PO_ALLOW_INJECTION set", qore_msg_text(path).c_str());
        return;
    }

    const qore_class_private* injectedClass = nullptr;
    const qore_ns_private* vns = nullptr;
    const QoreClass* c;
    {
        // acquire safe access to parse structures in the source program
        ProgramRuntimeParseAccessHelper rah(xsink, from_pgm.pgm);
        if (*xsink)
            return;
        if (qore_check_import_source(from_pgm, path, "CLASS-IMPORT-ERROR", xsink)) {
            return;
        }
        c = qore_root_ns_private::runtimeFindClass(*from_pgm.RootNS, path, vns);
        // a class that is not committed is not found, as a function is not; the thread that holds the parse lock writes
        // the lists of pending names, and only it reads them here: for another thread nothing is pending (see
        // qore_check_import_source())
        if (c && from_pgm.parsingLocked() && vns->isPendingClass(c->getName())) {
            c = nullptr;
        }

        // resolve the injected target class for the imported copy (set via makeImportClass)
        if (inject && c) {
            const qore_ns_private* tcns = nullptr;
            const QoreClass* oc = qore_root_ns_private::runtimeFindClass(*from_pgm.RootNS,
                new_name ? new_name : path, tcns);
            if (oc && !(from_pgm.parsingLocked() && tcns->isPendingClass(oc->getName()))) {
                // A method reference can resolve names in its creator's Program. The builtin frame records
                // the calling Program, provided a Qore call made it directly (see thread_capability_call_refusal()).
                const QoreStackLocation* frame = get_runtime_stack_location();
                const QoreProgram* caller = frame ? frame->getProgram() : nullptr;
                const QoreStackLocation* previous = frame ? frame->getNext() : nullptr;
                const bool owns_classes = caller && frame->getCallType() == CT_BUILTIN
                    && frame->getCallName() == "Program::importClass" && (!previous || previous->getCallType() == CT_USER)
                    && qore_class_private::get(*c)->declaredBy(caller) && qore_class_private::get(*oc)->declaredBy(caller);
                // only restricted code is refused: code that a trusted (governed) sandbox governs relates classes as
                // trusted code (qore#7737)
                if (!owns_classes && (qore_program_code_is_restricted_or_untrusted(caller)
                        || qore_caller_is_restricted_or_untrusted() || qore_caller_restricts_domain(QDOM_ALL))) {
                    xsink->raiseException("CLASS-IMPORT-ERROR", "only the declaring Program or trusted code may "
                        "relate these classes by injection");
                    return;
                }
                injectedClass = qore_class_private::get(*oc);
            }
            //printd(5, "qore_program_private::importClass() this: %p path: '%s' new_name: '%s' oc: %p\n", this, path,
            //  new_name ? new_name : "n/a", oc);
        }
    }

    if (!c) {
        xsink->raiseException("CLASS-IMPORT-ERROR", "can't find class \"%s\" in the source Program",
            qore_msg_text(path).c_str());
        return;
    }

    QoreProgram* src_pgm = c->getProgram();
    if (!src_pgm) {
        src_pgm = from_pgm.pgm;
    }

    // get exclusive access to program object for parsing
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink)
        return;
    // parse ownership excludes other writers; this excludes threads resolving names in this Program
    RuntimeNamespaceWriteLocker rnwl(*RootNS);

    // find/create target namespace based on source namespace
    QoreNamespace* tns;
    // When the imported symbol will be re-exported, mark each created namespace
    // along the path public — otherwise scanMergeCommittedNamespace skips
    // private namespaces during %requires merging, hiding all symbols inside.
    if (new_name && strstr(new_name, "::")) {
        NamedScope nscope(new_name);

        tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, nscope,
            qore_class_private::isPublic(*c) || reexport, !c->isSystem());
        qore_root_ns_private::runtimeImportClass(*RootNS, xsink, *tns, c, src_pgm, set_pub, nscope.getIdentifier(),
            inject, injectedClass, reexport);
    } else {
        tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, *vns, !c->isSystem(), reexport);
        printd(5, "qore_program_private::importClass() this: %p pgm: %p path: '%s' tns: %p '%s' RootNS: %p '%s' " \
            "(fp: %p p: %p)\n", this, pgm, path, tns, tns->getName(), RootNS, RootNS->getName(), from_pgm.pgm,
            src_pgm);
        qore_root_ns_private::runtimeImportClass(*RootNS, xsink, *tns, c, src_pgm, set_pub, new_name, inject,
            injectedClass, reexport);
    }
}

void qore_program_private::importHashDecl(ExceptionSink* xsink, qore_program_private& from_pgm, const char* path,
        const char* new_name, q_setpub_t set_pub, bool reexport) {
    if (&from_pgm == this) {
        xsink->raiseException("HASHDECL-IMPORT-ERROR", "cannot import hashdecl \"%s\" with the same source and " \
            "target Program objects", qore_msg_text(path).c_str());
        return;
    }

    const qore_ns_private* vns = nullptr;
    const TypedHashDecl* hd;
    {
        // acquire safe access to parse structures in the source program
        ProgramRuntimeParseAccessHelper rah(xsink, from_pgm.pgm);
        if (*xsink) {
            return;
        }
        if (qore_check_import_source(from_pgm, path, "HASHDECL-IMPORT-ERROR", xsink)) {
            return;
        }
        hd = qore_root_ns_private::runtimeFindHashDecl(*from_pgm.RootNS, path, vns);
        // see importClass()
        if (hd && from_pgm.parsingLocked() && vns->isPendingHashDecl(hd->getName())) {
            hd = nullptr;
        }
    }

    if (!hd) {
        xsink->raiseException("HASHDECL-IMPORT-ERROR", "can't find hashdecl \"%s\" in source Program",
            qore_msg_text(path).c_str());
        return;
    }

    // get exclusive access to program object for parsing
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink)
        return;
    // parse ownership excludes other writers; this excludes threads resolving names in this Program
    RuntimeNamespaceWriteLocker rnwl(*RootNS);

    // find/create target namespace based on source namespace
    QoreNamespace* tns;
    // When the imported symbol will be re-exported, mark each created namespace
    // along the path public — otherwise scanMergeCommittedNamespace skips
    // private namespaces during %requires merging, hiding all symbols inside.
    if (new_name && strstr(new_name, "::")) {
        NamedScope nscope(new_name);

        tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, nscope,
            typed_hash_decl_private::get(*hd)->isPublic() || reexport, !hd->isSystem());
        qore_root_ns_private::runtimeImportHashDecl(*RootNS, xsink, *tns, hd, from_pgm.pgm, set_pub,
            nscope.getIdentifier(), reexport);
    } else {
        tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, *vns, !hd->isSystem(), reexport);
        //printd(5, "qore_program_private::importHashDecl() this: %p path: %s nspath: %s tns: %p %s RootNS: %p %s\n",
        //  this, path, nspath.c_str(), tns, tns->getName(), RootNS, RootNS->getName());
        qore_root_ns_private::runtimeImportHashDecl(*RootNS, xsink, *tns, hd, from_pgm.pgm, set_pub, new_name,
            reexport);
    }

    // Resolve cross-namespace parent hashdecl pointer after import
    // The imported hashdecl may have a parent in a different namespace
    if (!*xsink) {
        qore_root_ns_private* rpriv = qore_root_ns_private::get(*RootNS);
        qore_ns_private::get(*tns)->hashDeclList.resolveExternalParentHashDecls(rpriv);
    }
}

void qore_program_private::inheritParseImports(QoreProgram& child, QoreProgram& parent, ExceptionSink* xsink) {
    RootQoreNamespace* parent_RootNS = parent.priv->RootNS;
    RootQoreNamespace* child_RootNS = child.priv->RootNS;
    qore_root_ns_private* parent_root = qore_root_ns_private::get(*parent_RootNS);
    // the parent's root indexes are iterated below while a module can be loaded into the parent in another thread
    RuntimeNamespaceMergeLocker rnml(*child_RootNS, *parent_RootNS);

    // Hashdecls: walk parent's root index, copy entries marked re-export into
    // child. Each entry was tagged via Program::importHashDecl(... reexport=True)
    // (or inherited from such) so the host explicitly opted to expose it.
    // System entries are skipped: the static system namespace already provides
    // them in the child.  Conflicts are swallowed silently — a duplicate name
    // in the child means the child's own %requires chain or static namespace
    // already has the symbol indexed, which is what we want.
    for (const auto& i : parent_root->thdmap) {
        const TypedHashDecl* hd = i.second.obj;
        if (!hd) {
            continue;
        }
        const typed_hash_decl_private* hdp = typed_hash_decl_private::get(*hd);
        if (!hdp->isReexport() || hdp->isSystem()) {
            continue;
        }
        QoreNamespace* tns = qore_root_ns_private::runtimeFindCreateNamespacePath(
            *child_RootNS, *i.second.ns, true);
        ExceptionSink xs;
        qore_root_ns_private::runtimeImportHashDecl(*child_RootNS, &xs, *tns, hd, &parent,
            CSP_UNCHANGED, nullptr, true);
        xs.clear();
    }

    // Classes: same shape as hashdecls.
    for (const auto& i : parent_root->clmap) {
        const QoreClass* c = i.second.obj;
        if (!c) {
            continue;
        }
        if (!qore_class_private::isReexport(*c) || c->isSystem()) {
            continue;
        }
        QoreNamespace* tns = qore_root_ns_private::runtimeFindCreateNamespacePath(
            *child_RootNS, *i.second.ns, true);
        ExceptionSink xs;
        qore_root_ns_private::runtimeImportClass(*child_RootNS, &xs, *tns, c, &parent,
            CSP_UNCHANGED, nullptr, false, nullptr, true);
        xs.clear();
    }

    (void)xsink;
}

void qore_program_private::getReexportImportSignature(const QoreProgram* pgm,
        std::vector<std::tuple<char, std::string, uint64_t>>& out) {
    out.clear();
    if (!pgm) {
        return;
    }
    RootQoreNamespace* rns = pgm->priv->RootNS;
    if (!rns) {
        return;
    }
    qore_root_ns_private* root = qore_root_ns_private::get(*rns);
    qore_root_ns_private::RuntimeNamespaceReadLocker rnrl(*root);
    for (const auto& i : root->thdmap) {
        const TypedHashDecl* hd = i.second.obj;
        if (!hd) {
            continue;
        }
        const typed_hash_decl_private* hdp = typed_hash_decl_private::get(*hd);
        if (!hdp->isReexport() || hdp->isSystem()) {
            continue;
        }
        std::string full;
        if (i.second.ns) {
            i.second.ns->getPath(full, true, true);
        }
        full += hd->getName();
        const typed_hash_decl_private* orig = hdp->getOrig();
        out.emplace_back('H', std::move(full), orig ? orig->getInstanceSerial() : hdp->getInstanceSerial());
    }
    for (const auto& i : root->clmap) {
        const QoreClass* c = i.second.obj;
        if (!c) {
            continue;
        }
        if (!qore_class_private::isReexport(*c) || c->isSystem()) {
            continue;
        }
        std::string full;
        if (i.second.ns) {
            i.second.ns->getPath(full, true, true);
        }
        full += c->getName();
        out.emplace_back('C', std::move(full), static_cast<uint64_t>(c->getID()));
    }
    std::sort(out.begin(), out.end());
}

namespace {
//! Appends the directories of \a source that \a target does not have to \a target
void qore_append_unique_module_paths(std::vector<std::string>& target, const std::vector<std::string>& source) {
    for (const std::string& path : source) {
        if (std::find(target.begin(), target.end(), path) == target.end()) {
            target.push_back(path);
        }
    }
}

//! An AOT module's own module path directories, added for a Program (see QoreModulePathScope)
struct QoreModulePathScopeEntry {
    const QoreProgram* pgm;
    const std::vector<std::string>* prepended;
    const std::vector<std::string>* appended;
    //! true if code that is not trusted chose the module, whose directories are then its choice (qore#7908)
    bool tenant;
};

//! The scopes of this thread, outermost first
thread_local std::vector<QoreModulePathScopeEntry> qore_module_path_scopes;
}

QoreModulePathScope::QoreModulePathScope(const QoreProgram* pgm, const std::vector<std::string>& prepended,
        const std::vector<std::string>& appended, bool tenant) : pgm(pgm) {
    qore_module_path_scopes.push_back({pgm, &prepended, &appended, tenant});
}

QoreModulePathScope::~QoreModulePathScope() {
    assert(!qore_module_path_scopes.empty());
    qore_module_path_scopes.pop_back();
}

void qore_program_private::getEffectiveModulePathLists(const QoreProgram* pgm, std::vector<std::string>& prepended,
        std::vector<std::string>& appended) {
    prepended.clear();
    appended.clear();
    // a nested module's own directories come before those of the module it is loaded for, as a source module's
    // Program puts its own before those it inherits
    for (auto i = qore_module_path_scopes.rbegin(), e = qore_module_path_scopes.rend(); i != e; ++i) {
        if (i->pgm == pgm) {
            qore_append_unique_module_paths(prepended, *i->prepended);
        }
    }
    if (pgm) {
        // a parse in the Program can add to them meanwhile
        AutoLocker al(pgm->priv->module_path_lock);
        qore_append_unique_module_paths(prepended, pgm->priv->prepended_module_paths);
        qore_append_unique_module_paths(appended, pgm->priv->appended_module_paths);
    }
    for (const QoreModulePathScopeEntry& entry : qore_module_path_scopes) {
        if (entry.pgm == pgm) {
            qore_append_unique_module_paths(appended, *entry.appended);
        }
    }
}

std::set<std::string> qore_program_private::getEffectiveTenantModulePaths(const QoreProgram* pgm) {
    std::set<std::string> rv;
    if (pgm) {
        rv = pgm->priv->getTenantModulePaths();
    }
    for (const QoreModulePathScopeEntry& entry : qore_module_path_scopes) {
        if (entry.tenant && entry.pgm == pgm) {
            rv.insert(entry.prepended->begin(), entry.prepended->end());
            rv.insert(entry.appended->begin(), entry.appended->end());
        }
    }
    return rv;
}

bool qore_program_private::isEffectiveTenantModulePath(const QoreProgram* pgm, const std::string& dir) {
    if (pgm && pgm->priv->isTenantModulePath(dir)) {
        return true;
    }
    for (const QoreModulePathScopeEntry& entry : qore_module_path_scopes) {
        if (entry.tenant && entry.pgm == pgm
            && (std::find(entry.prepended->begin(), entry.prepended->end(), dir) != entry.prepended->end()
                || std::find(entry.appended->begin(), entry.appended->end(), dir) != entry.appended->end())) {
            return true;
        }
    }
    return false;
}

void qore_program_private::inheritModulePathLists(QoreProgram& child, const QoreProgram* parent) {
    inheritModulePathListsIntern(child, parent, false);
}

void qore_program_private::inheritModulePathLists(QoreProgram& child, QoreProgram& parent, bool host_dirs_only) {
    inheritModulePathListsIntern(child, &parent, host_dirs_only);
}

void qore_program_private::inheritModulePathListsIntern(QoreProgram& child, const QoreProgram* parent,
        bool host_dirs_only) {
    // the lists that resolve modules for the parent in this thread, so that a source module loaded as a dependency
    // of an AOT module finds its own dependencies with the AOT module's directories too
    std::vector<std::string> prepended, appended;
    getEffectiveModulePathLists(parent, prepended, appended);
    // a copy: a parse in the parent can add to it meanwhile (the lists above were copied before it: a directory is
    // marked before it is added, so every directory in them that the code added is in the copy); with the
    // directories of the scopes of AOT modules that code that is not trusted chose, which are in the lists above
    const std::set<std::string> tenant = getEffectiveTenantModulePaths(parent);
    if (host_dirs_only) {
        // library code that code that is not trusted loads never searches the directories that that code added
        // (qore#7908)
        auto is_tenant = [&tenant] (const std::string& dir) -> bool {
            return tenant.find(dir) != tenant.end();
        };
        prepended.erase(std::remove_if(prepended.begin(), prepended.end(), is_tenant), prepended.end());
        appended.erase(std::remove_if(appended.begin(), appended.end(), is_tenant), appended.end());
    }
    AutoLocker al(child.priv->module_path_lock);
    // fork() waits for the change (see recordLock())
    std::lock_guard<std::mutex> rl(child.priv->threadContainerLock());
    if (!host_dirs_only) {
        // the directories that code that is not trusted added stay its choice in the module's Program (qore#7908);
        // marked before they are added
        child.priv->tenant_module_paths.insert(tenant.begin(), tenant.end());
    }
    qore_append_unique_module_paths(child.priv->prepended_module_paths, prepended);
    qore_append_unique_module_paths(child.priv->appended_module_paths, appended);
}

void qore_program_private::importFunction(ExceptionSink* xsink, QoreFunction* u, const qore_ns_private& oldns, const char* new_name, bool inject) {
    // get exclusive access to program object for parsing
    ProgramRuntimeParseContextHelper pch(xsink, pgm);
    if (*xsink)
        return;
    // parse ownership excludes other writers; this excludes threads resolving names in this Program
    RuntimeNamespaceWriteLocker rnwl(*RootNS);

    if (new_name && strstr(new_name, "::")) {
        NamedScope nscope(new_name);
        QoreNamespace* tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, nscope, u->hasPublic(), u->hasUser());
        qore_root_ns_private::runtimeImportFunction(*RootNS, xsink, *tns, u, nscope.getIdentifier(), inject);
        return;
    }

    // find/create target namespace based on source namespace
    QoreNamespace* tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*RootNS, oldns, u->hasUser());
    //printd(5, "qore_program_private::importFunction() this: %p tns: %p '%s' oldns: '%s' RootNS: %p %s\n", this, tns, tns->getName(), oldns.name.c_str(), RootNS, RootNS->getName());
    assert(oldns.name == tns->getName());
    qore_root_ns_private::runtimeImportFunction(*RootNS, xsink, *tns, u, new_name, inject);
}

void qore_program_private::exportGlobalVariable(ExceptionSink* xsink, const char* vname, bool readonly,
            qore_program_private& tpgm, const char* import_as) {
    const char* target_name = import_as ? import_as : vname;
    if (&tpgm == this) {
        xsink->raiseException("PROGRAM-IMPORTGLOBALVARIABLE-EXCEPTION", "Cannot import global variable \"%s\" with "
            "the same source and target Program objects", target_name);
        return;
    }
    // the code of the other Program can store anything in a variable that it shares with this one, also later; code
    // that a sandbox governs can make the call through a registered handle (qore#9790)
    if (!readonly && qore_program_check_governed_change(pgm, "share a writable global variable of", xsink)) {
        return;
    }

    const qore_ns_private* vns = nullptr;
    Var* v;
    {
        ProgramRuntimeParseAccessHelper pah(xsink, pgm);
        if (*xsink) {
            return;
        }
        if (qore_check_import_source(*this, vname, "PROGRAM-IMPORTGLOBALVARIABLE-EXCEPTION", xsink)) {
            return;
        }
        v = qore_root_ns_private::runtimeFindGlobalVar(*RootNS, vname, vns);
        // see importClass()
        if (v && parsingLocked() && vns->isPendingGlobalVar(v->getName())) {
            v = nullptr;
        }
    }

    if (!v) {
        xsink->raiseException("PROGRAM-IMPORTGLOBALVARIABLE-EXCEPTION", "There is no global variable \"%s\"", vname);
        return;
    }

    // get exclusive access to program object for parsing
    ProgramRuntimeParseContextHelper pch(xsink, tpgm.pgm);
    if (*xsink) {
        return;
    }
    // parse ownership excludes other writers; this excludes threads resolving names in the target Program
    RuntimeNamespaceWriteLocker rnwl(*tpgm.RootNS);

    // find/create target namespace based on source namespace
    QoreString tmp;
    QoreNamespace* tns;
    if (import_as) {
        QoreString nspath(import_as);
        ssize_t p = nspath.rfind("::");
        if (p != -1) {
            tmp = nspath.c_str() + p;
            import_as = tmp.c_str();
            nspath.terminate(p);
            NamedScope ns(nspath.c_str());
            // import into the specified namespace
            tns = qore_root_ns_private::get(*tpgm.RootNS)->runtimeFindCreateNamespacePath(ns, false, !v->isBuiltin());
        } else {
            // import into the equivalent namespace as the source variable
            tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*tpgm.RootNS, *vns, !v->isBuiltin());
        }
    } else {
        // import into the equivalent namespace as the source variable
        tns = qore_root_ns_private::runtimeFindCreateNamespacePath(*tpgm.RootNS, *vns, !v->isBuiltin());
    }
    //printd(5, "qore_program_private::exportGlobalVariable() this: %p vname: '%s' ro: %d vns: %p '%s::' RootNS: %p "
    //    "'%s::'\n", this, vname, readonly, vns, vns->name.c_str(), RootNS, RootNS->getName());
    qore_root_ns_private::get(*tpgm.RootNS)->runtimeImportGlobalVariable(xsink, *qore_ns_private::get(*tns), v,
        readonly, import_as);
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<qore_program_private_base::OpaqueTargetShard
    [1u << qore_program_private_base::OpaqueTargetShardBits]> opaque_shards_storage;
qore_program_private_base::OpaqueTargetShard (&qore_program_private_base::opaque_shards)
    [1u << OpaqueTargetShardBits] = opaque_shards_storage.value;

namespace {
//! the fork handler of the opaque target registry's shard locks, which are leaf locks never held together (see
//! QoreForkHandlers.h)
class OpaqueTargetShardsForkHandler : public QoreForkHandler {
public:
    OpaqueTargetShardsForkHandler() : QoreForkHandler(QFLR_LEAF, "opaque_target_shards") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (auto& shard : qore_program_private_base::opaque_shards) {
                shard.lock.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            constexpr unsigned count = 1u << qore_program_private_base::OpaqueTargetShardBits;
            for (unsigned i = count; i; --i) {
                qore_program_private_base::opaque_shards[i - 1].lock.unlock();
            }
        }
    }

    void child() noexcept override {
        for (auto& shard : qore_program_private_base::opaque_shards) {
            shard.lock.reinitAfterFork();
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<OpaqueTargetShardsForkHandler> opaque_target_shards_fork_handler;

}

#ifdef DEBUG
std::atomic<size_t> qore_program_private_base::opaque_target_count{0};

bool qore_program_private_base::isOpaqueTarget(const AbstractQoreNode* n) {
    // a target is counted when it is inserted and uncounted when it is erased, under its shard's lock and with
    // sequentially consistent operations, so a node still registered when it is freed is counted then
    if (!opaque_target_count.load()) {
        return false;
    }
    OpaqueTargetShard& shard = getOpaqueTargetShard(n);
    AutoLocker al(shard.lock);
    return shard.targets.find(const_cast<AbstractQoreNode*>(n)) != shard.targets.end();
}

void qore_debug_check_freed_node_not_opaque_target(const AbstractQoreNode* n) {
    // the registry is never destroyed (qore#8458), so the check also runs at exit
    if (qore_program_private_base::isOpaqueTarget(n)) {
        qore_stderr_printf("OPAQUE TARGET FREED WHILE REGISTERED: node %p (type %d): an opaque value's reference was "
            "released without its registration\n", n, n->getType());
        assert(false);
    }
}
#endif

QoreProgram* qore_program_private_base::getOpaqueTargetProgram(const AbstractQoreNode* n) {
    assert(n);
    OpaqueTargetShard& shard = getOpaqueTargetShard(n);
    AutoLocker al(shard.lock);
    auto i = shard.targets.find(const_cast<AbstractQoreNode*>(n));
    return i == shard.targets.end() ? nullptr : i->second.pgm;
}

void qore_program_private_base::setOpaqueTargetProgram(AbstractQoreNode* n, QoreProgram* pgm) {
    assert(n);
    assert(pgm);
    OpaqueTargetShard& shard = getOpaqueTargetShard(n);
    AutoLocker al(shard.lock);
    auto i = shard.targets.find(n);
    if (i == shard.targets.end()) {
        shard.targets.insert(opaque_target_map_t::value_type(n, OpaqueTargetInfo{pgm, 1}));
#ifdef DEBUG
        opaque_target_count.fetch_add(1);
#endif
        return;
    }
    assert(i->second.count == 1);
    i->second.pgm = pgm;
}

void qore_program_private_base::clearOpaqueTargets(ExceptionSink* xsink) {
    // take this Program's entries out of the registry under the lock, then do all the work outside
    // it: deleting an object runs its destructor, which is user code
    std::vector<AbstractQoreNode*> roots;
    for (OpaqueTargetShard& shard : opaque_shards) {
        // one shard lock at a time: each is a leaf lock
        AutoLocker al(shard.lock);
        for (auto i = shard.targets.begin(), e = shard.targets.end(); i != e;) {
            if (i->second.pgm == pgm) {
                roots.push_back(i->first);
                i = shard.targets.erase(i);
#ifdef DEBUG
                opaque_target_count.fetch_sub(1);
#endif
            } else {
                ++i;
            }
        }
    }
    if (roots.empty()) {
        return;
    }

    // Collect every object owned by this Program that is reachable from a registered target through
    // containers.  Deleting such an object releases its members, which breaks the cycle running
    // through the opaque edge.  Only this Program's objects are collected, and containers are never
    // modified: a container reached here may be shared with the Program that created it, and
    // touching that Program's data would corrupt it.
    //
    // The walk is iterative rather than recursive: container nesting is unbounded and this runs
    // during teardown, where a stack overflow could not be recovered from.  There is deliberately
    // no qore_check_cancel() here either — teardown must run to completion, or the cycles it exists
    // to break would be leaked instead.
    //
    // The registry holds no reference of its own; a registered target is alive here because the
    // opaque values referring to it are still in place.
    SafeDerefHelper sdh(xsink);
    std::set<AbstractQoreNode*> seen;
    std::vector<AbstractQoreNode*> pending(roots.begin(), roots.end());
    std::vector<QoreObject*> targets;
    {
        // the values in the containers are borrowed: no other thread changes one through a weak reference meanwhile
        // (qore#9670); nothing is released during the walk, which runs no code
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        while (!pending.empty()) {
            AbstractQoreNode* n = pending.back();
            pending.pop_back();
            if (!n || !seen.insert(n).second) {
                continue;
            }
            switch (n->getType()) {
                case NT_OBJECT: {
                    QoreObject* o = static_cast<QoreObject*>(n);
                    if (o->getProgram() == pgm && o->isValid()) {
                        // keep the object alive until it has been deleted below; sdh releases the
                        // reference even if anything here throws
                        o->ref();
                        sdh.deref(QoreValue(o));
                        targets.push_back(o);
                    }
                    // members are not walked: deleting the object releases them
                    break;
                }
                case NT_HASH: {
                    ConstHashIterator hi(static_cast<const QoreHashNode*>(n));
                    while (hi.next()) {
                        QoreValue v = hi.get();
                        if (v.hasNode()) {
                            pending.push_back(v.getInternalNode());
                        }
                    }
                    break;
                }
                case NT_LIST: {
                    ConstListIterator li(static_cast<const QoreListNode*>(n));
                    while (li.next()) {
                        QoreValue v = li.getValue();
                        if (v.hasNode()) {
                            pending.push_back(v.getInternalNode());
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }
    }

    for (auto* o : targets) {
        o->doDelete(xsink);
    }
}

void qore_program_private::del(ExceptionSink* xsink) {
    printd(5, "qore_program_private::del() pgm: %p (base_object: %d)\n", pgm, base_object);

    // Idempotent guard: del() is called only from waitForTerminationAndClear(), which can run twice: once from
    // ModuleManager at shutdown to break cross-program Type strong refs (issue #4816), and again when the reference
    // count reaches 0.  RootNS is set to nullptr at the end of del() so this flag detects the second call and
    // short-circuits.
    if (!RootNS) {
        return;
    }
    // waitForTerminationAndClear() waited for the batch JIT compiles that read the Program's code, after it had set
    // ptid, which refuses new ones (qore#5874)
    assert(!compile_holds);

    // the private-data visitor (qore_program_check_values()) refuses the Program from now on; the visitors that are
    // reading its data are waited for before any of it is released: they wait for no lock that is held while Qore
    // code runs, and release nothing while they are counted (qore#6948)
    {
        AutoLocker al(tlock);
        values_closed = true;
        while (values_visitors) {
            values_cond.wait(&tlock);
        }
    }

    // drain the background JIT compiles that reference this Program before any of its data is deleted: the compile
    // thread holds raw pointers to the QoreIRFunction objects owned by this Program (and the LocalVars and AST they
    // reference), and the lowering reads its data, such as its constants and global variables (issue #8319).
    // waitForTerminationAndClear(), the caller, drained them before it deleted any data, and no more were accepted
    // since (bg_compile_closed), so this normally finds nothing to wait for; it keeps the order for any other caller.
    // Only this Program's compiles are drained - the queued and in-progress compiles of other Programs are left
    // running, so teardown is not serialized behind the entire global compile queue.
    QoreJIT::instance().waitForBgCompileQueue(pgm);

    // dereference all external data, once no child Program copies it
    {
        AutoLocker al(plock);
        waitForExternalDataCopiesIntern();
    }
    // each data is released, also when the release of another one raises an exception (issue #6786); a module's
    // callback is always given a sink
    if (!extmap.empty()) {
        ExceptionSink local_xsink;
        ExceptionSink* deref_xsink = xsink ? xsink : &local_xsink;
        for (auto& i : extmap) {
            qore_ext_data_deref(i.second, deref_xsink);
        }
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        extmap.clear();
    }

    // the Program object released the Program after it had stopped reporting its code (clearScanHolder()), unless the
    // data of the Program is deleted while the object still holds it (a Program cleared at the end of the process by
    // qore_cleanup(), see clearRemainingPrograms(), while its owner holds the object): the object reports only the
    // thread initialization code and the thread entry handlers, which are released below, so it stops reporting first;
    // its later release of the Program finds nothing to clear
    clearScanHolder();
    assert(!scan_holder);
    ResolvedCallReferenceNode* old_thr_init;
    // the options of the code that set it, released with it after the lock (qore#6208)
    QoreThreadRuntimeParseOptions old_thr_init_po;
    {
        // the object that survives can still set or get the code (Program::setThreadInit())
        AutoLocker al(tlock);
        old_thr_init = thr_init;
        thr_init = nullptr;
        std::swap(old_thr_init_po.po, thr_init_po.po);
        std::swap(old_thr_init_po.override, thr_init_po.override);
        std::swap(old_thr_init_po.caller_domain_restrictions, thr_init_po.caller_domain_restrictions);
        std::swap(old_thr_init_po.lent_to_domain_restrictions, thr_init_po.lent_to_domain_restrictions);
        std::swap(old_thr_init_po.program_creation, thr_init_po.program_creation);
    }
    if (old_thr_init) {
        old_thr_init->deref(xsink);
    }

    // a Program that never ran waitForTerminationAndClear() can still have handlers
    setThreadEntryHandler(nullptr, nullptr, xsink, true);

    // and lifecycle subscriptions
    thread_hub->close(xsink);

    base_object = false;

    // delete defines; taken out under the stripe lock, which the defines change under, and released after it
    {
        dmap_t old_dmap;
        {
            std::lock_guard<std::mutex> rl(threadContainerLock());
            std::swap(old_dmap, dmap);
        }
        for (auto& i : old_dmap) {
            i.second.discard(xsink);
        }
    }

    assert(RootNS);
    // the objects of the Program's own classes that its constants hold are deleted first, while its data is intact;
    // see waitForTerminationAndClear() (#6791)
    if (!ns_const) {
        collectOwnedConstantObjects();
        deleteOwnedConstantObjects(xsink);
        // and the objects that only the constants hold (see waitForTerminationAndClear(); qore#8590)
        while (deleteConstantOnlyObjects(xsink)) {
        }
    }

    // have to delete global variables first because of destructors.
    clearNamespaceData(xsink);

    // clear constants if not already cleared, after the variables, whose destructors can read them (qore#8590)
    if (!ns_const) {
        // the entries are deleted after the values are released (see ConstantReleaseList)
        ConstantReleaseList l(xsink, &const_release_list);
        qore_root_ns_private::clearConstants(*RootNS, l);
        ns_const = true;
        //printd(5, "qore_program_private::del() this: %p cleared constants\n", this);
    }

    {
        // the declarations of the namespace that survive it (referenced by values or by other Programs) keep the
        // declarations whose types they name, and the others are destroyed together (issue #5790)
        QoreTypeOwnerBatch type_owner_batch(*qore_root_ns_private::get(*RootNS));

        // delete the namespace and all data
        qore_root_ns_private::get(*RootNS)->deleteData(xsink);

        // no more code of this Program runs: free the thread-local data of the family for the last time if this
        // Program is its root, including the data that the destructors run above have saved; the members of the
        // family that are still alive become roots of families of their own
        freeFamilyThreadData(true, xsink);

        RootQoreNamespace* rns;
        {
            // serialize clearing RootNS against QoreProgramRegistryForkHandler::prepare() (lck_programMap.wrlock())
            // so fixupAfterFork() in a child never dereferences a RootQoreNamespace being destroyed in the parent
            QoreAutoRWReadLocker al(&lck_programMap);
            rns = RootNS;
            RootNS = nullptr;
        }
        delete rns;
    }
    // no namespace refers to the Program any more: their dependency reference is released (see the constructor;
    // qore#8902).  The caller holds another one, so this does not destroy the Program: a reference to it, which keeps
    // its own dependency reference, or that dependency reference itself while clear() runs
    assert(dc.reference_count() > 1);
    depDeref();

    // delete all root code
    // method call can be repeated
    sb.del();
    // and the code compiled from it, which refers to the closures that it creates (qore#5822)
    sb.delCompiledCode();

    // clear expressions; they are deleted with the lock released, as their deletion can run code (qore#6493)
    {
        q_exp_set_t exps;
        {
            std::lock_guard<std::mutex> el(exp_set_lock);
            std::lock_guard<std::mutex> rl(threadContainerLock());
            exps.swap(exp_set);
        }
        for (auto& i : exps) {
            delete i;
        }
    }

    // no code of this Program runs any more and its background compiles are drained: the native code that only it
    // owns is removed from the JIT (qore#5772)
    QoreJIT::instance().releaseCodeOwner(pgm);

    // the pending classes scoped to the Program, whose types its declarations and code named: a declaration that
    // survived the namespace references the placeholder classes that it names (qore#7703)
    qore_program_release_pending_classes(this);

    //printd(5, "QoreProgram::~QoreProgram() this: %p deleting root ns %p\n", this, RootNS);

    for (name_section_sline_statement_map_t::const_iterator it = statementByFileIndex.begin(); it != statementByFileIndex.end(); it++) {
        it->second->sectionMap.clear();
        it->second->statementMap.clear();
        delete it->second;
    }
    statementByFileIndex.clear();
    for (name_section_sline_statement_map_t::const_iterator it = statementByLabelIndex.begin(); it != statementByLabelIndex.end(); it++) {
        it->second->sectionMap.clear();
        it->second->statementMap.clear();
        delete it->second;
    }
    statementByLabelIndex.clear();

    // release the dependency reference on the root of the family last, as it can delete the root
    leaveThreadDataFamily();
}

template <bool Native>
const QoreClass* qore_program_private::runtimeFindClassImpl(const char* class_name, ExceptionSink* xsink) const {
    // acquire safe access to parse structures in the source program
    ProgramRuntimeParseAccessHelper rah(xsink, pgm);
    if (*xsink)
        return nullptr;

    // include the ns arg to ensure that namespace-justified classes are resolved properly
    const qore_ns_private* ns;
    if constexpr (Native) {
        return qore_root_ns_private::runtimeFindClass(*RootNS, class_name, ns);
    } else {
        return qore_root_ns_private::runtimeFindClassByPath(*RootNS, class_name, ns);
    }
}

const QoreClass* qore_program_private::runtimeFindClass(const char* class_name, ExceptionSink* xsink) const {
    return runtimeFindClassImpl<true>(class_name, xsink);
}

const QoreClass* qore_program_private::findClassCanonical(const char* path, ExceptionSink* xsink) const {
    return runtimeFindClassImpl<false>(path, xsink);
}

QoreHashNode* qore_program_private::getThreadVars(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(getTopLevelLocalVars(xsink, true), xsink);
    if (!rv) {
        return nullptr;
    }
    std::vector<std::pair<std::string, Var*>> vars;
    {
        ProgramRuntimeParseAccessHelper pah(xsink, pgm);
        if (*xsink) {
            return nullptr;
        }
        qore_root_ns_private::get(*RootNS)->getThreadVars(vars);
    }
    for (auto& i : vars) {
        ReferenceHolder<QoreHashNode> v(new QoreHashNode(autoTypeInfo), xsink);
        v->setKeyValue("type", new QoreStringNode("thread_local"), xsink);
        v->setKeyValue("value", i.second->eval(), xsink);
        qore_set_local_var_debug_type(**v, i.second->getTypeInfo(), xsink);
        if (*xsink) {
            return nullptr;
        }
        // a variable of the root namespace with the name of a top-level local variable is given with "::"
        std::string key = rv->existsKey(i.first.c_str()) ? "::" + i.first : i.first;
        rv->setKeyValue(key.c_str(), v.release(), xsink);
    }
    return rv.release();
}

int qore_program_private::setThreadVarValue(const char* name, QoreValue val, ExceptionSink* xsink) {
    ValueHolder holder(val, xsink);

    // a top-level local variable instantiated in the thread
    if (strncmp(name, "::", 2)) {
        ThreadLocalProgramData* tlpd = nullptr;
        {
            AutoLocker al(tlock);
            pgm_data_map_t::iterator i = pgm_data_map.find(get_thread_program_data());
            if (i != pgm_data_map.end()) {
                tlpd = i->second;
            }
        }
        const LVList* lvl = sb.getLVList();
        if (tlpd && lvl) {
            unsigned n = std::min(static_cast<unsigned>(lvl->size()), tlpd->inst_count);
            for (unsigned i = sb.getInheritedLocalVarCount(); i < n; ++i) {
                const LocalVar* lv = lvl->lv[i];
                if (strcmp(lv->getName(), name)) {
                    continue;
                }
                if (lv->closureUse()) {
                    ClosureVarValue* cvv = tlpd->cvstack.try_find(lv->getName());
                    if (!cvv) {
                        break;
                    }
                    return qore_store_with_bind_retry(xsink, false, holder.release(),
                        [cvv](LValueHelper& lvh) -> int {
                            return cvv->getLValue(lvh, false);
                        },
                        [](LValueHelper& lvh, QoreValue v) -> int {
                            return lvh.assign(v, "<API assignment>");
                        });
                }
                LocalVarValue* lvv = tlpd->lvstack.findMaybe(lv);
                if (!lvv) {
                    break;
                }
                // AOT-compiled code that keeps the variable in native code would not see the value: never set it
                // silently
                if (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_STORAGE) {
                    qore_raise_native_local_set_error(name, xsink);
                    return -1;
                }
                // converted to the declared type of the variable, or refused, as an assignment in the code
                return qore_store_with_bind_retry(xsink, false, holder.release(),
                    [lv, lvv](LValueHelper& lvh) -> int {
                        return lv->getLValueForValue(*lvv, lvh);
                    },
                    [](LValueHelper& lvh, QoreValue v) -> int {
                        return lvh.assign(v, "<API assignment>");
                    });
            }
        }
    } else {
        name += 2;
    }

    const qore_ns_private* vns = nullptr;
    Var* v;
    {
        ProgramRuntimeParseAccessHelper pah(xsink, pgm);
        if (*xsink) {
            return -1;
        }
        v = qore_root_ns_private::runtimeFindGlobalVar(*RootNS, name, vns);
    }

    // a global variable that is not thread_local is never set: it is shared by every thread
    if (!v || !v->isThreadLocal()) {
        xsink->raiseException("UNKNOWN-VARIABLE", "there is no top-level local variable or thread_local variable "
            "\"%s\"", name);
        return -1;
    }

    // the current thread's value; a store whose check records reference elements is made again after they have been
    // bound with no lvalue lock held (qore#7391)
    return qore_store_with_bind_retry(xsink, false, holder.release(),
        [v](LValueHelper& lvh) -> int {
            return v->getLValue(lvh, false);
        },
        [](LValueHelper& lvh, QoreValue val) -> int {
            return lvh.assign(val, "<API assignment>");
        });
}

int qore_program_private::setGlobalVarValue(const char* name, QoreValue val, ExceptionSink* xsink) {
   ValueHolder holder(val, xsink);

   const qore_ns_private* vns = 0;
   Var* v;
   {
      ProgramRuntimeParseAccessHelper pah(xsink, pgm);
      if (*xsink)
         return -1;
      v = qore_root_ns_private::runtimeFindGlobalVar(*RootNS, name, vns);
   }

   if (!v) {
      xsink->raiseException("UNKNOWN-VARIABLE", "there is no global variable \"%s\"", name);
      return -1;
   }

   // the process-information variables are external information, as for their reads (getGlobalVariableVal()):
   // code restricted from external information cannot set those of a Program that may read external information,
   // whose code reads them as the environment and arguments of the process (qore#8013)
   if (isProcessInfoVar(v) && withholdProcessInfo()) {
      xsink->raiseException("SANDBOX-ACCESS-ERROR", "code restricted from external information cannot set the "
         "process-information variable \"%s\" of a Program that may read external information", v->getName());
      return -1;
   }

   // a store whose check records reference elements is made again after they have been bound with no lvalue lock
   // held (qore#7391)
   return qore_store_with_bind_retry(xsink, false, holder.release(),
      [v](LValueHelper& lvh) -> int {
         return v->getLValue(lvh, false);
      },
      [](LValueHelper& lvh, QoreValue val) -> int {
         return lvh.assign(val, "<API assignment>");
      });
}

QoreHashNode* qore_program_private::getTopLevelLocalVars(ExceptionSink* xsink, bool mark_native) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    ThreadLocalProgramData* tlpd = nullptr;
    {
        AutoLocker al(tlock);
        pgm_data_map_t::iterator i = pgm_data_map.find(get_thread_program_data());
        if (i != pgm_data_map.end()) {
            tlpd = i->second;
        }
    }
    const LVList* lvl = sb.getLVList();
    if (!tlpd || !lvl) {
        return rv.release();
    }
    // only the variables that are instantiated in the thread have values; the inherited ones are not variables of the
    // code of this Program
    unsigned n = std::min(static_cast<unsigned>(lvl->size()), tlpd->inst_count);
    for (unsigned i = sb.getInheritedLocalVarCount(); i < n; ++i) {
        const LocalVar* lv = lvl->lv[i];
        ReferenceHolder<QoreHashNode> v(new QoreHashNode(autoTypeInfo), xsink);
        // a variable that a closure uses is found by its name, as the code finds it
        if (lv->closureUse()) {
            ClosureVarValue* cvv = tlpd->cvstack.try_find(lv->getName());
            if (!cvv) {
                continue;
            }
            v->setKeyValue("type", new QoreStringNode("closure"), xsink);
            v->setKeyValue("value", cvv->eval(xsink), xsink);
        } else {
            LocalVarValue* lvv = tlpd->lvstack.findMaybe(lv);
            if (!lvv) {
                continue;
            }
            // AOT-compiled code that keeps the variable in native code has the value; the frame's copy is not it
            if (mark_native && (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_STORAGE)) {
                qore_add_unavailable_local(**rv, *lv, xsink);
                if (*xsink) {
                    return nullptr;
                }
                continue;
            }
            v->setKeyValue("type", new QoreStringNode("local"), xsink);
            v->setKeyValue("value", lvv->eval(xsink), xsink);
        }
        if (*xsink) {
            return nullptr;
        }
        qore_set_local_var_debug_type(**v, lv->getTypeInfo(), xsink);
        rv->setKeyValue(lv->getName(), v.release(), xsink);
    }
    return rv.release();
}

LocalVar* qore_program_private::createLocalVar(const char* name, const QoreTypeInfo* typeInfo) {
    std::lock_guard<std::recursive_mutex> lock(runtime_metadata_lock);
    // emplace into the deque-backed arena; returns a stable pointer
    // that stays valid for the Program's lifetime.  Avoids the per-
    // LocalVar `new`+list-node allocation of the prior safe_dslist
    // implementation — hot path in AOT deserialization.
    // fork() waits for the change (see recordLock())
    std::lock_guard<std::mutex> rl(threadContainerLock());
    return createLocalVarLocked(name, typeInfo);
}

void qore_program_private::addStatementToIndexIntern(name_section_sline_statement_map_t* statementIndex, const char* key, AbstractStatement *statement, int offs, const char* section, int sectionOffs) {
    // index is being built when parsing
    if ((!statement && !section) || !key)
        return;
    section_sline_statement_map_t *sssm;
    name_section_sline_statement_map_t::const_iterator it = statementIndex->find(key);
    if (it == statementIndex->end()) {
        printd(5, "qore_program_private::addStatementToIndexIntern(%p,'%s',%d,'%s',%d) key not found, this: %p\n", statementIndex, key, offs, section ? section : (const char*)"(null)",sectionOffs, this);
        std::unique_ptr<section_sline_statement_map_t> new_sssm(new section_sline_statement_map_t());
        // the working directory is the one that a relative file name was given in
        QoreString abs_path(key);
        q_normalize_path(abs_path);
        new_sssm->abs_path = abs_path.c_str();
        statementIndex->insert(name_section_sline_statement_map_t::value_type(key, new_sssm.get()));
        sssm = new_sssm.release();
    } else {
        sssm = it->second;
    }
    if (statement && statement->loc) {
        printd(5, "qore_program_private::addStatementToIndexIntern(%p,'%s',%d) insert line %d (%d-%d), this: %p\n", statementIndex, key, offs, statement->loc->start_line+offs, statement->loc->start_line, statement->loc->end_line, this);
        const auto& loc = *statement->loc;
        int line = loc.start_line + offs;
        // Keep the first statement as the line default. Compare saved spans without dereferencing earlier statements.
        auto [first, inserted] = sssm->statementMap.try_emplace(line, IndexedStatement{
            statement, loc.end_line - loc.start_line, loc.start_column, loc.end_column});
        if (!inserted && loc.start_column >= 0 && !first->second.matches(loc)) {
            sssm->otherSpans.try_emplace(section_sline_statement_map_t::spanKey(line, loc), statement);
        }
    }
    if (section) {
        if (sssm->sectionMap.find(section) == sssm->sectionMap.end()) {
            printd(5, "qore_program_private::addStatementToIndexIntern(%p,'%s','%s',%d) insert section, this: %p\n", statementIndex, key, section, sectionOffs, this);
            sssm->sectionMap.insert(std::pair<const char*, int>(section, sectionOffs));
        }
    }
}

AbstractStatement* qore_program_private::findIndexedStatementForLocation(const QoreProgramLocation& loc) const {
    const char* key = loc.getSource() ? loc.getSource() : loc.getFile();
    auto it = statementByFileIndex.find(key);
    if (it == statementByFileIndex.end()) {
        return nullptr;
    }
    return it->second->findSpan(loc.start_line + loc.offset, loc);
}

StatementBlock* qore_program_private::getAOTClosureDebugBlock(const QoreProgramLocation* loc) {
    AutoLocker al(&plock);
    if (!loc) {
        // the block is kept for the life of the Program: its location is never rolled back with a failed parse
        // (issue #6354)
        loc = getRuntimeLocation(0, 0);
    }
    aot_closure_debug_block_map_t::iterator i = aot_closure_debug_blocks.find(loc);
    if (i != aot_closure_debug_blocks.end()) {
        return i->second;
    }
    std::unique_ptr<StatementBlock> b(new StatementBlock(this, loc));
    {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        i = aot_closure_debug_blocks.insert(aot_closure_debug_block_map_t::value_type(loc, b.get())).first;
    }
    StatementBlock* rv = b.release();
    registerStatement(pgm, rv, false);
    return rv;
}

void qore_program_private::addAOTDebugStatement(const QoreProgramLocation* loc) {
    std::unique_ptr<StatementBlock> b(new StatementBlock(this, loc));
    StatementBlock* stmt = b.get();
    {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        aot_debug_statements.push_back(std::move(b));
    }
    registerStatement(pgm, stmt, true);
}

void qore_program_private::registerStatement(QoreProgram *pgm, AbstractStatement *statement, bool addToIndex) {
    if (pgm && statement) {
        // plock must already be held
        ReverseStatementIdMap_t::iterator i = pgm->priv->reverseStatementIds.find(statement);
        if (i == pgm->priv->reverseStatementIds.end()) {
            // statements are registered at run time as well (getAOTClosureDebugBlock()): fork() waits for the change
            // (see recordLock())
            std::lock_guard<std::mutex> rl(pgm->priv->threadContainerLock());
            // a new block can start at a line of the cache of blocks
            pgm->priv->blockIndexCache.clear();
            pgm->priv->statementIds.push_back(statement);
            pgm->priv->reverseStatementIds.insert(std::pair<AbstractStatement*, unsigned long>(statement, pgm->priv->statementIds.size()));
        }
        if (addToIndex && statement->loc) {
            if (statement->loc->getSource()) {
                printd(5, "qore_program_private::registerStatement(file+source), this: %p, statement: %p\n", pgm->priv, statement);
                pgm->priv->addStatementToIndexIntern(&pgm->priv->statementByFileIndex, statement->loc->getSource(), statement, statement->loc->offset, statement->loc->getFile(), statement->loc->offset);
                pgm->priv->addStatementToIndexIntern(&pgm->priv->statementByLabelIndex, statement->loc->getFile(), statement, 0, statement->loc->getSource(), statement->loc->offset);
            } else {
                printd(5, "qore_program_private::registerStatement(file), this: %p, statement: %p\n", pgm->priv, statement);
                pgm->priv->addStatementToIndexIntern(&pgm->priv->statementByFileIndex, statement->loc->getFile(), statement, statement->loc->offset/*is zero*/, nullptr, -1);
            }
        }
    }
}

QoreHashNode* qore_program_private::getSourceIndicesIntern(name_section_sline_statement_map_t* statementIndex,
        ExceptionSink* xsink) const {
    const QoreTypeInfo* subType = qore_get_complex_hash_type(bigIntTypeInfo);

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(subType), xsink);
    for (auto& it : *statementIndex) {
        ReferenceHolder<QoreHashNode> h2(new QoreHashNode(bigIntTypeInfo), xsink);
        qore_hash_private* ph2 = qore_hash_private::get(**h2);
        for (auto& it2 : it.second->sectionMap) {
            ph2->setKeyValueIntern(it2.first, it2.second);
        }
        rv->setKeyValue(it.first, h2.release(), xsink);
        // no possibility for an exception
        assert(!*xsink);
    }
    return rv.release();
}

#ifdef DEBUG
namespace {
struct DbgDebugCallGapGate {
    std::mutex m;
    std::condition_variable cv;
    std::atomic<bool> armed{false};
    bool entered = false;
    bool released = false;
    int count_at_wait = -1;
    int enter_count = 0;
};
QoreNeverDestroyed<DbgDebugCallGapGate> dbg_debug_call_gap_gate;
} // anonymous namespace

void qore_dbg_debug_call_gap_arm() {
    auto& g = dbg_debug_call_gap_gate.value;
    std::lock_guard<std::mutex> lg(g.m);
    g.entered = false;
    g.released = false;
    g.count_at_wait = -1;
    g.enter_count = 0;
    g.armed.store(true, std::memory_order_release);
}

void qore_dbg_debug_call_gap_enter(const qore_debug_program_private*) {
    auto& g = dbg_debug_call_gap_gate.value;
    if (!g.armed.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> ul(g.m);
    if (!g.armed.load(std::memory_order_relaxed) || g.released || g.entered) {
        return;
    }
    g.entered = true;
    ++g.enter_count;
    g.cv.notify_all();
    g.cv.wait(ul, [&g] { return g.released || !g.armed.load(std::memory_order_relaxed); });
}

void qore_dbg_debug_call_gap_before_wait(const qore_debug_program_private*, int count) {
    auto& g = dbg_debug_call_gap_gate.value;
    if (!g.armed.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lg(g.m);
    if (!g.armed.load(std::memory_order_relaxed)) {
        return;
    }
    g.count_at_wait = count;
    g.released = true;
    g.cv.notify_all();
}

bool qore_dbg_debug_call_gap_wait_enter(int timeout_ms) {
    auto& g = dbg_debug_call_gap_gate.value;
    std::unique_lock<std::mutex> ul(g.m);
    return g.cv.wait_for(ul, std::chrono::milliseconds(timeout_ms),
        [&g] { return g.entered || !g.armed.load(std::memory_order_relaxed); }) && g.entered;
}

void qore_dbg_debug_call_gap_release() {
    auto& g = dbg_debug_call_gap_gate.value;
    std::lock_guard<std::mutex> lg(g.m);
    g.released = true;
    g.cv.notify_all();
}

void qore_dbg_debug_call_gap_disarm() {
    auto& g = dbg_debug_call_gap_gate.value;
    std::lock_guard<std::mutex> lg(g.m);
    g.armed.store(false, std::memory_order_release);
    g.released = true;
    g.cv.notify_all();
}

int qore_dbg_debug_call_gap_count_at_wait() {
    auto& g = dbg_debug_call_gap_gate.value;
    std::lock_guard<std::mutex> lg(g.m);
    return g.count_at_wait;
}

int qore_dbg_debug_call_gap_enter_count() {
    auto& g = dbg_debug_call_gap_gate.value;
    std::lock_guard<std::mutex> lg(g.m);
    return g.enter_count;
}

void qore_dbg_debug_call_gap_fixup_after_fork() {
    auto& g = dbg_debug_call_gap_gate.value;
    new (&g.m) std::mutex();
    new (&g.cv) std::condition_variable();
    g.entered = false;
    g.released = true;
    g.count_at_wait = -1;
    g.enter_count = 0;
    g.armed.store(false, std::memory_order_release);
}
#endif

void qore_program_private::detachFromDebugProgram(ExceptionSink* xsink) {
    // again if another debugger replaced this one meanwhile, which stays attached when this one is detached
    while (dpgm.load(std::memory_order_acquire)) {
        // If the Program is being destroyed while this thread is attached, send a sync detach event first
        // (without holding dpgm_ad across dbgDetach, which acquires its own count via getDebugProgram()).
        ThreadLocalProgramData* tlpd = get_thread_local_program_data();
        if (tlpd) {
            tlpd->dbgDetach(xsink);
        }
        // Hold the debugger's call count under pgm->tlock before releasing tlock so a concurrent
        // DebugProgram::destructor() -> waitForTerminationAndClear() cannot free dp before
        // dp->removeProgram(pgm) runs (qore#9831).
        AutoQoreCounterDec dpgm_ad;
        qore_debug_program_private* dp;
        {
            AutoLocker al(tlock);
            dp = dpgm.load(std::memory_order_relaxed);
            if (dp) {
                dp->incCallCount(dpgm_ad);
            }
        }
        if (dp) {
            dp->removeProgram(pgm);
        }
    }
}

void qore_program_private::giveAotWarning(ExceptionSink* xsink) {
    // once for the Program (qore#7676)
    if (aot_warning_given.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (!p) {
        // the debugger was detached meanwhile: the next one gets the warning
        aot_warning_given.store(false, std::memory_order_release);
        return;
    }
    std::string label;
    {
        std::lock_guard<std::mutex> l(aot_without_debugging_lock);
        label = aot_without_debugging_label;
    }
    QoreString desc;
    desc.sprintf("a debugger is attached while code compiled without debugging (qcc -g) is loaded (%s): calls in it "
        "may give no entry/exit events, and some of its functions cannot be stepped", label.c_str());
    ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), nullptr);
    info->setKeyValue("label", new QoreStringNode(label), nullptr);
    if (!p->onWarning(pgm, "AOT-CODE-WITHOUT-DEBUGGING", desc.c_str(), *info, xsink, dpgm_ad)) {
        // the debugger was already being deleted: the next debugger gets the warning
        aot_warning_given.store(false, std::memory_order_release);
    }
}

void qore_program_private::onAttach(DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
    // a warning for code registered while the debugger is attached (qore#7789); delivered before taking the
    // outer debugger call count so dropping the last DebugProgram reference inside onWarning() cannot deadlock
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    printd(5, "qore_program_private::onAttach() this: %p, dp: %p\n", this, p);
    if (p) {
        p->onAttach(pgm, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}
void qore_program_private::onDetach(DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    printd(5, "qore_program_private::onDetach() this: %p, dp: %p\n", this, p);
    if (p) {
        p->onDetach(pgm, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onStep(const StatementBlock *blockStatement, const AbstractStatement *statement, unsigned bkptId, int &flow, DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onStep(pgm, blockStatement, statement, bkptId, flow, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onFunctionEnter(const StatementBlock *statement, DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onFunctionEnter(pgm, statement, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onFunctionExit(const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onFunctionExit(pgm, statement, returnValue, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onException(const AbstractStatement *statement, DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onException(pgm, statement, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onDataBreakpoint(const AbstractStatement* statement, const QoreListNode* hits,
        DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onDataBreakpoint(pgm, statement, hits, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

void qore_program_private::onDataBreakpointExpired(const QoreListNode* ids, ExceptionSink* xsink) {
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onDataBreakpointExpired(pgm, ids, xsink, dpgm_ad);
    }
}

void qore_program_private::onDataBreakpointForeignChange(const AbstractStatement* statement, const QoreListNode* hits,
        ExceptionSink* xsink) {
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onDataBreakpointForeignChange(pgm, statement, hits, xsink, dpgm_ad);
    }
}

void qore_program_private::onExit(const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement *&rts, ExceptionSink* xsink) {
    deliverPendingDebuggerWarning();
    AutoQoreCounterDec ad(&debug_program_counter, false);
    AutoQoreCounterDec dpgm_ad;
    qore_debug_program_private* p = getDebugProgram(ad, dpgm_ad);
    if (p) {
        p->onExit(pgm, statement, returnValue, rs, rts, xsink, dpgm_ad);
    } else {
        rs = DBG_RS_DETACH;
    }
}

const AbstractQoreFunctionVariant* qore_program_private::runtimeFindCall(const char* name, const QoreListNode* params, ExceptionSink* xsink) {
    // acquire safe access to parse structures in the source program
    ProgramRuntimeParseAccessHelper rah(xsink, pgm);

    return qore_root_ns_private::get(*RootNS)->runtimeFindCall(name, params, xsink);
}

QoreListNode* qore_program_private::runtimeFindCallVariants(const char* name, ExceptionSink* xsink) {
    // acquire safe access to parse structures in the source program
    ProgramRuntimeParseAccessHelper rah(xsink, pgm);

    return qore_root_ns_private::get(*RootNS)->runtimeFindCallVariants(name, xsink);
}

int qore_program_private::initDeferredCode() {
    int err = 0;
    while (true) {
        // the objects are taken from the set one at a time: the initialization of one can free another, which then
        // removes itself from the set (removeDeferredCode()), or defer more code, which is initialized by the loop too
        DeferredCodeObject* o;
        {
            std::lock_guard<std::mutex> lg(dset_lock);
            if (dset.empty()) {
                break;
            }
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            dset_t::iterator i = dset.begin();
            o = *i;
            dset.erase(i);
        }
        if (o->parseInitDeferred() && !err) {
            err = -1;
        }
    }
    return err;
}

bool qore_program_private::addCaseValue(const QoreDeferredCaseValueNode* n) {
    std::lock_guard<std::mutex> lg(dset_lock);
    if (case_values_released) {
        return false;
    }
    // code of the evaluation or another thread can have computed the value too
    if (!n->value_key) {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        case_values.emplace(case_value_count + 1, n);
        n->value_key = ++case_value_count;
    }
    return true;
}

void qore_program_private::removeCaseValue(const QoreDeferredCaseValueNode* n) {
    std::lock_guard<std::mutex> lg(dset_lock);
    // fork() waits for the change (see recordLock())
    std::lock_guard<std::mutex> rl(threadContainerLock());
    case_values.erase(n->value_key);
    n->value_key = 0;
}

bool qore_program_private::hasCaseValues() {
    std::lock_guard<std::mutex> lg(dset_lock);
    return !case_values.empty();
}

void qore_program_private::collectCaseValues(std::vector<QoreValue>& l) {
    std::lock_guard<std::mutex> lg(dset_lock);
    for (auto& i : case_values) {
        // a node is recorded before its value is published
        if (i.second->hasValue()) {
            l.push_back(i.second->getValueOrExp());
        }
    }
}

void qore_program_private::releaseCaseValues(ExceptionSink* xsink) {
    while (true) {
        // one at a time and outside of the lock, as a destructor can run code that matches a case
        QoreValue v;
        {
            std::lock_guard<std::mutex> lg(dset_lock);
            case_value_map_t::iterator i = case_values.begin();
            if (i == case_values.end()) {
                case_values_released = true;
                break;
            }
            const QoreDeferredCaseValueNode* n = i->second;
            {
                // fork() waits for the change (see recordLock())
                std::lock_guard<std::mutex> rl(threadContainerLock());
                case_values.erase(i);
            }
            n->value_key = 0;
            v = n->takeValue();
        }
        v.discard(xsink);
    }
}

void qore_program_private::commitDeferredSwitches(uint64_t serial) {
    while (true) {
        // the statements are taken from the list one at a time, as in initDeferredCode(); those of a parse that code
        // run by the commit has begun have another serial
        SwitchStatement* s;
        {
            std::lock_guard<std::mutex> lg(dset_lock);
            deferred_switch_map_t::iterator i = deferred_switches.lower_bound({serial, 0});
            if (i == deferred_switches.end() || i->first.first != serial) {
                break;
            }
            // fork() waits for the change (see recordLock())
            std::lock_guard<std::mutex> rl(threadContainerLock());
            s = i->second;
            deferred_switches.erase(i);
        }
        s->commitCaseValues(pgm);
    }
}

/*
    When a debug handler is invoked then current stack frame/node is not visible in get_thread_call_stack()
    as a statement is injected (not real function call). The statment information are passed as handler parameters
    so the higher level library can assemble backtrace.
    To do it correctly v C++ code requires manipulating call stack (CallStackHelper+CodeContextHelperBase) to provide
    fake entry and also ProgramThreadCountContextHelper to provide new frame corresponding to new stack entry for
    get_local_vars(frameId) function.
    These manipulations are very tricky so let's leave stack unchanged and assemble stack in higher-level
    server side debug library.
*/
void ThreadLocalProgramData::dbgAttach(ExceptionSink* xsink) {
    // a thread that the debugger does not want is not offered to it again (#3293)
    if (runState == DBG_RS_DETACH && !dbg_dont_attach.load(std::memory_order_acquire)) {
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        functionCallLevel = 0;
        printd(5, "ThreadLocalProgramData::dbgAttach this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        // the frames running now make their exit events when they return (issue #6602)
        dbgRecordAttachFrames();
        // a destructor's entry into the Program can attach the thread: see RObject::DestructorCodeHelper
        RObject::DestructorCodeHelper dch;
        getProgram()->priv->onAttach(rs, rts, xsink);
        setRunState(rs, rts);
        printd(5, "ThreadLocalProgramData::dbgAttach this: %p, rs: %d, rts: %p, xsink:%d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    }
}

namespace {
//! A frame of the Program's code that was running when the debugger attached (issue #6602)
/** In an anonymous namespace, with the table of the records below: the std::vector of it has internal linkage, so
    libqore exports no instance of it (qore#8604).
*/
struct DbgAttachFrame {
    //! the frame's call stack location
    const QoreStackLocation* loc;
    //! the frame's block, if known (a location of native code: a native entry or a direct native call)
    const StatementBlock* block;
    //! true for a location of native code, which is tagged (qore_rt_native_frame_tagged()), else the location of a
    //! call (CodeEvaluationHelper)
    bool native_loc;
};

typedef std::vector<DbgAttachFrame> DbgAttachFrames;

//! The records of the frames that were running when the debugger attached, by the thread-local data of a Program
/** The vector of an entry is read and written only by the thread that runs with its data, and has a stable address
    until the entry is removed (the nodes of an unordered_map keep theirs when the table grows), so the mutex guards
    only the table.
*/
class DbgAttachFrameTable {
public:
    //! registers the fork handler of the mutex: a child of fork() made while another thread held it can use the table
    DbgAttachFrameTable() : fork_handler(m, QFLR_LEAF, "debug_attach_frames") {
    }

    //! returns the records of the data, with the entry made if it has none: for the thread that records the frames
    DbgAttachFrames& create(const ThreadLocalProgramData* tlpd) {
        std::lock_guard<std::mutex> g(m);
        return frames[tlpd];
    }

    //! returns the records of the data, whose entry must exist (create() made it, and remove() has not removed it)
    DbgAttachFrames& get(const ThreadLocalProgramData* tlpd) {
        std::lock_guard<std::mutex> g(m);
        auto i = frames.find(tlpd);
        assert(i != frames.end());
        return i->second;
    }

    //! removes the entry of the data
    void remove(const ThreadLocalProgramData* tlpd) noexcept {
        std::lock_guard<std::mutex> g(m);
        frames.erase(tlpd);
    }

private:
    std::mutex m;
    //! a leaf lock, taken only while the table changes, with no other registered lock held by its holders
    QoreForkStdMutex fork_handler;
    std::unordered_map<const ThreadLocalProgramData*, DbgAttachFrames> frames;
};

//! the table of the records; never destroyed, as the data of a Program can be deleted when the process exits (qore#8458)
QoreNeverDestroyed<DbgAttachFrameTable> dbg_attach_frame_table;

DbgAttachFrameTable& dbgAttachFrameTable() {
    return dbg_attach_frame_table.value;
}

//! a block of an AST frame of the thread that runs while a debugger is attached, and its statement that runs (qore#5566)
/** Kept with internal linkage so libqore does not export std::vector instances of a debug-only type (qore#8563, qore#8604).
*/
struct DbgBlockEntry {
    const StatementBlock* block;
    const AbstractStatement* current;
};

//! Per-thread AST block chain held by ThreadLocalProgramData::dbg_block_chain (qore#5566, qore#8563)
/** Written only by the thread that owns its ThreadLocalProgramData; another thread reads it only while the owner is
    stopped at a step event in DebugProgram::onStep() (ThreadLocalProgramData::dbgSetJump(), under dbg_jump_lock).  The
    owner is not idle then: the debugger's callback can run code of the debugged Program on it (for example with
    Program::callFunction()), whose blocks push, pop and update entries; while the owner is stopped
    (ThreadLocalProgramData::dbg_stop_block is set), it therefore pushes and pops entries under dbg_jump_lock too, and
    without a lock otherwise (qore#9061).  The entries that the code pushes are above the entry of the stop, so its
    updates of their statements do not touch the entries that dbgSetJump() reads.  Kept in the anonymous namespace so std::vector<DbgBlockEntry> instances have
    internal linkage and are not exported from libqore.
*/
struct DbgBlockChain {
    std::vector<DbgBlockEntry> v;
};

inline DbgBlockChain* dbgBlockChain(void* p) {
    return static_cast<DbgBlockChain*>(p);
}

//! returns true if a recorded frame is the location \a loc
bool dbgIsAttachFrame(const DbgAttachFrame& frame, const QoreStackLocation* loc) {
    if (frame.loc != loc) {
        return false;
    }
    // a frame pushed later at the same address is not the recorded one: a location of native code is not tagged,
    // and the call of a function made since the debugger attached does not run as native code
    return frame.native_loc ? qore_rt_native_frame_tagged(loc)
        : dynamic_cast<const CodeEvaluationHelper*>(loc) != nullptr;
}
} // anonymous namespace

void ThreadLocalProgramData::dbgRecordAttachFrames() {
    dbgDropAttachFrames(0);
    QoreProgram* pgm = getProgram();
    DbgAttachFrames recorded;
    // a frame runs in the Program that was current when the frame above it was pushed, and the top frame in the
    // thread's current Program
    QoreProgram* frame_pgm = ::getProgram();
    for (const QoreStackLocation* loc = get_runtime_stack_location(); loc; loc = loc->getNext()) {
        if (frame_pgm == pgm && loc->getCallType() == CT_USER) {
            // a location of native code is tagged, so that a frame pushed later at its address is not taken for it
            if (const StatementBlock* block = qore_rt_native_frame_block(loc, true)) {
                recorded.push_back({loc, block, true});
            } else if (dynamic_cast<const CodeEvaluationHelper*>(loc)) {
                // the call of a function, which runs as native code, in the IR interpreter or in the AST
                // interpreter; the latter two make their own exit events
                recorded.push_back({loc, nullptr, false});
            }
        }
        frame_pgm = loc->getProgram();
    }
    if (!recorded.empty()) {
        std::reverse(recorded.begin(), recorded.end());
        // the entry is made before the thread's count changes, so that nothing is left to undo if it cannot be made
        DbgAttachFrames& frames = dbgAttachFrameTable().create(this);
        dbg_attach_frames_registered = true;
        frames = std::move(recorded);
        dbg_attach_frame_count = frames.size();
        // the thread's count of the records of all Programs, which the native returns of any Program keep requested
        dbg_frame_count = qore_jit_debug_frame_count();
        dbg_frame_count->fetch_add(static_cast<int>(dbg_attach_frame_count), std::memory_order_relaxed);
        qore_jit_request_debug_frame_return();
    }
}

void ThreadLocalProgramData::dbgDropAttachFrames(size_t keep) {
    if (dbg_attach_frame_count > keep) {
        assert(dbg_frame_count);
        assert(dbg_attach_frames_registered);
        dbg_frame_count->fetch_sub(static_cast<int>(dbg_attach_frame_count - keep), std::memory_order_relaxed);
        dbgAttachFrameTable().get(this).resize(keep);
        dbg_attach_frame_count = keep;
    }
}

void ThreadLocalProgramData::dbgReleaseAttachFrames() {
    dbgDropAttachFrames(0);
    if (dbg_attach_frames_registered) {
        dbgAttachFrameTable().remove(this);
        dbg_attach_frames_registered = false;
    }
}

ThreadLocalProgramData::DbgAttachFlushResult ThreadLocalProgramData::dbgFlushReturnedFrames(ExceptionSink* xsink,
        const QoreStackLocation* match) {
    // the innermost recorded frame still on the call stack; the recorded frames inside it have returned
    size_t live = 0;
    DbgAttachFlushResult result;
    if (!dbg_attach_frame_count) {
        return result;
    }
    // the records stay at their address while this function runs: the entry is removed only with the data
    DbgAttachFrames& frames = dbgAttachFrameTable().get(this);
    for (const QoreStackLocation* loc = get_runtime_stack_location(); loc && !live; loc = loc->getNext()) {
        for (size_t i = frames.size(); i; --i) {
            if (dbgIsAttachFrame(frames[i - 1], loc)) {
                live = i;
                break;
            }
        }
    }
    // a frame that left the call stack without its exit event ended with an exception: it makes its exit event with
    // no value now, innermost first, as the AST and IR interpreters make it when the exception leaves the frame; a
    // call whose block is not known (a function called through the call path that ran as native code) makes none
    while (frames.size() > live) {
        const StatementBlock* block = frames.back().block;
        // drop the top frame directly from the vector already looked up above (one table visit per flush)
        assert(dbg_frame_count);
        assert(dbg_attach_frames_registered);
        assert(dbg_attach_frame_count == frames.size());
        dbg_frame_count->fetch_sub(1, std::memory_order_relaxed);
        frames.pop_back();
        --dbg_attach_frame_count;
        if (block) {
            QoreValue rv;
            dbgFunctionExitIntern(block, rv, xsink);
        }
    }
    result.live = live;
    // a frame that is left is compared with the location while the records are at hand: an exit event of the loop
    // above can detach the debugger, which drops the records
    if (match && live && frames.size() == live) {
        const DbgAttachFrame& top = frames.back();
        result.top_matches = dbgIsAttachFrame(top, match);
        result.top_block = top.block;
    }
    return result;
}

void ThreadLocalProgramData::dbgNativeFrameReturn(const QoreStackLocation* top, const StatementBlock* block,
        const QoreValue& val, ExceptionSink* xsink) {
    if (!dbg_attach_frame_count) {
        return;
    }
    // a debugger that detached, or is detaching, gets no more events: the records are dropped, so that the native
    // returns of the thread stop checking for them
    if (runState == DBG_RS_DETACH || attachFlag.load(std::memory_order_acquire) < 0) {
        dbgDropAttachFrames(0);
        return;
    }
    // one visit of the table: the flush compares the innermost frame that is left with \a top
    DbgAttachFlushResult flushed = dbgFlushReturnedFrames(xsink, top);
    if (flushed.top_matches) {
        if (!block) {
            block = flushed.top_block;
        }
        dbgDropAttachFrames(flushed.live - 1);
        if (block) {
            // the debugger gets a copy: the frame's result cannot be changed
            QoreValue rv = val.refSelf();
            dbgFunctionExitIntern(block, rv, xsink);
            rv.discard(xsink);
        }
    }
}

void ThreadLocalProgramData::dbgDetach(ExceptionSink* xsink) {
    if (runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        dbgDropAttachFrames(0);
        printd(5, "ThreadLocalProgramData::dbgDetach this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        DebugRunStateEnum rs = DBG_RS_DETACH;
        const AbstractStatement* rts = runToStatement;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        // the end of a destructor's entry can detach it: see RObject::DestructorCodeHelper
        RObject::DestructorCodeHelper dch;
        getProgram()->priv->onDetach(rs, rts, xsink);
        setRunState(rs, rts);
        printd(5, "ThreadLocalProgramData::dbgDetach this: %p, rs: %d, rts: %p, xsink:%d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    }
}

void ThreadLocalProgramData::dbgClearTermination(ExceptionSink& xsink) {
    if (!xsink.isException()) {
        return;
    }
    QoreProgram* pgm = getProgram();
    if (!pgm || !pgm->priv->debugger_terminating) {
        return;
    }
    // the error code can be an inline short string, which has no node (issue #7038)
    if (QoreStringDataHelper(xsink.getExceptionErr()) == "THREAD-CANCELLED") {
        printd(5, "ThreadLocalProgramData::dbgClearTermination() this: %p, tid: %d\n", this, q_gettid());
        xsink.clear();
    }
}

int ThreadLocalProgramData::dbgStep(const StatementBlock* blockStatement, const AbstractStatement* statement, ExceptionSink* xsink) {
    checkAttach(xsink);
    checkBreakFlag();
    if (runState == DBG_RS_STOPPED || runState == DBG_RS_DETACH) {
        return 0;
    }
    // the exit events of the frames that were running when the debugger attached and ended with an exception since
    // (#6602)
    dbgCheckAttachFrames(xsink);
    if (*xsink) {
        return 0;
    }
    // the data breakpoints: a change made by the previous statement stops the thread before this one (qore#5565)
    if (pgm->priv->data_watches.active()) {
        dbgDataBreakpoints(statement ? statement : blockStatement, xsink);
        if (*xsink || runState == DBG_RS_DETACH) {
            return 0;
        }
    }
    int rc = 0;
    unsigned bkptId = 0;
    bool cond = runState == DBG_RS_STEP || (runState == DBG_RS_STEP_OVER && functionCallLevel == 0);
    if (!cond) {
        const AbstractStatement* st = statement ? statement : blockStatement;
        cond = isRunToStatement(st);
        if (!cond && st->getBreakpointFlag()) {   // fast breakpoint check
            printd(5, "ThreadLocalProgramData::dbgStep() this: %p, rs: %d, tid: %d, breakpoint phase-1\n", this, runState, q_gettid());
            bkptId = getProgram()->priv->onCheckBreakpoint(st, xsink);  // more precise check requiring lock
            cond = bkptId > 0;
        }
    }
    if (cond) {
        printd(5, "ThreadLocalProgramData::dbgStep() this: %p, bkptId: %d, rs: %d, rts: %p, tid: %d\n", this, bkptId, runState, runToStatement, q_gettid());
        functionCallLevel = 0;
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        // the stop that a jump requested while the debugger handles it is checked against (qore#5566): a stop of the
        // AST interpreter is in the innermost block of dbg_block_chain
        {
            const std::vector<DbgBlockEntry>* blocks = dbg_block_chain ? &dbgBlockChain(dbg_block_chain)->v : nullptr;
            std::lock_guard<std::mutex> lg(dbg_jump_lock);
            dbg_stop_block = blockStatement;
            dbg_stop_ast = dbg_ast_step && blocks && !blocks->empty() && blocks->back().block == blockStatement
                && blocks->back().current == statement;
            dbg_stop_depth = dbg_stop_ast ? blocks->size() - 1 : 0;
            dbg_jump_new = false;
        }
        getProgram()->priv->onStep(blockStatement, statement, bkptId, rc, rs, rts, xsink);
        bool jump;
        {
            std::lock_guard<std::mutex> lg(dbg_jump_lock);
            dbg_stop_block = nullptr;
            jump = dbg_jump_new;
            dbg_jump_new = false;
        }
        setRunState(rs, rts);
        dbgDataBreakpointsResync(xsink);
        // a requested jump leaves the blocks up to the one that has the target as a return request does; the block
        // that has it continues there (StatementBlock::dbgTakeJump())
        if (jump) {
            rc = *xsink ? 0 : RC_RETURN;
            if (!rc) {
                std::lock_guard<std::mutex> lg(dbg_jump_lock);
                dbg_jump_target = nullptr;
            }
        }
        printd(5, "ThreadLocalProgramData::dbgStep() this: %p, rs: %d, rts: %p, rc: %d, xsink:%d\n", this, runState, runToStatement, rc, xsink && xsink->isEvent());
    }
    return rc;
}

//! Returns the position of \a st in the statements of \a block, or -1
static int qore_dbg_statement_pos(const StatementBlock* block, const AbstractStatement* st) {
    if (!st) {
        return -1;
    }
    int pos = 0;
    for (const AbstractStatement* i : block->getStatements()) {
        if (i == st) {
            return pos;
        }
        ++pos;
    }
    return -1;
}

//! Returns true if the expression declares a variable: a declaration, a list of them, or the left side of an
//! assignment that declares (int x = 1, (int a, int b) = l)
static bool qore_dbg_expression_declares(QoreValue v) {
    switch (v.getType()) {
        case NT_VARREF:
            return v.get<const VarRefNode>()->declaresVariable();
        case NT_PARSE_LIST: {
            const QoreParseListNode* l = v.get<const QoreParseListNode>();
            for (size_t i = 0; i < l->size(); ++i) {
                if (qore_dbg_expression_declares(l->get(i))) {
                    return true;
                }
            }
            return false;
        }
        default:
            break;
    }
    if (const QoreAssignmentOperatorNode* a = dynamic_cast<const QoreAssignmentOperatorNode*>(v.getInternalNode())) {
        return qore_dbg_expression_declares(a->getLeft());
    }
    return false;
}

//! Returns true if the statement declares a local variable of its block, which a forward jump over it would leave
//! unassigned (qore#5566)
static bool qore_dbg_statement_declares(const AbstractStatement* st) {
    if (st->isDeclaration()) {
        return true;
    }
    const ExpressionStatement* es = dynamic_cast<const ExpressionStatement*>(st);
    return es && qore_dbg_expression_declares(es->getExpression());
}

int ThreadLocalProgramData::dbgSetJump(const AbstractStatement* target, std::string& reason, bool check_only) {
    std::lock_guard<std::mutex> lg(dbg_jump_lock);
    if (!dbg_stop_block) {
        reason = "the thread is not stopped before a statement";
        return -1;
    }
    if (!dbg_stop_ast) {
        reason = "jumps are only supported in code that runs on the AST interpreter (code that started while the "
            "debugger was attached); this frame runs compiled code";
        return -1;
    }
    // a stop in an exit handler that a jump runs as it leaves its blocks: the jump is in progress
    if (dbg_jump_target) {
        reason = "a jump is in progress: the thread is leaving the blocks between its stop and its target";
        return -1;
    }
    assert(dbg_block_chain);
    const std::vector<DbgBlockEntry>& dbg_blocks = dbgBlockChain(dbg_block_chain)->v;
    assert(dbg_stop_depth < dbg_blocks.size());
    // the start of the stop's frame in dbg_block_chain, if any
    size_t frame = SIZE_MAX;
    for (size_t idx = dbg_stop_depth + 1; idx-- > 0;) {
        if (!dbg_blocks[idx].block) {
            frame = idx;
            break;
        }
    }
    // the blocks of the stop's frame, innermost first, up to the start of the frame
    for (size_t idx = dbg_stop_depth + 1; idx-- > 0;) {
        const DbgBlockEntry& entry = dbg_blocks[idx];
        if (!entry.block) {
            break;
        }
        int tpos = qore_dbg_statement_pos(entry.block, target);
        if (tpos >= 0) {
            // a forward jump does not run the declarations that it passes: their variables would be read unassigned
            int cpos = qore_dbg_statement_pos(entry.block, entry.current);
            if (tpos > cpos) {
                int pos = 0;
                for (const AbstractStatement* st : entry.block->getStatements()) {
                    if (pos >= tpos) {
                        break;
                    }
                    if (pos >= cpos && pos >= 0 && qore_dbg_statement_declares(st)) {
                        reason = "a forward jump over the declaration of a local variable is not supported";
                        return -1;
                    }
                    ++pos;
                }
            }
            if (!check_only) {
                dbg_jump_target = target;
                dbg_jump_new = true;
                dbg_jump_frame = frame;
            }
            return 0;
        }
        // the block is left: not from an exit handler, whose block would continue after the jump
        if (idx > 0 && dbg_blocks[idx - 1].block) {
            for (const auto& h : dbg_blocks[idx - 1].block->getOnBlockExitList()) {
                if (h.second == entry.block) {
                    reason = "a jump out of an on_exit, on_success or on_error handler is not supported";
                    return -1;
                }
            }
        }
    }
    reason = "the statement is not in a block that the thread runs in its current function (a jump into a block "
        "that has not started, or to another function, is not supported)";
    return -1;
}

namespace {
//! adds the entry of \a block to \a chain (created if necessary) and gives its index in \a idx; false if out of memory
[[gnu::always_inline]] inline bool dbg_push_block(void*& chain, const StatementBlock* block, size_t& idx) {
    try {
        if (!chain) {
            chain = new DbgBlockChain();
        }
        std::vector<DbgBlockEntry>& blocks = dbgBlockChain(chain)->v;
        blocks.push_back({block, nullptr});
        idx = blocks.size() - 1;
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}
}

// while the thread is stopped at a step event (dbg_stop_block, which only this thread sets), the code that the
// debugger's callback runs on it pushes and pops the entries of the chain under dbg_jump_lock, as dbgSetJump() reads
// the chain in another thread (qore#9061); a step event of that code does not stop the thread again (dbgStep()
// returns while it is stopped).  The locked variants are out of line, so that the changes made outside a stop stay as
// they were
bool ThreadLocalProgramData::dbgPushBlock(const StatementBlock* block, size_t& idx) {
    if (dbg_stop_block) [[unlikely]] {
        return dbgPushBlockStopped(block, idx);
    }
    return dbg_push_block(dbg_block_chain, block, idx);
}

bool ThreadLocalProgramData::dbgPushBlockStopped(const StatementBlock* block, size_t& idx) {
    std::lock_guard<std::mutex> lg(dbg_jump_lock);
    return dbg_push_block(dbg_block_chain, block, idx);
}

void ThreadLocalProgramData::dbgPopBlock(const StatementBlock* block, size_t idx) {
    if (dbg_stop_block) [[unlikely]] {
        dbgPopBlockStopped(idx);
        return;
    }
    assert(dbg_block_chain);
    std::vector<DbgBlockEntry>& blocks = dbgBlockChain(dbg_block_chain)->v;
    if (blocks.size() > idx) {
        blocks.resize(idx);
    }
    // a jump that its frame did not reach (an exception left the frame first) ends with the frame
    if (dbg_jump_target && ((!block && dbg_jump_frame == idx) || blocks.empty())) {
        std::lock_guard<std::mutex> lg(dbg_jump_lock);
        dbg_jump_target = nullptr;
        dbg_jump_frame = SIZE_MAX;
    }
}

void ThreadLocalProgramData::dbgPopBlockStopped(size_t idx) {
    std::lock_guard<std::mutex> lg(dbg_jump_lock);
    assert(dbg_block_chain);
    std::vector<DbgBlockEntry>& blocks = dbgBlockChain(dbg_block_chain)->v;
    // the code that the callback runs pops only the entries that it pushed, above the entry of the stop: the jump
    // that the debugger requests for the frame of the stop stays
    assert(idx > dbg_stop_depth || !dbg_stop_ast);
    if (blocks.size() > idx) {
        blocks.resize(idx);
    }
}

// needs no lock while the thread is stopped: the code that the callback runs then sets the statements of only the
// entries that it pushed, above the entry of the stop, and dbgSetJump() reads only the entries up to the stop
void ThreadLocalProgramData::dbgSetCurrentStatement(size_t idx, const AbstractStatement* st) {
    assert(!dbg_stop_block || !dbg_stop_ast || idx > dbg_stop_depth);
    assert(dbg_block_chain);
    std::vector<DbgBlockEntry>& blocks = dbgBlockChain(dbg_block_chain)->v;
    if (idx < blocks.size()) {
        blocks[idx].current = st;
    }
}

void ThreadLocalProgramData::dbgReleaseBlocks() {
    assert(dbg_block_chain);
    delete dbgBlockChain(dbg_block_chain);
    dbg_block_chain = nullptr;
}

const AbstractStatement* ThreadLocalProgramData::dbgTakeJump(const StatementBlock* block) {
    std::lock_guard<std::mutex> lg(dbg_jump_lock);
    if (!dbg_jump_target || qore_dbg_statement_pos(block, dbg_jump_target) < 0) {
        return nullptr;
    }
    const AbstractStatement* target = dbg_jump_target;
    dbg_jump_target = nullptr;
    dbg_jump_frame = SIZE_MAX;
    return target;
}

int ThreadLocalProgramData::dbgSyntheticBlockStep(const StatementBlock* blockStatement, ExceptionSink* xsink) {
    checkAttach(xsink);
    checkBreakFlag();
    if (runState == DBG_RS_STOPPED || runState == DBG_RS_DETACH) {
        return 0;
    }
    // the exit events of the frames that were running when the debugger attached and ended with an exception since
    // (#6602)
    dbgCheckAttachFrames(xsink);
    if (*xsink) {
        return 0;
    }
    // the data breakpoints, as at the event of a statement: the step below ends with the resynchronization of the
    // snapshots, which would otherwise take a change made by the previous statement as the new snapshot without
    // reporting it (the entry of a loop body in native code, qore#5565)
    if (pgm->priv->data_watches.active()) {
        dbgDataBreakpoints(blockStatement, xsink);
        if (*xsink || runState == DBG_RS_DETACH) {
            return 0;
        }
    }

    int rc = 0;
    if (runState == DBG_RS_STEP || (runState == DBG_RS_STEP_OVER && functionCallLevel == 0)) {
        printd(5, "ThreadLocalProgramData::dbgSyntheticBlockStep() this: %p, rs: %d, tid: %d\n",
            this, runState, q_gettid());
        functionCallLevel = 0;
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        getProgram()->priv->onStep(blockStatement, nullptr, 0, rc, rs, rts, xsink);
        setRunState(rs, rts);
        dbgDataBreakpointsResync(xsink);
        printd(5, "ThreadLocalProgramData::dbgSyntheticBlockStep() this: %p, rs: %d, rts: %p, rc: %d, xsink:%d\n",
            this, runState, runToStatement, rc, xsink && xsink->isEvent());
    }
    return rc;
}

void ThreadLocalProgramData::dbgFunctionEnter(const StatementBlock* statement, ExceptionSink* xsink) {
    checkAttach(xsink);
    checkBreakFlag();
    if (runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        // the exit events of the frames that were running when the debugger attached and ended with an exception
        // since (#6602)
        dbgCheckAttachFrames(xsink);
        if (*xsink) {
            return;
        }
        // a change made before the call stops the thread at the entry of the function (qore#5565)
        if (pgm->priv->data_watches.active()) {
            dbgDataBreakpoints(statement, xsink);
            if (*xsink) {
                return;
            }
        }
    }
    if (runState == DBG_RS_STOPPED || runState == DBG_RS_DETACH) {
        // no code
    } else if (runState == DBG_RS_STEP || isRunToStatement(statement)) {
        printd(5, "ThreadLocalProgramData::dbgFunctionEnter() this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        functionCallLevel = 0;
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        getProgram()->priv->onFunctionEnter(statement, rs, rts, xsink);
        setRunState(rs, rts);
        dbgDataBreakpointsResync(xsink);
        printd(5, "ThreadLocalProgramData::dbgFunctionEnter() this: %p, rs: %d, rts: %p, xsink: %d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    } else if (runState == DBG_RS_STEP_OVER && functionCallLevel == 0) {
        functionCallLevel = 1;
        printd(5, "ThreadLocalProgramData::dbgFunctionEnter(), stepping over, this: %p, rs: %d, tid: %d\n", this, runState, q_gettid());
    } else if (functionCallLevel > 0) {
        functionCallLevel++;
    }
}

void ThreadLocalProgramData::dbgFunctionExit(const StatementBlock* statement, QoreValue& returnValue, ExceptionSink* xsink) {
    if (dbg_attach_frame_count && runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        // the exit events of the frames that were running when the debugger attached and ended with an exception
        // since, which are inside this one; a frame of the AST or IR interpreter that was running then makes its own
        // exit event now, also with an exception pending: its record is removed (#6602)
        DbgAttachFlushResult flushed = dbgFlushReturnedFrames(xsink, get_runtime_stack_location());
        if (flushed.top_matches) {
            dbgDropAttachFrames(flushed.live - 1);
        }
    }
    qore_program_private* pp = pgm->priv;
    // a change made by the last statement of the function stops the thread at its exit (qore#5565)
    if (pp->data_watches.active() && runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        dbgDataBreakpoints(statement, xsink);
    }
    // the watches of the local variables of the frame end with it, also those that are disabled: the frame boundary
    // of the function is still on the stack of local variables
    if (dbg_data_watches.load(std::memory_order_relaxed)) {
        std::vector<unsigned> expired;
        pp->data_watches.frameExit(this, lvstack.getFrameCount(), &expired);
        if (!expired.empty()) {
            dbgDataBreakpointsExpired(expired);
        }
    }
    dbgFunctionExitIntern(statement, returnValue, xsink);
}

void ThreadLocalProgramData::dbgFunctionExitIntern(const StatementBlock* statement, QoreValue& returnValue,
        ExceptionSink* xsink) {
    // the watches of the local variables of frames that have left the stack of local variables end: this is also the
    // exit event of a frame that was running when the debugger attached (native code), whose frame boundary has
    // been removed, or of a frame that ended with an exception (qore#5565)
    if (dbg_data_watches.load(std::memory_order_relaxed)) {
        std::vector<unsigned> expired;
        pgm->priv->data_watches.frameExit(this, lvstack.getFrameCount() + 1, &expired);
        if (!expired.empty()) {
            dbgDataBreakpointsExpired(expired);
        }
    }
    if (runState == DBG_RS_STOPPED || runState == DBG_RS_DETACH) {
        // no code
    } else if ((runState == DBG_RS_UNTIL_RETURN && functionCallLevel == 1) || runState == DBG_RS_STEP || (runState == DBG_RS_STEP_OVER && functionCallLevel == 0) || isRunToStatement(statement)) {
        printd(5, "ThreadLocalProgramData::dbgFunctionExit() this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        functionCallLevel = 0;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        getProgram()->priv->onFunctionExit(statement, returnValue, rs, rts, xsink);
        setRunState(rs, rts);
        dbgDataBreakpointsResync(xsink);
        printd(5, "ThreadLocalProgramData::dbgFunctionExit() this: %p, rs: %d, rts: %p, xsink: %d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    } else if (functionCallLevel > 0) {
        functionCallLevel--;
        printd(5, "ThreadLocalProgramData::dbgFunctionExit() exit, this: %p, rs: %d, level: %d, tid: %d\n", this, runState, functionCallLevel, q_gettid());
    } else {
        checkAttach(xsink);
        checkBreakFlag();
    }
}

void ThreadLocalProgramData::dbgException(const AbstractStatement* statement, ExceptionSink* xsink) {
    // A sink can request thread exit without holding an exception. Only real exceptions have an
    // exception object for the debugger callback; non-exception unwinds preserve the current run state.
    if (!xsink || !xsink->isException()) {
        return;
    }
    if (runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        printd(5, "ThreadLocalProgramData::dbgException() this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        checkAttach(xsink);
        // the exit events of the frames that were running when the debugger attached and ended with an exception
        // before this one was raised (#6602)
        if (dbg_attach_frame_count) {
            ExceptionSink frame_xsink;
            dbgFlushReturnedFrames(&frame_xsink);
            xsink->assimilate(frame_xsink);
        }
        // a change made before the exception stops the thread first (qore#5565)
        if (pgm->priv->data_watches.active() && runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
            dbgDataBreakpoints(statement, xsink);
            if (runState == DBG_RS_DETACH) {
                return;
            }
        }
        functionCallLevel = 0;
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        getProgram()->priv->onException(statement, rs, rts, xsink);
        setRunState(rs, rts);
        dbgDataBreakpointsResync(xsink);
        printd(5, "ThreadLocalProgramData::dbgException() this: %p, rs: %d, rts: %p, xsink: %d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    }
}

void ThreadLocalProgramData::dbgDataBreakpoints(const AbstractStatement* statement, ExceptionSink* xsink) {
    assert(runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH);
    qore_program_private* pp = pgm->priv;
    // an error of the comparison is raised to the code at the event, after an exception that it raises already
    ExceptionSink wsink;
    // the watches of local variables that the comparison found out of scope
    std::vector<unsigned> expired;
    // the changes made by writers that cannot be stopped, which are reported without stopping (decision 3)
    QoreListNode* foreign_hits = nullptr;
    ReferenceHolder<QoreListNode> hits(pp->data_watches.check(this, &wsink, true, &expired, &foreign_hits), &wsink);
    ReferenceHolder<QoreListNode> foreign(foreign_hits, &wsink);
    if (foreign) {
        // the debugged code does not stop here: the exceptions of the debugger's callback are not raised to it
        ExceptionSink fsink;
        pp->onDataBreakpointForeignChange(statement, *foreign, &fsink);
        fsink.clear();
        foreign = nullptr;
    }
    if (hits) {
        printd(5, "ThreadLocalProgramData::dbgDataBreakpoints() this: %p, rs: %d, hits: %d, tid: %d\n", this, runState,
            (int)hits->size(), q_gettid());
        functionCallLevel = 0;
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        // restores the run state if the callback ends with a C++ exception
        class RunStateGuard {
        public:
            RunStateGuard(ThreadLocalProgramData& tlpd, DebugRunStateEnum rs, const AbstractStatement* rts)
                    : tlpd(tlpd), rs(rs), rts(rts) {
            }
            ~RunStateGuard() {
                if (active) {
                    tlpd.runState = rs;
                    tlpd.runToStatement = rts;
                }
            }
            bool active = true;
        private:
            ThreadLocalProgramData& tlpd;
            DebugRunStateEnum rs;
            const AbstractStatement* rts;
        } rsg(*this, rs, rts);
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        pp->onDataBreakpoint(statement, *hits, rs, rts, xsink);
        rsg.active = false;
        setRunState(rs, rts);
        // the values that the debugger set while the thread was stopped
        hits = nullptr;
        dbgDataBreakpointsResync(&wsink);
        printd(5, "ThreadLocalProgramData::dbgDataBreakpoints() this: %p, rs: %d, rts: %p, xsink: %d\n", this,
            runState, runToStatement, xsink && xsink->isEvent());
    }
    hits = nullptr;
    // the watches that ended are reported after the stop, so that a change that ends a watch (a value with more
    // elements than it allows) is reported before its end
    if (!expired.empty()) {
        dbgDataBreakpointsExpired(expired);
    }
    if (wsink) {
        xsink->assimilate(wsink);
    }
}

void ThreadLocalProgramData::dbgDataBreakpointsResync(ExceptionSink* xsink) {
    qore_program_private* pp = pgm->priv;
    if (!pp->data_watches.active()) {
        return;
    }
    // the snapshots of the values that the debugger set while the thread was stopped, which do not stop the thread
    ExceptionSink wsink;
    std::vector<unsigned> expired;
    pp->data_watches.check(this, &wsink, false, &expired);
    if (!expired.empty()) {
        dbgDataBreakpointsExpired(expired);
    }
    if (wsink) {
        xsink->assimilate(wsink);
    }
}

void ThreadLocalProgramData::dbgDropDataWatches() {
    QoreDataWatchRegistry& dw = pgm->priv->data_watches;
    // the watches of thread_local variables can have a snapshot of the thread's values: an entry of a watch is added
    // by the thread only, after the watch was counted under the registry's lock
    if (dbg_data_watches.load(std::memory_order_relaxed) || dw.hasThreadLocalWatches()) {
        dw.dropThread(this);
    }
}

void ThreadLocalProgramData::dbgDataBreakpointsExpired(const std::vector<unsigned>& ids) {
    assert(!ids.empty());
    // the debugged code does not stop here: the exceptions of the debugger's callback are not raised to it
    ExceptionSink xsink;
    {
        ReferenceHolder<QoreListNode> l(new QoreListNode(bigIntTypeInfo), &xsink);
        for (unsigned id : ids) {
            l->push(static_cast<int64>(id), &xsink);
        }
        pgm->priv->onDataBreakpointExpired(*l, &xsink);
    }
    xsink.clear();
}

void qore_program_private::dbgRunExit(QoreValue& rv, ExceptionSink* xsink) {
    // called in the Program's context: the thread-local data is this Program's, if a debugger is attached
    ThreadLocalProgramData* tlpd = get_thread_local_program_data();
    if (tlpd) {
        tlpd->dbgExit(&sb, rv, xsink);
    }
}

void ThreadLocalProgramData::dbgExit(const StatementBlock* statement, QoreValue& returnValue, ExceptionSink* xsink) {
    if (runState != DBG_RS_STOPPED && runState != DBG_RS_DETACH) {
        // the exit events of the frames that were running when the debugger attached and ended with an exception
        // since; the others make no exit events after the exit (#6602)
        dbgCheckAttachFrames(xsink);
        dbgDropAttachFrames(0);
        printd(5, "ThreadLocalProgramData::dbgExit() this: %p, rs: %d, rts: %p, tid: %d\n", this, runState, runToStatement, q_gettid());
        DebugRunStateEnum rs = runState;
        const AbstractStatement* rts = runToStatement;
        functionCallLevel = 0;
        runState = DBG_RS_STOPPED;
        runToStatement = nullptr;
        getProgram()->priv->onExit(statement, returnValue, rs, rts, xsink);
        setRunState(rs, rts);
        printd(5, "ThreadLocalProgramData::dbgExit() this: %p, rs: %d, rts: %p, xsink: %d\n", this, runState, runToStatement, xsink && xsink->isEvent());
    }
}

QoreProgram::~QoreProgram() {
    printd(5, "QoreProgram::~QoreProgram() this: %p, pgmid: " QLLD "\n", this, (int64)priv->getProgramId());
    delete priv;
}

// the execution mode requested for the process, or -1 if none (see qore_set_default_exec_mode())
static std::atomic<int> qore_default_exec_mode{-1};

void qore_set_default_exec_mode(qore_exec_mode_t mode) {
    qore_default_exec_mode.store(static_cast<int>(mode), std::memory_order_release);
}

bool qore_get_default_exec_mode(qore_exec_mode_t& mode) {
    int m = qore_default_exec_mode.load(std::memory_order_acquire);
    if (m < 0) {
        return false;
    }
    mode = static_cast<qore_exec_mode_t>(m);
    return true;
}

// setup independent program object
QoreProgram::QoreProgram() : priv(new qore_program_private(this, PO_DEFAULT)) {
    printd(5, "QoreProgram::QoreProgram() this: %p, pgmid: " QLLD "\n", this, (int64)priv->getProgramId());
}

// setup independent program object
QoreProgram::QoreProgram(const QoreParseOptions& po) : priv(new qore_program_private(this, po)) {
}

QoreProgram::QoreProgram(int64 po) : QoreProgram(QoreParseOptions(po)) {
}

//! Creates the private data of a child Program with the given exec class settings
/** The name of the exec class is copied before the Program is constructed and registered, and is then moved into it,
    which cannot fail: a failure of the copy (std::bad_alloc) after the registration would leave the Program in the
    registry with nothing to free it (qore#8772)
*/
static qore_program_private* qore_new_child_program_private(QoreProgram* pgm, const QoreParseOptions& po,
        QoreProgram* p_pgm, const QoreParseOptions* parent_po, ExceptionSink* xsink, bool ec, const char* ecn) {
    std::string name;
    if (ecn) {
        name = ecn;
    }
    qore_program_private* priv = new qore_program_private(pgm, po, p_pgm, parent_po, xsink);
    priv->exec_class = ec;
    priv->exec_class_name.swap(name);
    return priv;
}

QoreProgram::QoreProgram(QoreProgram* pgm, const QoreParseOptions& po, bool ec, const char* ecn,
        const QoreParseOptions* parent_po, ExceptionSink* xsink)
        : priv(qore_new_child_program_private(this, po, pgm, parent_po, xsink, ec, ecn)) {
    printd(QPP_DBG_LVL, "QoreProgram::QoreProgram(), this: %p, pgm: %p, priv: %p, pgmid: " QLLD "\n", this, pgm, priv,
        (int64)priv->getProgramId());
}

#ifdef DEBUG
//! creates a child Program of \a parent with the given parse options, as Program::constructor() does for a Program
//! that is not independent (with the parent's public code), but without a Program object, whose destruction would
//! clear the Program; returns the Program with a reference for the caller, or nullptr if it could not be created
/** For the embedding tests of Programs released without being cleared (qore#8902), which look it up with dlsym();
    debug builds only.  The parent must be a Program that has not been deleted, and the caller must not run in a
    Program (as an embedding application's thread), as there are no creator restrictions to apply.
*/
extern "C" DLLEXPORT QoreProgram* qore_dbg_new_child_program(QoreProgram* parent, int64 parse_options) {
    assert(parent);
    assert(!getProgram());
    QoreParseOptions po(parse_options);
    ExceptionSink xsink;
    if (qore_program_private::checkSystemParseOptions(po, &xsink)) {
        xsink.clear();
        return nullptr;
    }
    QoreParseOptions parent_po = qore_program_private::readParseOptions(*parent);
    if (qore_program_private::checkNewProgramModernOptions(parent, parent_po, po, &xsink,
            "qore_dbg_new_child_program()")) {
        xsink.clear();
        return nullptr;
    }
    QoreProgram* pgm = new QoreProgram(parent, po, false, nullptr, &parent_po, &xsink);
    if (xsink) {
        qore_program_private::deleteFailedChild(pgm, &xsink);
        xsink.clear();
        return nullptr;
    }
    qore_program_private::get(*pgm)->deletable_decls.store(true, std::memory_order_release);
    return pgm;
}

//! returns true if the Program with the given ID has not been destroyed (it is in the registry of live Programs);
//! does not read the Program, so it can be called after qore_cleanup() (debug builds only)
extern "C" DLLEXPORT bool qore_dbg_is_live_program(qore_program_id_t id) {
    return qore_program_private::dbgIsLiveProgram(id);
}
#endif

QoreThreadLock* qore_program_ops::getParseLockImpl(QoreProgram* b) {
    return &b->priv->plock;
}

void QoreProgram::deref(ExceptionSink* xsink) {
    printd(QPP_DBG_LVL, "QoreProgram::deref() this: %p priv: %p %d->%d\n", this, priv, reference_count(), reference_count() - 1);
    if (priv->derefUnregister()) {
        // breakpoints refer to Programs with references only
        priv->deleteAllBreakpoints();
        priv->clear(xsink);
    }
}

void QoreProgram::deref() {
    printd(QPP_DBG_LVL, "QoreProgram::deref() this: %p priv: %p %d->%d\n", this, priv, reference_count(),
        reference_count() - 1);
    if (priv->derefUnregister()) {
        // the Program's own dependency reference is released, as clear() does, so that the Program is destroyed once
        // nothing refers to it (the user variants of its code, for example; qore#5822); its code is not deleted here,
        // so a Program that was never cleared stays allocated with its code and its namespaces, whose dependency
        // reference only the clearing of the Program releases (qore#8902; its owner is expected to make its final
        // owning release with waitForTerminationAndDeref(ExceptionSink*), or with deref(ExceptionSink*) when the
        // Program has stopped, instead of this method).  No code runs here, so no exception can be raised
        priv->depDeref();
    }
}

bool qore_program_private::derefUnregister() {
    // a reference that is not the last one is released without the registry lock
    int r = pgm->references.load(std::memory_order_relaxed);
    while (r > 1) {
        if (pgm->references.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return false;
        }
    }
    // the last reference: the count reaches zero with the registry lock held, where lookups take their references,
    // so the Program leaves the registry before any lookup can find it without references; another reference may
    // have been taken since the count was read, in which case this one is not the last one
    QoreAutoRWWriteLocker al(&lck_programMap);
    if (!pgm->ROdereference()) {
        return false;
    }
    programid_to_program_map_t::iterator i = programid_to_program_map.find(programId);
    assert(i != programid_to_program_map.end() && i->second == pgm);
    programid_to_program_map.erase(i);
    // the method lookups cached for code of this Program are no longer known to be stable (the classes that it is the
    // source Program of raise an error for a call once it is torn down; QoreCallTargetCheckCache, issue #5824)
    qore_bump_method_dispatch_epoch();
    return true;
}

ExceptionSink* qore_program_ops::getParseExceptionSinkImpl(QoreProgram* b) {
    if (b->priv->requires_exception)
        return nullptr;

    return b->priv->parseSink;
}

int QoreProgram::setWarningMask(int wm) {
    // the check and the change are atomic with a change of PO_LOCK_WARNINGS (issue #6078)
    std::lock_guard<std::recursive_mutex> lg(priv->pwo.parse_options.writeLock());
    if (!(priv->pwo.parse_options & PO_LOCK_WARNINGS)) {
        priv->pwo.setWarnMask(wm);
        return 0;
    }
    return -1;
}

// returns 0 for success, -1 for error
int QoreProgram::enableWarning(int code) {
    // the check and the change are atomic with a change of PO_LOCK_WARNINGS (issue #6078)
    std::lock_guard<std::recursive_mutex> lg(priv->pwo.parse_options.writeLock());
    if (!(priv->pwo.parse_options & PO_LOCK_WARNINGS)) {
        priv->pwo.orWarnMask(code);
        return 0;
    }
    return -1;
}

// returns 0 for success, -1 for error
int QoreProgram::disableWarning(int code) {
    // the check and the change are atomic with a change of PO_LOCK_WARNINGS (issue #6078)
    std::lock_guard<std::recursive_mutex> lg(priv->pwo.parse_options.writeLock());
    if (!(priv->pwo.parse_options & PO_LOCK_WARNINGS)) {
        priv->pwo.andWarnMask(~code);
        return 0;
    }
    return -1;
}

RootQoreNamespace* QoreProgram::getRootNS() const {
    return priv->RootNS;
}

QoreParseOptions QoreProgram::getParseOptions() const {
    return priv->pwo.parse_options;
}

int64 QoreProgram::getParseOptions64() const {
    return getParseOptions().getLo();
}

QoreListNode* QoreProgram::getUserFunctionList() {
    ExceptionSink xsink;
    ProgramRuntimeParseAccessHelper pah(&xsink, this);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    return qore_ns_private::getUserFunctionList(*priv->RootNS);
}

void QoreProgram::waitForTermination() {
    priv->waitForAllThreadsToTerminate();
}

void qore_program_private::decThreadCount(QoreProgram& pgm, int tid, ExceptionSink* xsink) {
    // an entry is left from the thread's fast entry into the Program first, if it has one, whichever kind of entry
    // ends: the thread is in the Program as long as it has either, and the number of its entries (the depth of its
    // record and its count in tidmap) is what each exit decrements, so the totals balance in any order; as a counted
    // exit is made only once the thread has no record of the Program left, the thread that leaves its last counted
    // entry, and completes a deletion that it deferred (decThreadCountIntern()), is no longer in the Program
    // (see fastEnter())
    if (pgm.priv->fastLeave(tid, xsink)) {
        return;
    }
    bool clear = false;
    unsigned derefs = pgm.priv->decThreadCount(tid, clear);
    if (derefs) {
        releaseDeferredDerefs(pgm, derefs, clear, xsink);
    }
}

void qore_program_private::fastExitSlow(int tid, ExceptionSink* xsink) {
    bool clear = false;
    unsigned derefs = decFastThreadCount(tid, clear);
    if (derefs) {
        releaseDeferredDerefs(*pgm, derefs, clear, xsink);
    }
}

void qore_program_private::unlockParsing(QoreProgram& pgm, ExceptionSink* xsink) {
    bool clear = false;
    unsigned derefs = pgm.priv->unlockParsing(clear);
    if (derefs) {
        releaseDeferredDerefs(pgm, derefs, clear, xsink);
    }
}

void qore_program_private::releaseDeferredDerefs(QoreProgram& pgm, unsigned derefs, bool clear,
        ExceptionSink* xsink) {
    assert(derefs);
    // the thread deleted the Program while running its code or holding its parse lock, and has left the code and
    // released the lock now: clear and dereference it as the deletion would have (see
    // QoreProgram::waitForTerminationAndDeref())
    ExceptionSink local_xsink;
    if (clear) {
        pgm.priv->waitForTerminationAndClear(&local_xsink);
    }
    while (derefs--) {
        pgm.deref(&local_xsink);
    }
    if (local_xsink) {
        if (xsink) {
            xsink->assimilate(local_xsink);
        } else {
            local_xsink.handleExceptions();
        }
    }
}

void QoreProgram::waitForTerminationAndDeref(ExceptionSink* xsink) {
    // a thread that runs the Program's code cannot wait for itself to leave it: the Program is kept until it has
    // left it, as it is kept while another thread runs its code (issue #5538)
    if (priv->deferDerefIfRunning()) {
        return;
    }
    if (xsink) {
        priv->waitForTerminationAndClear(xsink);
        deref(xsink);
        return;
    }

    ExceptionSink local_xsink;
    priv->waitForTerminationAndClear(&local_xsink);
    deref(&local_xsink);
    local_xsink.clear();
}

void QoreProgram::lockOptions() {
    // empties the process-information variables if a restriction of external information that the lock keeps
    // becomes the Program's own, after the locks; the old values are kept until the Program's data are released, as
    // there is no exception sink for them
    qore_program_private_base::ProcessInfoRestrictionGuard pirg(*priv);
    // atomic with the lock check of a change of the options (issue #6078); the write lock before po_mutex (see
    // qore_program_private_base::po_mutex); the restrictions that it has now are kept
    std::lock_guard<std::recursive_mutex> lg(priv->pwo.parse_options.writeLock());
    std::lock_guard<std::mutex> po_guard(priv->po_mutex);
    QORE_DBG_RECORD_CHANGE(QPRS_PARSE_OPTION_LOCK, priv);
    // the restrictions in effect for the caller: in a file with %push-parse-options, the file's own ones
    QoreParseOptions current = priv->pwo.parse_options.load();
    priv->locked_restrictions |= current & ~QoreParseOptions::POSITIVE_OPTIONS;
    // the Program's own compatibility options are locked as well: %modern does not reset them (issue #6382); those of
    // a file with %push-parse-options end with it
    priv->locked_compat |= priv->pwo.parse_options.loadShared()
        & qore_program_private_base::modernIncompatibleOptions();
    // a lock of all options, also in the Program of a module (qore#7860)
    priv->po_module_caller_lock = false;
    // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
    qore_note_program_debugger_lack();
    priv->po_locked = true;
    // the restrictions that a file with %push-parse-options locks are kept after it: they are the Program's own from
    // now on (issue #6207)
    const ParseOptionsOverlayFrame* frame = q_parse_overlay_find_delta(&priv->pwo.parse_options);
    if (frame && frame->kind == ParseOptionsOverlayFrame::PUSHED_FILE) {
        priv->keepLockedRestrictionsIntern();
    }
}

QoreParseOptions qore_program_private_base::getCreatorRestrictions(const QoreParseOptions& creator_po) {
    // the options of style and backward compatibility, %modern's included, are the created Program's own; the
    // options that decide what user code a child inherits from its parent are not restrictions of a Program that is
    // not a child (nor is the inheritance of the module data of a parent), and the system options are never
    // inherited this way; the options that keep system code from a Program are taken, as an independent Program
    // copies its namespace from the system namespace, not from its creator's
    const QoreParseOptions not_inherited = QoreParseOptions::POSITIVE_OPTIONS | lockedMayDisable()
        | modernImpliedOptions() | modernIncompatibleOptions()
        | QoreParseOptions(PO_USER_INHERITANCE_OPTIONS | PO_NO_INHERIT_PROGRAM_DATA | PO_SYSTEM_OPS);
    return creator_po & ~not_inherited;
}

bool qore_program_private_base::createsUnrestrictedPrograms(const QoreProgram* creator, bool sandboxed) {
    if (!creator || sandboxed) {
        return false;
    }
    // decided without po_mutex, so that the DEBUGGER decisions of lent calls and of the work that they hand on take
    // no lock (qore#8782): the options are read first (acquire), then the locks (acquire), which are set once and
    // never cleared after the Program is constructed (po_locked, po_debugger_locked); so a Program that is found
    // unlocked was unlocked when its options were read, and the answer was true at that time, as with the snapshot
    // that po_mutex gave (a change made at the same time is decided before or after it, either way)
    QoreParseOptions creator_po = creator->priv->pwo.parse_options.loadShared();
    if (creator->priv->po_debugger_locked.load(std::memory_order_acquire)) {
        return false;
    }
    bool creator_locked = creator->priv->po_locked.load(std::memory_order_acquire);
    return (creator_po & PO_NO_CHILD_PO_RESTRICTIONS)
        || (!getCreatorRestrictions(creator_po) && !creator_locked);
}

bool qore_program_holds_debugger_domain(const QoreProgram* pgm, bool sandboxed) {
    if (!pgm) {
        return false;
    }
    return (qore_program_private::getParseOptions(*pgm).getLo() & PO_ALLOW_DEBUGGER)
        || qore_program_private_base::createsUnrestrictedPrograms(pgm, sandboxed);
}

QoreParseOptions qore_program_private_base::restrictForCreator(const QoreProgram* creator,
        const QoreParseOptions& po, QoreParseOptions& restrictions, bool& restricted) {
    restricted = false;
    restrictions = QoreParseOptions();
    if (!creator) {
        return po;
    }
    // restricted code cannot create a Program that is free of its restrictions; code that a trusted (governed)
    // sandbox governs can, as trusted code (the Program still keeps its sandbox for its interrupts and limits, see the
    // constructor) (qore#7737)
    const bool sandboxed = qore_caller_is_restricted();
    // code without restrictions that is not locked has none that the Program could escape; such code creates an
    // independent Program with the options it gives, as before (QoreRepl, for example, creates one with
    // PO_ALLOW_REPARSE); a locked Program has no positive options that it cannot have, which the new Program does not
    // get either
    if (createsUnrestrictedPrograms(creator, sandboxed)) {
        return po;
    }
    QoreParseOptions creator_po;
    {
        // the options of the creator may be changed in another thread
        std::lock_guard<std::mutex> po_guard(creator->priv->po_mutex);
        creator_po = creator->priv->pwo.parse_options;
    }
    QoreParseOptions creator_restrictions = getCreatorRestrictions(creator_po);
    restricted = true;
    restrictions = creator_restrictions;
    // the restrictions of the creator are added, and the options that give more freedom that it does not have are
    // removed, as setParent() does for a child; the children of the Program of sandboxed code inherit them;
    // PO_ALLOW_REPARSE is kept, as it only allows code to be parsed in the new Program more than once (QoreRepl
    // creates its Program with it)
    QoreParseOptions allowed = creator_po | ~QoreParseOptions::POSITIVE_OPTIONS | QoreParseOptions(PO_ALLOW_REPARSE);
    if (sandboxed) {
        allowed &= ~QoreParseOptions(PO_NO_CHILD_PO_RESTRICTIONS);
    }
    return (po | restrictions) & allowed;
}

void qore_program_private_base::lockCreatorRestrictions(QoreProgram& pgm, const QoreParseOptions& restrictions) {
    std::lock_guard<std::mutex> po_guard(pgm.priv->po_mutex);
    // the options were given by restrictForCreator(), so the Program has the restrictions already
    assert((pgm.priv->pwo.parse_options & restrictions) == restrictions);
    pgm.priv->locked_restrictions |= restrictions;
    // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
    qore_note_program_debugger_lack();
    pgm.priv->po_locked = true;
}

void qore_program_private_base::lockModuleCallerRestrictions(QoreProgram& pgm, const QoreParseOptions& restrictions,
        bool was_locked) {
    std::lock_guard<std::mutex> po_guard(pgm.priv->po_mutex);
    // the module loader gave the Program the restrictions
    assert((pgm.priv->pwo.parse_options & restrictions) == restrictions);
    // a Program that was locked before the module was loaded into it keeps its lock of all options
    if (!was_locked) {
        pgm.priv->po_module_caller_lock = true;
    }
    if (restrictions) {
        pgm.priv->locked_restrictions |= restrictions;
        // a locked Program does not hold the DEBUGGER domain unless it allows the debugger (qore#8782)
        qore_note_program_debugger_lack();
        pgm.priv->po_locked = true;
    }
}

bool qore_program_private_base::optionsLocked(const QoreProgram& pgm) {
    return pgm.priv->po_locked;
}

// setExecClass() NOTE: string passed here will copied
void QoreProgram::setExecClass(const char* ecn) {
    priv->exec_class = true;
    if (ecn)
        priv->exec_class_name = ecn;
    else
        priv->exec_class_name.clear();
}

QoreNamespace* QoreProgram::getQoreNS() const {
    return priv->QoreNS;
}

void QoreProgram::depRef() {
    priv->depRef();
}

void QoreProgram::depDeref() {
    priv->depDeref();
}

bool QoreProgram::checkWarning(int code) const {
    return priv->warnSink && (code & priv->pwo.getWarnMask());
}

int QoreProgram::getWarningMask() const {
    return priv->warnSink ? priv->pwo.getWarnMask() : 0;
}

bool QoreProgram::existsFunction(const char* name) {
    // the lookup of callFunction(), with the same policy (qore#8293)
    return priv->existsFunction(name, {});
}

bool qore_program_private::existsFunction(const char* name, LexicalSemanticPolicy policy) {
    ExceptionSink xsink;
    ProgramRuntimeParseAccessHelper pah(&xsink, pgm);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return qore_root_ns_private::runtimeExistsFunction(*RootNS, name, policy);
}

void QoreProgram::parseSetParseOptions(const QoreParseOptions& po) {
    priv->parseSetParseOptions(&loc_builtin, po);
}

void QoreProgram::parseDisableParseOptions(const QoreParseOptions& po) {
    priv->parseDisableParseOptions(&loc_builtin, po);
}

namespace {
//! the parse directives of the options that %modern implies or does not allow (issue #5682)
struct QoreModernOptionName {
    const QoreParseOptions* option;
    int64 legacy_option;
    const char* directive;
};
}

void qore_program_private_base::describeParseOptions(const QoreParseOptions& po, QoreString& str) {
    static const QoreModernOptionName names[] = {
        {nullptr, PO_BROKEN_NARROWED_TYPES, "%broken-narrowed-types"},
        {nullptr, PO_STRICT_BOOLEAN_EVAL, "%strict-bool-eval"},
        {nullptr, PO_BROKEN_LIST_PARSING, "%broken-list-parsing"},
        {nullptr, PO_BROKEN_LOGIC_PRECEDENCE, "%broken-logic-precedence"},
        {nullptr, PO_BROKEN_INT_ASSIGNMENTS, "%broken-int-assignments"},
        {nullptr, PO_BROKEN_OPERATORS, "%broken-operators"},
        {nullptr, PO_BROKEN_LOOP_STATEMENT, "%broken-loop-statement"},
        {nullptr, PO_BROKEN_REFERENCES, "%broken-references"},
        {nullptr, PO_BROKEN_SPRINTF, "%broken-sprintf"},
        {nullptr, PO_BROKEN_CAST, "%broken-cast"},
        {nullptr, PO_BROKEN_NAMESPACE_RESOLUTION, "%broken-namespace-resolution"},
        {nullptr, PO_BROKEN_RANGE, "%broken-range"},
        {nullptr, PO_BROKEN_VARARGS, "%broken-varargs"},
        {nullptr, PO_BROKEN_LIST_RANGE, "%broken-list-range"},
        {&QoreParseOptions::BROKEN_SOFT_TYPES, 0, "%broken-soft-types"},
        {&QoreParseOptions::BROKEN_AUTO_CAST, 0, "%broken-auto-cast"},
        {&QoreParseOptions::BROKEN_GATE_INHERITANCE, 0, "%broken-gate-inheritance"},
        {&QoreParseOptions::NO_STRING_INDEX_CHAR, 0, "%no-string-index-char"},
        {&QoreParseOptions::NO_SUMMARIZE, 0, "%no-summarize"},
        {&QoreParseOptions::STREAMING_ANY, 0, "%streaming-any"},
        {&QoreParseOptions::NEGATIVE_OFFSETS, 0, "%negative-offsets"},
    };
    bool first = true;
    for (const auto& n : names) {
        QoreParseOptions o = n.option ? *n.option : QoreParseOptions(n.legacy_option);
        if (!(po & o)) {
            continue;
        }
        if (!first) {
            str.concat(", ");
        }
        first = false;
        str.concat(n.directive);
    }
}

void qore_program_private_base::describeDisabledModernOptions(const QoreParseOptions& po, QoreString& str) {
    // %no-negative-offsets is currently the only directive that disables an option that %modern implies
    static const QoreModernOptionName names[] = {
        {&QoreParseOptions::NEGATIVE_OFFSETS, 0, "%no-negative-offsets"},
    };
    bool first = true;
    for (const auto& n : names) {
        QoreParseOptions o = n.option ? *n.option : QoreParseOptions(n.legacy_option);
        if (!(po & o)) {
            continue;
        }
        if (!first) {
            str.concat(", ");
        }
        first = false;
        str.concat(n.directive);
    }
}

//! The reason that ends the descriptions of the conflicts between %modern and the options it does not allow
static constexpr const char* qore_modern_conflict_reason = ": the option changes the meaning of code, and %modern "
    "guarantees a consistent set of parse options";

void qore_program_private_base::describeModernSetConflict(const QoreParseOptions& current, const QoreParseOptions& po,
        const QoreParseOptions& conflict, const char* verb, QoreString& desc,
        const QoreParseOptions& disabled_conflict) {
    if (isModern(current)) {
        // an option that %modern does not allow is set while %modern is in effect
        describeParseOptions(conflict & po, desc);
        desc.sprintf(" cannot be %s while %%modern is in effect", verb);
    } else {
        // the options set put %modern in effect: given as such, or completed by the options set
        desc.concat((po & PO_MODERN) == PO_MODERN ? "%modern" : "%modern (which the options set complete)");
        QoreParseOptions with = conflict & po;
        QoreParseOptions in_effect = conflict & ~po;
        if (with) {
            desc.concat(" and ");
            describeParseOptions(with, desc);
            desc.sprintf(" cannot be %s together", verb);
            if (in_effect || disabled_conflict) {
                desc.concat(", nor while ");
                if (in_effect) {
                    describeParseOptions(in_effect, desc);
                    if (disabled_conflict) {
                        desc.concat(", ");
                    }
                }
                if (disabled_conflict) {
                    describeDisabledModernOptions(disabled_conflict, desc);
                }
                desc.concat(" is in effect");
            }
        } else {
            desc.sprintf(" cannot be %s while ", verb);
            if (in_effect) {
                describeParseOptions(in_effect, desc);
                if (disabled_conflict) {
                    desc.concat(", ");
                }
            }
            if (disabled_conflict) {
                describeDisabledModernOptions(disabled_conflict, desc);
            }
            desc.concat(" is in effect");
        }
    }
    desc.concat(qore_modern_conflict_reason);
}

void qore_program_private_base::describeModernSourceDefaultConflict(const char* filename,
        const QoreParseOptions& conflict, QoreString& desc, const QoreParseOptions& disabled_conflict) {
    desc.sprintf("'%s' is parsed in %%modern mode by its extension, which cannot be used while ",
        qore_msg_path(filename).c_str());
    if (conflict) {
        describeParseOptions(conflict, desc);
        if (disabled_conflict) {
            desc.concat(", ");
        }
    }
    if (disabled_conflict) {
        describeDisabledModernOptions(disabled_conflict, desc);
    }
    desc.concat(" is in effect");
    desc.concat(qore_modern_conflict_reason);
    desc.concat("; parse the code as a .q file, or without the option");
}

int qore_program_private_base::checkModernConflict(const QoreParseOptions& current, const QoreParseOptions& po, bool set,
        const char* what, ExceptionSink* xsink, const QoreParseOptions& own_disabled) {
    QoreParseOptions conflict = getModernConflict(current, po, set);
    QoreParseOptions all = current | po;
    QoreParseOptions disabled_conflict = (set && isModern(all))
        ? (own_disabled & modernImpliedOptions() & ~all) : QoreParseOptions();
    if (!conflict && !disabled_conflict) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNodeMaker("%s: ", what);
    if (set) {
        describeModernSetConflict(current, po, conflict, "set", *desc, disabled_conflict);
    } else {
        describeParseOptions(conflict, *desc);
        desc->concat(" cannot be disabled while %modern is in effect, which implies the option and guarantees a "
            "consistent set of parse options");
    }
    xsink->raiseException("OPTION-ERROR", desc);
    return -1;
}

int qore_program_private_base::parseCheckModernConflict(const QoreProgramLocation* loc, const QoreParseOptions& po,
        bool set, const QoreParseOptions& reset, const QoreParseOptions& own_disabled) {
    QoreParseOptions current = pwo.parse_options.load() & ~reset;
    QoreParseOptions conflict = getModernConflict(current, po, set);
    QoreParseOptions all = current | po;
    QoreParseOptions disabled_conflict = (set && isModern(all))
        ? (own_disabled & modernImpliedOptions() & ~all) : QoreParseOptions();
    if (!conflict && !disabled_conflict) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNode;
    if (set) {
        describeModernSetConflict(current, po, conflict, "used", *desc, disabled_conflict);
        // %modern is complete only with the restrictions that a module parse option mask added to the Program of the
        // module: the error names them, as the user did not write %modern (issue #5682)
        if (module_mask_added && isModern(all) && !isModern(all & ~module_mask_added)) {
            desc->concat("; %modern is complete only with ");
            describeParseOptions(module_mask_added, *desc);
            desc->concat(", which the module parse option mask adds (see set_module_parse_option_mask() and "
                "load_module_masked())");
            desc->concat("; remove the option, or load the module with a mask that does not add them");
        } else {
            desc->concat(isModern(current)
                ? "; remove the directive, or parse the code without %modern (as a .q file, or after %old-style)"
                : "; remove the option, or parse the code without %modern");
        }
    } else {
        // %no-negative-offsets is the only directive that disables an option that %modern implies
        desc->concat("%no-negative-offsets cannot be used while %modern is in effect, which implies ");
        describeParseOptions(conflict, *desc);
        desc->concat(" and guarantees a consistent set of parse options");
        // %modern is complete only with the restrictions that a module parse option mask added (see above)
        if (module_mask_added && isModern(current) && !isModern(current & ~module_mask_added)) {
            desc->concat("; %modern is complete only with ");
            describeParseOptions(module_mask_added, *desc);
            desc->concat(", which the module parse option mask adds (see set_module_parse_option_mask() and "
                "load_module_masked()); remove the directive, or load the module with a mask that does not add them");
        } else {
            desc->concat("; remove the directive, or parse the code without %modern (as a .q file, or after "
                "%old-style)");
        }
    }
    qore_program_private::makeParseException(pgm, *loc, "PARSE-OPTION-ERROR", desc);
    return -1;
}

int qore_program_private::checkModernSourceDefault(const QoreParseOptions& current, const char* filename,
        ExceptionSink* xsink, const QoreParseOptions& own_disabled) {
    QoreParseOptions conflict = current & modernIncompatibleOptions();
    QoreParseOptions disabled_conflict = own_disabled & modernImpliedOptions() & ~current;
    if (!conflict && !disabled_conflict) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNode;
    describeModernSourceDefaultConflict(filename, conflict, *desc, disabled_conflict);
    xsink->raiseException("PARSE-OPTION-ERROR", desc);
    return -1;
}

QoreParseOptions qore_aot_merge_parse_options(const QoreParseOptions& final, const QoreParseOptions& base) {
    return final | (base & ~qore_program_private_base::modernIncompatibleOptions());
}

bool qore_check_modern_parse_options(const QoreParseOptions& po, std::string& error) {
    if (!qore_program_private_base::isModern(po)) {
        return true;
    }
    QoreParseOptions conflict = po & qore_program_private_base::modernIncompatibleOptions();
    if (!conflict) {
        return true;
    }
    QoreString desc("PARSE-OPTION-ERROR: ");
    // the options are given together: nothing is in effect before them
    qore_program_private_base::describeModernSetConflict(QoreParseOptions(), po, conflict, "set", desc);
    error = desc.c_str();
    return false;
}

QoreParseOptions ParseOptionsOverlayFrame::view(const QoreParseOptions& shared) const {
    if (kind == STATEMENT) {
        return po;
    }
    QoreParseOptions rv = (shared & ~remove) | add;
    // a change for the whole Program made while the frame is in effect can conflict with the frame's own options
    // (%modern with a compatibility option that %modern does not allow)
    if (qore_program_private_base::isModern(rv)) {
        QoreParseOptions incompatible = rv & qore_program_private_base::modernIncompatibleOptions();
        if (incompatible) {
            if (add & incompatible) {
                // the frame's code is legacy code with a compatibility option of its own, and the Program got
                // %modern after the frame began: the frame's code keeps every option of %modern and every option
                // that %modern implies as it had them, the Program's options when the frame began with the frame's
                // own changes
                const QoreParseOptions modern_related = QoreParseOptions(PO_MODERN)
                    | qore_program_private_base::modernImpliedOptions() | QoreParseOptions::STRICT_PARSE_ERRORS;
                rv = (rv & ~modern_related) | (((base & ~remove) | add) & modern_related);
                // the frame's code was not %modern with its compatibility option (refused when it was set)
                assert(!qore_program_private_base::isModern(rv));
                if (qore_program_private_base::isModern(rv)) {
                    rv &= ~(QoreParseOptions(PO_MODERN) & ~add);
                }
            } else {
                // the frame's code set %modern itself, and the Program got a compatibility option that it does not
                // allow after the frame began: the frame's %modern wins for its code
                rv &= ~incompatible;
            }
        }
    }
    return qore_program_private_base::withImplications(rv);
}

QoreParseOptions SyncParseOptions::loadView() const {
    QoreParseOptions shared = loadShared();
    const ParseOptionsOverlayFrame* frame = q_parse_overlay_find(this);
    return frame ? frame->view(shared) : shared;
}

ParseWarnOptions ProgramParseWarnOptions::getView() const {
    QoreParseOptions shared = parse_options.loadShared();
    const ParseOptionsOverlayFrame* frame = q_parse_overlay_find(&parse_options);
    if (!frame) {
        return ParseWarnOptions(shared, warn_mask.load(std::memory_order_relaxed));
    }
    // a statement has a warning mask of its own, the other frames have the Program's own
    if (frame->kind == ParseOptionsOverlayFrame::STATEMENT) {
        return ParseWarnOptions(frame->po, frame->warn_mask);
    }
    return ParseWarnOptions(frame->view(shared), warn_mask.load(std::memory_order_relaxed));
}

QoreParseOptions qore_program_private_base::readParseOptions(const QoreProgram& p) {
    return p.priv->pwo.parse_options;
}

int qore_program_private_base::checkNewProgramModernOptions(const QoreProgram* parent,
        const QoreParseOptions& parent_po, const QoreParseOptions& po, ExceptionSink* xsink, const char* what) {
    // a child Program has its parent's options too, unless the parent allows other options for its children; the
    // caller read the parent's options once and creates the child with the same value (issues #6078, #6176)
    QoreParseOptions inherited;
    if (parent && !(parent_po & PO_NO_CHILD_PO_RESTRICTIONS)) {
        inherited = parent_po;
    }
    if (!isModern(inherited | po)) {
        return 0;
    }
    if (isModern(po) || !isModern(inherited)) {
        return checkModernConflict(inherited, po, true, what, xsink);
    }
    // %modern comes from the parent
    QoreStringMaker label("%s (the new Program has %%modern from its parent, which can allow other options for its "
        "child Programs with %%no-child-restrictions, or create an independent Program)", what);
    return checkModernConflict(inherited, po, true, label.c_str(), xsink);
}

int qore_program_private::raiseLockedOptions(const QoreParseOptions& requested, ExceptionSink* xsink) {
    QoreStringNode* desc = new QoreStringNode("parse options have been locked on this program object; requested:");
    for (unsigned i = 0; i < 64; ++i) {
        int64 bit = static_cast<int64>(uint64_t(1) << i);
        if (requested.getLo() & bit) {
            auto it = pomaps.pomap.find(bit);
            const char* name = it == pomaps.pomap.end() ? ParseOptionMap::find_name(QoreParseOptions(bit))
                : it->second;
            if (name) {
                desc->sprintf(" %s", name);
            } else {
                desc->sprintf(" bit %u", i);
            }
        }
        if (requested.getHi() & bit) {
            const char* name = ParseOptionMap::find_name(QoreParseOptions(0, bit));
            if (name) {
                desc->sprintf(" %s", name);
            } else {
                desc->sprintf(" bit %u", i + 64);
            }
        }
    }
    xsink->raiseException("OPTIONS-LOCKED", desc);
    return -1;
}

void QoreProgram::setParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
    priv->setParseOptions(po, xsink);
}

void QoreProgram::disableParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
    priv->disableParseOptions(po, xsink);
}

void QoreProgram::replaceParseOptions(const QoreParseOptions& po, ExceptionSink* xsink) {
    priv->replaceParseOptions(po, xsink);
}

QoreHashNode* QoreProgram::getThreadData() {
    // the thread's map holds the only reference, so the caller can change the hash
    QoreHashNode* h = priv->getThreadDataRef(true, false);
    assert(h);
    return h;
}

void qore_program_private_base::joinThreadDataFamily(QoreProgram* p_pgm) {
    qore_program_private* root = p_pgm->priv->tld_root.load(std::memory_order_acquire);
    assert(root);
    // the reference keeps the root valid while tld_root can point to it, including after the root has made this
    // Program the root of a family of its own
    root->depRef();
    tld_parent_root = root;
    bool member;
    {
        AutoLocker al(root->tld_lock);
        member = !root->tld_final;
        if (member) {
            std::lock_guard<std::mutex> cl(root->threadContainerLock());
            root->tld_members.insert(pgm->priv);
        }
    }
    tld_root.store(member ? root : pgm->priv, std::memory_order_release);
}

void qore_program_private_base::releaseFailedConstructionExternalData() noexcept {
    // taken as copyExternalData() takes it when a copy fails; moved, as an allocation here would fail the release
    extmap_t copies;
    {
        AutoLocker al(plock);
        std::lock_guard<std::mutex> rl(threadContainerLock());
        copies = std::move(extmap);
        extmap.clear();
    }
    for (auto& i : copies) {
        try {
            qore_ext_data_deref(i.second, &failed_construction_xsink);
        } catch (...) {
            // a module's error that cannot be raised for lack of memory: the others are released all the same
        }
    }
    failed_construction_xsink.clear();
}

void qore_program_private_base::releaseFailedConstructionData() noexcept {
    // the exceptions that the releases raise are not the caller's, whose construction failed; each step is made
    // whether the steps before it failed or not
    ExceptionSink& xsink = failed_construction_xsink;
    for (auto& i : dmap) {
        try {
            i.second.discard(&xsink);
        } catch (...) {
        }
    }
    dmap.clear();
    if (RootNS) {
        // the process-information variables and the other global variables, then the constants, as in del(); the
        // registered cleanup callbacks are not called here: a failure of the derived class has called them already,
        // and a failure of this base happens before the Program is registered or has copied external data, so that no
        // module can know of it, and while only this base of its private data is constructed (qore#8772)
        if (!ns_vars) {
            ns_vars = true;
            try {
                qore_root_ns_private::clearData(*RootNS, &xsink);
            } catch (...) {
            }
        }
        if (!ns_const) {
            ns_const = true;
            // without the list of del(), which needs memory; no code of the Program has run that the destructors
            // of the values could reach through a constant
            try {
                qore_root_ns_private::releaseConstants(*RootNS, &xsink);
            } catch (...) {
            }
        }
        {
            // the declarations that survive the namespaces keep the declarations whose types they name (see del());
            // the batch needs memory: without it, the namespaces are deleted as a copy of a namespace tree that fails
            // deletes them, and each declaration is decided when its last reference is released
            std::optional<QoreTypeOwnerBatch> type_owner_batch;
            try {
                type_owner_batch.emplace(*qore_root_ns_private::get(*RootNS));
            } catch (...) {
            }
            try {
                qore_root_ns_private::get(*RootNS)->deleteData(&xsink);
            } catch (...) {
            }
            delete RootNS;
            RootNS = nullptr;
        }
        QoreNS = nullptr;
    }
    xsink.clear();
}

void qore_program_private_base::leaveThreadDataFamily() {
    qore_program_private* root = tld_parent_root;
    if (!root) {
        return;
    }
    tld_parent_root = nullptr;
    {
        AutoLocker al(root->tld_lock);
        std::lock_guard<std::mutex> cl(root->threadContainerLock());
        root->tld_members.erase(pgm->priv);
    }
    root->depDeref();
}

QoreHashNode* qore_program_private::getThreadDataRef(bool create, bool ref) {
    ThreadProgramData* tpd = get_thread_program_data();
    assert(tpd);
    qore_program_private* root = tld_root.load(std::memory_order_acquire);
    while (true) {
        bool final = false;
        QoreHashNode* h = tpd->getThreadDataRef(root, create, final, ref);
        if (h || !final) {
            return h;
        }
        // the family's thread-local data has been freed for the last time; if this Program has become the root of a
        // family of its own meanwhile, its data is used
        qore_program_private* new_root = tld_root.load(std::memory_order_acquire);
        if (new_root != root) {
            root = new_root;
            continue;
        }
        // no code of the family runs after its root's teardown has freed the family's thread-local data for the last
        // time; release builds give the thread a hash that no family shares, freed when the thread ends
        assert(false);
        return tpd->getOrphanThreadDataRef(ref);
    }
}

void qore_program_private::clearThreadData(ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(getThreadDataRef(false), xsink);
    printd(5, "qore_program_private::clearThreadData() this: %p h: %p (size: %d)\n", this, *h, (int)(h ? h->size() : 0));
    if (h) {
        // no lock is held here: clearing the hash can run destructors
        qore_hash_private::get(**h)->clear(xsink);
    }
}

void qore_program_private::freeFamilyThreadData(bool final, ExceptionSink* xsink) {
    // each pass frees the data that the threads had when it started; the data saved meanwhile is freed by the next one
    // (qore#9751)
    QoreReleaseBoundScope bound_scope;
    for (bool first = true; ; first = false) {
        std::vector<ThreadProgramData*> threads;
        {
            AutoLocker al(tld_lock);
            if (!first && !tld_registry.empty()) {
                bound_scope.nextPass();
            }
            if (tld_registry.empty()) {
                if (final && !tld_final) {
                    tld_final = true;
                    // the members still alive become roots of families of their own; each keeps its dependency
                    // reference on this Program, so a thread that has just read its old root can still use it
                    for (qore_program_private* member : tld_members) {
                        member->tld_root.store(member, std::memory_order_release);
                    }
                    std::lock_guard<std::mutex> cl(threadContainerLock());
                    tld_members.clear();
                }
                break;
            }
            threads.reserve(tld_registry.size());
            for (ThreadProgramData* tpd : tld_registry) {
                // the reference keeps the thread's data valid until it has been processed here, even if the thread
                // ends meanwhile
                tpd->ref();
                threads.push_back(tpd);
            }
            std::lock_guard<std::mutex> cl(threadContainerLock());
            tld_registry.clear();
        }
        for (ThreadProgramData* tpd : threads) {
            QoreHashNode* h = tpd->detachThreadData(this);
            if (h) {
                // no lock is held here: dereferencing the hash can run destructors, which can save thread-local data
                // in the family again; the loop frees that too
                h->deref(xsink);
            }
            tpd->deref();
        }
    }
}

QoreValue QoreProgram::run(ExceptionSink* xsink) {
    printd(5, "QoreProgram::run() exec_class_name='%s' empty=%d\n",
        priv->exec_class_name.c_str(), (int)priv->exec_class_name.empty());
    if (!priv->exec_class_name.empty()) {
        runClass(priv->exec_class_name.c_str(), xsink);
        return priv->takeExecClassValue(priv->exec_class_rv);
    }
    return runTopLevel(xsink);
}

void QoreProgram::parse(FILE* fp, const char* name, ExceptionSink* xsink, ExceptionSink* wS, int wm) {
    priv->parse(fp, name, xsink, wS, wm);
}

void QoreProgram::parse(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* wS,
        int wm) {
    if (!str || str->empty()) {
        priv->parseEmpty(xsink, wS, wm);
        return;
    }

    priv->parse(str, lstr, xsink, wS, wm);
}

void QoreProgram::parse(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* wS,
        int wm, const QoreString* source, int offset) {
    if (!str || str->empty()) {
        priv->parseEmpty(xsink, wS, wm);
        return;
    }

    priv->parse(str, lstr, xsink, wS, wm, source, offset);
}

void QoreProgram::parse(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm) {
    if (!code || !code[0]) {
        priv->parseEmpty(xsink, wS, wm);
        return;
    }

    priv->parse(code, label, xsink, wS, wm);
}

void QoreProgram::parse(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm,
        const char* source, int offset) {
    if (!code || !code[0]) {
        priv->parseEmpty(xsink, wS, wm);
        return;
    }

    priv->parse(code, label, xsink, wS, wm, source, offset);
}

void QoreProgram::parseFile(const char* filename, ExceptionSink* xsink, ExceptionSink* wS, int wm,
        bool only_first_except) {
    // set with the parse lock held (see qore_program_private::parseFile())
    priv->parseFile(filename, xsink, wS, wm, only_first_except);
}

void QoreProgram::parsePending(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* wS,
        int wm) {
    if (!str || str->empty())
        return;

    priv->parsePending(str, lstr, xsink, wS, wm);
}

void QoreProgram::parsePending(const QoreString* str, const QoreString* lstr, ExceptionSink* xsink, ExceptionSink* wS,
        int wm, const QoreString* source, int offset) {
    if (!str || str->empty())
        return;

    priv->parsePending(str, lstr, xsink, wS, wm, source, offset);
}

void QoreProgram::parsePending(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm) {
    if (!code || !code[0])
        return;

    priv->parsePending(code, label, xsink, wS, wm);
}

void QoreProgram::parsePending(const char* code, const char* label, ExceptionSink* xsink, ExceptionSink* wS, int wm,
        const char* source, int offset) {
    if (!code || !code[0])
        return;

    priv->parsePending(code, label, xsink, wS, wm, source, offset);
}

void qore_note_storing_expression() {
    if (QoreProgram* pgm = getProgram()) {
        qore_program_private* pp = qore_program_private::get(*pgm);
        if (pp->expression_mode) {
            pp->expression_closure = true;
        }
    }
}

q_exp_t qore_program_private::createExpression(const QoreStringNode& source, const QoreStringNode& label,
        ExceptionSink* xsink) {
    bool has_closure = false;
    q_exp_t rv = parseExpression(source, label, xsink, &has_closure);
    if (!rv || !has_closure) [[likely]] {
        return rv;
    }
    // checked before the expression can be evaluated, by the code that creates it (qore#9790)
    if (qore_program_check_governed_text(pgm,
            "create an expression with a closure, a reference or an assignment in", xsink)) {
        deleteExpression(rv);
        return nullptr;
    }
    return rv;
}

QoreValue QoreProgram::runTopLevel(ExceptionSink* xsink) {
    // the top-level code is the Program's own code, whoever runs it, and has no frame of its own (qore#9790)
    QoreProgramEntryRecordHelper entry(this, true);
    // the top-level code of a Program that may not control threads is not run by the expression of the background
    // operator itself (qore#7087)
    if (qore_check_background_direct_entry(this, false, xsink)) {
        return QoreValue();
    }
    ProgramThreadCountContextHelper tch(xsink, this, true);
    if (*xsink)
        return QoreValue();
    // the frame of the top-level code is a frame of this context (see getContextFrame())
    tch.setTopLevel();

    // the top-level code runs in this Program with no object or class context: the code that runs it, such as the
    // builtin Program::run() method, has the Program object and class and the calling Program as its context, which
    // the closures created and the frames of the calls made in the top-level code would otherwise get
    ProgramCallContextHelper pcch(this);
    ObjectSubstitutionHelper osh(nullptr, nullptr);

    // Save and set runtime_po for this program's top-level code.
    // Without this, runtime_po retains the outer program's value,
    // causing runtime_check_parse_option() to check the wrong program's
    // options (e.g., PO_STRICT_ARGS from an outer %modern program leaking
    // into a sub-program without it).
    // RAII guard ensures restore even if an unexpected C++ exception propagates.
    // As with QoreProgramLocationHelper, the stack is checked when the location is set, with the caller's exception
    // sink, and not when it is restored
    class RuntimePoGuard {
    public:
        //! sets the parse options; raises STACK-LIMIT-EXCEEDED in xsink if the stack limit has been reached
        RuntimePoGuard(ExceptionSink* xsink, const QoreParseOptions& new_po) {
            swap_runtime_statement_location(xsink, nullptr, nullptr, new_po, saved_stmt, saved_loc, saved_po);
        }
        ~RuntimePoGuard() {
            update_runtime_statement_location(saved_stmt, saved_loc, saved_po);
        }
    private:
        const AbstractStatement* saved_stmt = nullptr;
        const QoreProgramLocation* saved_loc = nullptr;
        QoreParseOptions saved_po;
    };
    RuntimePoGuard po_guard(xsink, priv->pwo.parse_options);
    if (*xsink) {
        return QoreValue();
    }
    // the run counts as a call of user code
    if (check_user_call(xsink)) {
        return QoreValue();
    }
    ValueHolder rv(priv->sb.exec(xsink), xsink);
    // the end of the top-level code of a Program that a debugger ends is a cancellation point: a thread that the
    // debugger ended while it raised another exception, which the code caught, has a cancellation request, which it
    // raises here if the code ended with no statement or cancellation point after the catch (qore#5987)
    if (!*xsink && priv->debugger_terminating.load(std::memory_order_relaxed)) {
        qore_check_cancel(xsink, "end of the program's top-level code");
    }
    // the debugger's exit event of the top-level code gets the value that Program::run() returns, which it can
    // replace (#3401); after an exception, rv releases the value, and the event gets none
    QoreValue result = *xsink ? QoreValue() : rv.release();
    priv->dbgRunExit(result, xsink);
    if (*xsink) {
        // nothing is returned with an exception, also if the debugger set a value
        result.discard(xsink);
        return QoreValue();
    }
    return result;
}

template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue qore_program_private::callFunctionImpl(const char* name,
        const QoreListNode* args, ExceptionSink* xsink, LexicalSemanticPolicy policy, bool given_args) {
    SimpleRefHolder<FunctionCallNode> fc;

    printd(5, "QoreProgram::callFunction() creating function call to %s()\n", name);

    const FunctionEntry* fe;

    // need to grab parse lock for safe access to the user function map and imported function map
    {
        ProgramRuntimeParseAccessHelper pah(xsink, pgm);
        if (*xsink)
            return QoreValue();
        fe = qore_root_ns_private::runtimeFindFunctionEntry(*RootNS, name, policy);
    }

    if (!fe) {
        xsink->raiseException("NO-FUNCTION", "function '%s' does not exist", name);
        return QoreValue();
    }

    // the value of an enum member cannot run user code (qore#9207); a function that is called by name is user code
    // if it has a user variant
    if (fe->getFunction()->parseHasUserVariant()
            && qore_enum_member_eval_refuses_user_code(xsink, "a call of a user function by name")) {
        return QoreValue();
    }

    // a builtin function runs in this Program whoever calls it here: the caller is recorded for those that change the
    // Program (qore#9790); a user function runs its own code
    QoreProgramEntryRecordHelper entry(getProgram() != pgm && !fe->getFunction()->parseHasUserVariant() ? pgm
        : nullptr);

    // Evaluate the call through the standard FunctionCallNode path with this (the target) Program
    // bound as the call's Program: this is what correctly resolves the cross-Program context and parse
    // options for every kind of target (user function defined in the target, Program-internal builtin
    // like load_module() operating on the target, and privileged builtins like set_save_object_callback()
    // invoked by a trusted caller on a sandboxed target).  Hand-rolling the parse-option handling here
    // gets one of those cases wrong; the shared path handles all of them.
    if constexpr (LexicalInvocation) {
        fc = qore_make_function_call<FunctionCallNode>(policy, get_runtime_location(), fe,
            const_cast<QoreListNode*>(args), pgm);
        ParseNode::bindSemanticPolicy(*fc, policy);
    } else {
        fc = new FunctionCallNode(get_runtime_location(), fe, const_cast<QoreListNode*>(args), pgm);
    }
    // a list that the caller gives is a temporary list of evaluated values that the call takes over (qore#6052)
    if (given_args && args) {
        fc->setTmpArgs();
    }
    QoreValue rv = !*xsink ? fc->eval(xsink) : QoreValue();

    // let caller delete function arguments if necessary
    fc->takeArgs();

    return rv;
}

QoreValue QoreProgram::callFunction(const char* name, const QoreListNode* args, ExceptionSink* xsink) {
    return priv->callFunctionImpl<false>(name, args, xsink, {});
}

QoreValue qore_program_private::callFunction(const char* name, const QoreListNode* args, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    return callFunctionImpl<true>(name, args, xsink, policy);
}

QoreValue qore_program_private::callFunctionGivenArgs(const char* name, QoreListNode* args, ExceptionSink* xsink) {
    return callFunctionImpl<false>(name, args, xsink, {}, true);
}

void QoreProgram::parseCommit(ExceptionSink* xsink, ExceptionSink* wS, int wm) {
    // restricted code on the call stack commits no code in a Program with fewer restrictions than its own, as it
    // parses none there (qore#9301); checked before the commit switches to the Program, as for a parse
    if (priv->checkCallerParseRestrictions(xsink)) {
        return;
    }
    // before the commit switches to the Program: a sandboxed caller stays the caller of the initializers that the
    // commit runs (see QoreCallerSandboxHelper)
    QoreCallerSandboxHelper caller_sandbox(this, xsink);
    if (*xsink) {
        return;
    }
    ProgramRuntimeParseCommitContextHelper pch(xsink, this);
    if (*xsink)
        return;
    priv->parseCommit(xsink, wS, wm);
}

int QoreProgram::parseRollback(ExceptionSink* xsink) {
    return priv->parseRollback(xsink);
}

void QoreProgram::setExecMode(qore_exec_mode_t mode, bool user_requested) {
    priv->exec_mode = mode;
    priv->user_requested_exec_mode.store(user_requested, std::memory_order_release);
    priv->inherited_user_requested_exec_mode.store(false, std::memory_order_release);
}

qore_exec_mode_t QoreProgram::getExecMode() const {
    return priv->exec_mode;
}

int QoreProgram::setJitOptimizationLevel(int level) {
    if (level < -1 || level > 3) {
        return -1;
    }
    priv->jit_opt_level.store(level, std::memory_order_release);
    return 0;
}

int QoreProgram::getJitOptimizationLevel() const {
    const int level = priv->jit_opt_level.load(std::memory_order_acquire);
    return level >= 0 ? level : QoreJIT::getJITOptLevel();
}

void QoreProgram::setIRDump(bool dump) {
    priv->ir_dump = dump;
}

bool QoreProgram::getIRDump() const {
    return priv->ir_dump;
}

void QoreProgram::setIRFallbackWarn(bool warn) {
    priv->ir_fallback_warn = warn;
}

bool QoreProgram::getIRFallbackWarn() const {
    return priv->ir_fallback_warn;
}

void QoreProgram::setIRFallbackReport(bool report) {
    priv->ir_fallback_report = report;
}

bool QoreProgram::getIRFallbackReport() const {
    return priv->ir_fallback_report;
}

void QoreProgram::recordIRFallback(const char* reason) const {
    priv->recordIRFallback(reason);
}

void QoreProgram::printIRFallbackReport() const {
    priv->printIRFallbackReport();
}

void QoreProgram::runClass(const char* classname, ExceptionSink* xsink) {
    printd(5, "QoreProgram::runClass('%s') entered\n", classname);
    // find class; the name can have a namespace path
    const QoreClass* qc;
    if (strstr(classname, "::")) {
        const qore_ns_private* ns = nullptr;
        qc = qore_root_ns_private::runtimeFindClass(*priv->RootNS, classname, ns);
    } else {
        qc = qore_root_ns_private::runtimeFindClass(*priv->RootNS, classname);
    }
    if (!qc) {
        xsink->raiseException("CLASS-NOT-FOUND", "cannot find any class '%s' in any namespace", classname);
        return;
    }

    if (qore_class_private::runtimeCheckInstantiateClass(*qc, xsink)) {
        return;
    }

    ProgramThreadCountContextHelper tch(xsink, this, true);
    if (!*xsink) {
        // Save the exec-class instance in the program private data instead of discarding it
        // immediately.  The constructor may spawn background threads that reference members of
        // the exec-class object (e.g. an HttpServer member).  If we discard the instance here,
        // those members are destroyed while the background threads are still running, leading to
        // deadlocks or use-after-free.  The instance is discarded in
        // waitForTerminationAndClear() after all threads have terminated.
        priv->replaceExecClassValue(priv->exec_class_inst, QoreValue(), xsink);
        // the Program's own instance of its exec class, also in a lent Program call (qore#8690)
        priv->replaceExecClassValue(priv->exec_class_inst, qore_class_exec_own_constructor(*qc, nullptr, xsink),
            xsink);
        // the debugger's exit event of the exec class gets the value that Program::run() returns (the return value
        // that the class set), which it can replace (#3401); it gets a copy, as the value is changed only under tlock
        // (qore#6948)
        QoreValue rv = priv->getExecClassValue(priv->exec_class_rv);
        priv->dbgRunExit(rv, xsink);
        priv->replaceExecClassValue(priv->exec_class_rv, rv, xsink);
    }
}

void QoreProgram::parseFileAndRunClass(const char* filename, const char* classname) {
    ExceptionSink xsink;

    parseFile(filename, &xsink);

    if (!xsink.isEvent())
        runClass(classname, &xsink);
}

void QoreProgram::parseAndRunClass(FILE* fp, const char* name, const char* classname) {
    ExceptionSink xsink;

    parse(fp, name, &xsink);

    if (!xsink.isEvent())
        runClass(classname, &xsink);
}

void QoreProgram::parseAndRunClass(const char* str, const char* name, const char* classname) {
    ExceptionSink xsink;

    parse(str, name, &xsink);

    if (!xsink.isEvent())
        runClass(classname, &xsink);
}

void QoreProgram::parseFileAndRun(const char* filename) {
    ExceptionSink xsink;

    parseFile(filename, &xsink);

    if (!xsink.isEvent()) {
        // get class name
        if (priv->exec_class) {
            if (!priv->exec_class_name.empty())
                runClass(priv->exec_class_name.c_str(), &xsink);
            else {
                char* c, *bn = q_basenameptr(filename);
                if (!(c = strrchr(bn, '.')))
                    runClass(filename, &xsink);
                else {
                    QoreString qcn; // for possible class name
                    qcn.concat(bn, c - bn);
                    runClass(qcn.getBuffer(), &xsink);
                }
            }
        } else
            run(&xsink);
    }
}

void QoreProgram::parseAndRun(FILE* fp, const char* name) {
    ExceptionSink xsink;

    if (priv->exec_class && priv->exec_class_name.empty())
        xsink.raiseException("EXEC-CLASS-ERROR", "class name required if executing from stdin");
    else {
        parse(fp, name, &xsink);

        if (!xsink.isEvent())
            run(&xsink);
    }
}

void QoreProgram::parseAndRun(const char* str, const char* name) {
    ExceptionSink xsink;

    if (priv->exec_class && priv->exec_class_name.empty())
        xsink.raiseException("EXEC-CLASS-ERROR", "class name required if executing from a direct string");
    else {
        parse(str, name, &xsink);

        if (!xsink.isEvent())
            run(&xsink);
    }
}

bool QoreProgram::checkFeature(const char* f) const {
    qore_program_private::strset_t::const_iterator i = priv->featureList.find(f);
    return (i != priv->featureList.end());
}

void QoreProgram::addFeature(const char* f) {
    priv->addFeature(f);
}

QoreListNode* QoreProgram::getFeatureList() const {
    return priv->getFeatureList();
}

QoreListNode* qore_program_ops::getVarListImpl(QoreProgram* b) {
    return b->priv->getVarList();
}

const char* qore_program_ops::parseGetScriptDirImpl(QoreProgram* b) {
    return b->priv->parseGetScriptDir();
}

QoreStringNode* QoreProgram::getScriptDir() const {
    return priv->getScriptDir();
}

QoreStringNode* QoreProgram::getScriptPath() const {
    return priv->getScriptPath();
}

QoreStringNode* QoreProgram::getScriptName() const {
    return priv->getScriptName();
}

void QoreProgram::setScriptPath(const char* path) {
    priv->setScriptPathExtern(path);
}

const LVList* qore_program_ops::getTopLevelLVListImpl(QoreProgram* b) {
    return b->priv->sb.getLVList();
}

QoreValue QoreProgram::getGlobalVariableVal(const char* var, bool& found) const {
    const qore_ns_private* vns = nullptr;
    Var* v = qore_root_ns_private::runtimeFindGlobalVar(*(priv->RootNS), var, vns);
    if (!v) {
        found = false;
        return QoreValue();
    }
    found = true;
    // the process-information variables are external information (qore#7693)
    QoreValue rv;
    if (priv->withholdVarValue(v, rv)) {
        return rv;
    }
    return v->eval();
}

bool QoreProgram::withholdGlobalVarValue(const QoreExternalGlobalVar* var, QoreValue& rv) const {
    return priv->withholdVarValue(reinterpret_cast<const Var*>(var), rv);
}

QoreValue QoreProgram::getGlobalVariableValue(const char* var, bool& found) const {
    return getGlobalVariableVal(var, found);
}

//! returns true if code of \a pgm answers for the host when code restricted from external information calls it: the
//! Program is not restricted from external information itself, and it is not the calling code's Program
static bool qore_fetched_code_program_answers_for_host(const QoreProgram* pgm, const QoreProgram* caller_pgm) {
    // code that belongs to no Program (builtin code) runs as part of the calling code
    if (!pgm || pgm == caller_pgm) {
        return false;
    }
    return !(qore_program_private::getParseOptions(*pgm) & PO_NO_EXTERNAL_INFO);
}

extern qore_classid_t CID_EXPRESSION;
extern qore_classid_t CID_ABSTRACTSMARTLOCK;

//! how a fetched object is decided (qore#7693)
enum class FetchedObject {
    //! its methods are code that answers for the host, or what it holds cannot be looked at: refused
    Refuse,
    //! its methods act for the caller: its members are looked at
    Members,
    //! a Queue: its members and the values in the queue are looked at
    Queue,
};

//! returns true if the object has private data of the builtin class \a cid (a deleted object has none)
static bool qore_fetched_object_has_private_data(const QoreObject* obj, qore_classid_t cid) {
    ExceptionSink xsink;
    AbstractPrivateData* pd = const_cast<QoreObject*>(obj)->getReferencedPrivateData(cid, &xsink);
    xsink.clear();
    if (!pd) {
        return false;
    }
    pd->deref(&xsink);
    xsink.clear();
    return true;
}

//! decides a fetched object: the methods of a class of a Program that is not a module's answer as that Program's code
//! (see above); the methods of a module's class and of a builtin class are library code, which acts for its caller,
//! but what the object holds is looked at, and a builtin object whose private data can hold values that cannot be
//! looked at is refused (fails closed)
static FetchedObject qore_fetched_object_kind(const QoreObject* obj, const QoreProgram* caller_pgm) {
    const QoreClass* cls = obj->getClass();
    if (!cls) {
        return FetchedObject::Refuse;
    }
    // every class of the object's hierarchy is decided: a builtin parent class can keep values in private data that
    // a subclass (also a module's) inherits, and the methods of a parent class run as code of its Program
    FetchedObject rv = FetchedObject::Members;
    std::vector<const QoreClass*> todo = {cls};
    std::set<const QoreClass*> seen;
    while (!todo.empty()) {
        const QoreClass* c = todo.back();
        todo.pop_back();
        if (!seen.insert(c).second) {
            continue;
        }
        if (c->isSystem()) {
            qore_classid_t id = c->getID();
            if (id == CID_QUEUE) {
                rv = FetchedObject::Queue;
            // locks and counters hold no values, nor does the private data of Serializable; the calls of a Program
            // or an Expression object are lent calls
            } else if (id != CID_MUTEX && id != CID_RWLOCK && id != CID_CONDITION && id != CID_COUNTER
                    && id != CID_GATE && id != CID_SEQUENCE && id != CID_AUTOLOCK && id != CID_AUTOGATE
                    && id != CID_AUTOREADLOCK && id != CID_AUTOWRITELOCK && id != CID_PROGRAM
                    && id != CID_EXPRESSION && id != CID_ABSTRACTSMARTLOCK && id != CID_SERIALIZABLE
                    && qore_fetched_object_has_private_data(obj, id)) {
                // the object's private data of the builtin class can hold values that cannot be looked at; a builtin
                // class that keeps none for the object (Serializable, an abstract interface class) holds nothing
                return FetchedObject::Refuse;
            }
        } else {
            const QoreProgram* cpgm = c->getProgram();
            if (cpgm && !qore_program_is_module_inline(cpgm)
                    && qore_fetched_code_program_answers_for_host(cpgm, caller_pgm)) {
                return FetchedObject::Refuse;
            }
        }
        QoreParentClassIterator i(*c);
        while (i.next()) {
            todo.push_back(&i.getParentClass());
        }
    }
    return rv;
}

//! returns the first class of the hierarchy of \a cls whose methods answer for the host in a lent Program call of the
//! borrower \a borrower (nullptr if none is known), nullptr if none does
/** Every class of the hierarchy: the methods of a parent class run as code of its Program (see
    qore_fetched_object_kind()); a module's or a builtin class is library code, which acts for its caller
*/
static const QoreClass* qore_lent_call_host_class_for(const QoreClass& cls, const QoreProgram* borrower) {
    std::vector<const QoreClass*> todo = {&cls};
    std::set<const QoreClass*> seen;
    while (!todo.empty()) {
        const QoreClass* c = todo.back();
        todo.pop_back();
        if (!seen.insert(c).second) {
            continue;
        }
        if (!c->isSystem()) {
            const QoreProgram* cpgm = c->getProgram();
            if (cpgm && !qore_program_is_module_inline(cpgm)
                    && qore_fetched_code_program_answers_for_host(cpgm, borrower)) {
                return c;
            }
        }
        QoreParentClassIterator i(*c);
        while (i.next()) {
            todo.push_back(&i.getParentClass());
        }
    }
    return nullptr;
}

const QoreClass* qore_lent_call_host_class(const QoreClass& cls, const QoreCarriedLentCall& rec) {
    // a record that could not be made answers as for a borrower that is not known (fails closed): every class
    if (!rec.getTarget()) {
        return &cls;
    }
    return qore_lent_call_host_class_for(cls, rec.getBorrower());
}

int qore_lent_call_check_object_by_name(const QoreClass& cls, ExceptionSink* xsink) {
    const QoreProgram* borrower = nullptr;
    if (!qore_lent_program_call_borrower(borrower)) {
        return 0;
    }
    const QoreClass* c = qore_lent_call_host_class_for(cls, borrower);
    if (c) {
        xsink->raiseException("CREATE-OBJECT-ERROR", "an object of class '%s' cannot be created by name, "
            "from data or by C++ code (such as the reflection API) in a call of a Program for code restricted "
            "from external information (see Program::callFunction()): the methods of class '%s' would run as "
            "the code of that Program outside of the call", cls.getName(), c->getName());
        return -1;
    }
    return 0;
}

int qore_lent_call_check_function_by_name(const QoreProgram* fpgm, const char* name, ExceptionSink* xsink) {
    if (!fpgm) {
        return 0;
    }
    const QoreProgram* borrower = nullptr;
    if (!qore_lent_program_call_borrower(borrower)) {
        return 0;
    }
    if (qore_program_is_module_inline(fpgm) || !qore_fetched_code_program_answers_for_host(fpgm, borrower)) {
        return 0;
    }
    xsink->raiseException("REFLECTION-ACCESS-ERROR", "a handle to function '%s' cannot be made by name in a call of a "
        "Program for code restricted from external information (see Program::callFunction()): the function would run "
        "as the code of that Program outside of the call", name);
    return -1;
}

//! returns true if the value holds code that would answer for the host: a closure or a call reference, or an object
//! (whose methods are code, see qore_fetched_object_kind()), also in a hash, a list, the members of an object or a
//! Queue, or through a weak reference (qore#7693)
/** Iterative, so that a deeply nested value does not exhaust the stack; each container is looked at once
*/
static bool qore_value_holds_host_code(const QoreValue& val, const QoreProgram* caller_pgm) {
    std::vector<QoreValue> todo;
    std::set<const AbstractQoreNode*> seen;
    // the containers of weak references are held while they are looked at, and released at the end
    struct HeldNodes {
        std::vector<AbstractQoreNode*> nodes;
        ~HeldNodes() {
            // the last reference to a container can be released here, which can run destructors: their exceptions are
            // discarded, as the scan has no caller to give them to
            ExceptionSink xsink;
            for (AbstractQoreNode* n : nodes) {
                n->deref(&xsink);
            }
            xsink.clear();
        }
    } held_nodes;
    std::vector<AbstractQoreNode*>& held = held_nodes.nodes;
    // makes room for the entries to be added, so that a failed allocation leaves no reference behind
    auto reserve_held = [&held](size_t entries) {
        if (held.capacity() - held.size() < entries) {
            held.reserve(std::max(held.size() + entries, held.size() * 2));
        }
    };
    // returns the list or hash given, or a copy of it, which is held, if weak references designate it: another thread
    // can remove the values in it that are looked at later (qore#9670)
    auto readable = [&held, &reserve_held](const AbstractQoreNode* n) -> const AbstractQoreNode* {
        if (!qore_weak_designated_container(n)) [[likely]] {
            return n;
        }
        reserve_held(1);
        AbstractQoreNode* copy = qore_weak_designated_snapshot(n, false, nullptr).getInternalNode();
        held.push_back(copy);
        return copy;
    };
    // looks at an object: returns true if it is refused, otherwise queues what it holds
    auto scan_object = [&](const QoreObject* o) -> bool {
        if (!seen.insert(o).second) {
            return false;
        }
        FetchedObject kind = qore_fetched_object_kind(o, caller_pgm);
        if (kind == FetchedObject::Refuse) {
            return true;
        }
        // a shallow copy of its members (also the private ones), held while they are looked at; none if it was deleted
        reserve_held(2);
        ExceptionSink xsink;
        QoreHashNode* members = qore_object_private::get(*o)->copyData(&xsink, false);
        xsink.clear();
        if (members) {
            held.push_back(members);
            todo.push_back(members);
        }
        if (kind == FetchedObject::Queue) {
            // the queue's private data is held while its values are copied, and released with an exception sink of
            // its own, whose exceptions are discarded
            struct QueueHolder {
                Queue* q = nullptr;
                ~QueueHolder() {
                    if (q) {
                        ExceptionSink dsink;
                        q->deref(&dsink);
                        dsink.clear();
                    }
                }
            } qh;
            ExceptionSink qsink;
            qh.q = static_cast<Queue*>(const_cast<QoreObject*>(o)->getReferencedPrivateData(CID_QUEUE, &qsink));
            if (!qh.q) {
                // a deleted queue holds no values
                qsink.clear();
                return false;
            }
            std::vector<QoreValue> vals;
            qore_queue_private::get(*qh.q)->copyValues(vals);
            // the values are referenced: they are held before anything else can throw
            size_t nodes = 0;
            for (const QoreValue& qv : vals) {
                if (qv.hasNode()) {
                    ++nodes;
                }
            }
            try {
                reserve_held(nodes);
                todo.reserve(todo.size() + vals.size());
            } catch (...) {
                for (QoreValue& qv : vals) {
                    qv.discard(&qsink);
                }
                qsink.clear();
                throw;
            }
            for (const QoreValue& qv : vals) {
                if (qv.hasNode()) {
                    held.push_back(const_cast<AbstractQoreNode*>(qv.getInternalNode()));
                }
                todo.push_back(qv);
            }
        }
        return false;
    };
    todo.push_back(val);
    while (!todo.empty()) {
        QoreValue v = todo.back();
        todo.pop_back();
        switch (v.getType()) {
            case NT_FUNCREF: {
                const AbstractQoreNode* n = v.getInternalNode();
                // a binding that confers no privilege answers as its callback: a lent call reference that the host
                // wrapped (HostAttestation::untrusted(), SandboxManager::bindCall()) is still a lent call (qore#8862)
                while (const ResolvedCallReferenceNode* inner = qore_get_unprivileged_bound_callback(n)) {
                    n = inner;
                }
                // a reference that a Program object gave is called as a lent call, which answers as the code that
                // calls it (qore#7678); one that carries the record of a lent call answers as the borrower of that
                // call, so it is given only to that borrower (qore#8690)
                if (const FunctionCallReferenceNode* f = dynamic_cast<const FunctionCallReferenceNode*>(n)) {
                    if (f->isLentProgram() || f->getCarriedLentCall().isForBorrower(caller_pgm)) {
                        break;
                    }
                } else if (const StaticMethodCallReferenceNode* m
                        = dynamic_cast<const StaticMethodCallReferenceNode*>(n)) {
                    if (m->isLentProgram() || m->getCarriedLentCall().isForBorrower(caller_pgm)) {
                        break;
                    }
                }
                if (qore_fetched_code_program_answers_for_host(v.get<const ResolvedCallReferenceNode>()->getProgram(),
                        caller_pgm)) {
                    return true;
                }
                break;
            }

            case NT_RUNTIME_CLOSURE:
                if (qore_fetched_code_program_answers_for_host(v.get<const ResolvedCallReferenceNode>()->getProgram(),
                        caller_pgm)) {
                    return true;
                }
                break;

            case NT_OBJECT:
                if (scan_object(v.get<const QoreObject>())) {
                    return true;
                }
                break;

            // a weak reference to an object: decided as for the object, which the weak reference keeps allocated
            case NT_WEAKREF: {
                const QoreObject* o = v.get<const WeakReferenceNode>()->get();
                if (o && scan_object(o)) {
                    return true;
                }
                break;
            }

            case NT_WEAKREF_HASH: {
                QoreHashNode* h = v.get<const WeakHashReferenceNode>()->lock();
                if (h) {
                    held.push_back(h);
                    todo.push_back(h);
                }
                break;
            }

            case NT_WEAKREF_LIST: {
                QoreListNode* l = v.get<const WeakListReferenceNode>()->lock();
                if (l) {
                    held.push_back(l);
                    todo.push_back(l);
                }
                break;
            }

            case NT_HASH: {
                const QoreHashNode* h = v.get<const QoreHashNode>();
                if (!seen.insert(h).second) {
                    break;
                }
                ConstHashIterator i(static_cast<const QoreHashNode*>(readable(h)));
                while (i.next()) {
                    todo.push_back(i.get());
                }
                break;
            }

            case NT_LIST: {
                const QoreListNode* l = v.get<const QoreListNode>();
                if (!seen.insert(l).second) {
                    break;
                }
                ConstListIterator i(static_cast<const QoreListNode*>(readable(l)));
                while (i.next()) {
                    todo.push_back(i.getValue());
                }
                break;
            }

            default:
                break;
        }
    }
    return false;
}

int qore_program_check_code_creation(const QoreProgram* pgm, const char* what, ExceptionSink* xsink) {
    if (!qore_program_restrictions_seen.load(std::memory_order_relaxed)
            || (qore_program_private::getParseOptions(*pgm) & PO_NO_EXTERNAL_INFO)
            || qore_caller_may_read_external_info() || pgm == qore_get_information_calling_program()) {
        return 0;
    }
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "code restricted from external information cannot %s in Program "
        QLLD ", which may read external information: the code would run as that Program's code", what,
        (int64)pgm->getProgramId());
    return -1;
}

int qore_program_check_fetched_code_value(const QoreProgram* pgm, const QoreValue& val, const char* what,
        ExceptionSink* xsink) {
    // only for code that may not read external information; decided before the value is looked at, so that other
    // code pays nothing more
    if (!qore_program_restrictions_seen.load(std::memory_order_relaxed) || qore_caller_may_read_external_info()) {
        return 0;
    }
    // the values of the calling code's own Program are its own: it reaches them without this call; in any other
    // Program, also one restricted from external information itself, each code value is decided by the Program that
    // it belongs to, not by the Program that holds it
    if (pgm == qore_get_information_calling_program()) {
        return 0;
    }
    // the code of the calling code's own Program is its own (the Program of the borrower, which a lent call's
    // information requests answer for)
    if (!qore_value_holds_host_code(val, qore_get_information_calling_program())) {
        return 0;
    }
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: the value holds code of a Program that may read external "
        "information (a closure, a call reference or an object), which code restricted from external information may "
        "not fetch by name (the code would answer for the Program's host)", what);
    return -1;
}

// only called when parsing, therefore in the parse thread lock
void qore_program_ops::parseSetIncludePathImpl(QoreProgram* b, const char* path) {
    b->priv->include_path = path;
}

// only called when parsing, therefore in the parse thread lock
const char* qore_program_ops::parseGetIncludePathImpl(QoreProgram* b) {
    return b->priv->include_path.empty() ? nullptr : b->priv->include_path.c_str();
}

const AbstractQoreZoneInfo* QoreProgram::currentTZ() const {
    return priv->currentTZ();
}

void QoreProgram::setTZ(const AbstractQoreZoneInfo* n_TZ) {
    priv->setTZ(n_TZ);
}

bool qore_program_ops::parseExceptionRaisedImpl(QoreProgram* b) {
    return b->priv->parseExceptionRaised();
}

void QoreProgram::parseSetTimeZone(const char* zone) {
    return priv->parseSetTimeZone(zone);
}

QoreValue qore_parse_get_define_value(const QoreProgramLocation* loc, const char* str, QoreString& arg, bool& ok) {
    ok = true;
    char c = arg[0];
    // see if a string is being defined
    if (c == '"' || c == '\'') {
        // make sure the string is terminated in the same way
        char e = arg[arg.strlen() - 1];
        if (c != e || arg.strlen() == 1) {
            parse_error(*loc, "'%s' is defined with an unterminated string; %%define directives must be made on a single line", str);
            ok = false;
            return QoreValue();
        }

        // string is OK, remove quotes
        arg.trim_single_trailing(c);
        arg.trim_single_leading(c);
        size_t len = arg.strlen();
        const QoreEncoding* encoding = arg.getEncoding();
        return new QoreStringNode(arg.giveBuffer(), len, len + 1, encoding);
    }

    const char* p = arg.getBuffer();
    // check for 'true' and 'false'
    if (!strcasecmp(p, "true"))
        return true;
    if (!strcasecmp(p, "false"))
        return false;

    // an empty value is no value, as with %define without one (issue #6564)
    if (!*p) {
        return QoreValue();
    }

    // a number: an optional sign, decimal digits and an optional fraction; anything else, as text after the number
    // (1-2), is an error (issue #6564)
    const char* q = p;
    if (*q == '-' || *q == '+') {
        ++q;
    }
    bool digits = false;
    while (qore_isdigit(*q)) {
        ++q;
        digits = true;
    }
    bool flt = false;
    if (*q == '.') {
        flt = true;
        ++q;
        while (qore_isdigit(*q)) {
            ++q;
            digits = true;
        }
    }
    if (*q || !digits) {
        for (const char* a = p; *a; ++a) {
            if (qore_isalpha(*a)) {
                parse_error(*loc, "'%s' has unquoted alphabetic characters in the value; use quotes (\" or ') to "
                    "define strings", str);
                ok = false;
                return QoreValue();
            }
        }
        parse_error(*loc, "'%s' is defined with an invalid number: '%s'", str, arg.getBuffer());
        ok = false;
        return QoreValue();
    }

    // a number is decimal, also with a leading zero (issue #6530); an integer stays an integer: the two results are
    // not given by one conditional expression, whose type would be double
    if (flt) {
        double d = q_strtod(p);
        if (std::isinf(d)) {
            parse_error(*loc, "'%s' is defined with a number that cannot be represented: '%s'", str, arg.getBuffer());
            ok = false;
            return QoreValue();
        }
        return d;
    }
    errno = 0;
    int64 i = strtoll(p, 0, 10);
    if (errno == ERANGE) {
        parse_error(*loc, "'%s' is defined with a number that cannot be represented: '%s'; integers must be in the "
            "range " QLLD " (MININT) to " QLLD " (MAXINT)", str, arg.getBuffer(), -LLONG_MAX, LLONG_MAX);
        ok = false;
        return QoreValue();
    }
    return i;
}

void QoreProgram::parseDefine(const char* str, QoreValue val) {
   priv->parseDefine(&qoreCommandLineLocation, str, val);
}

void QoreProgram::parseDefine(const char* str, const char* val) {
   priv->parseDefine(&qoreCommandLineLocation, str, new QoreStringNode(val));
}

void QoreProgram::parseCmdLineDefines(const std::map<std::string, std::string> defmap, ExceptionSink& xs, ExceptionSink& ws, int wm) {
   parseCmdLineDefines(xs, ws, wm, defmap);
}

void QoreProgram::parseCmdLineDefines(ExceptionSink& xs, ExceptionSink& ws, int wm, const std::map<std::string, std::string>& defmap) {
    // before the parse switches to the Program, as for any parse (see qore_program_private::parse())
    QoreCallerSandboxHelper caller_sandbox(this, &xs);
    if (xs) {
        return;
    }
    priv->markSandboxedParse();
    ProgramRuntimeParseCommitContextHelper pch(&xs, this);

    if (xs) {
        return;
    }

    if (priv->checkParse(&xs)) {
        return;
    }

    // the sinks are local to this function: they are cleared on every way out (issue #7928)
    qore_program_private::ParseSinkScope sink_scope(*priv);
    priv->startParsing(&xs, &ws, wm);
    sink_scope.arm();

    for (std::map<std::string, std::string>::const_iterator it = defmap.begin(); it != defmap.end(); ++it) {
        const char *str = it->first.c_str();
        const char *val = it->second.c_str();
        QoreString arg(val);
        arg.trim();

        bool ok;
        QoreValue v = qore_parse_get_define_value(&qoreCommandLineLocation, str, arg, ok);
        if (!ok)
            break;
        priv->parseDefine(&qoreCommandLineLocation, str, v);
    }

    priv->parseSink = nullptr;
    priv->warnSink = nullptr;
}

QoreProgram* QoreProgram::programRefSelf() const {
   const_cast<QoreProgram*>(this)->ref();
   return const_cast<QoreProgram*>(this);
}

void QoreProgram::setExternalData(const char* owner, AbstractQoreProgramExternalData* pud) {
   priv->setExternalData(owner, pud);
}

AbstractQoreProgramExternalData* QoreProgram::getExternalData(const char* owner) const {
   return priv->getExternalData(owner);
}

AbstractQoreProgramExternalData* QoreProgram::removeExternalData(const char* owner) {
    // the removal waits until the copies of the data are made, so a copy() must not remove the data it copies
    assert(!ext_data_copy_frames || ext_data_copy_frames->parent != priv);
    return priv->removeExternalData(owner);
}

void QoreProgram::saveObject(QoreObject* obj) {
    priv->saveObject(obj);
}

QoreHashNode* QoreProgram::getGlobalVars() const {
    QoreHashNode* h = priv->getGlobalVars();
    // the process-information variables are external information (qore#7693)
    if (priv->withholdProcessInfo()) {
        for (const Var* v : {priv->argv_var, priv->qore_argv_var, priv->env_var}) {
            if (!v) {
                continue;
            }
            std::string key = std::string("Qore::") + v->getName();
            if (h->existsKey(key.c_str())) {
                // the value replaced is released here, where no lock is held: it is the last reference only if the
                // variable was assigned meanwhile, and then the code of a destructor can run, whose exception is
                // reported, as this function has no caller to raise it to
                ExceptionSink xsink;
                h->takeKeyValue(key.c_str()).discard(&xsink);
                h->setKeyValue(key.c_str(), priv->getRestrictedProcessInfoValue(v), nullptr);
                if (xsink) {
                    xsink.handleExceptions();
                }
            }
        }
    }
    return h;
}

int QoreProgram::setGlobalVarValue(const char* name, QoreValue val, ExceptionSink* xsink) {
   return priv->setGlobalVarValue(name, val, xsink);
}

QoreListNode* QoreProgram::getThreadList() const {
   ReferenceHolder<QoreListNode> rv(new QoreListNode(bigIntTypeInfo), nullptr);
   priv->getThreadList(**rv);
   return rv.release();
}

unsigned QoreProgram::getThreadCount() const {
   return priv->getThreadCount();
}

bool QoreProgram::waitForThreads(ExceptionSink* xsink, int64 timeout_ms, int tid) const {
    if (tid < 0) {
        xsink->raiseException("PROGRAM-THREAD-ERROR", "thread ID must be nonnegative");
        return false;
    }
    AutoLocker al(priv->plock);
    if ((!tid && (priv->tidmap.find(q_gettid()) != priv->tidmap.end() || priv->parse_tid == q_gettid()
                || priv->hasOwnFastEntry(q_gettid())))
            || tid == q_gettid()) {
        xsink->raiseException("PROGRAM-THREAD-ERROR", "cannot wait for the calling thread's Program activity");
        return false;
    }
    // the threads in the Program with a fast entry are waited for as well: new fast entries take the locked path
    // while the thread waits, and the threads that leave one wake it (see qore_program_private::fastEnter())
    qore_program_private::FastEntryWatch fast_watch(*priv);
    auto now = std::chrono::steady_clock::now();
    int64 max_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::time_point::max() - now).count();
    auto deadline = now + std::chrono::milliseconds(timeout_ms > 0 ? std::min(timeout_ms, max_ms) : 0);
    while (tid ? (priv->tidmap.find(tid) != priv->tidmap.end() || priv->fastEntryOfIntern(tid))
            : (priv->thread_count || priv->parse_count || priv->otherFastEntryIntern(-1))) {
        int64 remaining = -1;
        if (timeout_ms >= 0) {
            remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) {
                return false;
            }
        }
        ++priv->thread_waiting;
        int rc = remaining < 0 ? priv->pcond.waitWithInterrupt(&priv->plock, xsink)
            : priv->pcond.waitWithInterrupt(&priv->plock, remaining, xsink);
        --priv->thread_waiting;
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            return false;
        }
    }
    return true;
}

bool QoreProgram::cancelThread(int tid, const char* reason, ExceptionSink* xsink) const {
    if (tid <= 0 || tid == q_gettid()) {
        xsink->raiseException("PROGRAM-THREAD-ERROR", "cannot cancel invalid thread ID %d or the calling thread", tid);
        return false;
    }
    {
        AutoLocker al(priv->plock);
        if (priv->tidmap.find(tid) == priv->tidmap.end() && !priv->fastEntryOfIntern(tid)) {
            return false;
        }
    }
    // Do not hold the Program lock while acquiring the thread registry lock. If the TID was
    // recycled, the cancellation checkpoint rejects the request outside this Program's scope.
    return !thread_list.cancelThread(tid, reason, getProgramId());
}

unsigned QoreProgram::cancelThreads(ExceptionSink* xsink, const char* reason) const {
    std::vector<int> tids;
    {
        // declared before the lock, so that a transition is published after it is released
        ProgramThreadActivityPublisher activity;
        AutoLocker al(priv->plock);
        if (priv->tidmap.find(q_gettid()) != priv->tidmap.end() || priv->hasOwnFastEntry(q_gettid())) {
            xsink->raiseException("PROGRAM-THREAD-ERROR", "cannot cancel all threads from inside the Program");
            return 0;
        }
        // new fast entries take the locked path from before the adoption until the cancellation is published (the
        // watch is released after cancel_new_threads is set), so that a thread that enters the Program meanwhile is
        // counted, and the cancellation lasts until it has left as well
        qore_program_private::FastEntryWatch fast_watch(*priv);
        // the threads in the Program with a fast entry are counted until they leave it, so that the cancellation
        // wave lasts until the Program is idle; new entries take the locked path meanwhile (cancel_new_threads)
        priv->adoptFastEntriesIntern(activity);
#ifdef DEBUG
        // a test checks that new fast entries are closed between the adoption and the publication of the cancellation
        qore_program_private::dbg_cancel_fast_closed.store(priv->fast_closed.load(std::memory_order_seq_cst));
#endif
        unsigned checked = 0;
        for (auto& i : priv->tidmap) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "Program::cancelThreads()")) {
                return 0;
            }
            tids.push_back(i.first);
        }
        priv->cancel_new_threads = !!priv->thread_count;
        priv->updateFastClosedIntern();
    }
    unsigned count = 0;
    unsigned checked = 0;
    for (int tid : tids) {
        if (!(checked++ % 100) && qore_check_cancel(xsink, "Program::cancelThreads()")) {
            return count;
        }
        if (!thread_list.cancelThread(tid, reason, getProgramId())) {
            ++count;
        }
    }
    return count;
}

AbstractQoreProgramExternalData::~AbstractQoreProgramExternalData() {
}

void AbstractQoreProgramExternalData::init() {
}

AbstractQoreProgramExternalDataEx::~AbstractQoreProgramExternalDataEx() {
}

void AbstractQoreProgramExternalDataEx::init(ExceptionSink* xsink) {
}

AbstractQoreProgramExternalData* AbstractQoreProgramExternalDataEx::copy(QoreProgram* pgm) const {
    ExceptionSink xsink;
    AbstractQoreProgramExternalData* rv = qore_ext_data_copy(this, pgm, &xsink);
    // the destructor of the sink reports the exception as unhandled
    return rv;
}

void AbstractQoreProgramExternalDataEx::init() {
    ExceptionSink xsink;
    init(&xsink);
}

void AbstractQoreProgramExternalDataEx::doDeref() {
    ExceptionSink xsink;
    doDeref(&xsink);
}

namespace {
// converts a C++ exception that a legacy callback of AbstractQoreProgramExternalData let escape (issue #6786)
void ext_data_convert_std_exception(const char* func, const std::exception& e, ExceptionSink* xsink) {
    xsink->raiseException("PROGRAM-EXTERNAL-DATA-ERROR", "AbstractQoreProgramExternalData::%s() threw a C++ "
        "exception: %s", func, e.what());
}
}

AbstractQoreProgramExternalData* qore_ext_data_copy(const AbstractQoreProgramExternalData* data, QoreProgram* pgm,
        ExceptionSink* xsink) {
    assert(!*xsink);
    AbstractQoreProgramExternalData* rv;
    if (const AbstractQoreProgramExternalDataEx* ex = dynamic_cast<const AbstractQoreProgramExternalDataEx*>(data)) {
        rv = ex->copy(pgm, xsink);
    } else {
        try {
            rv = data->copy(pgm);
        } catch (AbstractException& e) {
            e.convert(xsink);
            return nullptr;
        } catch (std::exception& e) {
            ext_data_convert_std_exception("copy", e, xsink);
            return nullptr;
        }
    }
    // a copy returned together with an exception is released at once: the copy failed
    if (rv && *xsink) {
        qore_ext_data_deref(rv, xsink);
        return nullptr;
    }
    return rv;
}

void qore_ext_data_init(AbstractQoreProgramExternalData* data, ExceptionSink* xsink) {
    if (AbstractQoreProgramExternalDataEx* ex = dynamic_cast<AbstractQoreProgramExternalDataEx*>(data)) {
        ex->init(xsink);
        return;
    }
    try {
        data->init();
    } catch (AbstractException& e) {
        e.convert(xsink);
    } catch (std::exception& e) {
        ext_data_convert_std_exception("init", e, xsink);
    }
}

void qore_ext_data_deref(AbstractQoreProgramExternalData* data, ExceptionSink* xsink) {
    if (AbstractQoreProgramExternalDataEx* ex = dynamic_cast<AbstractQoreProgramExternalDataEx*>(data)) {
        ex->doDeref(xsink);
        return;
    }
    try {
        data->doDeref();
    } catch (AbstractException& e) {
        e.convert(xsink);
    } catch (std::exception& e) {
        ext_data_convert_std_exception("doDeref", e, xsink);
    }
}

int get_warning_code(const char* str) {
   for (unsigned i = 0; i < NUM_WARNINGS; i++)
      if (!strcasecmp(str, qore_warnings[i]))
         return 1 << i;
   return 0;
}

QoreDebugProgram::QoreDebugProgram(): priv(new qore_debug_program_private(this)) {};

QoreDebugProgram::~QoreDebugProgram() {
   printd(5, "QoreDebugProgram::~QoreDebugProgram() this: %p\n", this);
   delete priv;
}

void QoreDebugProgram::refForCallback() {
   ref();
}

void QoreDebugProgram::derefForCallback(ExceptionSink* xsink) {
   deref(xsink);
}

void QoreDebugProgram::onAttach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
    printd(5, "QoreDebugProgram::onAttach() this: %p\n", this);
    rs = DBG_RS_RUN;
}

void QoreDebugProgram::onDetach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
    printd(5, "QoreDebugProgram::onDetach() this: %p\n", this);
    rs = DBG_RS_DETACH;
}

void QoreDebugProgram::onStep(QoreProgram *pgm, const StatementBlock *blockStatement, const AbstractStatement *statement, unsigned bkptId, int &flow, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onFunctionEnter(QoreProgram *pgm, const StatementBlock *statement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onFunctionExit(QoreProgram *pgm, const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onException(QoreProgram *pgm, const AbstractStatement *statement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onExit(QoreProgram *pgm, const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onDataBreakpoint(QoreProgram* pgm, const AbstractStatement* statement,
        const QoreListNode* hits, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink) {
}

void QoreDebugProgram::onDataBreakpointExpired(QoreProgram* pgm, const QoreListNode* ids, ExceptionSink* xsink) {
}

void QoreDebugProgram::onDataBreakpointForeignChange(QoreProgram* pgm, const AbstractStatement* statement,
        const QoreListNode* hits, ExceptionSink* xsink) {
}

unsigned QoreDebugProgram::addDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink) {
    return priv->addDataBreakpoint(pgm, target, xsink);
}

QoreHashNode* QoreDebugProgram::checkDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target,
        ExceptionSink* xsink) {
    return priv->checkDataBreakpoint(pgm, target, xsink);
}

int QoreDebugProgram::removeDataBreakpoint(QoreProgram* pgm, unsigned id, ExceptionSink* xsink) {
    return priv->removeDataBreakpoint(pgm, id, xsink);
}

int QoreDebugProgram::setDataBreakpointEnabled(QoreProgram* pgm, unsigned id, bool enabled, ExceptionSink* xsink) {
    return priv->setDataBreakpointEnabled(pgm, id, enabled, xsink);
}

QoreListNode* QoreDebugProgram::getDataBreakpoints(QoreProgram* pgm, ExceptionSink* xsink) {
    return priv->getDataBreakpoints(pgm, xsink);
}

void QoreDebugProgram::onWarning(QoreProgram* pgm, const char* err, const char* desc, const QoreHashNode* info,
        ExceptionSink* xsink) {
    // the warning as the runtime wrote it before qore#7789
    qore_stderr_printf("warning: %s\n", desc);
}

void QoreDebugProgram::addProgram(QoreProgram *pgm, ExceptionSink* xsink) {
   printd(5, "QoreDebugProgram::addProgram(), this: %p, pgm: %p\n", this, pgm);
   priv->addProgram(pgm, xsink);
}

void QoreDebugProgram::removeProgram(QoreProgram *pgm) {
   printd(5, "QoreDebugProgram::removeProgram(), this: %p, pgm: %p\n", this, pgm);
   priv->removeProgram(pgm);
}

QoreListNode* QoreDebugProgram::getAllProgramObjects() {
   return priv->getAllProgramObjects();
}

bool QoreDebugProgram::attachThread(QoreProgram* pgm, int tid) const {
   return priv->attachThread(pgm, tid);
}

int QoreDebugProgram::breakProgramThread(QoreProgram *pgm, int tid) const {
   printd(5, "QoreDebugProgram::breakProgramThread(), this: %p, pgm: %p, tid: %d\n", this, pgm, tid);
   return priv->breakProgramThread(pgm, tid);
}

int QoreDebugProgram::setProgramTerminating(QoreProgram* pgm) const {
   printd(5, "QoreDebugProgram::setProgramTerminating(), this: %p, pgm: %p\n", this, pgm);
   return priv->setProgramTerminating(pgm);
}

int QoreDebugProgram::breakProgram(QoreProgram *pgm) const {
   printd(5, "QoreDebugProgram::breakProgram(), this: %p, pgm: %p\n", this, pgm);
   return priv->breakProgram(pgm);
}

void QoreDebugProgram::waitForTerminationAndClear(ExceptionSink* xsink) {
   printd(5, "QoreDebugProgram::waitForTerminationAndClear(), this: %p\n", this);
   priv->waitForTerminationAndClear(xsink);
}

int QoreDebugProgram::getInterruptedCount() {
   return priv->getInterruptedCount();
}

void QoreProgram::assignBreakpoint(QoreBreakpoint *bkpt, ExceptionSink *xsink) {
   priv->assignBreakpoint(bkpt, xsink);
}

void QoreProgram::deleteAllBreakpoints() {
   priv->deleteAllBreakpoints();
}

void QoreProgram::getBreakpoints(QoreBreakpointList_t &bkptList) {
   priv->getBreakpoints(bkptList);
}

void QoreProgram::getStatementBreakpoints(const AbstractStatement* statement, QoreBreakpointList_t &bkptList) {
   priv->getStatementBreakpoints(statement, bkptList);
}

QoreListNode* qore_program_private::findStatementIds(const char* name, int line, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(bigIntTypeInfo), xsink);
    const AbstractStatement* st = getStatementFromIndex(name, line);
    if (!st) {
        return rv.release();
    }
    auto same_str = [](const char* a, const char* b) -> bool {
        return a == b || (a && b && !strcmp(a, b));
    };
    // the start column and the ID of each statement found
    std::vector<std::pair<int, int64>> found;
    {
        const QoreProgramLocation* sloc = st->loc;
        AutoLocker al(&plock);
        for (size_t i = 0; i < statementIds.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "statement search")) {
                return nullptr;
            }
            const AbstractStatement* s = statementIds[i];
            if (!s || !s->loc) {
                continue;
            }
            const QoreProgramLocation* loc = s->loc;
            // another statement of the line is one with a known column
            if (s != st && (loc->start_column < 0 || loc->start_line != sloc->start_line
                    || loc->offset != sloc->offset || !same_str(loc->getFile(), sloc->getFile())
                    || !same_str(loc->getSource(), sloc->getSource()))) {
                continue;
            }
            found.emplace_back(loc->start_column, static_cast<int64>(i + 1));
        }
    }
    std::stable_sort(found.begin(), found.end(),
        [](const std::pair<int, int64>& a, const std::pair<int, int64>& b) { return a.first < b.first; });
    for (const auto& i : found) {
        rv->push(i.second, xsink);
        assert(!*xsink);
    }
    return rv.release();
}

namespace {
//! Collects the calls of the expressions of a statement that a debugger can step into, in the order in which they are
//! evaluated
class StepInTargetCollector {
public:
    StepInTargetCollector(qore_program_private& pgm, ExceptionSink* xsink) : pgm(pgm), xsink(xsink),
            rv(new QoreListNode(hashdeclStepInTargetInfo->getTypeInfo()), xsink) {
    }

    //! Adds the calls of a statement; its blocks are not searched
    void addStatement(const AbstractStatement* st) {
        if (auto* s = dynamic_cast<const ExpressionStatement*>(st)) {
            add(s->getExpression());
        } else if (auto* s = dynamic_cast<const ReturnStatement*>(st)) {
            add(s->getExpression());
        } else if (auto* s = dynamic_cast<const IfStatement*>(st)) {
            add(s->getCond());
        } else if (auto* s = dynamic_cast<const WhileStatement*>(st)) {
            // also a do-while statement
            add(s->getCond());
        } else if (auto* s = dynamic_cast<const ForStatement*>(st)) {
            add(s->getAssignment());
            add(s->getCond());
            add(s->getIterator());
        } else if (auto* s = dynamic_cast<const ForEachStatement*>(st)) {
            add(s->getList());
        } else if (auto* s = dynamic_cast<const SwitchStatement*>(st)) {
            add(s->getSwitchExp());
        } else if (auto* s = dynamic_cast<const ThrowStatement*>(st)) {
            add(s->getArgs());
        }
    }

    QoreListNode* release() {
        return *xsink ? nullptr : rv.release();
    }

private:
    //! the maximum depth of the expressions that are searched; deeper parts of an expression are not
    static constexpr int MaxDepth = 256;

    qore_program_private& pgm;
    ExceptionSink* xsink;
    ReferenceHolder<QoreListNode> rv;
    int depth = 0;

    void addArgs(const QoreParseListNode* parse_args, const QoreListNode* args) {
        if (parse_args) {
            for (size_t i = 0; i < parse_args->size(); ++i) {
                add(parse_args->get(i));
            }
        }
        if (args) {
            ConstListIterator li(args);
            while (li.next()) {
                add(li.getValue());
            }
        }
    }

    //! Adds a call
    /** @param variant the variant of the called code, if known at parse time; builtin code and the code of other
        Programs are not stepped into, so their calls are not added
        @param loc the location of the call
        @param cls the class of a method, if not given by its variant
        @param name the name of the called function or method, nullptr for the call of a call reference
        @param label the label of a call of a call reference
    */
    void addCall(const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc,
            const QoreClass* cls, const char* name, const char* label = nullptr) {
        unsigned long sid = 0;
        if (variant) {
            const UserVariantBase* uvb = variant->getUserVariantBase();
            const StatementBlock* entry = uvb ? uvb->getEntryStatementBlock() : nullptr;
            if (!entry) {
                return;
            }
            // the called code of another Program has no statement ID here
            sid = pgm.getStatementId(entry);
            if (!sid) {
                return;
            }
            // the class of a method, also of a constructor
            if (!cls) {
                if (auto* mvb = dynamic_cast<const MethodVariantBase*>(variant)) {
                    cls = mvb->getClass();
                }
            }
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclStepInTargetInfo, xsink), xsink);
        qore_hash_private* ph = qore_hash_private::get(**h);
        QoreStringNode* str = new QoreStringNode;
        if (name) {
            if (cls) {
                str->sprintf("%s::", cls->getName());
            }
            str->concat(name);
        } else {
            str->concat(label ? label : "<call>");
        }
        ph->setKeyValueIntern("name", str);
        ph->setKeyValueIntern("function", new QoreStringNode(name ? name : ""));
        ph->setKeyValueIntern("statement_id", static_cast<int64>(sid));
        if (loc) {
            ph->setKeyValueIntern("start_line", loc->start_line);
            ph->setKeyValueIntern("end_line", loc->end_line);
            ph->setKeyValueIntern("start_column", loc->start_column);
            ph->setKeyValueIntern("end_column", loc->end_column);
        }
        rv->push(h.release(), xsink);
    }

    void add(const QoreValue& val) {
        const AbstractQoreNode* node = val.getInternalNode();
        if (!node || val.isValue() || depth >= MaxDepth || *xsink) {
            return;
        }
        ++depth;
        addNode(node);
        --depth;
    }

    void addNode(const AbstractQoreNode* node) {
        // a closure is called later, if at all
        if (dynamic_cast<const QoreClosureParseNode*>(node)) {
            return;
        }
        // obj.method(args): the object is evaluated first, then the arguments
        if (auto* dot = dynamic_cast<const QoreDotEvalOperatorNode*>(node)) {
            add(dot->getExpression());
            const MethodCallNode* call = dot->getMethodCall();
            if (call) {
                addArgs(call->getParseArgs(), call->getArgs());
                addCall(call->getVariant(), dot->loc, call->getClass(), call->getName());
            }
            return;
        }
        if (auto* call = dynamic_cast<const ScopedObjectCallNode*>(node)) {
            addArgs(call->getParseArgs(), call->getArgs());
            addCall(call->getVariant(), call->loc, nullptr, "constructor");
            return;
        }
        // a declaration that creates an object: "C c(args)"
        if (auto* vrn = dynamic_cast<const VarRefNewObjectNode*>(node)) {
            if (vrn->isObjectConstruct()) {
                addArgs(vrn->getParseArgs(), vrn->getArgs());
                addCall(vrn->getVariant(), vrn->loc, QoreTypeInfo::getUniqueReturnClass(vrn->getTypeInfo()),
                    "constructor");
            }
            return;
        }
        if (auto* call = dynamic_cast<const AbstractMethodCallNode*>(node)) {
            addArgs(call->getParseArgs(), call->getArgs());
            addCall(call->getVariant(), call->loc, call->getClass(), call->getName());
            return;
        }
        if (auto* call = dynamic_cast<const AbstractFunctionCallNode*>(node)) {
            addArgs(call->getParseArgs(), call->getArgs());
            // a function whose variant is chosen at runtime is stepped into only if it has user code
            if (!call->getVariant()) {
                auto* fc = qore_get_function_call_node(call);
                const QoreFunction* f = fc ? fc->getFunction() : nullptr;
                if (f && !f->hasUser()) {
                    return;
                }
            }
            addCall(call->getVariant(), call->loc, nullptr, call->getName());
            return;
        }
        // the called code is only known at runtime
        if (auto* call = dynamic_cast<const CallReferenceCallNode*>(node)) {
            add(call->getExp());
            addArgs(call->getParseArgs(), call->getArgs());
            const AbstractQoreNode* exp = call->getExp().getInternalNode();
            auto* var = dynamic_cast<const VarRefNode*>(exp);
            addCall(nullptr, call->loc, nullptr, nullptr, var ? var->getName() : nullptr);
            return;
        }
        if (auto* op = dynamic_cast<const QoreQuestionMarkOperatorNode*>(node)) {
            for (unsigned i = 0; i < 3; ++i) {
                add(op->get(i));
            }
            return;
        }
        // also the [] and the {} operators
        if (auto* op = dynamic_cast<const QoreBinaryOperatorNode<>*>(node)) {
            add(op->getLeft());
            add(op->getRight());
            return;
        }
        if (auto* op = dynamic_cast<const QoreBinaryOperatorNode<LValueOperatorNode>*>(node)) {
            add(op->getLeft());
            add(op->getRight());
            return;
        }
        if (auto* op = dynamic_cast<const QoreSingleExpressionOperatorNode<>*>(node)) {
            add(op->getExp());
            return;
        }
        if (auto* op = dynamic_cast<const QoreSingleExpressionOperatorNode<LValueOperatorNode>*>(node)) {
            add(op->getExp());
            return;
        }
        if (auto* l = dynamic_cast<const QoreParseListNode*>(node)) {
            for (const QoreValue& v : l->getValues()) {
                add(v);
            }
            return;
        }
        if (auto* l = dynamic_cast<const QoreListNode*>(node)) {
            ConstListIterator li(l);
            while (li.next()) {
                add(li.getValue());
            }
            return;
        }
        if (auto* h = dynamic_cast<const QoreParseHashNode*>(node)) {
            const auto& keys = h->getKeys();
            const auto& values = h->getValues();
            for (size_t i = 0; i < keys.size(); ++i) {
                add(keys[i]);
                if (i < values.size()) {
                    add(values[i]);
                }
            }
            return;
        }
        // other expressions make no calls that are known at parse time, or their calls are not searched
    }
};
}

const StatementBlock* qore_program_private::getBlockFromIndex(const char* file, int line, int end_line) {
    if (!file) {
        return nullptr;
    }
    AutoLocker al(&plock);
    std::tuple<std::string, int, int> key(file, line, end_line);
    auto ci = blockIndexCache.find(key);
    if (ci != blockIndexCache.end()) {
        return ci->second;
    }
    const StatementBlock* rv = nullptr;
    int rv_lines = -1;
    for (const AbstractStatement* s : statementIds) {
        const StatementBlock* b = dynamic_cast<const StatementBlock*>(s);
        if (!b || !b->loc || b->loc->start_line + b->loc->offset != line || !b->loc->getFile()
            || strcmp(b->loc->getFile(), file)) {
            continue;
        }
        // the block with the given lines
        if (end_line >= 0 && b->loc->end_line + b->loc->offset == end_line) {
            rv = b;
            break;
        }
        // otherwise the innermost block, which has the fewest lines, as for the code of an AOT program, whose
        // statement index has one entry for each line that a statement starts at, as a block, so a block that starts
        // at the line of its first statement is the entry of that statement
        int lines = b->loc->end_line - b->loc->start_line;
        if (rv_lines < 0 || lines < rv_lines) {
            rv = b;
            rv_lines = lines;
        }
    }
    {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        blockIndexCache[key] = rv;
    }
    return rv;
}

QoreListNode* qore_program_private::getStepInTargets(int64 statement_id, ExceptionSink* xsink) {
    const AbstractStatement* st = resolveStatementId(statement_id);
    if (!st) {
        xsink->raiseException("PROGRAM-STATEMENT-ERROR", "cannot resolve statement id from (" QLLD ")",
            statement_id);
        return nullptr;
    }
    StepInTargetCollector collector(*this, xsink);
    collector.addStatement(st);
    return collector.release();
}

AbstractStatement* QoreProgram::findStatement(const char* fileName, int line) const {
   return priv->getStatementFromIndex(fileName, line);
}

AbstractStatement* QoreProgram::findFunctionStatement(const char* functionName, const QoreListNode* params, ExceptionSink* xsink) const {
    const AbstractQoreFunctionVariant* uv = runtimeFindCall(functionName, params, xsink);
    if (!uv)
        return nullptr;
    const UserVariantBase* uvb = uv->getUserVariantBase();
    //printd(5, "QoreProgram::findFunctionStatement() '%s' -> %p\n", functionName, uvb);
    if (!uvb)
        return nullptr;
    return uvb->getEntryStatementBlock();
}

unsigned long QoreProgram::getStatementId(const AbstractStatement* statement) const {
   return priv->getStatementId(statement);
}

AbstractStatement* QoreProgram::resolveStatementId(unsigned long statementId) const {
   return priv->resolveStatementId(statementId);
}

QoreHashNode* QoreProgram::getSourceFileNames(ExceptionSink* xsink) const {
   return priv->getSourceFileNames(xsink);
}

QoreHashNode* QoreProgram::getSourceLabels(ExceptionSink* xsink) const {
   return priv->getSourceLabels(xsink);
}

qore_program_id_t QoreProgram::getProgramId() const {
   return priv->getProgramId();
}

QoreProgram* QoreProgram::resolveProgramId(qore_program_id_t programId) {
   return qore_program_private::resolveProgramId(programId);
}

void QoreProgram::registerQoreObject(QoreObject *o, ExceptionSink* xsink) const {
}

void QoreProgram::unregisterQoreObject(QoreObject *o, ExceptionSink* xsink) const {
}

QoreObject* QoreProgram::findQoreObject() const {
   return nullptr;
}

QoreObject* QoreProgram::getQoreObject(QoreProgram* pgm) {
    return qore_program_private::getProgramControl(pgm);
}

void qore_program_private::cleanupAllPrograms(ExceptionSink* xsink) {
    if (!qore_shutdown.load(std::memory_order_relaxed)) {
        return;
    }

    std::vector<QoreProgram*> programs;
    {
        QoreAutoRWReadLocker al(&lck_programMap);
        programs.reserve(programid_to_program_map.size());
        for (auto& i : programid_to_program_map) {
            // a registered Program has references; a reference is taken with the registry lock held, so that the
            // Program cannot be destroyed during the iteration
            i.second->ref();
            programs.push_back(i.second);
        }
    }

    for (QoreProgram* p : programs) {
        // waitForTerminationAndDeref does cleanup and one deref
        p->waitForTerminationAndDeref(xsink);
        // Deref for the extra reference we added
        p->deref(xsink);
    }
}

QoreListNode* QoreProgram::getAllQoreObjects(ExceptionSink* xsink) {
    return qore_program_private::getAllQoreObjects(xsink);
}

bool QoreProgram::checkAllowDebugging(ExceptionSink* xsink) {
   return priv->checkAllowDebugging(xsink);
}

void QoreProgram::setSandboxManager(QoreSandboxManager* sm) {
    // a standard descriptor that the process has closed is reopened on the null device before the Program's code can
    // be sandboxed, so that no descriptor that sandboxed code creates takes its number (qore#8347; see
    // qore_refill_standard_descriptors(), and Program::setSandboxManager() in QC_Program.qpp for Qore code).  This
    // variant reports no error: if a descriptor cannot be reopened, the Program's code is also governed by the manager
    // that denies every policy access, so that it cannot create the descriptors that a policy governs
    if (sm) {
        // created first, so that std::bad_alloc leaves the Program as it was
        qore_sandbox_prepare_deny_all();
        ExceptionSink refill_xsink;
        if (qore_refill_standard_descriptors(&refill_xsink)) {
            refill_xsink.clear();
            // before the manager is set, so that the code is never governed by the manager alone
            priv->addDenyAllSandbox();
            // the manager is set: no descriptor that the library creates from now on takes a standard descriptor
            // number (qore#8533)
            qore_standard_descriptors_reserved.store(true);
        }
    }
    // the C++ API sets a manager that governs the Program's code alone (see qore_program_private::own_manager_additive)
    priv->setOwnSandboxManager(sm, false, false);
}

int QoreProgram::setSandboxManager(QoreSandboxManager* sm, ExceptionSink* xsink) {
    assert(xsink);
    // see setSandboxManager(QoreSandboxManager*); a standard descriptor that cannot be reopened is reported, and the
    // Program gets no manager, as with Program::setSandboxManager() (qore#8347); the C++ API makes no check of the
    // caller's permission to replace the manager
    try {
        if (priv->setOwnSandboxManager(sm, false, false, xsink)) {
            return -1;
        }
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "QoreProgram::setSandboxManager()");
        return -1;
    }
    return 0;
}

const AbstractQoreFunctionVariant* QoreProgram::runtimeFindCall(const char* name, const QoreListNode* params, ExceptionSink* xsink) const {
   return priv->runtimeFindCall(name, params, xsink);
}

QoreListNode* QoreProgram::runtimeFindCallVariants(const char* name, ExceptionSink* xsink) const {
   return priv->runtimeFindCallVariants(name, xsink);
}

const QoreClass* QoreProgram::findClass(const char* cls_path, ExceptionSink* xsink) const {
    return priv->runtimeFindClass(cls_path, xsink);
}

class_vec_t QoreProgram::findAllClassesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllClassesRegex(pattern, re_opts, xsink);
}

hashdecl_vec_t QoreProgram::findAllHashDeclsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllHashDeclsRegex(pattern, re_opts, xsink);
}

func_vec_t QoreProgram::findAllFunctionsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllFunctionsRegex(pattern, re_opts, xsink);
}

ns_vec_t QoreProgram::findAllNamespacesRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllNamespacesRegex(pattern, re_opts, xsink);
}

gvar_vec_t QoreProgram::findAllGlobalVarsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllGlobalVarsRegex(pattern, re_opts, xsink);
}

const_vec_t QoreProgram::findAllNamespaceConstantsRegex(const QoreString& pattern, int re_opts, ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllNamespaceConstantsRegex(pattern, re_opts, xsink);
}

const QoreExternalFunction* QoreProgram::findFunction(const char* path) const {
    const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(*priv->RootNS, path);
    return reinterpret_cast<const QoreExternalFunction*>(fe ? fe->getFunction() : nullptr);
}

const QoreExternalFunction* QoreProgram::findFunction(const char* path, const QoreNamespace*& pns) const {
    const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(*priv->RootNS, path);
    if (!fe) {
        pns = nullptr;
        return nullptr;
    }
    pns = fe->getNamespace()->ns;
    return reinterpret_cast<const QoreExternalFunction*>(fe->getFunction());
}

func_ns_vec_t QoreProgram::findAllFunctionsRegexNs(const QoreString& pattern, int re_opts,
        ExceptionSink* xsink) const {
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindAllFunctionsRegexNs(pattern, re_opts, xsink);
}

template <bool Native>
const TypedHashDecl* qore_program_private::findHashDeclImpl(const char* path, const QoreNamespace*& pns) const {
    pns = nullptr;

    if (parsing_in_progress || parse_commit_in_progress) {
        TypedHashDecl* hd = qore_root_ns_private::parseTryFindHashDecl(*RootNS, path);
        if (hd) {
            pns = hd->getNamespace();
            return hd;
        }
    }

    const qore_ns_private* pns_priv;
    const TypedHashDecl* th;
    if constexpr (Native) {
        th = qore_root_ns_private::runtimeFindHashDecl(*RootNS, path, pns_priv);
    } else {
        th = qore_root_ns_private::runtimeFindHashDeclByPath(*RootNS, path, pns_priv);
    }
    if (th) {
        pns = pns_priv->ns;
    }
    return th;
}

const TypedHashDecl* QoreProgram::findHashDecl(const char* path, const QoreNamespace*& pns) const {
    return priv->findHashDeclImpl<true>(path, pns);
}

const TypedHashDecl* qore_program_private::findHashDeclCanonical(const char* path, const QoreNamespace*& pns) const {
    return findHashDeclImpl<false>(path, pns);
}

template <bool Native>
const QoreEnumDecl* qore_program_private::findEnumImpl(const char* path, const QoreNamespace*& pns) const {
    pns = nullptr;

    if (parsing_in_progress || parse_commit_in_progress) {
        const QoreEnumDecl* e = qore_root_ns_private::parseTryFindEnum(*RootNS, path);
        if (e) {
            pns = e->getNamespace();
            return e;
        }
    }

    const qore_ns_private* pns_priv;
    const QoreEnumDecl* e;
    if constexpr (Native) {
        e = qore_root_ns_private::runtimeFindEnum(*RootNS, path, pns_priv);
    } else {
        e = qore_root_ns_private::runtimeFindEnumByPath(*RootNS, path, pns_priv);
    }
    if (e) {
        pns = pns_priv->ns;
    }
    return e;
}

const QoreEnumDecl* QoreProgram::findEnum(const char* path, const QoreNamespace*& pns) const {
    return priv->findEnumImpl<true>(path, pns);
}

const QoreEnumDecl* qore_program_private::findEnumCanonical(const char* path, const QoreNamespace*& pns) const {
    return findEnumImpl<false>(path, pns);
}

// issue #1796: include a non-const variant for binary modules
QoreNamespace* QoreProgram::findNamespace(const QoreString& path) {
    if (path == "::") {
        return priv->RootNS;
    }
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindNamespace(path);
}

const QoreNamespace* QoreProgram::findNamespace(const QoreString& path) const {
    if (path == "::") {
        return priv->RootNS;
    }
    return qore_root_ns_private::get(*priv->RootNS)->runtimeFindNamespace(path);
}

const QoreExternalGlobalVar* QoreProgram::findGlobalVar(const char* path, const QoreNamespace*& pns) const {
    const qore_ns_private* pns_priv;
    Var* var = qore_root_ns_private::runtimeFindGlobalVar(*priv->RootNS, path, pns_priv);
    if (var) {
        pns = pns_priv->ns;
    }
    return reinterpret_cast<const QoreExternalGlobalVar*>(var);
}

const QoreExternalConstant* QoreProgram::findNamespaceConstant(const char* path, const QoreNamespace*& pns) const {
    const qore_ns_private* pns_priv;
    const ConstantEntry* con = qore_root_ns_private::runtimeFindNamespaceConstant(*priv->RootNS, path, pns_priv);
    if (con) {
        pns = pns_priv->ns;
    }
    return reinterpret_cast<const QoreExternalConstant*>(con);
}

int QoreProgram::issueModuleCmd(const char* module, const char* cmd, ExceptionSink* xsink) {
    QMM.issueRuntimeCmd(module, this, cmd, xsink);
    return *xsink ? -1 : 0;
}

// never destroyed: code run at exit can use them (qore#8518)
static QoreNeverDestroyed<QoreRWLock> QoreBreakpoint_lck_breakpoint_storage;
QoreRWLock& QoreBreakpoint::lck_breakpoint = QoreBreakpoint_lck_breakpoint_storage.value;
// the breakpoint list can be used in a child process created with fork() (see QoreForkHandlers.h)
QoreRWLock& qore_program_private::getBreakpointLockForFork() {
    return QoreBreakpoint::lck_breakpoint;
}

static QoreNeverDestroyed<QoreForkRWLock> breakpoint_fork_handler(qore_program_private::getBreakpointLockForFork(),
    QFLR_LEAF, "breakpoints");
static QoreNeverDestroyed<bkp_list_t> QoreBreakpoint_breakpointList_storage;
bkp_list_t& QoreBreakpoint::breakpointList = QoreBreakpoint_breakpointList_storage.value;
unsigned QoreBreakpoint::breakpointIdCounter = 1;

unsigned qore_breakpoint_ops::allocateBreakpointId() {
    QoreAutoRWWriteLocker al(&QoreBreakpoint::lck_breakpoint);
    return QoreBreakpoint::breakpointIdCounter++;
}

void qore_breakpoint_ops::unassignAllStatementsImpl(QoreBreakpoint* b) {
    for (std::list<AbstractStatement*>::iterator it = b->statementList.begin(); it != b->statementList.end(); ++it) {
        (*it)->unassignBreakpoint(b);
    }
    b->statementList.clear();
}

QoreBreakpoint& QoreBreakpoint::operator=(const QoreBreakpoint& other) {
    qore_program_private* other_pgm = other.getPgm();
    QoreAutoRWReadLocker al(other_pgm ? &other_pgm->lck_breakpoint : nullptr);
    enabled = other.enabled;
    policy = other.policy;
    pgm = other_pgm;
    statementList = other.statementList;
    tidMap = other.tidMap;

    return *this;
}

QoreBreakpoint::QoreBreakpoint(): pgm(nullptr), enabled(false), policy(BKP_PO_NONE) {
    QoreAutoRWWriteLocker al(&QoreBreakpoint::lck_breakpoint);
    QoreBreakpoint::breakpointList.push_back(this);
    breakpointId = breakpointIdCounter++;
}

QoreBreakpoint::QoreBreakpoint(const QoreBreakpoint& other) : QoreBreakpoint() {
    // a new breakpoint with its own ID, which is not assigned to a Program or to statements
    qore_program_private* other_pgm = other.getPgm();
    QoreAutoRWReadLocker al(other_pgm ? &other_pgm->lck_breakpoint : nullptr);
    enabled = other.enabled;
    policy = other.policy;
    tidMap = other.tidMap;
}

void QoreBreakpoint::deref(ExceptionSink* xsink) {
    deref();
}

void QoreBreakpoint::deref() {
    // a reference that is not the last one is released without the lock of the list of all breakpoints
    int r = references.load(std::memory_order_relaxed);
    while (r > 1) {
        if (references.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return;
        }
    }
    // the last reference: the breakpoint leaves the list as its count reaches zero, with the lock held, where
    // getReferencedBreakpoint() takes its references, so the list never holds a breakpoint without references
    {
        QoreAutoRWWriteLocker al(&lck_breakpoint);
        if (!ROdereference()) {
            return;
        }
        breakpointList.remove(this);
    }
    delete this;
}

QoreBreakpoint::~QoreBreakpoint() {
    // the breakpoint left the list of all breakpoints with its last reference (see deref())
    if (qore_program_private* p = getPgm()) {
        QoreAutoRWWriteLocker al(&p->lck_breakpoint);
        // fork() waits for the change (see qore_program_private_base::recordLock())
        std::lock_guard<std::mutex> rl(p->threadContainerLock());
        p->breakpointList.remove(this);
        qore_breakpoint_ops(this).unassignAllStatements();
    } else {
        qore_breakpoint_ops(this).unassignAllStatements();
    }
}

// lck_breakpoint lock should be acquired
bool qore_breakpoint_ops::isStatementAssignedImpl(QoreBreakpoint* b, const AbstractStatement *statement) {
    return std::find(b->statementList.begin(), b->statementList.end(), statement) != b->statementList.end();
}

bool QoreBreakpoint::checkBreak() const {
    if (!enabled)
        return false;
    switch (policy) {
    case BKP_PO_NONE:
        return true;
    case BKP_PO_ACCEPT:
        return tidMap.find(q_gettid()) != tidMap.end();
    case BKP_PO_REJECT:
        return tidMap.find(q_gettid()) == tidMap.end();
    default:
        return false;
    }
}

bool qore_breakpoint_ops::checkPgmImpl(QoreBreakpoint* b, ExceptionSink* xsink) {
    if (b->getPgm()) {
        return true;
    } else {
        if (xsink) {
            xsink->raiseException("BREAKPOINT-ERROR", "QoreProgram is not assigned");
        }
        return false;
    }
}

void QoreBreakpoint::assignProgram(QoreProgram *new_pgm, ExceptionSink* xsink) {
    if (new_pgm) {
        new_pgm->assignBreakpoint(this, xsink);
    } else {
        if (qore_program_private* p = getPgm()) {
            QoreAutoRWWriteLocker al(&p->lck_breakpoint);
            {
                // fork() waits for the change (see qore_program_private_base::recordLock()); not held while the
                // breakpoint is released, which takes the lock of all breakpoints
                std::lock_guard<std::mutex> rl(p->threadContainerLock());
                p->breakpointList.remove(this);
                qore_breakpoint_ops(this).unassignAllStatements();
            }
            pgm = nullptr;
            deref();
        }
    }
}

QoreProgram* QoreBreakpoint::getProgram() const {
    qore_program_private* p = getPgm();
    return p ? p->pgm : nullptr;
}

QoreProgram* qore_breakpoint_ops::getReferencedProgramImpl(QoreBreakpoint* b) {
    // the Program of the breakpoint is read with the registry lock held: a Program unassigns its breakpoints when its
    // last reference is released and when it is destroyed, before it takes the registry lock to leave the set of
    // instances, so a Program read here exists until the lock is released, and it has references if it is still
    // registered
    QoreAutoRWReadLocker al(&qore_program_private::lck_programMap);
    qore_program_private* p = b->getPgm();
    if (!p || !qore_program_private::isRegisteredIntern(p->pgm)) {
        return nullptr;
    }
    p->pgm->ref();
    return p->pgm;
}

void QoreBreakpoint::assignStatement(AbstractStatement* statement, ExceptionSink* xsink) {
    if (qore_breakpoint_ops(this).checkPgm(xsink)) {
        QoreAutoRWWriteLocker al(&getPgm()->lck_breakpoint);
        if (getPgm()->isBreakpointRegistered(this)) {
            if (statement && !qore_breakpoint_ops(this).isStatementAssigned(statement)) {
                // fork() waits for the change (see qore_program_private_base::recordLock())
                std::lock_guard<std::mutex> rl(getPgm()->threadContainerLock());
                statementList.push_back(statement);
                statement->assignBreakpoint(this);
            }
        }
    }
}

void QoreBreakpoint::unassignStatement(AbstractStatement* statement, ExceptionSink* xsink) {
    if (qore_breakpoint_ops(this).checkPgm(xsink)) {
        QoreAutoRWWriteLocker al(&getPgm()->lck_breakpoint);
        if (getPgm()->isBreakpointRegistered(this)) {
            if (statement && qore_breakpoint_ops(this).isStatementAssigned(statement)) {
                std::lock_guard<std::mutex> rl(getPgm()->threadContainerLock());
                statementList.remove(statement);
                statement->unassignBreakpoint(this);
            }
        }
    }
}

void QoreBreakpoint::getStatements(AbstractStatementList_t &statList, ExceptionSink* xsink) {
    statList.clear();
    QoreAutoRWReadLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    for (AbstractStatementList_t::iterator it = statementList.begin(); it != statementList.end(); ++it) {
        statList.push_back(*it);
    }
}

QoreListNode* QoreBreakpoint::getStatementIds(ExceptionSink* xsink) {
    QoreAutoRWReadLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    ReferenceHolder<QoreListNode> l(new QoreListNode(bigIntTypeInfo), xsink);
    for (AbstractStatementList_t::iterator it = statementList.begin(); it != statementList.end(); ++it) {
        (*l)->push(getPgm()->getStatementId(*it), nullptr);
    }
    return l.release();
}

AbstractStatement* QoreBreakpoint::resolveStatementId(unsigned long statementId, ExceptionSink* xsink) const {
    AbstractStatement *s = nullptr;
    if (qore_breakpoint_ops(this).checkPgm(xsink)) {
        s = getPgm()->resolveStatementId(statementId);
        if (!s) {
            if (xsink) {
                xsink->raiseException("BREAKPOINT-ERROR", "Cannot resolve statement (%lu)", statementId);
            }
        }
    }
    return s;
}

void QoreBreakpoint::getThreadIds(TidList_t &tidList, ExceptionSink* xsink) {
    tidList.clear();
    QoreAutoRWReadLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    for (TidMap_t::iterator it = tidMap.begin(); it != tidMap.end(); ++it) {
        for (int j = 0; j < it->second; j++) {
            tidList.push_back(it->first+j);
        }
    }
}

void QoreBreakpoint::setThreadIds(TidList_t tidList, ExceptionSink* xsink) {
    QoreAutoRWWriteLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    tidList.sort();  // or create copy not to sort argument list ?
    // the thread IDs of a breakpoint are changed under the stripe lock of the breakpoint (see
    // qore_program_private_base::recordLock())
    std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
    tidMap.clear();
    TidList_t::iterator it = tidList.begin();
    while (it != tidList.end()) {
        int tid = *it;
        int cnt = 1;
        ++it;
        while (it != tidList.end()) {
            if (tid + cnt != *it) break;
            ++it;
            cnt++;
        }
        //printd(5, "QoreBreakpoint::setThreadIds(), tid: %d, cnt: %d\n", tid, cnt);
        tidMap.insert(TidMap_t::value_type(tid, cnt));
    }
}

void QoreBreakpoint::addThreadId(int tid, ExceptionSink* xsink) {
    QoreAutoRWWriteLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    // see setThreadIds()
    std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
    if (!tidMap.empty()) {
        TidMap_t::iterator it2 = tidMap.upper_bound(tid);
        if (it2 != tidMap.begin()) {
            TidMap_t::iterator it = it2;
            --it;
            if ((tid >= it->first && tid < it->first + it->second) ) {
                // already exists
                return;
            }
            if (tid == it->first + it->second) {
                // extend existing range
                it->second++;
                if (it2 != tidMap.end() && tid == it2->first - 1) {
                    // join
                    it->second += it2->second;
                    tidMap.erase(it2);
                }
                return;
            }
        }
        if (it2 != tidMap.end() && tid == it2->first - 1) {
            // extend lower bound
            tidMap.insert(TidMap_t::value_type(it2->first - 1, it2->second + 1));
            tidMap.erase(it2);
            return;
        }
    }
    tidMap.insert(TidMap_t::value_type(tid, 1));
}

void QoreBreakpoint::removeThreadId(int tid, ExceptionSink* xsink) {
    QoreAutoRWWriteLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    // see setThreadIds()
    std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
    if (!tidMap.empty()) {
        TidMap_t::iterator it = tidMap.upper_bound(tid);
        if (it != tidMap.begin()) {
            --it;  // we can iterate from end() as well
            if (tid >= it->first && tid < it->first + it->second) {
                if (tid == it->first) {
                    tidMap.insert(TidMap_t::value_type(it->first + 1, it->second - 1));
                    tidMap.erase(it);
                } else if (tid == it->first + it->second - 1) {
                    it->second--;
                } else {
                    tidMap.insert(TidMap_t::value_type(tid + 1, it->first + it->second - tid - 1));
                    it->second = tid - it->first;
                }
            }
        }
    }
}

bool QoreBreakpoint::isThreadId(int tid, ExceptionSink* xsink) {
    QoreAutoRWReadLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    //printd(5, "QoreBreakpoint::isThreadId(%d), tidMap.empty()==%d\n", tid, tidMap.empty());
    if (!tidMap.empty()) {
        TidMap_t::iterator it = tidMap.upper_bound(tid);
        if (it != tidMap.begin()) {
            --it;  // we can iterate from end() as well
            //printd(5, "QoreBreakpoint::isThreadId(%d), it.tid: %d, it.cnt: %d\n", tid, it->first, it->second);
            return (tid >= it->first && tid < it->first + it->second);
        }
        //printd(5, "QoreBreakpoint::isThreadId(%d), it@begin()\n", tid);
    }
    return false;
}

void QoreBreakpoint::clearThreadIds(ExceptionSink* xsink) {
    QoreAutoRWWriteLocker al(getPgm() ? &getPgm()->lck_breakpoint : nullptr);
    // see setThreadIds()
    std::lock_guard<std::mutex> rl(qore_program_private_base::recordLock(this));
    tidMap.clear();
}

unsigned QoreBreakpoint::getBreakpointId() const {
    return breakpointId;
}

QoreBreakpoint* qore_breakpoint_ops::getReferencedBreakpoint(unsigned breakpointId) {
    QoreAutoRWReadLocker al(&QoreBreakpoint::lck_breakpoint);
    for (QoreBreakpoint* b : QoreBreakpoint::breakpointList) {
        if (b->breakpointId == breakpointId) {
            b->ref();
            return b;
        }
    }
    return nullptr;
}

QoreBreakpoint* QoreBreakpoint::resolveBreakpointId(unsigned breakpointId) {
    QoreAutoRWReadLocker al(&QoreBreakpoint::lck_breakpoint);
    for (bkp_list_t::const_iterator i = QoreBreakpoint::breakpointList.begin();
            i != QoreBreakpoint::breakpointList.end(); i++) {
        if ((*i)->breakpointId == breakpointId)
            return *i;
    }
    return nullptr;
}

QoreObject* QoreBreakpoint::getQoreObject() {
    // the object holds its own reference; objects are not cached, as a cached object could be found after its last
    // reference had been released and while it was being destroyed
    ref();
    return new QoreObject(QC_BREAKPOINT, ::getProgram(), this);
}

void QoreBreakpoint::setQoreObject(QoreObject *n_qo) {
}

//! the state of a QoreExternalProgramContextHelper: the record of the lent Program call, then the entry, which is left
//! before the record is removed
class QoreExternalProgramContextPriv {
public:
    //! records the entry as a lent Program call if the code that makes it may not read external information, then
    //! enters the Program
    /** The record is decided in the context of the code that makes the entry, before it switches to the Program, as
        Program::callFunction() decides it; in the library, so that every binary module that enters another Program
        with this helper (the reflection module's entries, also of a module built before the record was made by the
        module: qore#8670) makes it.  In a process where no Program ever had a restriction, nothing can be lent and
        nothing is allocated.  The record raises nothing into \a xsink, which can already hold an exception (an entry
        made by a destructor that runs while an exception propagates): a record that cannot be made ends the process
        (ExceptionSink::outOfMemory()), so no entry is made without it.
    */
    DLLLOCAL QoreExternalProgramContextPriv(ExceptionSink* xsink, QoreProgram* pgm) : lent_info(pgm, xsink) {
        // a C++ exception of the entry propagates to the C++ code that enters the Program, once the thread is as it
        // was (issue #6198); the interpreter's entries raise it as a Qore exception instead (issue #6255)
        pch.setRethrow(xsink, pgm, true);
    }

private:
    //! the record of the lent Program call, if made; declared first, so that it is removed after the entry is left
    QoreLentProgramInfoHelper lent_info;
    //! the entry
    ProgramThreadCountContextHelper pch;
};

QoreExternalProgramContextHelper::QoreExternalProgramContextHelper(ExceptionSink* xsink, QoreProgram* pgm)
        : priv(new QoreExternalProgramContextPriv(xsink, pgm)) {
}

QoreExternalProgramContextHelper::~QoreExternalProgramContextHelper() {
    delete priv;
}

bool qore_program_thread_entry_pending(const QoreProgram* pgm) {
    return pgm && thread_entry_pending(pgm);
}

class QoreExternalProgramCallContextHelperPriv : ProgramCallContextHelper {
public:
    DLLLOCAL QoreExternalProgramCallContextHelperPriv(QoreProgram* pgm) : ProgramCallContextHelper(pgm) {
    }
};

QoreExternalProgramCallContextHelper::QoreExternalProgramCallContextHelper(QoreProgram* pgm) : priv(new QoreExternalProgramCallContextHelperPriv(pgm)) {
}

QoreExternalProgramCallContextHelper::~QoreExternalProgramCallContextHelper() {
    delete priv;
}

// exit hooks: code that the library calls before it waits for the threads of the process, or of a Program being
// deleted, to end; see qore_register_exit_hook()
namespace {
struct QoreExitHook {
    //! the hook's ID, which also orders the hooks: they run in the reverse order of their registration
    int64 id;
    //! the Program whose code registered the hook, with a dependency reference (QoreProgram::depRef())
    /** The reference keeps the Program's memory while the hook is taken out of the registry to run; it does not keep
        the Program from being deleted, which runs the Program's hooks that are still registered
    */
    QoreProgram* pgm;
    //! the hook; referenced
    ResolvedCallReferenceNode* code;
    //! the run-time parse options of the code that registered the hook, which the hook runs with (qore#6208)
    /** A hook that is a call reference to builtin code sets no options of its own, and the thread that runs the hooks
        (the one that deletes the Program, or the main thread at the end of the process) has its own
    */
    QoreThreadRuntimeParseOptions po;

    //! Releases the hook's references; called without the registry lock
    void release(ExceptionSink* xsink) {
        // the options' references to Programs are released here, not when the object is overwritten or destroyed
        // with the registry lock held (qore#6208)
        po = QoreThreadRuntimeParseOptions();
        code->deref(xsink);
        pgm->depDeref();
    }
};

//! guards the hooks; never held while a hook runs or a reference is released
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> exit_hook_lock_storage;
std::mutex& exit_hook_lock = exit_hook_lock_storage.value;
//! the hooks registered, in registration order
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::vector<QoreExitHook>> exit_hooks_storage;
std::vector<QoreExitHook>& exit_hooks = exit_hooks_storage.value;
//! the last hook ID assigned
int64 exit_hook_seq = 0;
//! set when the hooks of the process have started to run: no hook can be registered afterwards
bool exit_hooks_closed = false;
//! the system threads (qore_start_system_thread()) being started outside the lock
/** The hooks do not start to run while one is being started, so that the hook that stops it runs after it exists
*/
int system_threads_starting = 0;
//! signalled when the last system thread being started has been started
/** never destroyed, like the lock and the fork handler that recreates it in a child process (qore#8458)
*/
static QoreNeverDestroyed<std::condition_variable> exit_hook_cond_storage;
static std::condition_variable& exit_hook_cond = exit_hook_cond_storage.value;

//! The fork handler of the exit hook registry, a leaf lock: its holders take no other registered lock
/** In the child, the threads that were starting system threads are gone with their reservations
*/
class QoreExitHookForkHandler : public QoreForkHandler {
public:
    QoreExitHookForkHandler() : QoreForkHandler(QFLR_LEAF, "exit_hooks") {
    }

    void prepare() noexcept override {
        exit_hook_lock.lock();
    }

    void parent() noexcept override {
        exit_hook_lock.unlock();
    }

    void child() noexcept override {
        // the condition is created again in place: the waiters are gone with their threads; the mutex is held by this
        // thread since prepare(): released, so that ThreadSanitizer sees the release (issue #6817)
        new (&exit_hook_cond) std::condition_variable();
        exit_hook_lock.unlock();
        system_threads_starting = 0;
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<QoreExitHookForkHandler> exit_hook_fork_handler;

//! Closes the registry for the process, or for a Program, and waits for the system threads being started
void qore_close_exit_hooks(QoreProgram* pgm) {
    std::unique_lock<std::mutex> l(exit_hook_lock);
    if (!pgm) {
        exit_hooks_closed = true;
    } else {
        // the Program's hooks start: its code can register no more
        qore_program_private::get(*pgm)->exit_hooks_closed = true;
    }
    exit_hook_cond.wait(l, [] () { return !system_threads_starting; });
}

//! Takes the last hook registered of a Program, or of any Program, out of the registry
/** @return true if a hook was taken
*/
bool qore_take_last_exit_hook(QoreProgram* pgm, QoreExitHook& hook) {
    std::lock_guard<std::mutex> l(exit_hook_lock);
    for (auto i = exit_hooks.rbegin(), e = exit_hooks.rend(); i != e; ++i) {
        if (!pgm || i->pgm == pgm) {
            hook = *i;
            exit_hooks.erase(std::next(i).base());
            return true;
        }
    }
    return false;
}

//! Returns true if a hook of a Program, or of any Program, is registered
static bool qore_has_exit_hook(QoreProgram* pgm) {
    std::lock_guard<std::mutex> l(exit_hook_lock);
    for (const QoreExitHook& hook : exit_hooks) {
        if (!pgm || hook.pgm == pgm) {
            return true;
        }
    }
    return false;
}

//! Runs a hook taken from the registry and releases it
void qore_run_exit_hook(QoreExitHook& hook) {
    // a Program can be deleted by a deletion loop, which stays in place at the stack limit for the release of the hook
    // and of the data that it holds
    RObject::DestructorCodeHelper data_helper(true);
    ExceptionSink xsink;
    {
        // the hook runs in its Program, without the policy of a sandboxed caller that deletes a Program; a Program
        // that is being deleted meanwhile refuses it with an exception
        // the hook runs with the options of the code that registered it (qore#6208), installed before the Program
        // is entered, whose thread entry handler and initialization run then
        QoreThreadRuntimeParseOptionsHelper po_helper(&hook.po);
        ProgramThreadCountContextHelper tch(&xsink, hook.pgm, true);
        if (!xsink) {
            QoreSandboxPolicyBarrierHelper barrier;
            // the hook can run at the stack limit too, on the part of the stack kept for destructors
            RObject::DestructorCodeHelper code_helper;
            hook.code->invoke(nullptr, &xsink).discard(&xsink);
        }
    }
    hook.release(&xsink);
    // an exception is reported, and the next hook runs
    xsink.handleExceptions();
}
}

int64 qore_register_exit_hook(const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
    // a hook runs, at the end of the process, with its Program's access and without a sandbox: the exit hooks are
    // process-wide, so code that is restricted or acts for restricted code cannot register one, also through a policy
    // barrier (fails closed: restricted if the governing sandbox cannot be resolved) (qore#7745)
    if (qore_caller_is_restricted()) {
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered by code that is restricted or "
            "acts for restricted code: the exit hooks are process-wide");
        return -1;
    }
    QoreProgram* pgm = getProgram();
    assert(pgm);
    // any caller (ungoverned or trusted-governed) registers only a hook that runs without a sandbox: a hook that
    // records the provenance of a sandbox or runs the code of a sandboxed Program, or a hook registered by a sandboxed
    // Program, would run with the sandbox's code, interrupts, or limits at the end of the process (qore#7745,
    // qore#6948); fails closed
    QoreValue hook_value(const_cast<ResolvedCallReferenceNode*>(code));
    std::string desc;
    int rc = qore_caller_is_sandboxed() && qore_program_is_sandboxed(pgm)
        ? 1
        : qore_process_wide_registration_of_decision(&hook_value, 1, desc);
    // a stop of the check (a cancellation or an interrupt of the thread, or a limit of the sandbox of the calling code)
    // and a bound of the check are reported as such, for every caller, not as a hook that the rule refuses (qore#6947)
    if (rc == 8) {
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered: the check of the hook was "
            "stopped: %s; it was not registered", desc.c_str());
        return -1;
    }
    if (rc == 13) {
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered with %s; it was not registered",
            desc.c_str());
        return -1;
    }
    if (rc) {
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered if it records sandbox provenance "
            "or runs code of a sandboxed Program (see SandboxManager::callDetached()), or by a sandboxed Program: "
            "the exit hooks are process-wide");
        return -1;
    }
    // the options of the code that registers the hook, which it runs with: captured before the lock, as the capture
    // walks the thread's stack (qore#7039); released after it if the hook is not registered
    QoreThreadRuntimeParseOptions po = QoreThreadRuntimeParseOptions::capture();
    std::lock_guard<std::mutex> l(exit_hook_lock);
    if (exit_hooks_closed) {
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered after the exit hooks have run");
        return -1;
    }
    if (qore_program_private::get(*pgm)->exit_hooks_closed) {
        // it would never run: the Program's hooks have run, or are running, because it is being deleted
        xsink->raiseException("EXIT-HOOK-ERROR", "an exit hook cannot be registered by the code of a Program whose "
            "exit hooks have run");
        return -1;
    }
    int64 id = ++exit_hook_seq;
    // taking the references cannot fail, and releasing them takes no lock
    pgm->depRef();
    exit_hooks.push_back({id, pgm, code->refRefSelf(), po});
    return id;
}

bool qore_deregister_exit_hook(int64 id, ExceptionSink* xsink) {
    QoreProgram* pgm = getProgram();
    QoreExitHook hook;
    bool found = false;
    {
        std::lock_guard<std::mutex> l(exit_hook_lock);
        for (auto i = exit_hooks.begin(), e = exit_hooks.end(); i != e; ++i) {
            // a Program removes only its own hooks
            if (i->id == id && i->pgm == pgm) {
                hook = *i;
                exit_hooks.erase(i);
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return false;
    }
    hook.release(xsink);
    return true;
}

void qore_run_exit_hooks(QoreProgram* pgm) {
    // a thread that cannot register any more does not touch the hooks, which libc exit() can destroy (qore#8294)
    if (q_thread_refused_at_exit()) {
        return;
    }
    // the hooks are taken one at a time, so that a hook that deletes a Program, or a Program deleted meanwhile by
    // another thread, runs that Program's hooks still registered when it is deleted, and none is run after it
    qore_close_exit_hooks(pgm);
    if (!qore_has_exit_hook(pgm)) {
        return;
    }
    // a hook runs in a Qore thread; a thread that is not one is registered before a hook is taken: its registration
    // is refused once exit() has begun (qore#8294), and the hooks are then left as they are, not run, as the process
    // is ending
    QoreForeignThreadHelper qfth;
    if (!qfth && !is_valid_qore_thread()) {
        return;
    }
    QoreExitHook hook;
    if (!qore_take_last_exit_hook(pgm, hook)) {
        return;
    }
    do {
        qore_run_exit_hook(hook);
    } while (qore_take_last_exit_hook(pgm, hook));
}

bool qore_exit_hooks_started() {
    std::lock_guard<std::mutex> l(exit_hook_lock);
    return exit_hooks_closed;
}

namespace {
//! The argument of a thread started by qore_start_system_thread()
struct QoreSystemThreadArg {
    //! the callback; referenced
    ResolvedCallReferenceNode* code;
    //! the Program the callback runs in; with a dependency reference
    QoreProgram* pgm;

    //! takes the references; cannot throw
    QoreSystemThreadArg(const ResolvedCallReferenceNode* code, QoreProgram* pgm) noexcept
            : code(code->refRefSelf()), pgm(pgm) {
        pgm->depRef();
    }

    void release(ExceptionSink* xsink) {
        code->deref(xsink);
        pgm->depDeref();
    }
};

//! Releases the argument of a system thread that did not start, also when the start throws
class QoreSystemThreadArgHolder {
public:
    QoreSystemThreadArgHolder(QoreSystemThreadArg* arg, ExceptionSink* xsink) : arg(arg), xsink(xsink) {
    }

    ~QoreSystemThreadArgHolder() {
        if (arg) {
            arg->release(xsink);
            delete arg;
        }
    }

    //! the thread owns the argument
    void disown() {
        arg = nullptr;
    }

    QoreSystemThreadArg* get() const {
        return arg;
    }

private:
    QoreSystemThreadArg* arg;
    ExceptionSink* xsink;
};

//! Releases a system thread start reserved in qore_start_system_thread() however the start ends
class QoreSystemThreadStartReservation {
public:
    ~QoreSystemThreadStartReservation() {
        std::lock_guard<std::mutex> l(exit_hook_lock);
        if (!--system_threads_starting) {
            exit_hook_cond.notify_all();
        }
    }
};

void qore_system_thread_main(ExceptionSink* xsink, void* arg) {
    std::unique_ptr<QoreSystemThreadArg> sta(static_cast<QoreSystemThreadArg*>(arg));
    {
        ProgramThreadCountContextHelper tch(xsink, sta->pgm, true);
        if (!*xsink) {
            // counted in the Program now: a cancellation of the Program's threads in progress includes this thread,
            // as it includes the threads that the Program starts with background (see QoreProgram::cancelThreads())
            if (qore_program_private::get(*sta->pgm)->cancellingNewThreads()) {
                thread_list.cancelThread(q_gettid(), "Program thread cancellation requested",
                    sta->pgm->getProgramId());
            }
            sta->code->invoke(nullptr, xsink).discard(xsink);
        }
    }
    sta->release(xsink);
}

#ifdef DEBUG
//! the number of system thread starts that fail after they were reserved; see qore_dbg_fail_next_system_thread_starts()
std::atomic<int> system_thread_dbg_fail_starts{0};

//! Returns true if a system thread start must fail (debug builds, for tests)
bool qore_dbg_fail_system_thread_start() {
    int count = system_thread_dbg_fail_starts.load();
    while (count > 0) {
        if (system_thread_dbg_fail_starts.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}
#endif
}

int qore_start_system_thread(const ResolvedCallReferenceNode* code, QoreProgram* pgm, ExceptionSink* xsink) {
    // allocated before the start is reserved: whatever throws after the reservation releases it, and the argument
    QoreSystemThreadArgHolder arg(new QoreSystemThreadArg(code, pgm), xsink);
    // the start is reserved under the lock; the hooks do not start to run until it has been made (see
    // qore_close_exit_hooks()), so that the hook that stops the thread runs after it exists
    {
        std::lock_guard<std::mutex> l(exit_hook_lock);
        if (exit_hooks_closed || qore_program_private::get(*pgm)->exit_hooks_closed) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system thread cannot be started after the exit hooks "
                "of the process or of its Program have started");
            return -1;
        }
        ++system_threads_starting;
    }
    // released after the start, also if the start throws
    QoreSystemThreadStartReservation reservation;
    // started without the lock, which creating a thread must not hold (it takes other locks, and fork() handlers)
#ifdef DEBUG
    if (qore_dbg_fail_system_thread_start()) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "the system thread start failed (debug fault injection)");
        return -1;
    }
#endif
    int tid = q_start_thread(xsink, qore_system_thread_main, arg.get(), QTF_NO_SANDBOX_INHERIT);
    if (tid >= 0) {
        // the thread owns the argument
        arg.disown();
    }
    return tid;
}

#ifdef DEBUG
void qore_dbg_fail_next_system_thread_starts(int count) {
    system_thread_dbg_fail_starts.store(count > 0 ? count : 0);
}

int qore_dbg_system_threads_starting() {
    std::lock_guard<std::mutex> l(exit_hook_lock);
    return system_threads_starting;
}
#endif

void qore_drop_exit_hooks(QoreProgram* pgm) {
    // the Program is destroyed: its hooks are released without their dependency references, which belong to the
    // destruction already
    std::vector<QoreExitHook> drop;
    {
        std::lock_guard<std::mutex> l(exit_hook_lock);
        for (auto i = exit_hooks.begin(); i != exit_hooks.end();) {
            if (i->pgm == pgm) {
                drop.push_back(*i);
                i = exit_hooks.erase(i);
            } else {
                ++i;
            }
        }
    }
    if (drop.empty()) {
        return;
    }
    ExceptionSink xsink;
    for (auto& i : drop) {
        i.code->deref(&xsink);
    }
    xsink.handleExceptions();
}

int QoreForeignCodeProgramHold::hold(QoreProgram* code_pgm, ExceptionSink* n_xsink, bool on_stack) {
    assert(!pgm);
    int t = q_gettid();
    // the code is on the thread's stack while the hold lasts
    if (on_stack && qore_thread_push_foreign_code_entry(code_pgm, n_xsink)) {
        return -1;
    }
    if (qore_program_private::get(*code_pgm)->incThreadCount(t, n_xsink)) {
        if (on_stack) {
            qore_thread_pop_foreign_code_entry(code_pgm);
        }
        return -1;
    }
    pgm = code_pgm;
    entry = on_stack;
    xsink = n_xsink;
    tid = t;
    return 0;
}

void QoreForeignCodeProgramHold::release() {
    QoreProgram* p = pgm;
    pgm = nullptr;
    if (entry) {
        entry = false;
        qore_thread_pop_foreign_code_entry(p);
    }
    // a deletion of the Program that the code made while it was held is completed here (see deferDerefIfRunning()):
    // the exceptions of the destructors that it runs go to the sink of the call; without one (see hold()), they are
    // reported here, as no caller receives them
    if (xsink) {
        qore_program_private::decThreadCount(*p, tid, xsink);
        return;
    }
    ExceptionSink local_xsink;
    qore_program_private::decThreadCount(*p, tid, &local_xsink);
    local_xsink.handleExceptions();
}

int qore_program_private::getValuesForCheck(QoreListNode& rv) {
    // Lock order: tlock and the stripe lock (threadContainerLock()) are leaves, each taken alone; the runtime read
    // lock of the root namespace and the read locks of the variables are taken by getGlobalVars() and
    // getStaticVarValuesForCheck() with neither held
    {
        AutoLocker al(tlock);
        if (thr_init) {
            rv.push(thr_init->refSelf(), nullptr);
        }
        QoreThreadEntryHandlers* h = thread_entry_handlers.load(std::memory_order_relaxed);
        if (h) {
            if (h->on_enter) {
                rv.push(h->on_enter->refSelf(), nullptr);
            }
            if (h->on_exit) {
                rv.push(h->on_exit->refSelf(), nullptr);
            }
        }
        if (exec_class_rv.hasNode()) {
            rv.push(exec_class_rv.refSelf(), nullptr);
        }
        if (exec_class_inst.hasNode()) {
            rv.push(exec_class_inst.refSelf(), nullptr);
        }
    }
    {
        // the defines change under the stripe lock (setDefine(), unDefine()), also at parse time (parseDefine()),
        // and so do the saved objects (saveObject())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        for (const auto& i : dmap) {
            if (i.second.hasNode()) {
                rv.push(i.second.refSelf(), nullptr);
            }
        }
        for (const auto& i : saved_objects) {
            i.first->ref();
            rv.push(i.first, nullptr);
        }
    }
    // del() deletes the namespace only after the visitors counted in values_visitors have left
    if (RootNS) {
        QoreHashNode* gv = getGlobalVars();
        if (gv) {
            rv.push(gv, nullptr);
        }
        // the static variables of the classes of the Program (qore#6948)
        if (qore_root_ns_private::getStaticVarValuesForCheck(*RootNS, rv)) {
            return -1;
        }
    }
    return 0;
}

QoreListNode* qore_program_check_values(AbstractPrivateData* pd) {
    QoreProgram* pgm = static_cast<QoreProgram*>(pd);
    if (qore_program_is_sandboxed(pgm)) {
        return nullptr;
    }
    qore_program_private* priv = qore_program_private::get(*pgm);
    // the data of the Program is read only while del() has not started releasing it: del() waits for the visitors
    // counted here (the caller of an Expression holds only a dependency reference to its Program; qore#6948)
    {
        AutoLocker al(priv->tlock);
        if (priv->values_closed) {
            return nullptr;
        }
        ++priv->values_visitors;
    }
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    // the list is released (if it is not returned) after the visitor has left: the release can run a destructor
    // that deletes the Program
    ReferenceHolder<QoreListNode> rv(&xs);
    {
        // leaves the count before the list is released (declared after it)
        auto leave = [priv]() {
            AutoLocker al(priv->tlock);
            if (!--priv->values_visitors && priv->values_closed) {
                priv->values_cond.broadcast();
            }
        };
        ON_BLOCK_EXIT(leave);
        try {
            rv = new QoreListNode(autoTypeInfo);
            if (priv->getValuesForCheck(**rv)) {
                return nullptr;
            }
        } catch (std::bad_alloc&) {
            return nullptr;
        }
    }
    return rv.release();
}

void qore_program_private::recordBackgroundThreadStart(QoreProgram* pgm, QoreValue exp,
        const QoreProgramLocation* loc) {
    if (!pgm || !loc) {
        return;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    if (!(qore_program_private::getParseWarningMask(*pgm) & QP_WARN_UNASSIGNED_VARIABLE)) {
        return;
    }
    if (exp.getType() != NT_FUNCTION_CALL) {
        return;
    }
    const FunctionCallNode* fcn = exp.get<const FunctionCallNode>();
    const QoreFunction* func = fcn ? fcn->getFunction() : nullptr;
    if (!func) {
        return;
    }
    pp->thread_start_checks.push_back({func, fcn->getVariant(), 0, false, loc, "background"});
}

void qore_program_private::recordCallableThreadStart(QoreProgram* pgm, QoreValue arg0, size_t call_arg_count,
        const QoreProgramLocation* loc, const char* spawn_kind) {
    if (!pgm || !loc || !arg0.hasNode()) {
        return;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    if (!(qore_program_private::getParseWarningMask(*pgm) & QP_WARN_UNASSIGNED_VARIABLE)) {
        return;
    }
    const ResolvedCallReferenceNode* rcr = dynamic_cast<const ResolvedCallReferenceNode*>(arg0.getInternalNode());
    const QoreFunction* func = rcr ? rcr->getFunction() : nullptr;
    if (!func) {
        return;
    }
    pp->thread_start_checks.push_back({func, nullptr, call_arg_count, true, loc, spawn_kind});
}

void qore_program_private::runThreadTopLevelVarChecks() {
    if (thread_start_checks.empty() || top_level_thread_reads.empty()
            || !(pwo.getWarnMask() & QP_WARN_UNASSIGNED_VARIABLE)) {
        return;
    }

    struct WarnKey {
        const UserVariantBase* uvb;
        const LocalVar* lvar;
        const QoreProgramLocation* loc;
        bool operator==(const WarnKey& o) const {
            return uvb == o.uvb && lvar == o.lvar && loc == o.loc;
        }
    };
    struct WarnKeyHash {
        size_t operator()(const WarnKey& k) const {
            size_t h = std::hash<const void*>()(k.uvb);
            h ^= std::hash<const void*>()(k.lvar) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<const void*>()(k.loc) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_set<WarnKey, WarnKeyHash> emitted;

    for (const ThreadStartCheck& check : thread_start_checks) {
        if (!check.func) {
            continue;
        }
        const UserVariantBase* target_uvb = nullptr;
        if (check.variant) {
            target_uvb = check.variant->getUserVariantBase();
        } else {
            size_t matches = 0;
            for (const AbstractQoreFunctionVariant* v : check.func->getVariantList()) {
                const UserVariantBase* uv = v->getUserVariantBase();
                if (!uv) {
                    continue;
                }
                if (check.has_arg_count) {
                    const AbstractFunctionSignature* sig = v->getSignature();
                    if (sig) {
                        size_t max_args = sig->numParams();
                        size_t min_args = 0;
                        for (size_t i = 0; i < max_args; ++i) {
                            if (!sig->hasDefaultArg(i)) {
                                ++min_args;
                            }
                        }
                        if (check.call_arg_count < min_args
                                || (check.call_arg_count > max_args && !(v->getFlags() & QCF_USES_EXTRA_ARGS))) {
                            continue;
                        }
                    }
                }
                target_uvb = uv;
                ++matches;
                if (matches > 1) {
                    target_uvb = nullptr;
                    break;
                }
            }
        }
        if (!target_uvb) {
            continue;
        }
        auto it = top_level_thread_reads.find(target_uvb);
        if (it == top_level_thread_reads.end()) {
            continue;
        }
        const char* fn_name = check.func->getName();
        for (const TopLevelThreadRead& r : it->second) {
            if (!r.lvar || !r.loc) {
                continue;
            }
            if (!emitted.insert({target_uvb, r.lvar, r.loc}).second) {
                continue;
            }
            const char* var_name = r.lvar->getName();
            QoreStringMaker hint("declare top-level variable '%s' with 'our' to share it across threads, or pass "
                "it as an argument to '%s()'", var_name, fn_name);
            QoreDiagnosticMetadata metadata("UNSHARED-TOP-LEVEL-VAR-IN-THREAD", hint.c_str());
            metadata.addFact("variable", var_name);
            metadata.addFact("function", fn_name);
            metadata.addFact("spawnKind", check.spawn_kind);
            metadata.addFact("topLevelLocal", "true");
            metadata.addSuggestion(QoreStringMaker("declare '%s' with 'our'", var_name).c_str());
            metadata.addSuggestion(QoreStringMaker("pass '%s' as an argument to '%s()'", var_name, fn_name).c_str());
            if (check.loc) {
                metadata.addRelatedLocation("threadStart", *check.loc,
                    "function started in another thread here");
            }
            QoreStringNode* desc = new QoreStringNodeMaker("function '%s()' started directly in another thread via "
                "'%s' reads top-level local variable '%s' declared without 'our' before assigning it; in another "
                "thread, non-'our' top-level variables have no value until assigned in that thread",
                fn_name, check.spawn_kind, var_name);
            qore_program_private::makeParseWarning(pgm, *r.loc, QP_WARN_UNASSIGNED_VARIABLE, "UNASSIGNED-VARIABLE",
                desc, metadata);
        }
    }
}
