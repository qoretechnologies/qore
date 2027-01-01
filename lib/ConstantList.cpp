/*
    ConstantList.cpp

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
#include "qore/intern/ConstantList.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/xxhash.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreCancelScope.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_enum_decl_private.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_set>
#include <vector>

// parse-time thread-local depth of constant value initialization in progress (see ConstantList.h)
thread_local constinit unsigned qore_constant_init_depth = 0;

static QoreValue resolveRtConstRefDeep(const QoreValue& start, ExceptionSink* xsink, bool& changed);

//! Gives the value that the init function of a constant compiled ahead of time computed the type of the constant
/** As the AST interpreter does when it initializes a constant (ConstantEntry::parseInit()), the value of a constant
    with an explicit declared type is retyped to it.  The type of a constant without one is that of the value that the
    AST interpreter computed at compile time, which the init function can compute with less specific container types
    (from the parse types of the expressions); its value is retyped to it as well, unless it already has that type:
    retyping a container to its own type gives the containers that it holds its value type, which drops the more
    specific types that they have, as the AST interpreter keeps them (#5925).

    A value that does not have the type is kept as it is.  If memory is missing, the value could have the type: that is
    an error.  This is a safeguard: no known module reaches it, as the compiler converts the values before it writes
    them, and a value that an initializer gives to a constant with a declared type is converted before it is stored.

    @return 0 for OK, -1 if memory was missing: MEMORY-ALLOCATION-ERROR has been raised; the caller owns the value
*/
static int reapplyConstantType(const QoreTypeInfo* typeInfo, QoreValue& value, bool explicit_type,
        ExceptionSink* xsink) {
    if (!typeInfo || value.isNothing()) {
        return 0;
    }
    // complex types are unique, so the same type is the same pointer; QoreTypeInfo::equal() does not tell a code
    // type from one with a signature
    if (!explicit_type && value.getFullTypeInfo() == typeInfo) {
        return 0;
    }

    ExceptionSink type_xsink;
    // an error of the conversion is dropped, but for missing memory
    QoreUncheckedConversionHelper unchecked(true);
    QoreTypeInfo::retypeValue(value, typeInfo, &type_xsink);
    if (type_xsink) {
        if (qore_list_private::isAllocationError(&type_xsink)) {
            xsink->assimilate(type_xsink);
            return -1;
        }
        type_xsink.clear();
    }
    QoreTypeInfo::acceptAssignment(typeInfo, "<constant>", value, &type_xsink);
    if (type_xsink) {
        if (qore_list_private::isAllocationError(&type_xsink)) {
            xsink->assimilate(type_xsink);
            return -1;
        }
        type_xsink.clear();
    }
    return 0;
}

//! Finds what delays the conversion of a constant's value to its declared type to the commit of the parse
/** The conversion of a hash to a hashdecl type evaluates the initializers of the members that the hash does not have.
    The hashdecls that the type names are searched: those of the elements of a list or hash, and those of the types of
    the members of a hashdecl and of its parents.  The values of the members are not compared: a type that names a
    hashdecl with an initializer that is code is found also if the value has all members.

    A hashdecl that is being initialized can have members or a parent that are not resolved yet: the value cannot be
    checked against them, and the initializers that they lead to are not known.

    @param type_info the declared type of the constant
    @param value the value of the initializer, which needs no evaluation
    @param reason what was found in the hashdecl, to follow its name in a message: the first member with an
    initializer that is not a value or, if there is none, the first member or parent that is not resolved yet, or that
    the hashdecl itself is not complete (see typed_hash_decl_private::isUnfinished())

    @return the hashdecl, or nullptr if the value can be converted now
*/
static const TypedHashDecl* findConversionCode(const QoreTypeInfo* type_info, const QoreValue& value,
        std::string& reason) {
    // a list or hash without elements has nothing to convert to an element type
    switch (value.getType()) {
        case NT_LIST:
            if (value.get<const QoreListNode>()->empty()) {
                return nullptr;
            }
            break;
        case NT_HASH:
            if (value.get<const QoreHashNode>()->empty() && !QoreTypeInfo::getTypedHash(type_info)) {
                return nullptr;
            }
            break;
        default:
            return nullptr;
    }

    // a hashdecl can name itself in the type of a member, so each type is searched once
    std::vector<const QoreTypeInfo*> types = {type_info};
    std::unordered_set<const void*> found = {type_info};
    auto add = [&types, &found](const QoreTypeInfo* ti) {
        if (ti && found.insert(ti).second) {
            types.push_back(ti);
        }
    };
    // the first hashdecl with a member or a parent that is not resolved yet; an initializer that is code goes first
    const TypedHashDecl* unresolved = nullptr;
    while (!types.empty()) {
        const QoreTypeInfo* ti = types.back();
        types.pop_back();
        for (const QoreAcceptSpec& accept : ti->getAcceptSpecs()) {
            add(accept.spec.getComplexHash());
            add(accept.spec.getComplexList());
            const TypedHashDecl* hd = accept.spec.getHashDecl();
            if (!hd || !found.insert(hd).second) {
                continue;
            }
            // the initializers and the types of the members are known once the hashdecl is parse-initialized, which
            // initializes its parents as well
            const_cast<typed_hash_decl_private*>(typed_hash_decl_private::get(*hd))->parseInit();
            for (const TypedHashDecl* decl = hd; decl;
                    decl = typed_hash_decl_private::get(*decl)->getParentHashDecl()) {
                // the initializers of a builtin hashdecl are not user code; the types of the members of a form of a
                // builtin generic hashdecl can name user hashdecls
                const bool builtin = decl->isSystem();
                // a declaration for type arguments can be complete only later than its generic hashdecl: the types and
                // the initializers that it does not have yet cannot be searched
                if (!unresolved && typed_hash_decl_private::get(*decl)->isUnfinished()) {
                    unresolved = decl;
                    reason = ", which is still being initialized";
                }
                for (auto& i : typed_hash_decl_private::get(*decl)->getMembers().member_list) {
                    if (!i.second) {
                        continue;
                    }
                    // also an initializer that is not parse-initialized yet, in a hashdecl that is being initialized
                    if (!builtin && i.second->exp.hasNode() && !i.second->exp.isValue()) {
                        reason = ", whose member '";
                        reason.append(i.first);
                        reason.append("' has an initialization expression");
                        return decl;
                    }
                    // a member without a type has no parse type either
                    if (!i.second->getTypeInfo() && i.second->parseTypeInfo && !unresolved) {
                        unresolved = decl;
                        reason = ", whose member '";
                        reason.append(i.first);
                        reason.append("' has a type that is not resolved yet");
                    }
                    add(i.second->getTypeInfo());
                }
                if (!unresolved && typed_hash_decl_private::get(*decl)->hasUnresolvedParent()) {
                    unresolved = decl;
                    reason = ", whose parent is not resolved yet";
                }
            }
        }
    }
    return unresolved;
}

static bool qore_is_deferred_runtime_init_err(const QoreValue& err_val) {
    if (err_val.getType() != NT_STRING) {
        return false;
    }

    QoreStringValueHelper err_str(err_val);
    const char* err = err_str->c_str();
    return !strcmp(err, "EXTERNAL-STUB-CONSTANT")
        || !strcmp(err, "AOT-PENDING-CONSTANT")
        || !strcmp(err, "AOT-PENDING-CLASS")
        || !strcmp(err, "AOT-PENDING-FUNCTION");
}

bool qore_is_deferred_runtime_init_exception(ExceptionSink* xsink) {
    if (!xsink || !xsink->isException()) {
        return false;
    }

    for (QoreException* ex = qore_exception_sink_ops(xsink).getException(); ex; ex = ex->next) {
        if (qore_is_deferred_runtime_init_err(ex->err)) {
            return true;
        }
    }
    return false;
}

#ifdef DEBUG
const char* ClassNs::getName() const {
   return isNs() ? getNs()->name.c_str() : getClass()->name.c_str();
}
#endif

#ifdef DEBUG
std::atomic<qore_dbg_constant_store_hook_t> qore_dbg_constant_store_hook{nullptr};
#endif

namespace {
//! One lock per cache line, so that entries hashed to different locks do not share one
struct alignas(64) ConstantValueLock {
    std::mutex m;
};

//! The locks entries share for runtime changes to their values; see ConstantEntry::runtimeValueLock()
/** A store or a copy holds one for a few pointer copies, so a small fixed set is enough; entries are spread over
    them by address.
*/
constexpr size_t ConstantValueLockCount = 64;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<ConstantValueLock[ConstantValueLockCount]> constant_value_locks_storage;
ConstantValueLock (&constant_value_locks)[ConstantValueLockCount] = constant_value_locks_storage.value;

//! the fork handler of the constant value locks, which are leaf locks never held together (see QoreForkHandlers.h)
class ConstantValueLocksForkHandler : public QoreForkHandler {
public:
    ConstantValueLocksForkHandler() : QoreForkHandler(QFLR_LEAF, "constant_value_locks") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (ConstantValueLock& l : constant_value_locks) {
                l.m.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (size_t i = ConstantValueLockCount; i; --i) {
                constant_value_locks[i - 1].m.unlock();
            }
        }
    }

    void child() noexcept override {
        for (ConstantValueLock& l : constant_value_locks) {
            new (&l.m) std::mutex();
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<ConstantValueLocksForkHandler> constant_value_locks_fork_handler;
}

std::mutex& ConstantEntry::runtimeValueLock() const {
    // the low bits only reflect the allocation granularity
    return constant_value_locks[(reinterpret_cast<uintptr_t>(this) >> 6) % ConstantValueLockCount].m;
}

void ConstantEntry::retireValue(QoreValue& v) {
    if (!v.needsRef()) {
        v.clear();
        return;
    }
    if (!rt_retired) {
        rt_retired.reset(new std::vector<QoreValue>);
    }
    rt_retired->push_back(v);
    v.clear();
}

//! Monotonic across the process: relative order is all that is read, and a Program never sees another's nodes.
static std::atomic<uint64_t> qore_constant_init_seq_counter{0};

uint64_t qore_next_constant_init_seq() {
    return qore_constant_init_seq_counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

ConstantEntry::ConstantEntry(const QoreProgramLocation* loc, const char* n, QoreValue val, const QoreTypeInfo* ti,
        bool n_pub, bool n_init, bool n_builtin, ClassAccess n_access, QoreParseTypeInfo* pti)
        : loc(loc), name(n), typeInfo(ti), parseTypeInfo(pti), val(val), in_init(false), pub(n_pub),
        init(n_init), builtin(n_builtin), deferred_type(pti != nullptr), explicit_type(ti || pti),
        untyped_init(false), has_init_expr(false),
        saved_val_set(false), aot_shell_pending(false), external_stub(false), external_stub_dependent(false),
        delayed_init(false), aot_parse_shell_value_set(false), runtime_dependent(false), mod_imported(false),
        // a constant created already initialized -- every builtin -- is finished now; one that still has to
        // be initialized is stamped when ConstantEntryInitHelper retires
        init_seq(n_init ? qore_next_constant_init_seq() : 0),
        access(n_access) {
    QoreProgram* pgm = getProgram();
    declaring_pgm_id = pgm ? pgm->getProgramId() : QORE_NO_PROGRAM_ID;
    if (pgm)
        pwo = qore_program_private::getParseWarnOptions(pgm);

    if (!builtin) {
        LexicalParsePolicyHelper::capture(semantic_policy);
    }

    // the constants of a class that a binary module creates have the owner of their class (qore#7858)
    const char* mod_name = qore_get_new_member_owner_module();
    if (mod_name) {
        from_module = mod_name;
    }

    //printd(5, "ConstantEntry::ConstantEntry() this: %p '%s' ti: '%s' nti: '%s'\n", this, n,
    //  QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(val.getTypeInfo()));
}

ConstantEntry::ConstantEntry(const ConstantEntry& old)
        : loc(old.loc), pwo(old.pwo), semantic_policy(old.semantic_policy), name(old.name),
        typeInfo(old.typeInfo.get()), initializer_kind(old.initializer_kind), user_code(old.user_code),
        in_init(false), pub(old.pub), init(true), builtin(old.builtin),
        deferred_type(old.deferred_type), explicit_type(old.explicit_type),
        untyped_init(old.untyped_init),
        has_init_expr(old.has_init_expr),
        saved_val_set(false),
        aot_shell_pending(false),
        external_stub(old.external_stub),
        external_stub_dependent(old.external_stub_dependent),
        delayed_init(false),
        // a shell's compile-time value is copied with the entry so every Program importing the same shell
        // resolves constant initializers the same way
        aot_parse_shell_value_set(old.aot_parse_shell_value_set.load()),
        runtime_dependent(old.runtime_dependent),
        mod_imported(old.mod_imported),
        // an unpopulated AOT shell keeps its deferred initializer in the copy, so the importing Program can run
        // it from its own entry
        aot_pending_init(old.aot_pending_init),
        access(old.access), from_module(old.from_module), runtime_dependent_path(old.runtime_dependent_path),
        domain(old.domain) {
    assert(!old.in_init);
    assert(old.init);
    QORE_CLASS_COPY_FAULT_POINT();
    // each copy resolves references to itself, so code parsed in the importing Program reads that Program's value
    if (old.runtime_ref) {
        runtime_ref = new RuntimeConstantRefNode(loc, this);
    }
    // nothing is thrown from here on: the destructor, which would release the values, does not run if the constructor
    // throws (qore#9292)
    aot_parse_shell_value = old.aot_parse_shell_value.refSelf();
    runtime_compiled_define = old.runtime_compiled_define.refSelf();
    // Another thread can store the value while it is copied: importing a module copies the entries of the
    // module's Program, and module code loading another module stores that module's values there.  The value
    // and the flags describing it are taken at one point, or the copy can hold a value its flags say it does not
    // have, which it then never releases.
    std::lock_guard<std::mutex> value_lock(old.runtimeValueLock());
    val = old.val.refSelf();
    saved_val = old.saved_val.refSelf();
    saved_val_set = old.saved_val_set.load();
    // the copy has the expression of an initializer that has not finished, so the initializer has not run for it
    delayed_init = old.hasDelayedInit();
    init_class = old.init_class;
    init_ns = old.init_ns;
    init_failure = old.init_failure;
    init_failed = old.init_failed.load();
    declaring_pgm_id = old.declaring_pgm_id;
    aot_shell_pending = old.aot_shell_pending.load();
    // the copy keeps the original's sequence: importing a module must not reorder its constants relative
    // to each other, or the AOT writer would pick a different owner for a shared value in the importing
    // Program than the module was built with
    init_seq = old.init_seq;
    //printd(5, "ConstantEntry::ConstantEntry() this: %p copy '%s' ti: '%s' nti: '%s'\n", this, name.c_str(),
    //  QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(val.getTypeInfo()));
}

SourceValueInitParseOptionsHelper::SourceValueInitParseOptionsHelper(const QoreParseOptions& po) : init_po(po),
        rc(rc_get_tls_ref()), old_rc_po(rc.getParseOptions()) {
    rc.setParseOptions(po);
}

SourceValueInitParseOptionsHelper::~SourceValueInitParseOptionsHelper() {
    rc.setParseOptions(old_rc_po);
}

const QoreException* qore_parse_exception_tail() {
    ExceptionSink* psink = qore_program_ops(getProgram()).getParseExceptionSink();
    return psink ? qore_es_private::get(*psink)->tail : nullptr;
}

void qore_describe_init_exceptions(ExceptionSink& xsink, const QoreException* prev_tail, const char* what,
        const char* name, const QoreProgramLocation* loc) {
    // the exceptions that the initialization raised (ExceptionSink::appendLastDescription() changes the first
    // exception of the sink, which can be another one of the parse); none if the sink does not hold the last
    // exception that it held before any more
    QoreException* e = qore_es_private::get(xsink)->head;
    if (prev_tail) {
        while (e && e != prev_tail) {
            e = e->next;
        }
        if (e) {
            e = e->next;
        }
    }
    for (; e; e = e->next) {
        if (e->desc.getType() == NT_STRING) {
            // the description can be an inline short string, which has no node (issue #7038)
            QoreStringNodeValueHelper desc_str(e->desc);
            QoreStringNodeHolder desc(desc_str->copy());
            desc->sprintf(" (while initializing %s '%s')", what, name);
            e->desc.discard(nullptr);
            e->desc = desc.release();
        }
        // an exception raised outside of user code (ex: by an operator of the initializer folded here, which runs
        // without a location) is located at the declaration, so that it can be reported at its source (issue #6516)
        if (e->start_line < 0 && loc) {
            e->set(*loc);
            e->start_column = loc->start_column;
            e->end_column = loc->end_column;
        }
    }
}

QoreValue ConstantEntry::getParseValue(const QoreProgramLocation* consumer_loc) const {
    if (domain && parse_check_restriction(domain)) {
        parse_error(consumer_loc ? *consumer_loc : *loc, "parse options do not allow access to constant '%s' "
            "(functional domain: %s)", getName(),
            qore_describe_source_domains(qore_parse_options_denied_domains(parse_get_parse_options(), domain)).c_str());
        return QoreValue();
    }
    if (val.isEnum()) {
        const QoreEnumMember* member = val.getEnumMember();
        // while a module's redeclaration of another module's enum is initialized, a reference to a member of the enum
        // is checked as one to the member of the redeclaration, as for an enum declared new, whose own members are
        // referenced (qore#9159).  The value read is that of the enum: the redeclaration is kept only if it has the
        // members and values of the enum (each one compared), and a value that references the enum, as that of a
        // constant, must have its type
        const QoreEnumMember* ref_member = qore_enum_decl_private::parseGetRedeclaredMember(member);
        if (!ref_member) {
            const QoreEnumDecl* ed = member->getEnumDecl();
            parse_error(consumer_loc ? *consumer_loc : *loc, "enum member '%s::%s' is referenced, but the "
                "declaration of enum '%s' being initialized has no member '%s'", ed->getName(), member->getName(),
                ed->getName(), member->getName());
            return QoreValue();
        }
        // the value of a member of an enum is initialized before it is read (qore#9207)
        if (qore_enum_decl_private::parseInitMemberReference(consumer_loc ? consumer_loc : loc, ref_member)) {
            return QoreValue();
        }
    }
    return runtime_ref ? QoreValue(static_cast<AbstractQoreNode*>(runtime_ref)) : val;
}

// the runtime parse options of the running code, without the domains that its module declares for the module's own
// code, as for its calls of builtin code (qore#8712)
static QoreParseOptions constant_runtime_options() {
    ThreadData* td = qore_get_thread_data();
    return qore_relieve_running_module_code_declared_domains(runtime_get_parse_options(), td,
        runtime_get_program(td));
}

bool ConstantEntry::runtimeAllowsDomain() const {
    return !domain || qore_parse_options_allow_domain(constant_runtime_options(), domain);
}

bool ConstantEntry::checkRuntimeDomain(ExceptionSink* xsink) const {
    if (!domain) {
        return true;
    }
    QoreParseOptions po = constant_runtime_options();
    if (qore_parse_options_allow_domain(po, domain)) {
        return true;
    }
    if (xsink) {
        xsink->raiseException("INVALID-CONSTANT-ACCESS", "parse options do not allow access to constant '%s' "
            "(functional domain: %s)", getName(),
            qore_describe_source_domains(qore_parse_options_denied_domains(po, domain)).c_str());
    }
    return false;
}

void ConstantEntry::setRuntimeDependent(std::string path, QoreValue compiled_define, int64 required_domain) {
    domain = required_domain;
    assert(builtin);
    assert(!runtime_ref);
    runtime_dependent_path = std::move(path);
    runtime_compiled_define = compiled_define;
    runtime_dependent = true;
    runtime_ref = new RuntimeConstantRefNode(loc, this);
}

void ConstantEntry::delRuntimeRef() {
    if (runtime_ref) {
        // the node only refers to this entry; it holds no value of its own
        runtime_ref->deref(nullptr);
        runtime_ref = nullptr;
    }
    // a builtin define value is a plain value that cannot throw when released
    runtime_compiled_define.discard(nullptr);
    runtime_compiled_define.clear();
}

QoreValue ConstantEntry::getParseDefineValue() const {
    return runtime_dependent && qore_aot_is_compiler_process() ? runtime_compiled_define : val;
}

void ConstantEntry::del(QoreListNode& l) {
    delRuntimeRef();
    //printd(5, "ConstantEntry::del(l) this: %p '%s' node: %p (%d) %s %d (saved_val: %s)\n", this, name.c_str(),
    //  node, get_node_type(node), get_type_name(node), node->reference_count(), saved_val.getTypeName());
    // the entry is deleted only after the values are released, which can run destructors that read it: it has no
    // value from now on, and no initializer runs for it (qore#8590)
    released = true;
    delayed_init = false;
    init_failed = false;
    init_failure.reset();
    if (rt_retired) {
        for (QoreValue& v : *rt_retired) {
            l.push(v, nullptr);
        }
        rt_retired.reset();
    }
    aot_init_expr.discard(nullptr);
    aot_init_expr.clear();
    aot_parse_shell_value_set = false;
    if (aot_parse_shell_value.needsRef()) {
        l.push(aot_parse_shell_value, nullptr);
    }
    aot_parse_shell_value.clear();
    if (saved_val_set) {
        saved_val_set = false;
        val.discard(nullptr);
        if (saved_val.needsRef()) {
            l.push(saved_val, nullptr);
        }
        saved_val.clear();
    } else if (val.needsRef()) {
        l.push(val, nullptr);
    }
    val.clear();
}

void ConstantEntry::collectValue(std::vector<QoreValue>& l) {
    // an entry that another Program shares is not deleted by the teardown of this one (see deref()), so the objects
    // of its value are not its to delete
    if (reference_count() != 1) {
        return;
    }
    std::lock_guard<std::mutex> vl(runtimeValueLock());
    QoreValue v = saved_val_set ? saved_val : val;
    if (v.needsRef()) {
        l.push_back(v);
    }
}

void ConstantEntry::del(ExceptionSink* xsink) {
    delRuntimeRef();
    if (rt_retired) {
        for (QoreValue& v : *rt_retired) {
            v.discard(xsink);
        }
        rt_retired.reset();
    }
    aot_init_expr.discard(xsink);
    aot_parse_shell_value.discard(xsink);
#ifdef DEBUG
    aot_init_expr.clear();
    aot_parse_shell_value.clear();
#endif
    if (saved_val_set) {
        val.discard(xsink);
        saved_val.discard(xsink);
#ifdef DEBUG
        val.clear();
        saved_val.clear();
#endif
    } else {
        // note that objects may be present here when discarding with xsink == nullptr if there is a builtin object in
        // a class constant; in this case the destructor cannot throw an exception
        val.discard(xsink);
#ifdef DEBUG
        val.clear();
#endif
    }
}

int ConstantEntry::convertRuntimeValue(QoreValue& value, ExceptionSink* xsink) const {
    if (!explicit_type) {
        if (untyped_init && value.isNothing()) {
            xsink->raiseException("CONSTANT-INITIALIZER-ERROR", "an untyped initializer returned NOTHING; "
                "declare an or-nothing type if the value is optional (while initializing constant '%s')", name.c_str());
            return -1;
        }
        return 0;
    }
    ExceptionSink conv_xsink;
    // the types of the values that the references give are checked, not those of the references
    bool changed = false;
    QoreValue resolved = resolveRtConstRefDeep(value, &conv_xsink, changed);
    value.discard(&conv_xsink);
    value = resolved;
    // as ConstantEntry::parseCommitRuntimeInit() does
    if (!conv_xsink) {
        QoreTypeInfo::retypeValue(value, typeInfo, &conv_xsink);
    }
    if (!conv_xsink) {
        QoreTypeInfo::acceptAssignment(typeInfo, "<constant>", value, &conv_xsink);
    }
    if (!conv_xsink) {
        return 0;
    }
    value.discard(&conv_xsink);
    value = QoreValue();
    xsink->assimilate(conv_xsink);
    return -1;
}

void ConstantEntry::setRuntimeValue(QoreValue result, ExceptionSink* xsink) {
    // AOT init functions can lose container metadata while computing values.
    // Re-apply the declared constant type before storing so runtime overload
    // dispatch sees the same value type as source mode.
    if (convertRuntimeValue(result, xsink)) {
        return;
    }
    if (!explicit_type && reapplyConstantType(typeInfo, result, false, xsink)) {
        result.discard(xsink);
        return;
    }

#ifdef DEBUG
    // the last point where a thread copying the entry can run before the store; see dbg_hold_constant_store()
    if (qore_dbg_constant_store_hook_t hook = qore_dbg_constant_store_hook.load()) {
        hook(name.c_str());
    }
#endif

    std::lock_guard<std::mutex> value_lock(runtimeValueLock());
    retireValue(saved_val);
    if (val.getType() == NT_RTCONSTREF) {
        saved_val = result;
    } else {
        retireValue(val);
        val = result;
        saved_val = result.refSelf();
    }
    // a reader tests saved_val_set before it reads saved_val; see acquireRuntimeValue()
    std::atomic_thread_fence(std::memory_order_release);
    saved_val_set = true;
    init = true;
    if (!init_seq) {
        init_seq = qore_next_constant_init_seq();
    }
    aot_shell_pending = false;
}

void ConstantEntry::materializeRuntimeRefs(ExceptionSink* xsink) {
    QoreValue stored;
    {
        std::lock_guard<std::mutex> value_lock(runtimeValueLock());
        stored = (saved_val_set ? saved_val : val).refSelf();
    }
    // the node the stored value holds, which the replacement below requires to be unchanged
    const AbstractQoreNode* stored_node = stored.getInternalNode();

    // Resolving evaluates the constants the value refers to, which can run their deferred initializers, so it
    // runs with no lock held.  The stored value cannot be freed meanwhile: a value that is replaced is retired.
    bool changed = false;
    QoreValue resolved = resolveRtConstRefDeep(stored, xsink, changed);
    // the entry holds another reference, so this cannot run a destructor
    stored.discard(nullptr);
    if (xsink && *xsink) {
        resolved.discard(nullptr);
        return;
    }
    if (!changed) {
        resolved.discard(nullptr);
        return;
    }

    // an init function's value with a declared type has no references here: convertRuntimeValue() resolved them and
    // reported any error of the conversion
    if (reapplyConstantType(typeInfo, resolved, explicit_type, xsink)) {
        // the entry keeps its references, which are resolved when the constant is read
        resolved.discard(xsink);
        return;
    }

    {
        std::lock_guard<std::mutex> value_lock(runtimeValueLock());
        QoreValue& target = saved_val_set ? saved_val : val;
        // another thread may have stored or resolved the value meanwhile; its value stands
        if (target.getInternalNode() == stored_node) {
            retireValue(target);
            target = resolved;
            resolved.clear();
            if (!saved_val_set) {
                saved_val = target.refSelf();
                std::atomic_thread_fence(std::memory_order_release);
                saved_val_set = true;
            }
        }
    }
    // an unused result is this thread's copy, so releasing it runs no destructor of the constant's value
    resolved.discard(xsink);
}

void ConstantEntry::materializeAOTParseShellValue(ExceptionSink* xsink) {
    if (!aot_parse_shell_value_set) {
        return;
    }
    bool changed = false;
    QoreValue resolved = resolveRtConstRefDeep(aot_parse_shell_value, xsink, changed);
    if (xsink && *xsink) {
        // a reference this preload cannot follow -- the constant it names is not among the preloaded shells;
        // discard the value so the consuming parse defers the initializer as it did before shells carried
        // values, rather than folding a reference node into a typed container
        xsink->clear();
        resolved.discard(nullptr);
        aot_parse_shell_value.discard(nullptr);
        aot_parse_shell_value = QoreValue();
        aot_parse_shell_value_set = false;
        return;
    }
    if (!changed) {
        resolved.discard(nullptr);
        return;
    }
    if (reapplyConstantType(typeInfo, resolved, explicit_type, xsink)) {
        // as above: the consuming parse defers the initializer
        xsink->clear();
        resolved.discard(nullptr);
        aot_parse_shell_value.discard(nullptr);
        aot_parse_shell_value = QoreValue();
        aot_parse_shell_value_set = false;
        return;
    }
    aot_parse_shell_value.discard(xsink);
    aot_parse_shell_value = resolved;
}

void ConstantEntry::makeExternalStubDeclaration() {
    assert(!builtin);
    delayed_init = false;
    init_failed = false;
    init_failure.reset();
    untyped_init = false;
    has_init_expr = false;
    aot_shell_pending = false;
    external_stub = true;
    external_stub_dependent = false;
    init = true;
    if (!init_seq) {
        init_seq = qore_next_constant_init_seq();
    }

    saved_val.discard(nullptr);
    saved_val_set = false;
    aot_init_expr.discard(nullptr);

    QoreValue placeholder = val;
    val.clear();
    val = new RuntimeConstantRefNode(loc, this, true);
    placeholder.discard(nullptr);
}

// The class parse context is already active.  Preserve the constant's options and diagnostic context
// just as for type resolution during parseInit().
int ConstantEntry::parseResolveSignatureType(const QoreClass* cls) {
    if (!parseTypeInfo) {
        return 0;
    }
    DeclarationTypeParamScopeHelper scope(cls, "constant", name.c_str());
    ParseWarnHelper pwh(pwo);
    AOTPreloadedSourceSymbolResolutionHelper source_symbols;
    const QoreException* prev_tail = qore_parse_exception_tail();
    int err = parseResolveDeclaredType();
    if (err) {
        if (ExceptionSink* xsink = qore_program_ops(getProgram()).getParseExceptionSink()) {
            qore_describe_init_exceptions(*xsink, prev_tail, "constant", name.c_str(), loc);
        }
    }
    return err;
}

// Resolve once, in the declaration's parse context.  Either a reference to the constant or the signature of
// its class can need the type first.  Neither needs to evaluate the initializer to determine the declared type.
int ConstantEntry::parseResolveDeclaredType() {
    int err = 0;
    if (parseTypeInfo) {
        typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
        parseTypeInfo = nullptr;
    }
    return err;
}

int ConstantEntry::parseInit(ClassNs ptr) {
    //printd(5, "ConstantEntry::parseInit() this: %p '%s' pub: %d init: %d in_init: %d node: %p '%s' "
    //  "class context: %p '%s' ns: %p ('%s') pub: %d\n", this, name.c_str(), pub, init, in_init, node,
    //  get_type_name(node), ptr.getClass(), ptr.getClass() ? ptr.getClass()->name.c_str() : "<none>", ptr.getNs(),
    //  ptr.getNs() ? ptr.getNs()->name.c_str() : "<none>", ptr.getNs() ? ptr.getNs()->pub : 0);
    if (init) {
        return 0;
    }

    if (in_init) {
        parse_error(*loc, "recursive constant reference found to constant '%s'", name.c_str());
        return -1;
    }

    ConstantEntryInitHelper ceih(*this);

    if (!val.hasNode() && !deferred_type) {
        return 0;
    }

    int err = 0;
    bool external_stub_constant_ref = false;
    // true if the value is converted to the declared type when the parse is committed, as the conversion can run user
    // code or the type names a hashdecl that is not resolved yet
    bool delay_conversion = false;

    QoreProgram* pgm = getProgram();
    if (!builtin) {
        QoreParseContext parse_context;
        parse_context.setFlags(PF_CONST_EXPRESSION);
        // the first use of user code in the expression is recorded for the value of a member of an enum that
        // references the constant (qore#9207)
        user_code.clear();
        parse_context.user_code = &user_code;

        qore_class_private* p = ptr.getClass();
        DeclarationTypeParamScopeHelper type_param_scope(p ? p->cls : nullptr, "constant", name.c_str());
        QoreParseClassHelper qpch(p ? p->cls : nullptr, ptr.getNs());
        init_class = p;
        init_ns = parse_get_ns();

        // ensure that there is no accessible local variable state
        VariableBlockHelper vbh;

        // set parse options and warning mask for this statement
        ParseWarnHelper pwh(pwo);

        //printd(5, "ConstantEntry::parseInit() this: %p '%s' about to init val: '%s' class: %p '%s'\n", this,
        //    name.c_str(), val.getFullTypeName(), p, p ? p->name.c_str() : "n/a");

        AOTPreloadedSourceSymbolResolutionHelper apssrh;
        // the exceptions that the initialization raises are those after the last one of the parse sink now: the sink
        // holds the other exceptions of the parse too
        const QoreException* prev_tail = qore_parse_exception_tail();
        err = parseResolveDeclaredType();

        const QoreTypeInfo* declaredTypeInfo = explicit_type ? typeInfo.get() : nullptr;
        parse_context.expected_type_info = declaredTypeInfo;
        {
            // the initializer is the value of the constant of the declared type (issue #5782)
            QoreParseTargetHelper target(parse_context, val, declaredTypeInfo);
            if (parse_init_value(val, parse_context)) {
                err = -1;
            }
        }
        if (declaredTypeInfo) {
            const QoreTypeInfo* exprTypeInfo = parse_context.typeInfo;
            qore_type_result_e res = QoreTypeInfo::parseAccepts(declaredTypeInfo, exprTypeInfo);
            if (res == QTI_NOT_EQUAL && qore_program_ops(pgm).getParseExceptionSink()) {
                QoreStringNode* edesc = new QoreStringNodeMaker("constant '%s' declared as ", name.c_str());
                QoreTypeInfo::describeTypeComparison(*edesc, declaredTypeInfo, ", but initializer expression is ",
                    exprTypeInfo);
                qore_program_private::makeParseException(pgm, *loc, "PARSE-TYPE-ERROR", edesc);
                err = -1;
            }
            typeInfo = declaredTypeInfo;
        } else {
            typeInfo = parse_context.typeInfo;
        }
        external_stub_constant_ref = parse_context.external_stub_constant_ref;

        if (declaredTypeInfo && val.hasNode() && !val.needsEval() && !err
                && !qore_program_ops(pgm).parseExceptionRaised()) {
            std::string reason;
            if (const TypedHashDecl* hd = findConversionCode(declaredTypeInfo, val, reason)) {
                delay_conversion = true;
                // the value of a member of an enum cannot use the constant then (qore#9207): it is evaluated before the
                // commit
                if (user_code.empty()) {
                    parse_context.recordUserCode("instantiates hashdecl", hd->getName());
                    user_code.append(reason);
                }
            }
        }

        // Enrich exception with constant name for better debugging
        if (err) {
            ExceptionSink* xsink = qore_program_ops(getProgram()).getParseExceptionSink();
            // the exceptions that the initialization raised (ExceptionSink::appendLastDescription() changes the first
            // exception of the sink, which can be another one of the parse); none if the sink does not hold the last
            // exception that it held before any more
            if (xsink) {
                qore_describe_init_exceptions(*xsink, prev_tail, "constant", name.c_str(), loc);
            }
        }
        assert(!parse_context.lvids);
        pgm = parse_context.pgm;
        assert(pgm == getProgram());
    }

    //printd(5, "ConstantEntry::parseInit() this: %p %s initialized to node: %p (%s) value: %d type: '%s'\n", this,
    //  name.c_str(), node, get_type_name(node), node->is_value(), QoreTypeInfo::getName(typeInfo));

    if (external_stub_constant_ref) {
        external_stub_dependent = true;
    }

    // do not evaluate expression if any parse exceptions have been thrown
    if (!val.hasNode() || (!val.getInternalNode()->needs_eval() && !delay_conversion)
            || qore_program_ops(pgm).parseExceptionRaised()) {
        if (!QoreTypeInfo::hasType(typeInfo)) {
            // a date has the type of its subtype, as a date literal does (issue #5722)
            typeInfo = QoreTypeInfo::getKnownValueType(val);
        } else if (explicit_type && val && !val.needsEval() && !qore_program_ops(pgm).parseExceptionRaised()) {
            // only fold the value into the declared type when the declared type actually accepts the
            // initializer expression; if the parse-time type check above already raised a PARSE-TYPE-ERROR,
            // running acceptAssignment() here would report a second, redundant RUNTIME-TYPE-ERROR for the
            // same mismatch
            ExceptionSink type_xsink;
            QoreTypeInfo::retypeValue(val, typeInfo, &type_xsink, semantic_policy);
            if (!type_xsink) {
                QoreTypeInfo::acceptAssignment(typeInfo, "<constant>", val, &type_xsink, semantic_policy);
            }
            if (type_xsink) {
                qore_program_private::addParseException(getProgram(), type_xsink, loc);
                err = -1;
            }
        }
        return err;
    }

    saved_val = val.takeIfNode();
    saved_val_set = true;
    // Publication replaces the inferred type with the type of the value. Preserve the rule of the expression
    // for a compiled initializer, whose value may be different at startup (qore#10189).
    untyped_init = !explicit_type && !QoreTypeInfo::hasType(typeInfo);
    has_init_expr = true;
    delayed_init.store(true, std::memory_order_release);
    val = new RuntimeConstantRefNode(loc, this);
    return err;
}

//! see QoreLibIntern.h
const char* qore_thread_error_code(ExceptionSink& xsink) {
    QoreValue err = xsink.getExceptionErr();
    if (err.getType() != NT_STRING) {
        return nullptr;
    }
    // the error code can be an inline short string, which has no node (issue #7038)
    QoreStringDataHelper e(err);
    for (const char* code : {"THREAD-CANCELLED", "PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT",
            "STACK-LIMIT-EXCEEDED", QORE_PARSE_STACK_ERR}) {
        if (e == code) {
            return code;
        }
    }
    return nullptr;
}

namespace {

//! returns true if the initializer of a constant ended because of the thread that ran it, also with thread_exit
static bool constant_init_ended_by_thread(ExceptionSink& xsink) {
    return !xsink.isException() || xsink.isThreadExit() || qore_thread_error_code(xsink);
}

//! An initializer of a constant that the thread runs; see ConstantEntry::parseCommitRuntimeInit()
struct RunningConstantInit {
    const ConstantEntry* ce;
    RunningConstantInit* prev;
    //! true if a constant that the initializer read could not be initialized at that moment: if the initializer fails,
    //! the failure is not that of its constant
    bool not_now = false;
};

//! the initializers of constants that the thread runs, the last one first
constinit thread_local RunningConstantInit* running_constant_inits = nullptr;

//! records for the initializer that reads a constant, if any, that the constant cannot be initialized now
static void constant_init_not_now() {
    if (running_constant_inits) {
        running_constant_inits->not_now = true;
    }
}

}

bool ConstantEntry::inDelayedInit() const {
    for (const RunningConstantInit* i = running_constant_inits; i; i = i->prev) {
        if (i->ce == this) {
            return true;
        }
    }
    return false;
}

bool ConstantEntry::declaredByOther(qore_program_id_t pgm_id) const {
    return declaring_pgm_id != QORE_NO_PROGRAM_ID && pgm_id != QORE_NO_PROGRAM_ID && declaring_pgm_id != pgm_id;
}

//! Returns true if the code that reads \a ce is not given the error of its initializer
/** The error was made for the code that runs the initializer: restricted code that is not known to be the declaring
    Program's own gets an error that names only the constant, also while a parse of that Program is committed.  To be
    called before the declaring Program is entered.
*/
static bool constant_init_error_is_hidden(const ConstantEntry& ce) {
    if (!ConstantInitProgramHelper::readerIsRestricted()) {
        return false;
    }
    const QoreProgram* pgm = getProgram();
    return !pgm || pgm->getProgramId() != ce.declaring_pgm_id || !ConstantInitProgramHelper::restrictionsAreOwn();
}

//! Raises the error for restricted code (see constant_init_error_is_hidden()) in \a xsink, which has no exception
static void constant_init_raise_hidden(const ConstantEntry& ce, ExceptionSink& xsink) {
    assert(!xsink);
    xsink.raiseException("CONSTANT-INITIALIZER-FAILED", "constant '%s' has no value, as its initializer failed; the "
        "error is given only to unrestricted code and to the Program that declares the constant", ce.getName());
}

//! Replaces all exceptions of the initializer of \a ce with one that says nothing about them
/** For code that is not given the error (see constant_init_error_is_hidden()).  An error of the thread keeps its code;
    if it is the request of a cancellation scope, the owner of the scope still recognizes it.  A pending exit of the
    thread is kept.
*/
static void constant_init_hide_error(const ConstantEntry& ce, ExceptionSink& xsink) {
    if (!xsink.isException()) {
        return;
    }
    const char* code = qore_thread_error_code(xsink);
    const bool thread_exit = xsink.isThreadExit();
    QoreHashNode* arg = code
        ? qore_cancel_scope_redacted_arg(xsink.getExceptionErr(), xsink.getExceptionArg())
        : nullptr;
    xsink.clear();
    if (code) {
        xsink.raiseExceptionArg(code, arg ? QoreValue(arg) : QoreValue(),
            "the thread was ended while it initialized constant '%s'", ce.getName());
    } else {
        constant_init_raise_hidden(ce, xsink);
    }
    if (thread_exit) {
        xsink.raiseThreadExit();
    }
}

struct ConstantInitFailure {
    std::string err;
    QoreString desc;
    QoreExceptionLocation loc;
    QoreRuntimeLocationPids loc_pids;
    // the marks of the exception, which decide what restricted code sees of it
    qore_program_id_t sandboxed_pgm_id;
    bool sandboxed;
    bool host_origin;
    // true if the exception is a diagnostic of a parse (see QoreException::parser_origin)
    bool parser_origin;
    // true if the location is only what a hash says (see QoreException::from_info)
    bool from_info;

    //! @param ex the exception that the initializer raised
    //! @param ce_loc the location of the constant, for an exception without one; may be nullptr
    //! @param declaring_pgm_id the ID of the Program that declares the constant
    DLLLOCAL ConstantInitFailure(const QoreException& ex, const QoreProgramLocation* ce_loc,
            qore_program_id_t declaring_pgm_id) : loc(ex),
            loc_pids(ex.loc_pids), sandboxed_pgm_id(ex.sandboxed_pgm_id), sandboxed(ex.sandboxed),
            host_origin(ex.host_origin), parser_origin(ex.parser_origin), from_info(ex.from_info) {
        {
            QoreStringValueHelper str(ex.err);
            err = str->c_str();
        }
        QoreStringValueHelper str(ex.desc);
        desc = **str;
        if (loc.start_line < 0 && ce_loc) {
            loc.set(*ce_loc);
            loc.start_column = ce_loc->start_column;
            loc.end_column = ce_loc->end_column;
            // a real location, also for an exception made from a hash; it is in the code of the declaring Program
            from_info = false;
            // if the error was raised in code of another Program that was entered, the location stays hidden
            loc_pids.entered_pid = loc_pids.entered && loc_pids.entered_pid != declaring_pgm_id ? 0 : declaring_pgm_id;
            loc_pids.entered = true;
        }
    }

    //! Raises the error of the constant \a ce in \a xsink, which has no exception
    /** @param hidden true for code that gets only an error that names the constant; see constant_init_error_is_hidden()
    */
    DLLLOCAL void raise(const ConstantEntry& ce, bool hidden, ExceptionSink& xsink) const {
        assert(!xsink);
        if (hidden) {
            constant_init_raise_hidden(ce, xsink);
            return;
        }
        xsink.raiseException(err.c_str(), new QoreStringNode(desc));
        QoreException* ex = qore_exception_sink_ops(xsink).getException();
        if (!ex) {
            return;
        }
        static_cast<QoreExceptionLocation&>(*ex) = loc;
        ex->start_column = loc.start_column;
        ex->end_column = loc.end_column;
        ex->loc_pids = loc_pids;
        // the marks of the code that reads the constant are kept
        if (sandboxed && !ex->sandboxed) {
            ex->sandboxed = true;
            ex->sandboxed_pgm_id = sandboxed_pgm_id;
        }
        ex->host_origin = ex->host_origin || host_origin;
        ex->parser_origin = parser_origin;
        // the location set above is that of the exception kept, or that of the constant if the exception had none
        ex->from_info = from_info;
    }
};

#ifdef DEBUG
//! Records a refusal by ConstantInitProgramHelper::enter() in the file that the variable names, if it is set
/** Shows for a whole test run that ordinary code is not refused
*/
static void qore_dbg_trace_constant_refusal(const char* name) {
    if (const char* path = getenv("QORE_TEST_CONSTANT_REFUSALS")) {
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "%d %s\n", static_cast<int>(getpid()), name);
            fclose(f);
        }
    }
}
#endif

bool ConstantInitProgramHelper::readerIsRestricted() {
    return qore_caller_is_untrusted_module_loader() || qore_caller_is_sandboxed();
}

int ConstantInitProgramHelper::enter(const ConstantEntry& ce, bool compiled) {
    assert(!pgm);
    const QoreProgram* current = getProgram();
    if (ce.declaring_pgm_id == QORE_NO_PROGRAM_ID || (current && current->getProgramId() == ce.declaring_pgm_id)) {
        return 0;
    }
    pgm = qore_program_private::getReferencedProgram(ce.declaring_pgm_id);
    if (!pgm) {
        xsink->raiseException("PROGRAM-ERROR", "the value of constant '%s' cannot be initialized: the Program that "
            "declares it has been deleted", ce.getName());
        return -1;
    }
    if (!compiled && !qore_program_is_module_inline(*pgm) && readerIsRestricted()) {
#ifdef DEBUG
        qore_dbg_trace_constant_refusal(ce.getName());
#endif
        constant_init_not_now();
        xsink->raiseException("CONSTANT-NOT-INITIALIZED", "constant '%s' has no value yet, and restricted code of "
            "another Program cannot initialize it; it can be read once the Program that declares it has initialized it",
            ce.getName());
        return -1;
    }
    context.emplace(xsink, *pgm, true);
    if (*xsink) {
        constant_init_not_now();
        xsink->appendLastDescription(" (the value of constant '%s' is not available yet, as the Program that declares "
            "it cannot be entered now, for example because code is parsed in it; a later read can succeed)",
            ce.getName());
        return -1;
    }
    return 0;
}

int ConstantEntry::parseCommitRuntimeInit(ExceptionSink* runtime_xsink) {
    ExceptionSink xsink;
    // the Program whose parse is committed, if this is no read, gets the error, also if the initializer runs in another
    // one that declares the constant, which has no parse to report it to
    QoreProgram* const commit_pgm = runtime_xsink ? nullptr : getProgram();
    // declared before the expression and the value, which are released before the Program is left
    ConstantInitProgramHelper init_pgm(&xsink);
    // the expression, with a reference, as another thread can finish the initializer first
    ValueHolder init_expr(&xsink);
    bool stub_dependent = false;
    // the error of an earlier run
    std::shared_ptr<const ConstantInitFailure> failure;
    // true if the code that reads the constant is not given the error; found before the declaring Program is entered
    const bool hide_error = runtime_xsink && constant_init_error_is_hidden(*this);
    if (init_failed.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> value_lock(runtimeValueLock());
        failure = init_failure;
    }
    if (failure) {
        failure->raise(*this, hide_error, xsink);
    } else if (inDelayedInit()) {
        xsink.raiseException("RECURSIVE-CONSTANT-REFERENCE", "recursive reference detected while initializing the "
            "runtime value of constant '%s'", name.c_str());
    } else if (init_pgm.enter(*this)) {
        // another thread can have completed the value in the meantime
        if (!hasDelayedInit()) {
            xsink.clear();
            return 0;
        }
    } else {
        // in a parse commit, only one thread runs the initializer
        bool in_progress = false;
        {
            std::lock_guard<std::mutex> value_lock(runtimeValueLock());
            if (!delayed_init.load(std::memory_order_relaxed)) {
                return 0;
            }
            // the initializer can have failed in another thread in the meantime
            failure = init_failure;
            assert(saved_val_set);
            // a value that needs no evaluation is only converted to the declared type (see parseInit())
            assert(failure || saved_val.needsEval() || (explicit_type && saved_val.hasNode()));
            in_progress = !failure && delayed_init_runners
                && qore_program_private::get(*getProgram())->commit_entry_restricted;
            if (!in_progress && !failure) {
                ++delayed_init_runners;
                stub_dependent = external_stub_dependent;
                init_expr = saved_val.refSelf();
                // Preserve the init expression for AOT lowering: the reference keeps it alive after saved_val is
                // replaced.
                if (aot_init_expr.isNothing()) {
                    aot_init_expr = saved_val.refSelf();
                }
            }
        }
        if (failure) {
            failure->raise(*this, hide_error, xsink);
        } else if (in_progress) {
            constant_init_not_now();
            xsink.raiseException("CONSTANT-INITIALIZATION-IN-PROGRESS", "constant '%s' cannot be read: its value is "
                "being initialized by another thread", name.c_str());
        }
    }
    if (xsink) {
        if (runtime_xsink) {
            runtime_xsink->assimilate(xsink);
        } else {
            qore_program_private::addParseException(commit_pgm, xsink, loc);
        }
        return -1;
    }

    // the value of this thread until it is published
    ValueHolder new_val(&xsink);
    // ends the run also if a C++ exception leaves this function: the constant keeps its expression then
    struct RunHelper {
        ConstantEntry& ce;
        RunningConstantInit run;
        bool active = true;

        RunHelper(ConstantEntry& ce) : ce(ce), run{&ce, running_constant_inits} {
            running_constant_inits = &run;
        }

        ~RunHelper() {
            if (active) {
                std::lock_guard<std::mutex> value_lock(ce.runtimeValueLock());
                end();
            }
        }

        //! called with the value lock held
        void end() {
            assert(running_constant_inits == &run);
            running_constant_inits = run.prev;
            --ce.delayed_init_runners;
            active = false;
        }
    } run_helper(*this);

    // ends the run and stores its result; returns false if another thread has stored the value already.  A failure is
    // stored only if no other thread runs the initializer, which can still complete the value; the initialization stays
    // delayed then, so that each read raises the error
    auto publish = [&](bool set, const QoreTypeInfo* new_type, std::shared_ptr<const ConstantInitFailure> failed)
            -> bool {
        // released after the lock: the expression, or the value if it is not used
        QoreValue old;
        {
            std::lock_guard<std::mutex> value_lock(runtimeValueLock());
            run_helper.end();
            if (!delayed_init.load(std::memory_order_relaxed)) {
                return false;
            }
            // another thread can have stored its failure, which stays then
            if (failed && (delayed_init_runners || init_failure)) {
                return true;
            }
            if (new_type) {
                typeInfo = new_type;
            }
            old = saved_val;
            saved_val = new_val.release();
            saved_val_set = set;
            if (!set) {
                external_stub_dependent = true;
            }
            if (failed) {
                init_failure = std::move(failed);
                init_failed.store(true, std::memory_order_release);
            } else {
                delayed_init.store(false, std::memory_order_release);
            }
        }
        // init_expr has a reference to it
        old.discard(nullptr);
        return true;
    };

    if (stub_dependent) {
        publish(false, nullptr, nullptr);
        return 0;
    }

    // the type of the value, if no type was declared
    const QoreTypeInfo* new_type = nullptr;
    int err = 0;
    bool defer_runtime_init = false;
    // how often this thread had not enough stack for a type before the initializer runs
    const unsigned type_stack_refusals = qore_get_type_stack_refusals();

    // evaluate expression
    // counted, as two threads can run initializers
    struct ParseCommitInProgressHelper {
        std::atomic<unsigned>& count;
        ParseCommitInProgressHelper(std::atomic<unsigned>& count) : count(count) {
            ++count;
        }
        ~ParseCommitInProgressHelper() {
            --count;
        }
    };
    // the initializer runs with the parse options of the code that declares the constant, as its compiled form does
    // (qore#6189), not with those of the code that triggers the evaluation: the statement that parses or loads the
    // declaring code, or, for a parse at startup, none; any override of that code is suspended, as for the module's
    // initialization, so that the value of the constant is not shaped by the code that happens to load it
    // (qore#6205).  Both the thread's options and those of the thread-local RuntimeConfig, which the AST interpreter
    // reads, are set
    SourceValueInitParseOptionsHelper init_po(pwo.parse_options);
    {
        // the initializer has the private access of the class that declares the constant, and none outside a class; not
        // that of the code that parses the declaring code or that reads the constant first; an open update scope
        // records the class, as it does for a call of a method of the class (qore#7795)
        ClassOnlySubstitutionHelper class_helper(init_class);
        NamespaceParseContextHelper ns_helper(init_ns);
        ParseCommitInProgressHelper pcih(qore_program_private::get(*getProgram())->parse_commit_in_progress);
        ValueEvalOptimizedRefHolder v(*init_expr, &xsink);

        //printd(5, "ConstantEntry::parseInit() this: %p %s evaluated to node: %p (%s)\n", this, name.c_str(), *v,
        //  get_type_name(*v));

        if (!xsink) {
            new_val = v.takeReferencedValue();
            if (explicit_type) {
                QoreTypeInfo::retypeValue(*new_val, typeInfo, &xsink, semantic_policy);
                if (!xsink) {
                    QoreTypeInfo::acceptAssignment(typeInfo, "<constant>", *new_val, &xsink, semantic_policy);
                }
            } else {
                // A literal NOTHING and an expression with an optional type both declare that absence is valid.
                if (untyped_init && new_val->isNothing()) {
                    xsink.raiseException("CONSTANT-INITIALIZER-ERROR", "an untyped initializer returned NOTHING; "
                        "declare an or-nothing type if the value is optional");
                }
                // a date has the type of its subtype, as a date literal does (issue #5722)
                new_type = QoreTypeInfo::getKnownValueType(*new_val);
            }
            assert(!new_val->getInternalNode() || !new_val->needsEval());
        } else {
            // The init expression references a value that is not available at
            // compile time: either a qcc --stub constant supplied by the runtime
            // host, an AOT-deserialized shell whose __const_init has not run
            // yet, a sibling function/class that is linked later, or a reflected
            // class/hashdecl lookup committed later in the same parse. Type and
            // cast checks can wrap the deferred dependency as a chained
            // exception, so examine the whole exception chain before deciding
            // this is a hard initialization failure.
            defer_runtime_init = qore_is_deferred_runtime_init_exception(&xsink);
            if (!defer_runtime_init) {
                new_type = nothingTypeInfo;
            }
        }
    }

    if (defer_runtime_init) {
        xsink.clear();
        publish(false, nullptr, nullptr);
        return 0;
    }

    if (xsink.isEvent()) {
        new_val = QoreValue();
        // Enrich exception with constant name for better debugging
        xsink.appendLastDescription(" (while initializing constant '%s')", name.c_str());
        // the failure of a thread that was ended is not the failure of the constant: the constant keeps its expression,
        // the run ends with this function, and the next read runs the initializer again; neither is a failure after the
        // read of a constant that could not be initialized now, nor that of an initializer that reads this constant; and
        // neither is a failure that restrictions other than those of the declaring Program itself can have caused; and
        // neither is any after the thread had not enough stack for a type, as a later read can have enough
        const bool not_now = run_helper.run.not_now || type_stack_refusals != qore_get_type_stack_refusals();
        if (not_now && run_helper.run.prev) {
            run_helper.run.prev->not_now = true;
        }
        if (!not_now && !constant_init_ended_by_thread(xsink)
                && !(runtime_xsink && !ConstantInitProgramHelper::restrictionsAreOwn())
                && !publish(true, new_type, std::make_shared<const ConstantInitFailure>(
                    *qore_exception_sink_ops(xsink).getException(), loc, declaring_pgm_id))) {
            // another thread has completed the value in the meantime, which this thread reads as well
            xsink.clear();
            return 0;
        }
        if (hide_error) {
            constant_init_hide_error(*this, xsink);
        }
        qore_module_load_mark_user_code_ran();
        // The failed expression is preserved separately for AOT lowering. Do not leave it as the
        // constant's runtime value: a later read during parse error recovery would execute it again
        // without the initialization guard, potentially recursing or reentering IR lowering.
        if (runtime_xsink) {
            // an exception raised outside of user code (ex: by an operator of the initializer, which runs without a
            // location) is located at the constant, so that it can be reported at its source (issue #6516); the error
            // that hides it has the location of the read
            if (loc && !hide_error) {
                for (QoreException* ex = qore_exception_sink_ops(xsink).getException(); ex; ex = ex->next) {
                    if (ex->start_line < 0) {
                        ex->set(*loc);
                        ex->start_column = loc->start_column;
                        ex->end_column = loc->end_column;
                    }
                }
            }
            runtime_xsink->assimilate(xsink);
        } else {
            qore_program_private::addParseException(commit_pgm, xsink, loc);
        }
        if (!err) {
            err = -1;
        }
    } else {
        publish(true, new_type, nullptr);
    }

    return err;
}

// Collapse a chain of plain RuntimeConstantRefNode indirections to the concrete
// stored value.  This helper returns a borrowed value and is therefore only
// suitable for paths that cannot materialize a computed reference, such as
// ConstantEntry::getValue().
const QoreValue& ConstantEntry::resolveRtConstRef(const QoreValue& start) {
    const QoreValue* v = &start;
    for (unsigned i = 0; v->getType() == NT_RTCONSTREF && i < 65536; ++i) {
        ConstantEntry* rce = v->get<const RuntimeConstantRefNode>()->getConstantEntry();
        // the expression of an initializer that has not finished is not the value; a constant whose initializer failed
        // has none
        if (rce->hasDelayedInit()) {
            return rce->init_failed.load(std::memory_order_acquire) ? rce->saved_val : *v;
        }
        if (!rce->saved_val_set) {
            return rce->aot_shell_pending || rce->external_stub ? *v : rce->saved_val;
        }
        v = &rce->saved_val;
    }
    return *v;
}

// Collapse and evaluate RuntimeConstantRefNode values to an owned value.  AOT
// uses RuntimeConstantRefNode subclasses for references to nested constant
// paths; those must be evaluated polymorphically instead of manually unwrapping
// only the base ConstantEntry.
static QoreValue materializeRtConstRefValue(const QoreValue& start, ExceptionSink* xsink, bool& changed) {
    changed = false;
    QoreValue cur = start.refSelf();
    for (unsigned i = 0; cur.getType() == NT_RTCONSTREF && i < 65536; ++i) {
        QoreValue next = cur.eval(xsink);
        cur.discard(nullptr);
        if (*xsink) {
            next.discard(nullptr);
            return QoreValue();
        }
        cur = next;
        changed = true;
    }
    return cur;
}

namespace {

//! A list or hash of a constant value whose entries resolveRtConstRefDeep() goes through
/** Owned by RtConstContainerStack; the list or hash is not changed: entries that a reference is resolved in are
    stored in a copy of it, which is made for the first one.
*/
struct RtConstContainer {
    //! the list or hash, with a reference
    QoreValue value;
    //! the copy of the list or hash with the resolved entries, if any, with a reference
    AbstractQoreNode* copy = nullptr;
    //! the current member of a hash, and the one after it
    const HashMember* member = nullptr;
    const HashMember* next_member = nullptr;
    //! the index of the entry of a list after the current one
    size_t next_index = 0;
    //! true if the value is not the one that is stored in the constant
    bool changed;

    RtConstContainer(QoreValue value, bool changed) : value(value), changed(changed) {
        assert(value.getType() == NT_HASH || value.getType() == NT_LIST);
        if (value.getType() == NT_HASH) {
            next_member = qore_hash_private::get(*value.get<const QoreHashNode>())->member_list.front();
        }
    }

    //! returns true if a value can be or contain a reference to a constant
    static bool canHoldReference(const QoreValue& v) {
        switch (v.getType()) {
            case NT_RTCONSTREF:
            case NT_HASH:
            case NT_LIST:
                return true;
            default:
                return false;
        }
    }

    //! goes to the next entry that can be or contain a reference to a constant; returns false if there is none
    bool next() {
        if (value.getType() == NT_HASH) {
            while (next_member) {
                member = next_member;
                next_member = member->next;
                if (canHoldReference(member->val)) {
                    return true;
                }
            }
            return false;
        }
        const QoreListNode* l = value.get<const QoreListNode>();
        for (size_t e = l->size(); next_index < e;) {
            if (canHoldReference(l->retrieveEntry(next_index++))) {
                return true;
            }
        }
        return false;
    }

    //! returns the current entry, whose reference the list or hash keeps
    QoreValue get() const {
        return value.getType() == NT_HASH
            ? member->val
            : value.get<const QoreListNode>()->retrieveEntry(next_index - 1);
    }

    //! stores the resolved value of the current entry; takes the reference of \a v
    void set(QoreValue v, ExceptionSink* xsink) {
        ValueHolder holder(v, xsink);
        if (value.getType() == NT_HASH) {
            if (!copy) {
                copy = value.get<const QoreHashNode>()->realCopy();
            }
            // This is not a source-level assignment; it is materializing a serialized constant-reference graph.
            // Preserve the resolved value exactly, including complex container metadata, instead of applying hash
            // assignment's plain-hash type stripping.
            qore_hash_private::get(*static_cast<QoreHashNode*>(copy))->setKeyValueIntern(member->key.c_str(),
                holder.release());
        } else {
            if (!copy) {
                copy = value.get<const QoreListNode>()->realCopy();
            }
            static_cast<QoreListNode*>(copy)->setEntry(next_index - 1, holder.release(), xsink);
        }
    }

    //! returns the resolved list or hash with its reference; the object has none any more
    QoreValue take() {
        if (copy) {
            value.discard(nullptr);
            value = copy;
            copy = nullptr;
            changed = true;
        }
        QoreValue rv = value;
        value.clear();
        return rv;
    }
};

//! The lists and hashes that resolveRtConstRefDeep() is in, outermost first
class RtConstContainerStack {
public:
    explicit RtConstContainerStack(ExceptionSink* xsink) : xsink(xsink) {
    }

    ~RtConstContainerStack() {
        while (!containers.empty()) {
            pop();
        }
    }

    RtConstContainerStack(const RtConstContainerStack&) = delete;
    RtConstContainerStack& operator=(const RtConstContainerStack&) = delete;

    //! takes the reference of the list or hash in all cases
    void push(const RtConstContainer& c) {
        assert(!c.copy);
        ValueHolder holder(c.value, nullptr);
        containers.push_back(c);
        holder.release();
    }

    //! removes the innermost list or hash and releases the references that it still has
    void pop() {
        RtConstContainer c = containers.back();
        containers.pop_back();
        if (c.copy) {
            c.copy->deref(xsink);
        }
        c.value.discard(nullptr);
    }

    RtConstContainer& back() {
        return containers.back();
    }

    bool empty() const {
        return containers.empty();
    }

private:
    std::vector<RtConstContainer> containers;
    ExceptionSink* xsink;
};

}

// AOT constant containers can hold nested RuntimeConstantRefNode values.  Only the containers that actually contain
// such references are copied.  A constant value can be nested to any depth (a function can make it), so the walk does
// not recurse into it; nothing is allocated for a value without nested lists and hashes that have entries of these
// types.
//
// The walk holds a reference to each list or hash that it is in and no lock.  The value of a constant is not changed
// in place, and the references that it holds are not the last ones, so no destructor runs for a value of a constant.
static QoreValue resolveRtConstRefDeep(const QoreValue& start, ExceptionSink* xsink, bool& changed) {
    QoreValue v = materializeRtConstRefValue(start, xsink, changed);
    if (*xsink) {
        return QoreValue();
    }
    if (v.getType() != NT_HASH && v.getType() != NT_LIST) {
        return v;
    }
    RtConstContainer c(v, changed);
    if (!c.next()) {
        return v;
    }
    RtConstContainerStack stack(xsink);
    stack.push(c);
    while (true) {
        // resolve the current entry of the innermost list or hash
        bool entry_changed;
        v = materializeRtConstRefValue(stack.back().get(), xsink, entry_changed);
        if (*xsink) {
            return QoreValue();
        }
        if (v.getType() == NT_HASH || v.getType() == NT_LIST) {
            RtConstContainer child(v, entry_changed);
            if (child.next()) {
                stack.push(child);
                continue;
            }
        }
        // store it, and go to the next entry; a list or hash without one is itself a resolved entry
        while (true) {
            if (entry_changed) {
                stack.back().set(v, xsink);
                if (*xsink) {
                    return QoreValue();
                }
            } else {
                v.discard(nullptr);
            }
            if (stack.back().next()) {
                break;
            }
            v = stack.back().take();
            entry_changed = stack.back().changed;
            stack.pop();
            if (stack.empty()) {
                changed = entry_changed;
                return v;
            }
        }
    }
}

//! Constants whose stored value this thread is currently materializing, innermost last
/** A cycle in the serialized AOT constant-reference graph is always contained in one thread's call stack, so
    per-thread state detects it exactly and needs no locking.  The stack is only ever a few entries deep, so a
    linear scan costs far less than the container walk it guards.
*/
static thread_local std::vector<const ConstantEntry*> rt_deep_resolve_in_flight;

bool qore_constant_deep_resolve_in_flight(const ConstantEntry* ce) {
    return std::find(rt_deep_resolve_in_flight.begin(), rt_deep_resolve_in_flight.end(), ce)
        != rt_deep_resolve_in_flight.end();
}

QoreValue ConstantEntry::getReferencedValue() const {
    ExceptionSink xsink;
    bool changed;
    // Mark this entry in flight for the walk below, so a serialized reference that leads back to it is
    // reported by RuntimeConstantPathRefNode::resolvePath() instead of recursing until the stack overflows.
    rt_deep_resolve_in_flight.push_back(this);
    struct DeepResolveGuard {
        ~DeepResolveGuard() {
            rt_deep_resolve_in_flight.pop_back();
        }
    } deep_resolve_guard;
    QoreValue rv = resolveRtConstRefDeep(val, &xsink, changed);
    if (!xsink) {
        return rv;
    }
    rv.discard(nullptr);

    // This accessor cannot report exceptions. Preserve the historical raw
    // return path for genuinely unresolved AOT/external constants.
    xsink.clear();
    const QoreValue& v = resolveRtConstRef(val);
    // an initializer that is running, in this thread or in another one, has no value yet
    if (v.getType() == NT_RTCONSTREF && v.get<const RuntimeConstantRefNode>()->getConstantEntry()->hasDelayedInit()) {
        return QoreValue();
    }
    return v.refSelf();
}

const QoreValue ConstantEntry::getValue() const {
    return resolveRtConstRef(val);
}

QoreValue ConstantEntry::getAOTOwnershipValue() const {
    std::lock_guard<std::mutex> value_lock(runtimeValueLock());
    return (saved_val_set ? saved_val : val).refSelf();
}

ConstantList::ConstantList(const ConstantList& old, const QoreParseOptions& po, ClassNs p) : ptr(p) {
    //printd(5, "ConstantList::ConstantList(old: %p, p: %s %s) this: %p cls: %p ns: %p\n", &old, p.getType(),
    //  p.getName(), this, ptr.getClass(), ptr.getNs());
    cnemap.reserve(old.cnemap.size());
    for (cnemap_t::const_iterator i = old.cnemap.begin(), e = old.cnemap.end(); i != e; ++i) {
        assert(i->second->init);
        // only check copying criteria when copying a constant list in a namespace
        if (p.isNs()) {
            // check the public flag; all constants are copied for a debugger
            if (!i->second->pub && !q_inherit_all_user_code)
                continue;
            if (po & PO_NO_INHERIT_USER_CONSTANTS && i->second->isUser())
                continue;
            if (po & PO_NO_INHERIT_SYSTEM_CONSTANTS && i->second->isSystem())
                continue;
        }

        ConstantEntry* ce = i->second;

        // the destructor does not run if the constructor fails: the entries copied and the references taken are
        // released here (qore#7708)
        try {
            QORE_CLASS_COPY_FAULT_POINT();
            if (ce->getModuleName() || !get_module_context_name()) {
                ce->ref();
            } else {
                ce = new ConstantEntry(*ce);
            }
            try {
                cnemap.append(cnemap_t::value_type(ce->getName(), ce));
            } catch (...) {
                ce->deref(nullptr);
                throw;
            }
            // the Program that the namespace is copied into does not export the public user constants that it
            // inherited, as it does not export the classes that it inherited (qore#8994); the entry, which is
            // shared with the source list, is not changed.  The list holds the entry here, so clearIntern() releases
            // it if the name cannot be added
            if (p.isNs() && ce->isUserPublic()) {
                inherited.push_back(ce);
            }
        } catch (...) {
            clearIntern(nullptr);
            throw;
        }
        //printd(5, "ConstantList::ConstantList(old=%p) this=%p copying %s (%p)\n", &old, this, i->first,
        //  i->second->node);
    }
    // sorted for findInherited()
    std::sort(inherited.begin(), inherited.end(), std::less<const ConstantEntry*>());
    // the commit of a parse initializes the constants after this mark (parseCommitRuntimeInit()): those that the copy
    // starts with belong to the Program that declares them, and one that is not initialized yet is initialized by its
    // first read
    runtime_init_hwm = cnemap.size();
}

ConstantList::~ConstantList() {
    //QORE_TRACE("ConstantList::~ConstantList()");
    // for non-debug mode with old modules: clear constants here
    //fprintf(stderr, "XXX ConstantList::~ConstantList() this=%p size=%d\n", this, cnemap.size());

    reset();
}

void ConstantList::reset() {
   if (!cnemap.empty())
      clearIntern(0);
}

void ConstantList::clearIntern(ExceptionSink* xsink) {
    for (auto& i : cnemap) {
        if (i.second) {
            i.second->deref(xsink);
        }
    }

    cnemap.clear();
    runtime_init_hwm = 0;
    // the entries that the names referred to are gone
    exported_inherited.clear();
    inherited.clear();
}

ConstantReleaseList::ConstantReleaseList(ExceptionSink* xsink, ConstantReleaseList** active) : xsink(xsink),
        values(new QoreListNode(autoTypeInfo)), active(active) {
    if (active) {
        assert(!*active);
        *active = this;
    }
}

void ConstantReleaseList::releaseValues() {
    if (values) {
        QoreListNode* list = values;
        values = nullptr;
        list->deref(xsink);
    }
}

ConstantReleaseList::~ConstantReleaseList() {
    // the values first: their destructors can read the constants, whose entries are deleted afterwards
    releaseValues();
    released.clear();
    if (active) {
        assert(*active == this);
        *active = nullptr;
    }
    // the references to the entries that other lists held too; if another list released one meanwhile, this is the
    // last reference, which releases its values and deletes it now
    for (ConstantEntry* ce : shared) {
        ce->deref(xsink);
    }
    for (ConstantEntry* ce : entries) {
        delete ce;
    }
}

void ConstantReleaseList::index(const ConstantList* cl, ConstantEntry* ce) {
    try {
        released.push_back(std::make_pair(cl, ce));
    } catch (std::bad_alloc&) {
        // the constant is then not found by name while the values are released: a reference to it that is first
        // resolved then raises an exception, which is the behavior before qore#8590
    }
}

bool ConstantReleaseList::holdShared(ConstantEntry* ce) {
    try {
        shared.push_back(ce);
    } catch (std::bad_alloc&) {
        return false;
    }
    ce->ref();
    return true;
}

ConstantEntry* ConstantReleaseList::findReleased(const ConstantList* cl, const char* name) const {
    // only references first resolved during teardown search here
    for (auto& i : released) {
        if (i.first == cl && !strcmp(i.second->getName(), name)) {
            return i.second;
        }
    }
    return nullptr;
}

void ConstantReleaseList::retire(ConstantEntry* ce) {
    try {
        entries.push_back(ce);
    } catch (std::bad_alloc&) {
        // the entry has no values any more; deleting it now only exposes it to a destructor run by the release of
        // the values, which is the order before qore#8590; it is not found by name any more (no allocation)
        released.erase(std::remove_if(released.begin(), released.end(),
            [ce](const std::pair<const ConstantList*, ConstantEntry*>& i) { return i.second == ce; }),
            released.end());
        delete ce;
    }
}

// called at runtime
void ConstantList::clear(ConstantReleaseList& l) {
    for (auto& i : cnemap) {
        if (ConstantEntry* ce = i.second) {
            // an entry that another list holds too (of a Program sharing the namespace) can be released by that
            // list at any time: the release list takes a reference of its own to it, so that it stays valid while
            // it can be found by name (see ConstantReleaseList::index()); an entry that only this list holds
            // cannot gain a reference, and the release list deletes it after its index
            if (ce->reference_count() > 1 && !l.holdShared(ce)) {
                // not found by name then, as before qore#8590
                ce->deref(l);
                continue;
            }
            l.index(this, ce);
            ce->deref(l);
        }
    }

    cnemap.clear();
    runtime_init_hwm = 0;
    // the entries that the names referred to are gone
    exported_inherited.clear();
    inherited.clear();
}

void ConstantList::collectValues(std::vector<QoreValue>& l) const {
    for (auto& i : cnemap) {
        if (i.second) {
            i.second->collectValue(l);
        }
    }
}

// called at runtime
void ConstantList::deleteAll(ExceptionSink* xsink) {
    clearIntern(xsink);
}

void ConstantList::parseDeleteAll() {
    ExceptionSink xsink;
    clearIntern(&xsink);

    if (xsink.isEvent())
        qore_program_private::addParseException(getProgram(), xsink);
}

static bool parsingExternalStubDeclarations() {
    QoreProgram* pgm = getProgram();
    return pgm && qore_program_private::get(*pgm)->isParsingStubDeclarations();
}

cnemap_t::iterator ConstantList::parseAdd(const QoreProgramLocation* loc, const char* name, QoreValue value,
        const QoreTypeInfo* typeInfo, bool pub, ClassAccess access, QoreParseTypeInfo* parseTypeInfo) {
    // first check if the constant has already been defined
    if (cnemap.find(name) != cnemap.end()) {
        parse_error(*loc, "constant \"%s\" has already been defined", name);
        value.discard(nullptr);
        delete parseTypeInfo;
        return cnemap.end();
    }

    ConstantEntry* ce = parseCreateEntry(loc, name, value, typeInfo, pub, access, parseTypeInfo);
    return cnemap.append(cnemap_t::value_type(ce->getName(), ce));
}

ConstantEntry* ConstantList::parseCreateEntry(const QoreProgramLocation* loc, const char* name, QoreValue value,
        const QoreTypeInfo* typeInfo, bool pub, ClassAccess access, QoreParseTypeInfo* parseTypeInfo) {
    // when an explicit declared type is deferred (parseTypeInfo set), do not infer the type from the value here;
    // keep typeInfo null and let ConstantEntry::parseInit() resolve parseTypeInfo when hashdecls/classes are committed
    const QoreTypeInfo* ti = parseTypeInfo
        ? typeInfo
        : (typeInfo || (value.hasNode() && value.getInternalNode()->needs_eval()) ? typeInfo
            // a date has the type of its subtype, as a date literal does (issue #5722)
            : QoreTypeInfo::getKnownValueType(value));
    ConstantEntry* ce = new ConstantEntry(loc, name, value, ti, pub, false, false, access, parseTypeInfo);
    // Class constants can arrive directly or via the parser's temporary member list. Capture the original
    // initializer kind here, before either list can resolve the expression or replace it with a stub.
    // ti can be inferred from a literal. Only the original arguments say whether a type was written.
    if (!typeInfo && !parseTypeInfo) {
        ce->initializer_kind = value.getTypeName();
    }
    if (parsingExternalStubDeclarations()) {
        ce->makeExternalStubDeclaration();
    }
    return ce;
}

cnemap_t::iterator ConstantList::add(const char* name, QoreValue value, const QoreTypeInfo* typeInfo,
        ClassAccess access, const QoreProgramLocation* loc) {
#ifdef DEBUG
    if (cnemap.find(name) != cnemap.end()) {
        printd(0, "ConstantList::add() %s added twice!", name);
        assert(false);
    }
#endif
    ConstantEntry* ce;
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        ce = new ConstantEntry(loc ? loc : &loc_builtin, name, value,
            typeInfo || (value.hasNode() && value.getInternalNode()->needs_eval()) ? typeInfo : value.getTypeInfo(),
            true, true, true, access);
    } catch (...) {
        // the entry owns the value only once it has been made (qore#9292)
        value.discard(nullptr);
        throw;
    }
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        // not addNew(): a module that adds a constant twice, which a debug build does not allow, gets the last one
        return cnemap.insert(cnemap_t::value_type(ce->getName(), ce)).first;
    } catch (...) {
        ce->deref(nullptr);
        throw;
    }
}

ConstantEntry* ConstantList::findEntry(const char* name) {
    cnemap_t::iterator i = cnemap.find(name);
    return i == cnemap.end() ? 0 : i->second;
}

const ConstantEntry* ConstantList::findEntry(const char* name) const {
    cnemap_t::const_iterator i = cnemap.find(name);
    return i == cnemap.end() ? 0 : i->second;
}

QoreValue ConstantList::find(const char* name, const QoreTypeInfo*& constantTypeInfo, ClassAccess& access,
        bool& found, const QoreProgramLocation* consumer_loc) {
    cnemap_t::iterator i = cnemap.find(name);
    if (i != cnemap.end()) {
        if (!i->second->parseInit(ptr)) {
            constantTypeInfo = i->second->getParseTypeInfo();
            access = i->second->getAccess();
            found = true;
            // AOT incremental dependency: see ConstantEntry::get().  Records
            // the defining source file so a folded cross-unit constant/enum
            // reference still triggers a rebuild when that file changes.
            qore_aot_note_referenced_decl(i->second->loc, consumer_loc);
            qore_aot_record_folded_constant_import(consumer_loc, i->second, ptr);
            return i->second->getParseValue(consumer_loc);
        }
        constantTypeInfo = nothingTypeInfo;
        found = true;
        return QoreValue();
    }

    constantTypeInfo = nullptr;
    found = false;
    return QoreValue();
}

bool ConstantList::inList(const char* name) const {
    cnemap_t::const_iterator i = cnemap.find(name);
    return i != cnemap.end() ? true : false;
}

bool ConstantList::inList(const std::string& name) const {
    cnemap_t::const_iterator i = cnemap.find(name.c_str());
    return i != cnemap.end() ? true : false;
}

void ConstantList::mergeUserPublic(const ConstantList& src, const ConstantList& target) {
    if (src.cnemap.empty()) {
        return;
    }
    // Constant lists are normally small, where the compact vector's linear lookup wins.  Large repeated module
    // merges are different: a target/source Cartesian scan can perform millions of strcmp() calls.  Build a
    // transient content-keyed index only when that scan is large enough to amortize hashing the destination.
    std::unique_ptr<std::unordered_set<const char*, qore_hash_str, eqstr>> name_index;
    const size_t known = target.cnemap.size() + cnemap.size();
    if (known && src.cnemap.size() > 256 / known) {
        QORE_CLASS_COPY_FAULT_POINT();
        name_index = std::make_unique<std::unordered_set<const char*, qore_hash_str, eqstr>>();
        name_index->reserve(known + src.cnemap.size());
        for (const auto& i : target.cnemap) {
            name_index->insert(i.first);
        }
        for (const auto& i : cnemap) {
            name_index->insert(i.first);
        }
    }

    for (const auto& i : src.cnemap) {
        if (!src.isUserPublic(*i.second)) {
            continue;
        }

        // skip constants that already exist (same module re-imported via different dependency paths,
        // e.g. QUnit -> Util and FsUtil -> Util); scanMergeCommittedNamespace already validated
        // that any existing constant has the same identity
        if (name_index ? !name_index->insert(i.first).second : (target.inList(i.first) || inList(i.first))) {
            continue;
        }

        QORE_CLASS_COPY_FAULT_POINT();
        ConstantEntry* n = new ConstantEntry(*i.second);
        // the importing Program uses the constant but does not export it in turn
        n->setModuleImported();
        addNew(n);
    }
}

cnemap_t::iterator ConstantList::addNew(ConstantEntry* ce) {
    // the entry is released if it cannot be added (qore#9292)
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        return cnemap.append(cnemap_t::value_type(ce->getName(), ce));
    } catch (...) {
        ce->deref(nullptr);
        throw;
    }
}

void ConstantList::reserveMerged(const ConstantList& merged) {
    // an empty list takes the whole container
    if (!cnemap.empty() && !merged.cnemap.empty()) {
        QORE_CLASS_COPY_FAULT_POINT();
        cnemap.reserveMore(merged.cnemap.size());
    }
}

void ConstantList::takeMerged(ConstantList& merged) noexcept {
    if (cnemap.empty()) {
        cnemap.swap(merged.cnemap);
        return;
    }
    assert(cnemap.size() + merged.cnemap.size() <= cnemap.capacity());
    for (auto& i : merged.cnemap) {
        assert(!inList(i.first));
        cnemap.append(i);
    }
    merged.cnemap.clear();
}

int ConstantList::importSystemConstants(const ConstantList& src, ExceptionSink* xsink) {
    for (cnemap_t::const_iterator i = src.cnemap.begin(), e = src.cnemap.end(); i != e; ++i) {
        if (!i->second->isSystem())
            continue;

        if (inList(i->first)) {
            // a constant of a binary module that the Program loaded itself, imported from the parent that has the
            // module too, is the constant to import (qore#8863)
            const ConstantEntry* ce = findEntry(i->first);
            if (ce && qore_import_is_own_module_definition(i->second->getModuleName(), ce->getModuleName())) {
                continue;
            }
            xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system constant %s due to an existing " \
                "constant with the same name in the target namespace", i->first);
            return -1;
        }

        ConstantEntry* n = new ConstantEntry(*i->second);
        cnemap.append(cnemap_t::value_type(n->getName(), n));
    }
    return 0;
}

// the run-time merge: a constant that the list has is kept, and the new one is left in the list that is merged
void ConstantList::assimilate(ConstantList& n) {
    cnemap.reserve(cnemap.size() + n.cnemap.size());
    for (size_t k = 0; k < n.cnemap.size();) {
        cnemap_t::iterator i = n.cnemap.begin() + k;
        // a constant that the list has is kept, and the new one stays in the list that is merged, which is kept with
        // the namespace that was added (qore_ns_private::runtimeAssimilate(), qore#7530)
        if (inList(i->first)) {
            ++k;
            continue;
        }
        // a constant that the list merged copied from another Program's list keeps the marking, which moves with the
        // entry (qore#8994); the room for it is allocated before the entry is moved, so that the marking cannot be
        // lost, and nothing below throws then
        const ConstantEntry* ce = i->second;
        std::vector<const ConstantEntry*>::const_iterator ni = n.findInherited(ce);
        bool is_inherited = ni != n.inherited.end();
        if (is_inherited) {
            q_reserve_one(inherited);
        }
        // "move" data to new list
        cnemap.append(cnemap_t::value_type(i->first, i->second));
        if (is_inherited) {
            inherited.insert(std::lower_bound(inherited.begin(), inherited.end(), ce,
                std::less<const ConstantEntry*>()), ce);
            // the list merged no longer has the entry
            n.inherited.erase(ni);
        }
        // the entry was moved to this list above and stays alive; the erase drops the index of n.cnemap, whose later
        // lookups scan the vector
        n.cnemap.erase(i);
        // the count of the initialized constants does not include the moved one any more
        if (k < n.runtime_init_hwm) {
            --n.runtime_init_hwm;
        }
    }
}

bool ConstantList::isInheritedExported(const char* name) const {
    for (const std::string& i : exported_inherited) {
        if (i == name) {
            return true;
        }
    }
    return false;
}

std::vector<const ConstantEntry*>::const_iterator ConstantList::findInherited(const ConstantEntry* ce) const {
    std::vector<const ConstantEntry*>::const_iterator i = std::lower_bound(inherited.begin(), inherited.end(), ce,
        std::less<const ConstantEntry*>());
    return (i != inherited.end() && *i == ce) ? i : inherited.end();
}

bool ConstantList::setInheritedExported(const char* name, bool exported) {
    for (std::vector<std::string>::iterator i = exported_inherited.begin(), e = exported_inherited.end(); i != e;
            ++i) {
        if (*i == name) {
            if (!exported) {
                exported_inherited.erase(i);
                return true;
            }
            return false;
        }
    }
    if (!exported) {
        return false;
    }
    const ConstantEntry* ce = findEntry(name);
    // only a public inherited or imported constant needs it; the Program exports its own public constants anyway
    if (!ce || !ce->isPublic() || isUserPublic(*ce)) {
        return false;
    }
    exported_inherited.push_back(name);
    return true;
}

// duplicate checking is done here
void ConstantList::assimilate(ConstantList& n, const char* type, const char* name,
        std::vector<std::string>* pending_names, std::vector<std::string>* pending_exports) {
    qore_ns_private* ns = ptr.getNs();
    const bool imported_ns = ns && ns->imported;

    // assimilate target list
    for (cnemap_t::iterator i = n.cnemap.begin(), e = n.cnemap.end(); i != e; ++i) {
        ConstantEntry* existing = findEntry(i->first);
        if (existing) {
            // A child Program can parse a user module that redeclares public API constants inherited from the
            // parent Program: the inherited constant is kept and the parsed declaration dropped, as given by
            // q_inherited_api_redeclaration() (#5331, qore#8948, qore#9136)
            QoreInheritedRedeclaration redecl = (imported_ns && existing->isPublic() && i->second->isPublic())
                ? q_inherited_api_redeclaration(existing->getModuleName(), i->second->getModuleName())
                : QoreInheritedRedeclaration::DUPLICATE;
            if (redecl == QoreInheritedRedeclaration::KEEP) {
                continue;
            }
            if (redecl == QoreInheritedRedeclaration::KEEP_IF_EQUAL) {
                // the constant of another module: the redeclaration is kept until the constants are initialized and
                // compared with it then, as one with another value is an error (qore#9159); the list takes the
                // entry, so that it is not released with the list of the parse
                assert(ns);
                ns->pending_const_redecls.reserveOne();
                ns->pending_const_redecls.add(i->second);
                // the entry now belongs to the list of pending redeclarations and stays alive with its name, which the
                // key of the value in n.cnemap points to; the list n is only cleared below
                i->second = nullptr;
                continue;
            }
            if (redecl == QoreInheritedRedeclaration::KEEP_EXPORT) {
                // the Program declares the constant, so it exports the inherited one as its own from now on; the
                // record for the rollback is allocated before the setting is changed, so that the change is always
                // recorded
                std::string export_name(i->first);
                if (pending_exports) {
                    q_reserve_one(*pending_exports);
                }
                if (setInheritedExported(i->first, true) && pending_exports) {
                    pending_exports->push_back(std::move(export_name));
                }
                continue;
            }
            parse_error(*i->second->loc, "constant \"%s\" has already been defined in %s \"%s\"", i->first, type,
                name);
            continue;
        }

        cnemap.append(cnemap_t::value_type(i->first, i->second));
        // track the new constant name for rollback support
        if (pending_names) {
            pending_names->push_back(i->first);
        }
        // the entry now belongs to this list and stays alive with its name, which the key of the value in n.cnemap
        // points to; parseDeleteAll() releases only the entries that are left in n
        i->second = nullptr;
    }

    n.parseDeleteAll();
}

void ConstantList::parseAdd(const QoreProgramLocation* loc, const std::string& name, QoreValue val,
        ClassAccess access, const char* cname, const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo) {
    if (inList(name)) {
        parse_error(*loc, "constant \"%s\" has already been defined in class \"%s\"", name.c_str(), cname);
        val.discard(nullptr);
        delete parseTypeInfo;
        return;
    }

    ConstantEntry* ce = parseCreateEntry(loc, name.c_str(), val, typeInfo, false, access, parseTypeInfo);
    cnemap.append(cnemap_t::value_type(ce->getName(), ce));
}

int ConstantList::parseInit() {
    int err = 0;
    // by index: constants can be appended meanwhile, which are initialized already
    for (size_t i = 0, e = cnemap.size(); i < e; ++i) {
        if ((cnemap.begin() + i)->second->parseInit(ptr) && !err) {
            err = -1;
        }
    }
    return err;
}

// returns the ID of the Program whose parse is committed; none if a class is registered outside of a Program, whose
// constants have values
static qore_program_id_t constant_commit_pgm_id() {
    const QoreProgram* pgm = getProgram();
    return pgm ? pgm->getProgramId() : QORE_NO_PROGRAM_ID;
}

bool ConstantList::onlyOthersToInit() const {
    const qore_program_id_t pgm_id = constant_commit_pgm_id();
    bool others = false;
    for (size_t idx = runtime_init_hwm, end = cnemap.size(); idx < end; ++idx) {
        const ConstantEntry* ce = (cnemap.begin() + idx)->second;
        if (ce->hasDelayedInit() && !ce->inDelayedInit()) {
            if (!ce->declaredByOther(pgm_id)) {
                return false;
            }
            others = true;
        }
    }
    return others;
}

int ConstantList::parseCommitRuntimeInit() {
    // the list can be shared with the Program that declares the constants: nothing is marked as initialized for it
    if (onlyOthersToInit()) {
        return 0;
    }
    int err = 0;
    const qore_program_id_t pgm_id = constant_commit_pgm_id();
    // Initialize only constants beyond the high water mark to avoid double evaluation
    // while allowing new constants added in REPL sessions (AOT mode) to be initialized
    //
    // The constants to initialize are listed first, each with a reference, as an initializer can change this list: a
    // module that it loads adds constants, which the module's commit has initialized; and with PO_ALLOW_REPARSE it can
    // parse other code or roll back a parse that another initializer started, which removes the constants of that parse
    struct EntryList {
        std::vector<std::pair<size_t, ConstantEntry*>> l;
        ~EntryList() {
            for (auto& i : l) {
                i.second->deref(nullptr);
            }
        }
    } entries;
    for (size_t idx = runtime_init_hwm, end = cnemap.size(); idx < end; ++idx) {
        ConstantEntry* ce = (cnemap.begin() + idx)->second;
        // an initializer that this thread runs has parsed the code that is committed now; the initializer of a constant
        // of another Program is run by its first read
        if (ce->hasDelayedInit() && !ce->inDelayedInit() && !ce->declaredByOther(pgm_id)) {
            entries.l.emplace_back(idx, ce);
            ce->ref();
        }
    }
    for (auto& [idx, ce] : entries.l) {
        // an entry that was removed is not initialized; the others can have moved if one was removed
        if (idx >= cnemap.size() || (cnemap.begin() + idx)->second != ce) {
            cnemap_t::const_iterator i = cnemap.begin(), e = cnemap.end();
            while (i != e && i->second != ce) {
                ++i;
            }
            if (i == e) {
                continue;
            }
        }
        //printd(5, "ConstantList::parseInit() this: %p '%s' (class: %p '%s' ns: %p '%s')\n", this, ce->getName(),
        //  ptr.getClass(), ptr.getClass() ? ptr.getClass()->name.c_str() : "n/a", ptr.getNs(),
        //  ptr.getNs() ? ptr.getNs()->name.c_str() : "n/a");
        if (ce->parseCommitRuntimeInit() && !err) {
            err = -1;
        }
    }
    runtime_init_hwm = cnemap.size();
    return err;
}

QoreHashNode* ConstantList::getInfo() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    qore_hash_private* hp = qore_hash_private::get(**h);
    for (auto& entry : cnemap) {
        if (entry.second->runtimeAllowsDomain()) {
            hp->setKeyValueIntern(entry.first, entry.second->val.refSelf());
        }
    }

    return h.release();
}

void ConstantList::parseTake(const char* name, std::vector<ConstantEntry*>& removed) {
    cnemap_t::iterator i = cnemap.find(name);
    if (i != cnemap.end()) {
        removed.push_back(i->second);
        // the marking is removed with the entry, before the entry can be freed
        std::vector<const ConstantEntry*>::const_iterator ii = findInherited(i->second);
        if (ii != inherited.end()) {
            inherited.erase(ii);
        }
        // the key of the value in the map points into the name of the entry, which is freed with the entry: the value
        // is erased before the entry is released, so that the map never holds a key of a freed entry
        // the count of the initialized constants does not include the removed one any more
        if (static_cast<size_t>(i - cnemap.begin()) < runtime_init_hwm) {
            --runtime_init_hwm;
        }
        cnemap.erase(i);
    }
}
