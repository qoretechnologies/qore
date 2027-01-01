/*
    Datasource.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    NOTE that 2 copies of connection values are kept in case
    the values are changed while a connection is in use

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
#include <qore/QoreBufferNode.h>
#include "qore/intern/qore_dbi_private.h"
#include "qore/intern/qore_ds_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreSQLStatement.h"
#include "qore/intern/QC_SQLStatement.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/xxhash.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreOpenFlags.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {
enum class DbiTypedStorage {
    List,
    Buffer,
};

struct DbiTypedShape {
    DbiTypedStorage storage = DbiTypedStorage::List;
    QoreBufferElementType buffer_type = QoreBufferElementType::Invalid;
    const QoreTypeInfo* element_type = autoTypeInfo;
    bool nullable = false;

    const QoreTypeInfo* getElementType() const {
        return nullable ? qore_get_or_nothing_type(element_type) : element_type;
    }

    const QoreTypeInfo* getColumnType() const {
        if (storage == DbiTypedStorage::Buffer) {
            return qore_get_complex_buffer_type(buffer_type, nullable);
        }
        return qore_get_complex_list_type(getElementType());
    }

    const QoreTypeInfo* getRowType() const {
        if (storage == DbiTypedStorage::Buffer) {
            return qore_buffer_element_scalar_type_info(buffer_type, nullable);
        }
        return getElementType();
    }
};

static std::string dbi_lower_type(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) -> char { return static_cast<char>(qore_ascii_tolower(c)); });

    size_t begin = 0;
    while (begin < value.size() && qore_isspace(value[begin])) {
        ++begin;
    }

    size_t end = value.size();
    while (end > begin && qore_isspace(value[end - 1])) {
        --end;
    }

    value = value.substr(begin, end - begin);
    size_t paren = value.find('(');
    if (paren != std::string::npos) {
        value.resize(paren);
        while (!value.empty() && qore_isspace(value.back())) {
            value.pop_back();
        }
    }
    return value;
}

static bool dbi_type_is_one_of(const std::string& value, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (value == name) {
            return true;
        }
    }
    return false;
}

static std::string dbi_get_string_value(QoreValue value) {
    if (value.getType() != NT_STRING) {
        return std::string();
    }

    ExceptionSink xsink;
    QoreString str;
    value.getAsString(str, 0, &xsink);
    return xsink ? std::string() : std::string(str.c_str());
}

static std::string dbi_get_desc_string(const QoreHashNode* desc, const char* key) {
    return desc ? dbi_get_string_value(desc->getKeyValue(key)) : std::string();
}

static int64 dbi_get_desc_int(const QoreHashNode* desc, const char* key, int64 def = 0) {
    if (!desc) {
        return def;
    }

    QoreValue value = desc->getKeyValue(key);
    return value.getType() == NT_INT ? value.getAsBigInt() : def;
}

static bool dbi_get_desc_nullable(const QoreHashNode* desc) {
    if (!desc) {
        return false;
    }

    QoreValue value = desc->getKeyValue("nullable");
    return value.getType() == NT_BOOLEAN ? value.getAsBool() : false;
}

static const QoreHashNode* dbi_get_desc_column(const QoreHashNode* desc, const char* key) {
    if (!desc) {
        return nullptr;
    }

    QoreValue value = desc->getKeyValue(key);
    return value.getType() == NT_HASH ? value.get<const QoreHashNode>() : nullptr;
}

static bool dbi_shape_from_native_type(const std::string& native_type, int64 maxsize, DbiTypedShape& shape) {
    std::string type = dbi_lower_type(native_type);
    if (type.empty()) {
        return false;
    }

    if (type.size() > 2 && type.compare(type.size() - 2, 2, "[]") == 0) {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, autoTypeInfo, true};
        return true;
    }

    if (!type.empty() && type[0] == '_') {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, autoTypeInfo, true};
        return true;
    }

    if (dbi_type_is_one_of(type, {"bool", "boolean", "bit", "sql_bit"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Bool, boolTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"tinyint", "int1", "sql_tinyint"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Int8, bigIntTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"smallint", "int2", "sql_smallint"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Int16, bigIntTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"integer", "int", "int4", "serial", "mediumint", "sql_integer"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Int32, bigIntTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"bigint", "int8", "bigserial", "longlong", "sql_bigint"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Int64, bigIntTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"real", "float4", "sql_real", "binary_float"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Float32, floatTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"double", "double precision", "float8", "sql_double", "binary_double"})) {
        shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Float64, floatTypeInfo, false};
        return true;
    }

    if (type == "float") {
        shape = {DbiTypedStorage::Buffer,
            maxsize == 4 ? QoreBufferElementType::Float32 : QoreBufferElementType::Float64, floatTypeInfo, false};
        return true;
    }

    if (dbi_type_is_one_of(type, {"numeric", "decimal", "number", "sql_numeric", "sql_decimal"})) {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, numberTypeInfo, false};
        return true;
    }

    if (type.find("char") != std::string::npos || type.find("text") != std::string::npos
            || type.find("clob") != std::string::npos || type == "string" || type == "enum"
            || type == "set" || type == "uuid" || type == "xml") {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, stringTypeInfo, true};
        return true;
    }

    if (type.find("date") != std::string::npos || type.find("time") != std::string::npos) {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, dateTypeInfo, false};
        return true;
    }

    if (type.find("binary") != std::string::npos || type.find("blob") != std::string::npos
            || type == "bytea" || type == "raw" || type == "varbinary") {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, binaryTypeInfo, false};
        return true;
    }

    if (type == "json" || type == "jsonb" || type == "geometry" || type == "geography") {
        shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, autoTypeInfo, true};
        return true;
    }

    return false;
}

static bool dbi_shape_from_desc(const QoreHashNode* desc, DbiTypedShape& shape) {
    if (!desc) {
        return false;
    }

    if (dbi_shape_from_native_type(dbi_get_desc_string(desc, "native_type"), dbi_get_desc_int(desc, "maxsize"), shape)) {
        shape.nullable = shape.nullable || dbi_get_desc_nullable(desc);
        return true;
    }

    switch (dbi_get_desc_int(desc, "type", NT_NOTHING)) {
        case NT_BOOLEAN:
            shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Bool, boolTypeInfo, dbi_get_desc_nullable(desc)};
            return true;
        case NT_INT:
            shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Int64, bigIntTypeInfo, dbi_get_desc_nullable(desc)};
            return true;
        case NT_FLOAT:
            shape = {DbiTypedStorage::Buffer, QoreBufferElementType::Float64, floatTypeInfo, dbi_get_desc_nullable(desc)};
            return true;
        case NT_NUMBER:
            shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, numberTypeInfo, dbi_get_desc_nullable(desc)};
            return true;
        case NT_STRING:
            shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, stringTypeInfo, true};
            return true;
        case NT_DATE:
            shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, dateTypeInfo, dbi_get_desc_nullable(desc)};
            return true;
        case NT_BINARY:
            shape = {DbiTypedStorage::List, QoreBufferElementType::Invalid, binaryTypeInfo,
                dbi_get_desc_nullable(desc)};
            return true;
        default:
            break;
    }

    return false;
}

enum class DbiInferredKind {
    Unknown,
    Bool,
    Int,
    Float,
    Number,
    String,
    Date,
    Binary,
    Auto,
};

static DbiInferredKind dbi_value_kind(QoreValue value) {
    switch (value.getType()) {
        case NT_BOOLEAN:
            return DbiInferredKind::Bool;
        case NT_INT:
            return DbiInferredKind::Int;
        case NT_FLOAT:
            return DbiInferredKind::Float;
        case NT_NUMBER:
            return DbiInferredKind::Number;
        case NT_STRING:
            return DbiInferredKind::String;
        case NT_DATE:
            return DbiInferredKind::Date;
        case NT_BINARY:
            return DbiInferredKind::Binary;
        default:
            return DbiInferredKind::Auto;
    }
}

static void dbi_merge_kind(DbiInferredKind& current, DbiInferredKind value) {
    if (current == DbiInferredKind::Unknown) {
        current = value;
        return;
    }
    if (current == value) {
        return;
    }
    if ((current == DbiInferredKind::Int && value == DbiInferredKind::Float)
            || (current == DbiInferredKind::Float && value == DbiInferredKind::Int)) {
        current = DbiInferredKind::Float;
        return;
    }
    if ((current == DbiInferredKind::Int || current == DbiInferredKind::Float
            || current == DbiInferredKind::Number)
            && (value == DbiInferredKind::Int || value == DbiInferredKind::Float
                || value == DbiInferredKind::Number)) {
        current = DbiInferredKind::Number;
        return;
    }
    current = DbiInferredKind::Auto;
}

static DbiTypedShape dbi_shape_from_kind(DbiInferredKind kind, bool nullable) {
    switch (kind) {
        case DbiInferredKind::Bool:
            return {DbiTypedStorage::Buffer, QoreBufferElementType::Bool, boolTypeInfo, nullable};
        case DbiInferredKind::Int:
            return {DbiTypedStorage::Buffer, QoreBufferElementType::Int64, bigIntTypeInfo, nullable};
        case DbiInferredKind::Float:
            return {DbiTypedStorage::Buffer, QoreBufferElementType::Float64, floatTypeInfo, nullable};
        case DbiInferredKind::Number:
            return {DbiTypedStorage::List, QoreBufferElementType::Invalid, numberTypeInfo, nullable};
        case DbiInferredKind::String:
            return {DbiTypedStorage::List, QoreBufferElementType::Invalid, stringTypeInfo, nullable};
        case DbiInferredKind::Date:
            return {DbiTypedStorage::List, QoreBufferElementType::Invalid, dateTypeInfo, nullable};
        case DbiInferredKind::Binary:
            return {DbiTypedStorage::List, QoreBufferElementType::Invalid, binaryTypeInfo, nullable};
        default:
            return {DbiTypedStorage::List, QoreBufferElementType::Invalid, autoTypeInfo, true};
    }
}

static DbiTypedShape dbi_infer_list_shape(const QoreListNode* list, ExceptionSink* xsink) {
    DbiInferredKind kind = DbiInferredKind::Unknown;
    bool nullable = false;

    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "typed DBI result inference")) {
            return dbi_shape_from_kind(DbiInferredKind::Auto, true);
        }

        QoreValue value = i.getValue();
        if (value.getType() == NT_NOTHING || value.getType() == NT_NULL) {
            nullable = true;
            continue;
        }
        dbi_merge_kind(kind, dbi_value_kind(value));
    }

    return dbi_shape_from_kind(kind, nullable);
}

static bool dbi_list_has_nulls(const QoreListNode* list, ExceptionSink* xsink) {
    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "typed DBI result null scan")) {
            return true;
        }
        qore_type_t value_type = i.getValue().getType();
        if (value_type == NT_NOTHING || value_type == NT_NULL) {
            return true;
        }
    }
    return false;
}

static QoreListNode* dbi_make_typed_list(const QoreListNode* source, const QoreTypeInfo* element_type,
        ExceptionSink* xsink) {
    if (element_type == autoTypeInfo) {
        return source->listRefSelf();
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(element_type), xsink);
    ConstListIterator i(source);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "typed DBI list conversion")) {
            return nullptr;
        }

        rv->push(i.getReferencedValue(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    return rv.release();
}

static QoreValue dbi_make_column_value(const QoreListNode* source, const DbiTypedShape& shape,
        ExceptionSink* xsink) {
    if (shape.storage == DbiTypedStorage::Buffer) {
        return new QoreBufferNode(shape.buffer_type, shape.nullable, source, xsink);
    }

    return dbi_make_typed_list(source, shape.getElementType(), xsink);
}

static bool dbi_append_signature(std::string& signature, const qore_dbi_typed_result_members_t& members,
        ExceptionSink* xsink) {
    signature = "typed-dbi-result-v1|";
    for (size_t i = 0; i < members.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "typed DBI result signature")) {
            return true;
        }
        signature += std::to_string(i);
        signature += ':';
        signature += members[i].first;
        signature += ':';
        signature += QoreTypeInfo::getPath(members[i].second);
        signature += ';';
    }
    return false;
}

struct DbiTypedColumnInfo {
    std::string name;
    const QoreListNode* source = nullptr;
    DbiTypedShape shape;
};
}

void qore_ds_private::statementExecuted(int rc) {
    // we always assume we are in a transaction after executing a transaction-relevant statement
    // unless the connection was aborted; a connection that recovery code opened again is not in the transaction of the
    // call that lost it
    if (isInterrupted()) {
        return;
    }
    if (!inTransaction()) {
        // DBActionHelper holds the connection for the statement independently of these flags. A server that
        // commits each statement itself has no pending work. An observer borrows its caller's connection, so
        // keep tracking its statements for endObserverTransaction() to detach before the caller releases it.
        if (serverAutoCommit() && !QoreDsObserverCall::isNested(this)) {
            autocommit_statement = !connection_aborted;
            return;
        }
        if (!connection_aborted) {
            assert(!active_transaction);
            assert(isopen);
            setInTransaction(true);
            active_transaction = true;
            return;
        }
    }
    else if (!rc && !active_transaction)
        active_transaction = true;
}

void qore_ds_private::clearTypedResultHashDeclCache() {
    QoreDsLock al(m);
    // a cache inherited from the parent of a child process created with fork() is given up, not released
    typed_result_hashdecl_cache_t* cache = typed_result_hashdecl_cache.peek();
    if (!cache) {
        return;
    }
    size_t count = 0;
    for (auto& i : *cache) {
        if (count && !(count % 100)) {
            qore_check_cancel(nullptr, "typed DBI result hashdecl cache cleanup");
        }
        typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(i.second))->deref();
        ++count;
    }
    typed_result_hashdecl_cache.reset();
}

const TypedHashDecl* qore_ds_private::getTypedResultHashDecl(const char* driver_name, const std::string& signature,
        const qore_dbi_typed_result_members_t& members, ExceptionSink* xsink) {
    QoreDsLock al(m);
    // a cache inherited from the parent of a child process created with fork() is not read: the child mints its own
    // hashdecls
    if (typed_result_hashdecl_cache_t* cache = typed_result_hashdecl_cache.peek()) {
        auto i = cache->find(signature);
        if (i != cache->end()) {
            return i->second;
        }
    }

    std::string safe_driver;
    if (driver_name) {
        for (const char* p = driver_name; *p; ++p) {
            unsigned char c = static_cast<unsigned char>(*p);
            safe_driver += qore_isalnum(c) ? static_cast<char>(c) : '_';
        }
    }
    if (safe_driver.empty()) {
        safe_driver = "dbi";
    }

    unsigned hash = XXH32(signature.data(), signature.size(), 0);
    char hash_str[9];
    snprintf(hash_str, sizeof(hash_str), "%08x", hash);

    std::string name = "__minted_" + safe_driver + "_" + hash_str;
    TypedHashDeclHolder hd_holder(new TypedHashDecl(name.c_str(), name.c_str()));
    TypedHashDecl* hd = *hd_holder;
    for (size_t n = 0; n < members.size(); ++n) {
        if (n && !(n % 100) && qore_check_cancel(xsink, "typed DBI result hashdecl creation")) {
            return nullptr;
        }
        const auto& member = members[n];
        hd->addMember(member.first.c_str(), member.second, QoreValue());
    }

    typed_result_hashdecl_cache.get()[signature] = hd_holder.release();
    return hd;
}

qore_ds_option_setter::qore_ds_option_setter(const qore_ds_option_setter* source, bool copier)
        // getCallerRestrictions() needs a thread that Qore knows; C++ code can create or configure a datasource on a
        // thread without Qore thread data, where no Qore code is calling, so nothing restricts it (qore#6142)
        : restrictions(is_valid_qore_thread() ? QoreModuleCommandRestrictions::getCallerRestrictions()
            : QoreModuleCommandRestrictions()),
        // the domains of the code that library code acts for (qore#7910); empty without Qore thread data; those of the
        // code that chose, for a datasource created for its choice (a creator snapshot or proof, qore#8320)
        caller_domains(source ? source->caller_domains : qore_get_caller_restricted_domains()),
        // decides without allocating: nothing that can fail follows the reference to the policy manager
        allows_uncontrolled(qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)),
        allows_raw(source ? source->allows_raw : qore_sandbox_allows_raw_datasources(QoreSandboxManagerHelper::Policy)),
        copier(copier),
        // fails closed (issue #6942): code that a policy governs whose policy cannot be resolved gets a policy that
        // denies every access
        policy(qore_sandbox_policy_fail_closed(qore_find_thread_sandbox_policy_manager_ref())),
        // the raw policy of the code that chose (qore#8320), without the confinements of its calls (qore#7832); cannot
        // throw
        raw_policy(source ? source->raw_policy : qore_find_thread_sandbox_raw_policy_manager_ref(policy)) {
    if (source && raw_policy) {
        raw_policy->ref();
    }
    // without a policy manager, allows_uncontrolled is not always true: a context that the code reaches can refuse
    // uncontrolled APIs without a manager, such as that of sandboxed code that no manager governs and that is
    // restricted from a domain that they do not enforce (qore#8947, qore#9621); allowsUncontrolledApis() then refuses
}

bool qore_ds_option_setter::allowsRawDatasources() const {
    // the same rule as SandboxManager::isRawDatasourceCreationAllowed(): code restricted from the database domain
    // chooses no target (qore#8320)
    if (caller_domains.hasAny(QoreParseOptions(QDOM_DATABASE))) {
        return false;
    }
    // without a manager: the decision of the walk when the record was made, which applies the restriction classes of
    // the code as well
    if (!raw_policy) {
        return allows_raw;
    }
    // read now, as allowsUncontrolledApis() does: the setting, or uncontrolled APIs that the code can use, which reach
    // any database; code restricted from a restriction class (by its parse options or those of the code that it acts
    // for) is refused uncontrolled APIs that do not enforce it, so its sandbox's denial holds (qore#7832)
    return raw_policy->getRawDatasourcePolicySetting()
        || (!(caller_domains.getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)
            && raw_policy->getRawDatasourcePolicy());
}

bool qore_ds_option_setter::allowsUncontrolledApis() const {
    // read now: a host that changes the policy of the sandbox later is honored in both directions (qore#6142)
    return policy ? policy->getUncontrolledApiPolicy() : allows_uncontrolled;
}

qore_ds_creators_t qore_ds_make_creators(const qore_ds_setter_t& creator) {
    assert(creator);
    return std::make_shared<const std::vector<qore_ds_setter_t>>(1, creator);
}

qore_ds_creators_t qore_ds_merge_creators(const qore_ds_setter_t& a, const qore_ds_creators_t& b) {
    assert(a);
    assert(b);
    std::vector<qore_ds_setter_t> v;
    v.reserve(b->size() + 1);
    v.push_back(a);
    // the entries of b are not equivalent to each other
    for (const qore_ds_setter_t& i : *b) {
        if (!a->isEquivalent(*i)) {
            v.push_back(i);
        }
    }
    return std::make_shared<const std::vector<qore_ds_setter_t>>(std::move(v));
}

namespace {
//! returns true if \a v has a record equivalent to \a s
bool qore_ds_has_equivalent(const std::vector<qore_ds_setter_t>& v, const qore_ds_setter_t& s) {
    for (const qore_ds_setter_t& i : v) {
        if (i->isEquivalent(*s)) {
            return true;
        }
    }
    return false;
}
}

qore_ds_creators_t qore_ds_merge_creators(const qore_ds_creators_t& a, const qore_ds_creators_t& b) {
    assert(a);
    assert(b);
    if (a == b) {
        return a;
    }
    std::vector<qore_ds_setter_t> v;
    for (const qore_ds_setter_t& i : *b) {
        if (!qore_ds_has_equivalent(*a, i)) {
            if (v.empty()) {
                v.reserve(a->size() + b->size());
                v.insert(v.end(), a->begin(), a->end());
            }
            v.push_back(i);
        }
    }
    if (v.empty()) {
        // every entry of b is equivalent to one of a
        return a;
    }
    return std::make_shared<const std::vector<qore_ds_setter_t>>(std::move(v));
}

//! the entries of a QoreDatasourceConnectChoosers object: records of code, without duplicates (qore#6142)
struct qore_ds_connect_choosers_private {
    std::vector<qore_ds_setter_t> entries;

    //! adds \a s if it is not an entry already; can throw std::bad_alloc
    void add(const qore_ds_setter_t& s) {
        if (s && std::find(entries.begin(), entries.end(), s) == entries.end()) {
            entries.push_back(s);
        }
    }

    //! returns entry \a i, or nullptr if it is out of range
    const qore_ds_option_setter* get(size_t i) const {
        assert(i < entries.size());
        return i < entries.size() ? entries[i].get() : nullptr;
    }
};

QoreDatasourceConnectChoosers::QoreDatasourceConnectChoosers() noexcept : priv(nullptr) {
}

QoreDatasourceConnectChoosers::~QoreDatasourceConnectChoosers() {
    delete priv;
}

size_t QoreDatasourceConnectChoosers::size() const {
    return priv ? priv->entries.size() : 0;
}

bool QoreDatasourceConnectChoosers::allowsUncontrolledApis() const {
    // an empty record is never a permission: a filled record always has a creator
    if (!priv || priv->entries.empty()) {
        return false;
    }
    for (const qore_ds_setter_t& i : priv->entries) {
        if (!i->allowsUncontrolledApis()) {
            return false;
        }
    }
    return true;
}

bool QoreDatasourceConnectChoosers::allowsUncontrolledApis(size_t i) const {
    // an entry that does not exist is never a permission
    const qore_ds_option_setter* s = priv ? priv->get(i) : nullptr;
    assert(s);
    return s ? s->allowsUncontrolledApis() : false;
}

bool QoreDatasourceConnectChoosers::getRestrictions(size_t i, QoreModuleCommandRestrictions& r) const {
    const qore_ds_option_setter* s = priv ? priv->get(i) : nullptr;
    assert(s);
    if (!s) {
        return false;
    }
    r = s->getRestrictions();
    return true;
}

bool QoreDatasourceConnectChoosers::getCallerDomainRestrictions(size_t i, QoreParseOptions& po) const {
    const qore_ds_option_setter* s = priv ? priv->get(i) : nullptr;
    assert(s);
    if (!s) {
        return false;
    }
    po = s->getCallerDomainRestrictions();
    return true;
}

QoreSandboxManager* QoreDatasourceConnectChoosers::getPolicyManagerRef(size_t i) const {
    const qore_ds_option_setter* s = priv ? priv->get(i) : nullptr;
    assert(s);
    return s ? s->getPolicyManagerRef() : nullptr;
}

void QoreDatasourceConnectChoosers::clear() {
    if (priv) {
        // the records are released after the vector is emptied, so that this object is consistent if one of them
        // releases the last reference to a policy manager
        std::vector<qore_ds_setter_t> old;
        old.swap(priv->entries);
    }
}

int qore_ds_private::getConnectChoosers(QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const {
    // the creators: one pointer, copied in a leaf section; the vector is never changed once it is shared
    return getConnectChoosersIntern(getCreators(), c, xsink);
}

int qore_ds_private::getInUseConnectChoosers(QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const {
    // the creators copied with the values in use: no other section on the pending values (qore#5747)
    return getConnectChoosersIntern(conn_creators ? conn_creators : getCreators(), c, xsink);
}

template <typename F>
void qore_ds_private::visitConnectChoosers(const qore_ds_creators_t& cr, F f) const {
    assert(cr && !cr->empty());
    // the setters of the options that choose the connection target (qore#8343): the options can choose the target, or
    // part of it (a data source name, a connection string or URL, a server, a file), so their setters chose the
    // connection as the setters of the connection values do; read in a leaf section, as getOptionSnapshotIntern()
    // reads them, and filtered by the driver's declarations outside it
    qore_ds_option_setter_map_t opts;
    std::string pending_name;
    qore_ds_setter_t pending_setter;
    {
        QoreDsLock al(m, QoreDsLock::Leaf);
        opts = opt_setters;
        // an option that is being given to the driver of an open connection counts too
        if (pending_opt_setter) {
            pending_name = pending_opt_name;
            pending_setter = pending_opt_setter;
        }
    }
    const qore_dbi_private* driver = dsl ? qore_dbi_private::get(*dsl) : nullptr;
    // fail-closed: without a driver, every option counts
    auto is_destination = [driver](const std::string& name) -> bool {
        return !driver || driver->isDestinationOption(name.c_str());
    };

    for (const qore_ds_setter_t& i : *cr) {
        f(i, ConnectChooserRole{ConnectChooserRole::Creator, QDCP_COUNT, nullptr});
    }
    // the setters of the values in use: owned by the thread that holds the connection, which calls this
    for (unsigned i = 0; i < QDCP_COUNT; ++i) {
        if (param_setter[i]) {
            f(param_setter[i], ConnectChooserRole{ConnectChooserRole::Value, (qore_ds_conn_param)i, nullptr});
        }
    }
    for (const auto& i : opts) {
        if (i.second && is_destination(i.first)) {
            f(i.second, ConnectChooserRole{ConnectChooserRole::Option, QDCP_COUNT, i.first.c_str()});
        }
    }
    if (pending_setter && is_destination(pending_name)) {
        f(pending_setter, ConnectChooserRole{ConnectChooserRole::Option, QDCP_COUNT, pending_name.c_str()});
    }
}

int qore_ds_private::getConnectChoosersIntern(const qore_ds_creators_t& cr, QoreDatasourceConnectChoosers& c,
        ExceptionSink* xsink) const {
    try {
        std::unique_ptr<qore_ds_connect_choosers_private> np(new qore_ds_connect_choosers_private);
        np->entries.reserve(cr->size() + QDCP_COUNT + 1);
        visitConnectChoosers(cr, [&np](const qore_ds_setter_t& s, const ConnectChooserRole&) {
            np->add(s);
        });
        if (!c.priv) {
            c.priv = np.release();
        } else {
            // the previous entries are released when np is destroyed
            c.priv->entries.swap(np->entries);
        }
        return 0;
    } catch (const std::bad_alloc&) {
        c.clear();
        xsink->outOfMemory();
        return -1;
    }
}

int qore_ds_private::checkRawDatasourceChoosers(ExceptionSink* xsink) const {
    // the names of the connection values in a message; never the values
    static const char* value_names[QDCP_COUNT] = {
        "user name", "password", "database name", "host name", "port",
    };
    try {
        // the chooser that is reported: the first that may not choose the target
        bool denied = false;
        std::string desc;
        // the creators copied with the values in use, as for the destinations (getInUseConnectChoosers())
        visitConnectChoosers(conn_creators ? conn_creators : getCreators(),
                [&](const qore_ds_setter_t& s, const ConnectChooserRole& role) {
            if (denied || s->isCopier() || s->allowsRawDatasources()) {
                return;
            }
            denied = true;
            switch (role.kind) {
                case ConnectChooserRole::Creator:
                    desc = "the code that created the datasource";
                    break;
                case ConnectChooserRole::Value:
                    desc = "the code that set the ";
                    desc += value_names[role.param];
                    break;
                case ConnectChooserRole::Option:
                    desc = "the code that set option '";
                    desc += role.option;
                    desc += "'";
                    break;
            }
        });
        if (!denied) {
            return 0;
        }
        qore_raise_access_refusal(xsink, QoreAccessKind::Datasource,
            "the connection target of the datasource was chosen by "
            "code that may not choose the connection target of a datasource (%s): a sandbox that governs it does "
            "not allow raw datasources, or the code is restricted from database access; such code may use only the "
            "datasources and pools that trusted code lends it", desc.c_str());
        return -1;
    } catch (const std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
}

int Datasource::getConnectChoosers(QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const {
    return priv->getConnectChoosers(c, xsink);
}

const QoreListNode* Datasource::getCheckedConnectTargets() const {
    return priv->checked_targets;
}

QoreDsRestrictingManagers::~QoreDsRestrictingManagers() {
    for (QoreSandboxManager* sm : managers) {
        // a sandbox manager has no Qore data to release with an exception sink
        sm->deref();
    }
}

void QoreDsRestrictingManagers::add(QoreSandboxManager* sm) {
    assert(sm);
    if (std::find(managers.begin(), managers.end(), sm) != managers.end()) {
        sm->deref();
        return;
    }
    managers.push_back(sm);
}

int qore_ds_private::getRestrictingManagers(QoreDsRestrictingManagers& managers, ExceptionSink* xsink) const {
    // the code that chose the connection is read from the snapshot of the values that the connection is opened with,
    // which setConnectionValues() copied in one section: the destinations that are checked are those of the values
    // that the driver connects with, and no other section on the pending values is taken
    QoreDatasourceConnectChoosers ch;
    if (getInUseConnectChoosers(ch, xsink)) {
        return -1;
    }
    for (size_t i = 0, e = ch.size(); i < e; ++i) {
        QoreSandboxManager* sm = ch.getPolicyManagerRef(i);
        if (!sm) {
            continue;
        }
        // outgoing connections only: a bind policy that denies binds (the default of a tenant sandbox) makes the manager
        // restrict as networkRestricts() reports, but says nothing of the destinations of a connection, which no driver
        // that cannot report them may be refused for (qore#9158)
        if (!sm->network().isRestricting() && !sm->filesystemRestricts()) {
            sm->deref();
            continue;
        }
        // each manager once: the creator and the setters are often governed by the same sandbox
        managers.add(sm);
    }
    return 0;
}

//! raises a database connection denial exception with a restricted or full description depending on the caller
void qore_dbi_raise_connect_denied(ExceptionSink* xsink, const char* err,
        const char* restricted_desc, const char* full_desc) {
    assert(xsink && err && restricted_desc && full_desc);
    const char* text = qore_dbi_msg_restricted() ? restricted_desc : full_desc;
    xsink->raiseException(err, "%s", qore_msg_text(text).c_str());
}

//! filters policy-refusal and path/resolution exceptions in \a local_xsink for restricted callers, leaving
//! non-policy exceptions (such as thread cancellation, program interrupt, or sandbox limits) untouched, then
//! assimilates into \a xsink; restricted texts name no value of the connection (qore#10174)
static void qore_dbi_filter_policy_exception(ExceptionSink& local_xsink, ExceptionSink* xsink,
        const char* driver, bool is_socket = false) {
    for (QoreException* e = qore_es_private::get(local_xsink)->head; e; e = e->next) {
        QoreStringDataHelper err(e->err);
        if (!err) {
            continue;
        }
        const char* err_str = err.c_str();
        QoreString replacement_text;
        bool replace = false;
        if (!strcmp(err_str, "NETWORK-ACCESS-DENIED")) {
            replacement_text.sprintf("the %s connection is denied by the sandbox", driver);
            replace = true;
        } else if (!strcmp(err_str, "FILESYSTEM-ACCESS-DENIED")) {
            if (is_socket) {
                replacement_text.sprintf("the UNIX socket of the %s connection is denied by the sandbox", driver);
            } else {
                replacement_text.sprintf("a file required by the %s connection is denied by the sandbox", driver);
            }
            replace = true;
        } else if (!strcmp(err_str, "SOCKET-CONNECT-ERROR")) {
            replacement_text.sprintf("the UNIX socket of the %s connection cannot be used", driver);
            replace = true;
        } else if (!strcmp(err_str, "SANDBOX-PATH-ERROR")) {
            if (is_socket) {
                replacement_text.sprintf("the UNIX socket of the %s connection cannot be checked against the sandbox",
                    driver);
            } else {
                replacement_text.sprintf("a file required by the %s connection cannot be checked against the sandbox",
                    driver);
            }
            replace = true;
        } else if (!strcmp(err_str, "QOREADDRINFO-GETINFO-ERROR")) {
            replacement_text.sprintf("a destination of the %s connection cannot be resolved, so the connection "
                "cannot be checked against the sandbox", driver);
            replace = true;
        }
        if (replace) {
            QoreStringNode* replacement = new QoreStringNode(replacement_text.c_str());
            qore_exception_release_value(e->desc);
            e->desc = replacement;
            qore_exception_release_value(e->arg);
            e->arg = QoreValue();
        }
    }
    xsink->assimilate(local_xsink);
}

//! returns the numeric address of a resolved address, or an empty string if it cannot be formatted
static std::string qore_dbi_numeric_address(const struct sockaddr* addr, socklen_t len) {
    char buf[NI_MAXHOST];
    if (getnameinfo(addr, len, buf, sizeof(buf), nullptr, 0, NI_NUMERICHOST)) {
        return std::string();
    }
    return buf;
}

//! checks a TCP destination of a connection against the sandboxes; returns the hash of the checked destination
/** The host is resolved once, and every address is checked with the host name (so that an allowed host pattern
    applies) against every sandbox; the addresses are given to the driver, which connects to them only
*/
static QoreHashNode* qore_dbi_check_tcp_target(const char* driver, const QoreStringNode* host,
        int64 port, const QoreDsRestrictingManagers& managers, ExceptionSink* xsink) {
    const bool restricted = qore_dbi_msg_restricted();
    if (host->empty() || port < 1 || port > 65535) {
        if (!restricted) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s driver reported an invalid destination of a "
                "connection (host '%s', port " QLLD "), which cannot be checked against the sandbox", driver,
                qore_msg_text(*host).c_str(), port);
        } else {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s driver reported an invalid destination of a "
                "connection, which cannot be checked against the sandbox", driver);
        }
        return nullptr;
    }
    QoreString service;
    service.sprintf(QLLD, port);
    QoreAddrInfo ai;
    {
        // a resolution error is reported as a denial: the destination cannot be checked; non-resolution exceptions
        // (thread cancellation, interrupt, sandbox limits) pass through unchanged, while any chained resolution
        // error is filtered for restricted callers (qore#10174)
        ExceptionSink rxsink;
        if (ai.getInfo(&rxsink, host->c_str(), service.c_str(), Q_AF_UNSPEC, 0, Q_SOCK_STREAM) || !ai.getAddrInfo()) {
            bool non_dns_error = false;
            for (const QoreException* e = qore_es_private::get(rxsink)->head; e; e = e->next) {
                QoreStringDataHelper err(e->err);
                if (!err || strcmp(err.c_str(), "QOREADDRINFO-GETINFO-ERROR")) {
                    non_dns_error = true;
                    break;
                }
            }
            if (non_dns_error) {
                if (restricted) {
                    qore_dbi_filter_policy_exception(rxsink, xsink, driver);
                } else {
                    xsink->assimilate(rxsink);
                }
                return nullptr;
            }
            rxsink.clear();
            if (!restricted) {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "the host '%s' of a %s connection cannot be resolved, "
                    "so the connection cannot be checked against the sandbox", qore_msg_text(*host).c_str(), driver);
            } else {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "a destination of a %s connection cannot be resolved, "
                    "so the connection cannot be checked against the sandbox", driver);
            }
            return nullptr;
        }
    }
    ReferenceHolder<QoreListNode> addresses(new QoreListNode(stringTypeInfo), xsink);
    for (struct addrinfo* p = ai.getAddrInfo(); p; p = p->ai_next) {
        if (p->ai_family != AF_INET && p->ai_family != AF_INET6) {
            continue;
        }
        for (QoreSandboxManager* sm : managers.get()) {
            if (!restricted) {
                if (!sm->checkNetworkAccess(host->c_str(), p->ai_addr, (socklen_t)p->ai_addrlen, QSEC_NET_TCP, xsink)) {
                    return nullptr;
                }
            } else {
                ExceptionSink local_xsink;
                if (!sm->checkNetworkAccess(host->c_str(), p->ai_addr, (socklen_t)p->ai_addrlen, QSEC_NET_TCP,
                        &local_xsink)) {
                    qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                    return nullptr;
                }
            }
        }
        std::string addr = qore_dbi_numeric_address(p->ai_addr, (socklen_t)p->ai_addrlen);
        if (addr.empty()) {
            if (!restricted) {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "an address of the host '%s' of a %s connection cannot "
                    "be given to the driver, so the connection cannot be checked against the sandbox",
                    qore_msg_text(*host).c_str(), driver);
            } else {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "an address of a %s connection cannot be given to the "
                    "driver, so the connection cannot be checked against the sandbox", driver);
            }
            return nullptr;
        }
        // each address once: a host can resolve to an address more than once (one for each socket type)
        bool found = false;
        ConstListIterator i(*addresses);
        while (i.next()) {
            // note: safe; the list holds the string nodes made below
            if (addr == i.getValue().get<const QoreStringNode>()->c_str()) {
                found = true;
                break;
            }
        }
        if (!found) {
            addresses->push(new QoreStringNode(addr), xsink);
        }
    }
    if (addresses->empty()) {
        if (!restricted) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the host '%s' of a %s connection has no IPv4 or IPv6 "
                "address, so the connection cannot be checked against the sandbox", qore_msg_text(*host).c_str(),
                driver);
        } else {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "a destination of a %s connection has no IPv4 or IPv6 "
                "address, so the connection cannot be checked against the sandbox", driver);
        }
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("host", host->refSelf(), xsink);
    rv->setKeyValue("port", port, xsink);
    rv->setKeyValue("addresses", addresses.release(), xsink);
    return rv.release();
}

//! checks a UNIX socket destination of a connection against the sandboxes; returns the hash of the checked destination
static QoreHashNode* qore_dbi_check_socket_target(const char* driver, const QoreStringNode* path,
        const QoreDsRestrictingManagers& managers, ExceptionSink* xsink) {
    const bool restricted = qore_dbi_msg_restricted();
#ifdef _Q_WINDOWS
    if (!restricted) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the %s connection uses the UNIX socket '%s', which cannot be "
            "checked against the sandbox on this platform", driver, qore_msg_path(*path).c_str());
    } else {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the %s connection uses a UNIX socket, which cannot be "
            "checked against the sandbox on this platform", driver);
    }
    return nullptr;
#else
    // an abstract socket (Linux) is not a file that the filesystem policy can decide on
    if (path->empty() || path->c_str()[0] != '/') {
        if (!restricted) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s connection uses the UNIX socket '%s', which is not "
                "an absolute path and cannot be checked against the sandbox", driver, qore_msg_path(*path).c_str());
        } else {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s connection uses a UNIX socket that is not an "
                "absolute path and cannot be checked against the sandbox", driver);
        }
        return nullptr;
    }
    for (QoreSandboxManager* sm : managers.get()) {
        if (!restricted) {
            if (qore_socket_check_unix_sandbox_rules(*sm, path->c_str(), false, xsink)) {
                return nullptr;
            }
        } else {
            ExceptionSink local_xsink;
            if (qore_socket_check_unix_sandbox_rules(*sm, path->c_str(), false, &local_xsink)) {
                qore_dbi_filter_policy_exception(local_xsink, xsink, driver, true);
                return nullptr;
            }
        }
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("socket", path->refSelf(), xsink);
    return rv.release();
#endif
}

int qore_ds_private::checkConnectTargets(ExceptionSink* xsink) {
    clearCheckedTargets();
    QoreDsRestrictingManagers managers;
    if (getRestrictingManagers(managers, xsink)) {
        return -1;
    }
    if (managers.empty()) {
        // no sandbox that restricts network or filesystem access chose the connection: nothing is checked
        return 0;
    }
    const qore_dbi_private* drv = qore_dbi_private::get(*dsl);
    // a driver that reaches local resources only checks them itself (qore_dbi_check_connect_path())
    if (drv->caps & DBI_CAP_LOCAL_ONLY) {
        return 0;
    }
    if (!drv->f.get_connect_targets) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network, "the %s driver cannot report the destinations of its "
            "connections, so it cannot be used for a connection chosen by code whose sandbox restricts network or "
            "filesystem access", drv->name);
        return -1;
    }
    ReferenceHolder<QoreListNode> targets(drv->f.get_connect_targets(ds, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    if (!targets || targets->empty()) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the %s driver reported no destination for a connection, "
            "which therefore cannot be checked against the sandbox", drv->name);
        return -1;
    }
    ReferenceHolder<QoreListNode> checked(new QoreListNode(autoTypeInfo), xsink);
    ConstListIterator i(*targets);
    while (i.next()) {
        const QoreHashNode* t = i.getValue().getType() == NT_HASH ? i.getValue().get<const QoreHashNode>() : nullptr;
        QoreValue socket = t ? t->getKeyValue("socket") : QoreValue();
        QoreValue host = t ? t->getKeyValue("host") : QoreValue();
        QoreValue port = t ? t->getKeyValue("port") : QoreValue();
        QoreHashNode* c;
        // a driver can report a value that it was given, which can be an inline short string with no node (issue
        // #7038)
        if (socket.getType() == NT_STRING && host.isNothing()) {
            c = qore_dbi_check_socket_target(drv->name, *QoreStringNodeValueHelper(socket), managers, xsink);
        } else if (host.getType() == NT_STRING && port.getType() == NT_INT && socket.isNothing()) {
            c = qore_dbi_check_tcp_target(drv->name, *QoreStringNodeValueHelper(host), port.getAsBigInt(),
                managers, xsink);
        } else {
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s driver reported an invalid destination of a "
                "connection, which cannot be checked against the sandbox", drv->name);
            return -1;
        }
        if (!c) {
            return -1;
        }
        checked->push(c, xsink);
    }
    checked_targets = checked.release();
    return 0;
}

//! checks a TCP destination checked at open again for a reconnect, against the policies in force now (qore#8669)
/** Each address that the connection was given is checked with the host name, so that a host pattern of a policy
    still applies; the host name is not resolved again, as the driver reconnects to these addresses only
*/
static int qore_dbi_recheck_tcp_target(const char* driver, const QoreHashNode& t,
        const QoreDsRestrictingManagers& managers, ExceptionSink* xsink) {
    QoreValue host = t.getKeyValue("host");
    QoreValue port = t.getKeyValue("port");
    QoreValue addresses = t.getKeyValue("addresses");
    if (host.getType() != NT_STRING || port.getType() != NT_INT || addresses.getType() != NT_LIST
            || addresses.get<const QoreListNode>()->empty()) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "a destination of the %s connection that was checked when it "
            "was opened cannot be read, so its reconnect cannot be checked against the sandbox", driver);
        return -1;
    }
    QoreStringNodeValueHelper h(host);
    const bool restricted = qore_dbi_msg_restricted();
    QoreString service;
    service.sprintf(QLLD, port.getAsBigInt());
    ConstListIterator i(addresses.get<const QoreListNode>());
    while (i.next()) {
        QoreValue a = i.getValue();
        struct addrinfo hints = {};
        // the address and the port are numeric: nothing is resolved
        hints.ai_flags = AI_NUMERICHOST;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (a.getType() != NT_STRING
                || getaddrinfo(QoreStringNodeValueHelper(a)->c_str(), service.c_str(), &hints, &res) || !res) {
            if (res) {
                freeaddrinfo(res);
            }
            if (!restricted) {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "an address of the host '%s' of the %s connection that "
                    "was checked when it was opened cannot be read, so its reconnect cannot be checked against the "
                    "sandbox", qore_msg_text(*h).c_str(), driver);
            } else {
                qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                    "an address of the %s connection that was checked when "
                    "it was opened cannot be read, so its reconnect cannot be checked against the sandbox", driver);
            }
            return -1;
        }
        std::unique_ptr<struct addrinfo, decltype(&freeaddrinfo)> holder(res, &freeaddrinfo);
        for (QoreSandboxManager* sm : managers.get()) {
            if (!restricted) {
                if (!sm->checkNetworkAccess(h->c_str(), res->ai_addr, (socklen_t)res->ai_addrlen, QSEC_NET_TCP,
                        xsink)) {
                    return -1;
                }
            } else {
                ExceptionSink local_xsink;
                if (!sm->checkNetworkAccess(h->c_str(), res->ai_addr, (socklen_t)res->ai_addrlen, QSEC_NET_TCP,
                        &local_xsink)) {
                    qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                    return -1;
                }
            }
        }
    }
    return 0;
}

#ifdef DEBUG
//! the fault of the reconnect check of the thread (qore_ds_dbg_reconnect_check_fault_e)
static thread_local int qore_ds_dbg_reconnect_check_fault = QDS_DBG_RECONNECT_CHECK_NONE;

void qore_ds_dbg_set_reconnect_check_fault(int fault) {
    qore_ds_dbg_reconnect_check_fault = fault;
}
#endif

int qore_ds_private::checkReconnect(ExceptionSink* xsink) const {
#ifdef DEBUG
    // a check that refuses without an exception, or that raises one and allows, which no check of the policies does;
    // qore_dbi_check_reconnect() must refuse both (qore#8669)
    if (qore_ds_dbg_reconnect_check_fault == QDS_DBG_RECONNECT_CHECK_SILENT_REFUSAL) {
        return -1;
    }
    if (qore_ds_dbg_reconnect_check_fault == QDS_DBG_RECONNECT_CHECK_ALLOW_WITH_EXCEPTION) {
        xsink->raiseException("DBG-RECONNECT-CHECK-FAULT", "the reconnect check raised an exception and allowed the "
            "reconnect");
        return 0;
    }
#endif
    // the code that chose the target may still choose one (qore#8320): a reconnect is decided as open() decides
    if (checkRawDatasourceChoosers(xsink)) {
        return -1;
    }
    // the sandboxes that restrict the connection now, with the policies in force now; a record that cannot be read
    // refuses the reconnect
    QoreDsRestrictingManagers managers;
    if (getRestrictingManagers(managers, xsink)) {
        return -1;
    }
    if (managers.empty()) {
        return 0;
    }
    const qore_dbi_private* drv = qore_dbi_private::get(*dsl);
    // a driver that reaches local resources only checks them itself (qore_dbi_check_connect_path())
    if (drv->caps & DBI_CAP_LOCAL_ONLY) {
        return 0;
    }
    if (!checked_targets) {
        // opened while no sandbox restricted it: the driver would resolve and reach destinations never checked
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the %s connection was opened while no sandbox restricted it, "
            "and a sandbox restricts it now: it cannot reconnect, and must be reopened, so that its destinations are "
            "checked", drv->name);
        return -1;
    }
    if (checked_targets->empty()) {
        // checkConnectTargets() never keeps an empty list; refused all the same
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the %s connection has no checked destination, so its "
            "reconnect cannot be checked against the sandbox", drv->name);
        return -1;
    }
    ConstListIterator i(checked_targets);
    while (i.next()) {
        // note: safe; checkConnectTargets() made the list of hashes
        const QoreHashNode* t = i.getValue().get<const QoreHashNode>();
        QoreValue socket = t->getKeyValue("socket");
        if (socket.getType() == NT_STRING) {
#ifdef _Q_WINDOWS
            // checkConnectTargets() refuses a UNIX socket on Windows, so this is not reached; refused all the same
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "the %s connection uses a UNIX socket, which cannot be "
                "checked against the sandbox on this platform", drv->name);
            return -1;
#else
            QoreStringNodeValueHelper spath(socket);
            const bool restricted = qore_dbi_msg_restricted();
            for (QoreSandboxManager* sm : managers.get()) {
                if (!restricted) {
                    if (qore_socket_check_unix_sandbox_rules(*sm, spath->c_str(), false, xsink)) {
                        return -1;
                    }
                } else {
                    ExceptionSink local_xsink;
                    if (qore_socket_check_unix_sandbox_rules(*sm, spath->c_str(), false, &local_xsink)) {
                        qore_dbi_filter_policy_exception(local_xsink, xsink, drv->name, true);
                        return -1;
                    }
                }
            }
#endif
            continue;
        }
        if (qore_dbi_recheck_tcp_target(drv->name, *t, managers, xsink)) {
            return -1;
        }
    }
    return 0;
}

struct QoreDbiPinnedPath {
    //! the pinned path, if any (dirfd >= 0)
    QoreSandboxPinnedPath pin;
    //! the path that a driver opens by name (qore_dbi_pinned_path_get())
    std::string path;
    //! the path as given, for a path that is not pinned
    std::string given;
    //! the access that the path was checked for (QSEC_*)
    int mode = 0;
};

//! returns the name of a file that belongs to the file of a pinned path, or -1 for a suffix with a '/' (EINVAL)
static int q_dbi_pinned_name(const QoreDbiPinnedPath* pin, const char* suffix, std::string& name) {
    if (suffix && strchr(suffix, '/')) {
        errno = EINVAL;
        return -1;
    }
    name = pin->pin.dirfd >= 0 ? pin->pin.leaf : pin->given;
    if (suffix) {
        name += suffix;
    }
    // a name relative to the pinned directory is a single component, which is opened without following a link
    // (qore#8548)
    if (pin->pin.dirfd >= 0 && q_pinned_name_check(name.c_str())) {
        return -1;
    }
    return 0;
}

QoreDbiPinnedPath* qore_dbi_pin_connect_path(Datasource* ds, const char* path, int mode, ExceptionSink* xsink) {
    assert(ds && path);
    const bool restricted = qore_dbi_msg_restricted();
    const char* driver = ds->getDriverName();
    std::unique_ptr<QoreDbiPinnedPath> rv(new QoreDbiPinnedPath);
    rv->given = path;
    rv->mode = mode;
    {
        // the file of a connection is not a directory: a path that names one (it ends with '/', '.' or '..') is
        // refused, as the name of the file in the pinned directory would have more than one component (qore#8548)
        size_t len = strlen(path);
        const char* leaf = strrchr(path, '/');
        leaf = leaf ? leaf + 1 : path;
        if (len && (path[len - 1] == '/' || !strcmp(leaf, ".") || !strcmp(leaf, ".."))) {
            if (!restricted) {
                xsink->raiseErrnoException("DATASOURCE-PATH-ERROR", EISDIR, "cannot open '%s'",
                    qore_msg_path(path).c_str());
            } else {
                xsink->raiseErrnoException("DATASOURCE-PATH-ERROR", EISDIR,
                    "cannot open a file required by the %s connection", driver);
            }
            return nullptr;
        }
    }
    QoreDsRestrictingManagers managers;
    if (qore_ds_private::get(*ds)->getRestrictingManagers(managers, xsink)) {
        return nullptr;
    }
    // every policy checks the name
    for (QoreSandboxManager* sm : managers.get()) {
        if (!restricted) {
            if (!sm->checkFilesystemAccess(path, mode, xsink)) {
                return nullptr;
            }
        } else {
            ExceptionSink local_xsink;
            if (!sm->checkFilesystemAccess(path, mode, &local_xsink)) {
                qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                return nullptr;
            }
        }
    }
#ifndef _Q_WINDOWS
    if (!managers.get().empty()) {
        // the path is pinned with the first policy and checked with the others (qore#7518)
        QoreSandboxPinnedPath& pin = rv->pin;
        int rc;
        if (!restricted) {
            rc = q_sandbox_pin_path_managers(managers.get(), path, mode, mode & QSEC_CREATE, pin, xsink);
        } else {
            ExceptionSink local_xsink;
            rc = q_sandbox_pin_path_managers(managers.get(), path, mode, mode & QSEC_CREATE, pin, &local_xsink);
            if (rc == -1) {
                qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                return nullptr;
            }
        }
        if (rc == -1) {
            return nullptr;
        }
        if (rc) {
            if (!restricted) {
                xsink->raiseErrnoException("DATASOURCE-PATH-ERROR", errno, "cannot open '%s'",
                    qore_msg_path(path).c_str());
            } else {
                xsink->raiseErrnoException("DATASOURCE-PATH-ERROR", errno,
                    "cannot open a file required by the %s connection", driver);
            }
            return nullptr;
        }
        if (pin.alias) {
            // a descriptor alias names the file of a descriptor, which a connection does not keep
            if (!restricted) {
                qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                    "Access to '%s' denied: a descriptor alias cannot "
                    "be the file of a connection", qore_msg_path(path).c_str());
            } else {
                qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                    "a file required by the %s connection is denied: "
                    "a descriptor alias cannot be the file of a connection", driver);
            }
            return nullptr;
        }
#ifdef __linux__
        // /proc/self and not /proc/thread-self, as the connection can outlive the thread that opens it
        QoreStringMaker p("/proc/self/fd/%d/%s", pin.dirfd, pin.leaf.c_str());
        rv->path = p.c_str();
#else
        rv->path = pin.canon;
#endif
        return rv.release();
    }
#endif
    // no sandbox restricts the connection (or Windows, where the path is checked but not pinned)
    rv->path = path;
    return rv.release();
}

int qore_dbi_pinned_path_open(const QoreDbiPinnedPath* pin, const char* suffix, int flags, int mode) {
    assert(pin);
    // the access of the open must be one that the path was checked for
    bool write = (flags & QORE_OPEN_ACCESS_MODE) != O_RDONLY || (flags & O_TRUNC) || (flags & O_CREAT);
    if ((write && !(pin->mode & QSEC_WRITE)) || ((flags & O_CREAT) && !(pin->mode & QSEC_CREATE))) {
        errno = EACCES;
        return -1;
    }
    std::string name;
    if (q_dbi_pinned_name(pin, suffix, name)) {
        return -1;
    }
    int fd;
#ifndef _Q_WINDOWS
    if (pin->pin.dirfd >= 0) {
        fd = qore_cancellable_openat(pin->pin.dirfd, name.c_str(), flags | O_NOFOLLOW, mode, nullptr);
        // the driver's own descriptor: never on a standard descriptor number (qore#8540)
        return qore_move_internal_descriptor(fd);
    }
#endif
#ifndef _Q_WINDOWS
    fd = qore_cancellable_openat(AT_FDCWD, name.c_str(), flags, mode, nullptr);
#else
    fd = ::open(name.c_str(), flags, mode);
#endif
    // the driver's own descriptor: never on a standard descriptor number (qore#8540)
    return qore_move_internal_descriptor(fd);
}

int qore_dbi_pinned_path_unlink(const QoreDbiPinnedPath* pin, const char* suffix) {
    assert(pin);
    if (!(pin->mode & (QSEC_DELETE | QSEC_WRITE))) {
        errno = EACCES;
        return -1;
    }
    std::string name;
    if (q_dbi_pinned_name(pin, suffix, name)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    if (pin->pin.dirfd >= 0) {
        return unlinkat(pin->pin.dirfd, name.c_str(), 0);
    }
#endif
    return unlink(name.c_str());
}

int qore_dbi_pinned_path_access(const QoreDbiPinnedPath* pin, const char* suffix, int amode) {
    assert(pin);
    std::string name;
    if (q_dbi_pinned_name(pin, suffix, name)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    if (pin->pin.dirfd >= 0) {
        struct stat sbuf;
        // a link is not followed: it does not give access to the file that it reaches
        if (fstatat(pin->pin.dirfd, name.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW)) {
            return -1;
        }
        if (S_ISLNK(sbuf.st_mode)) {
            errno = ELOOP;
            return -1;
        }
        return amode == F_OK ? 0 : faccessat(pin->pin.dirfd, name.c_str(), amode, AT_EACCESS);
    }
#endif
    return access(name.c_str(), amode);
}

int qore_dbi_pinned_path_dirfd(const QoreDbiPinnedPath* pin) {
    assert(pin);
#ifndef _Q_WINDOWS
    return pin->pin.dirfd >= 0 ? pin->pin.dirfd : AT_FDCWD;
#else
    return -1;
#endif
}

const char* qore_dbi_pinned_path_leaf(const QoreDbiPinnedPath* pin) {
    assert(pin);
    return pin->pin.dirfd >= 0 ? pin->pin.leaf.c_str() : pin->given.c_str();
}

const char* qore_dbi_pinned_path_get(const QoreDbiPinnedPath* pin) {
    assert(pin);
    return pin->path.c_str();
}

void qore_dbi_pinned_path_free(QoreDbiPinnedPath* pin) {
    delete pin;
}

int qore_dbi_check_connect_path(Datasource* ds, const char* path, int mode, ExceptionSink* xsink) {
    assert(ds && path);
    QoreDsRestrictingManagers managers;
    if (qore_ds_private::get(*ds)->getRestrictingManagers(managers, xsink)) {
        return -1;
    }
    const bool restricted = qore_dbi_msg_restricted();
    const char* driver = ds->getDriverName();
    for (QoreSandboxManager* sm : managers.get()) {
        if (!restricted) {
            if (!sm->checkFilesystemAccess(path, mode, xsink)) {
                return -1;
            }
        } else {
            ExceptionSink local_xsink;
            if (!sm->checkFilesystemAccess(path, mode, &local_xsink)) {
                qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                return -1;
            }
        }
    }
    return 0;
}

int qore_dbi_check_connect_address(Datasource* ds, const char* hostname, const struct sockaddr* addr,
        socklen_t len, ExceptionSink* xsink) {
    assert(ds && addr);
    // the same managers as the check of the destinations before the connection (checkConnectTargets())
    QoreDsRestrictingManagers managers;
    if (qore_ds_private::get(*ds)->getRestrictingManagers(managers, xsink)) {
        return -1;
    }
    const bool restricted = qore_dbi_msg_restricted();
    const char* driver = ds->getDriverName();
    for (QoreSandboxManager* sm : managers.get()) {
        if (!restricted) {
            if (!(hostname ? sm->checkNetworkAccess(hostname, addr, len, QSEC_NET_TCP, xsink)
                    : sm->checkNetworkAccess(addr, len, QSEC_NET_TCP, xsink))) {
                return -1;
            }
        } else {
            ExceptionSink local_xsink;
            if (!(hostname ? sm->checkNetworkAccess(hostname, addr, len, QSEC_NET_TCP, &local_xsink)
                    : sm->checkNetworkAccess(addr, len, QSEC_NET_TCP, &local_xsink))) {
                qore_dbi_filter_policy_exception(local_xsink, xsink, driver);
                return -1;
            }
        }
    }
    return 0;
}

int qore_dbi_check_reconnect(Datasource* ds, ExceptionSink* xsink) {
    assert(ds && xsink);
    // decided with a sink of its own: the caller's sink can hold an exception of the operation already (ex: the loss
    // of the transaction), which must not decide the reconnect; a denial is added to the caller's sink (qore#8669)
    ExceptionSink check_xsink;
    int rc;
    try {
        rc = qore_ds_private::get(*ds)->checkReconnect(&check_xsink);
    } catch (const std::bad_alloc&) {
        check_xsink.outOfMemory();
        rc = -1;
    }
    // any exception of the check refuses the reconnect, also with a result that allows it: the driver must not
    // reconnect with an error of the check pending
    if (rc || check_xsink) {
        if (!check_xsink) {
            // a refusal is never silent
            qore_raise_access_refusal(&check_xsink, QoreAccessKind::Datasource, "the reconnect of the %s connection "
                "was refused by the sandbox", ds->getDriverName());
        }
        xsink->assimilate(check_xsink);
        return -1;
    }
    return 0;
}

bool qore_dbi_connect_restricted(Datasource* ds) {
    assert(ds);
    QoreDsRestrictingManagers managers;
    ExceptionSink xsink;
    if (qore_ds_private::get(*ds)->getRestrictingManagers(managers, &xsink)) {
        // a record that cannot be read is never a permission
        xsink.clear();
        return true;
    }
    return !managers.empty();
}

int Datasource::addOptionChooser(const char* opt, QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const {
    assert(opt);
#ifdef DEBUG
    // the setter is read with m held: not from a section that holds one (see QoreDsLock)
    assert(!QoreDsLock::dbgDepth());
#endif
    qore_ds_setter_t setter = priv->getOptionSetter(opt);
    if (!setter) {
        return 0;
    }
    try {
        if (!c.priv) {
            c.priv = new qore_ds_connect_choosers_private;
        }
        c.priv->add(setter);
        return 1;
    } catch (const std::bad_alloc&) {
        c.clear();
        xsink->outOfMemory();
        return -1;
    }
}

qore_ds_option_setter::~qore_ds_option_setter() {
    if (raw_policy) {
        raw_policy->deref(nullptr);
    }
    if (policy) {
        policy->deref(nullptr);
    }
}

QoreSandboxManager* qore_ds_option_setter::getPolicyManagerRef() const {
    if (policy) {
        policy->ref();
    }
    return policy;
}

qore_ds_option_snapshot::~qore_ds_option_snapshot() {
    if (opt) {
        ExceptionSink xsink;
        opt->deref(&xsink);
    }
}

namespace {
//! makes the code that sets an option visible to the driver of an open connection while it is given the value
/** The driver judges the value by the code that sets it (Datasource::getOptionRestrictions()), but the value is not
    kept, and so the setter is not recorded with the kept values, until the driver accepts it (qore#5741)
*/
class PendingOptionSetterHelper {
public:
    PendingOptionSetterHelper(qore_ds_private& ds, const char* name,
            const std::shared_ptr<const qore_ds_option_setter>& setter) : ds(ds) {
        assert(setter);
        QoreDsLock al(ds.m);
        // an option is set by one thread at a time
        assert(!ds.pending_opt_setter);
        // the name is assigned first: if it cannot be, nothing is pending
        ds.pending_opt_name = name;
        ds.pending_opt_setter = setter;
    }

    //! clears the slot if the value was not kept: commitOption() clears it when it keeps the value
    ~PendingOptionSetterHelper() {
        // the reference is released after the lock: the caller holds another, but the lock is a leaf lock
        std::shared_ptr<const qore_ds_option_setter> setter;
        QoreDsLock al(ds.m);
        setter.swap(ds.pending_opt_setter);
    }

    PendingOptionSetterHelper(const PendingOptionSetterHelper&) = delete;
    PendingOptionSetterHelper& operator=(const PendingOptionSetterHelper&) = delete;

private:
    qore_ds_private& ds;
};
}

#ifdef DEBUG
namespace {
//! the hook that setOption() calls after the driver accepted a value, for the calling thread
thread_local qore_ds_private::dbg_option_commit_hook_t dbg_option_commit_hook = nullptr;
thread_local void* dbg_option_commit_hook_arg = nullptr;
}

void qore_ds_private::setDbgOptionCommitHook(dbg_option_commit_hook_t hook, void* arg) {
    dbg_option_commit_hook = hook;
    dbg_option_commit_hook_arg = arg;
}

namespace {
//! the number of sections on a qore_ds_private::m that the current thread is in (qore#6142)
thread_local int qore_ds_m_depth = 0;
//! the hook that a view of the pending connection values calls, for the calling thread (qore#6142)
thread_local qore_ds_pending_params::dbg_view_hook_t dbg_pending_view_hook = nullptr;
thread_local void* dbg_pending_view_hook_arg = nullptr;
}

int QoreDsLock::dbgDepth() {
    return qore_ds_m_depth;
}

QoreThreadLock& QoreDsLock::checkLeaf(QoreThreadLock& l) {
    // QoreThreadLock is not recursive: a leaf section entered with an m held can deadlock, and a section that holds
    // an m can call driver code (see QoreDsLock)
    assert(!qore_ds_m_depth);
    return l;
}

void QoreDsLock::dbgEnter() {
    ++qore_ds_m_depth;
}

void QoreDsLock::dbgLeave() {
    assert(qore_ds_m_depth > 0);
    --qore_ds_m_depth;
}

void qore_ds_pending_params::setDbgViewHook(dbg_view_hook_t hook, void* arg) {
    dbg_pending_view_hook = hook;
    dbg_pending_view_hook_arg = arg;
}

void qore_ds_pending_params::dbgCheck(const QoreDsLock& l) const {
    // the values are guarded by the lock of their owner, and by no other
    assert(l.holds(m));
    if (dbg_pending_view_hook) {
        dbg_pending_view_hook(m, dbg_pending_view_hook_arg);
    }
}
#endif

namespace {
//! undoes qore_ds_private::prepareOption() unless the value was kept
class OptionCommitHelper {
public:
    OptionCommitHelper(qore_ds_private& ds, const char* name,
            const std::shared_ptr<const qore_ds_option_setter>& setter) : ds(ds), name(name) {
        ds.prepareOption(name, setter, prep);
    }

    ~OptionCommitHelper() {
        if (!committed) {
            ds.cancelOption(name, prep);
        }
    }

    //! keeps the value; cannot fail
    void commit(QoreValue val, const std::shared_ptr<const qore_ds_option_setter>& setter, ExceptionSink* xsink) {
        assert(!committed);
        committed = true;
        ds.commitOption(name, val, setter, prep, xsink);
    }

    OptionCommitHelper(const OptionCommitHelper&) = delete;
    OptionCommitHelper& operator=(const OptionCommitHelper&) = delete;

private:
    qore_ds_private& ds;
    const char* name;
    qore_ds_private::OptionCommitPrep prep;
    bool committed = false;
};
}

int qore_ds_private::setOption(const char* name, const QoreValue val,
        const std::shared_ptr<const qore_ds_option_setter>& setter, ExceptionSink* xsink) {
    assert(setter);
    // the errors of this call are collected in a sink of its own, as the caller's can already hold an exception
    ExceptionSink opt_xsink;
    // issue #3243: validate options before sending them to the driver
    OptInputHelper opt_helper(&opt_xsink, *qore_dbi_private::get(*dsl), name, true, val);
    if (opt_xsink) {
        xsink->assimilate(opt_xsink);
        return -1;
    }
    // a connection opened by the parent of a child process created with fork() is given up: the option is set on
    // the next connection
    if (isInherited()) {
        abandonInherited();
    }
    // everything that keeping the value needs is allocated before the driver is given the value: once the driver
    // accepted it, the connection has it, and keeping it with its setter cannot fail
    OptionCommitHelper commit(*this, name, setter);
    // with an open connection, the driver must accept the value as well; it judges the value by the code that sets
    // it (Datasource::getOptionRestrictions()), which it sees as the setter of the option while it is called
    //
    // The setter stays in the pending slot until commitOption() keeps the value and clears the slot in the same
    // critical section: the connection has the new value from the moment the driver accepts it, so a copy made by
    // another thread in the meantime must see either the pending setter (and not copy the value) or the kept value
    // with its setter, never the driver's value without a setter (getOptionSnapshot())
    int rc = 0;
    std::optional<PendingOptionSetterHelper> pending;
    if (private_data) {
        pending.emplace(*this, name, setter);
        rc = qore_dbi_private::get(*dsl)->opt_set_validated(ds, name, opt_helper.val, &opt_xsink);
    }
    if (opt_xsink) {
        // a value that was refused is not kept: it never becomes current, also not on the next connection, and the
        // previous setter of the option stays recorded; the pending slot is cleared when the helper is destroyed
        xsink->assimilate(opt_xsink);
        return -1;
    }
#ifdef DEBUG
    if (dbg_option_commit_hook) {
        dbg_option_commit_hook(*this, name, dbg_option_commit_hook_arg);
    }
#endif
    // the copy of the option that is set on every new connection, kept with the code that set it (qore#5741); this
    // also clears the pending slot, if any
    commit.commit(opt_helper.val.refSelf(), setter, xsink);
    return rc;
}

void qore_ds_private::prepareOption(const char* name, const std::shared_ptr<const qore_ds_option_setter>& setter,
        OptionCommitPrep& prep) {
    assert(name);
    assert(setter);
    assert(!prep.member);
    // the record of the setter of a new option
    {
        qore_ds_option_setter_map_t tmp;
        tmp.emplace(name, setter);
        prep.node = tmp.extract(tmp.begin());
    }
    QoreDsLock al(m);
    // an option is set by one thread at a time, and a driver does not set options from its own option-setting function
    assert(!placeholder_opt);
    // assigned first, so that nothing is changed if it cannot be
    placeholder_opt_name = name;
    // the member of the option; a new member has no value, so it does not count as set until the value is kept
    prep.member = qore_hash_private::get(*opt)->findCreateMember(name, prep.created_member);
    assert(prep.member);
    placeholder_opt = prep.created_member;
}

QoreDsApplyStoredOptionsHelper::QoreDsApplyStoredOptionsHelper(const Datasource& ds) : ds(ds) {
    qore_ds_private* priv = qore_ds_private::get(const_cast<Datasource&>(ds));
    QoreDsLock al(priv->m);
    ++priv->applying_stored_options;
}

QoreDsApplyStoredOptionsHelper::~QoreDsApplyStoredOptionsHelper() {
    qore_ds_private* priv = qore_ds_private::get(const_cast<Datasource&>(ds));
    QoreDsLock al(priv->m);
    assert(priv->applying_stored_options > 0);
    --priv->applying_stored_options;
}

bool qore_ds_is_option_placeholder(const Datasource& ds, const char* name) {
    return qore_ds_private::get(const_cast<Datasource&>(ds))->isOptionPlaceholder(name);
}

void qore_ds_private::cancelOption(const char* name, OptionCommitPrep& prep) noexcept {
    if (!prep.member || !prep.created_member) {
        return;
    }
    QoreDsLock al(m);
    placeholder_opt = false;
    // the member created for the value, which still has no value: the option is set by one thread at a time
    assert(prep.member->val.isNothing());
    QoreValue v = qore_hash_private::get(*opt)->takeKeyValueIntern(name);
    assert(v.isNothing());
    (void)v;
    prep.member = nullptr;
}

void qore_ds_private::commitOption(const char* name, QoreValue val,
        const std::shared_ptr<const qore_ds_option_setter>& setter, OptionCommitPrep& prep, ExceptionSink* xsink) {
    assert(name);
    assert(setter);
    assert(prep.member);
    // declared before the lock is taken, so that they are released after it: the old value can be an object, and the
    // old setter can hold the last reference to a policy manager
    ValueHolder new_val(val, xsink);
    ValueHolder old_val(xsink);
    std::shared_ptr<const qore_ds_option_setter> old_setter;
    // the pending setter of the option (see setOption()), released after the lock as well
    std::shared_ptr<const qore_ds_option_setter> old_pending;

    QoreDsLock al(m);
    // nothing below allocates or fails: the member and the record of the setter were allocated by prepareOption()
    hash_assignment_priv ha(*qore_hash_private::get(*opt), prep.member, prep.created_member);
    old_val = ha.swap(new_val.release());
    prep.member = nullptr;
    placeholder_opt = false;
    qore_ds_option_setter_map_t::iterator i = opt_setters.find(name);
    if (i != opt_setters.end()) {
        old_setter = std::move(i->second);
        i->second = setter;
    } else {
        assert(!prep.node.empty());
        opt_setters.insert(std::move(prep.node));
    }
    // the value is kept: the setter that setOption() made visible to the driver is no longer pending; cleared in the
    // same critical section, so that there is no moment in which the connection's value has no setter
    if (pending_opt_setter) {
        assert(pending_opt_name == name);
        old_pending.swap(pending_opt_setter);
    }
}

void qore_ds_private::addOptionSetters(const qore_ds_option_setter_map_t& setters) {
    // created before the lock is taken, and what is not taken from it is released after the lock
    qore_ds_option_setter_map_t tmp(setters);
    QoreDsLock al(m);
    // only map nodes are moved: options that have a setter here keep it
    opt_setters.merge(tmp);
}

qore_ds_option_snapshot qore_ds_private::getOptionSnapshot() const {
    return getOptionSnapshotIntern(nullptr, nullptr);
}

void qore_ds_private::setPendingConnectionValues(const qore_ds_private* other) {
    // the values, their setters and the creators of other, in one section on its lock
    qore_ds_pending_params::Values vals;
    qore_ds_creators_t other_creators;
    {
        QoreDsLock al(other->m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(other->pending, al);
        vals = v.get();
        other_creators = v.creators();
    }
    // the creators of this datasource become the union of its own and those of other, built outside the lock; the
    // merge is repeated if another thread changed them meanwhile, so that no creator is lost
    qore_ds_creators_t mine = getCreators();
    while (true) {
        qore_ds_creators_t merged = qore_ds_merge_creators(mine, other_creators);
        // declared before the lock, so that what it holds is released after it
        qore_ds_creators_t stale;
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::View v(pending, al);
        if (v.creators() != mine) {
            // changed by another thread: merged again with the current creators
            stale = std::move(mine);
            mine = v.creators();
            continue;
        }
        // the previous values and creators are released with the locals, after the lock
        std::swap(v.get(), vals);
        v.creators().swap(merged);
        break;
    }
    setAutoCommit(other->getAutoCommit());
}

qore_ds_copy_snapshot qore_ds_private::getCopySnapshot(const qore_ds_setter_t& copier) const {
    qore_ds_pending_params::Values vals;
    qore_ds_creators_t old_creators;
    qore_ds_option_snapshot opts = getOptionSnapshotIntern(&vals, &old_creators);
    // the creators of the copy, built outside the lock: the copier and the creators of the original (qore#6142)
    qore_ds_creators_t creators = qore_ds_merge_creators(copier, old_creators);
    return qore_ds_copy_snapshot{std::move(opts), std::move(vals), std::move(creators)};
}

qore_ds_option_snapshot qore_ds_private::getOptionSnapshotIntern(qore_ds_pending_params::Values* pending_vals,
        qore_ds_creators_t* creators) const {
    // the values that the driver of an open connection reports, including its defaults; read first and without the
    // lock, as the driver is not called with it held.  Without a connection, the kept values below are the options
    ReferenceHolder<QoreHashNode> vals(private_data ? getCurrentOptionHash(true) : new QoreHashNode(autoTypeInfo),
        nullptr);
    // the values that the datasource keeps and their setters, read together with the lock held as commitOption()
    // changes them; they are newer than any value that the driver reported above
    ReferenceHolder<QoreHashNode> kept(new QoreHashNode(autoTypeInfo), nullptr);
    qore_ds_option_setter_map_t setters;
    std::string pending;
    {
        // a leaf section: a copy is never made with an m held
        QoreDsLock al(m, QoreDsLock::Leaf);
        if (pending_vals) {
            // the pending connection values and their setters, and the creators, in the same section as the options
            // (qore#6142)
            qore_ds_pending_params::ConstView v(this->pending, al);
            *pending_vals = v.get();
            assert(creators);
            *creators = v.creators();
        }
        ConstHashIterator hi(opt);
        while (hi.next()) {
            qore_hash_private::get(**kept)->setKeyValueIntern(hi.getKey(), hi.get().refSelf());
        }
        setters = opt_setters;
        if (pending_opt_setter) {
            pending = pending_opt_name;
        }
    }

    ExceptionSink xsink;
    // a value that the driver is being given and that the datasource does not keep yet is not copied: it has no
    // setter that it could be judged by
    if (!pending.empty() && !kept->existsKey(pending.c_str())) {
        vals->removeKey(pending.c_str(), &xsink);
    }
    // each kept value replaces the value that the driver reported, so that it is paired with the code that set it;
    // values that are not current are not copied, as getCurrentOptionHash() does not copy them
    ConstHashIterator hi(*kept);
    while (hi.next()) {
        QoreValue v = hi.get();
        if (v.isNothing() || (v.getType() == NT_BOOLEAN && !v.getAsBool())) {
            vals->removeKey(hi.getKey(), &xsink);
        } else {
            vals->setKeyValue(hi.getKey(), v.refSelf(), &xsink);
        }
    }
    // the setters of all options are copied, also of those whose value was removed or disabled and is not copied: the
    // code that did so chose the connection as well (visitConnectChoosers())
    return qore_ds_option_snapshot(vals.release(), std::move(setters));
}

QoreHashNode* qore_ds_private::getCurrentOptionHash(bool ensure_hash) const {
    // held until it is returned: memory that cannot be allocated for a member (std::bad_alloc) frees it (qore#8772)
    ReferenceHolder<QoreHashNode> options(nullptr);

    ReferenceHolder<QoreHashNode> opts(getOptionHash(), nullptr);
    ConstHashIterator hi(*opts);
    while (hi.next()) {
        QoreValue v = hi.get();
        // if we have private data, then we are dealing with runtime data
        if (private_data) {
            const QoreHashNode* ov = hi.get().get<const QoreHashNode>();
            v = ov->getKeyValue("value");
        }
        // otherwise for pending data, we already have the value in "v"
        if (v.isNothing() || (v.getType() == NT_BOOLEAN && !v.getAsBool())) {
            continue;
        }

        if (!options) {
            options = new QoreHashNode(autoTypeInfo);
        }

        qore_hash_private::get(**options)->setKeyValueIntern(hi.getKey(), v.refSelf());
    }

    if (ensure_hash && !options) {
        options = new QoreHashNode(autoTypeInfo);
    }

    return options.release();
}

QoreHashNode* qore_ds_private::getConfigHash() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    h->setKeyValue("type", new QoreStringNode(dsl->getName()), nullptr);
    if (private_data) {
        if (!username.empty()) {
            h->setKeyValue("user", new QoreStringNode(username), nullptr);
        }
        if (!password.empty()) {
            h->setKeyValue("pass", new QoreStringNode(password), nullptr);
        }
        if (!dbname.empty()) {
            h->setKeyValue("db", new QoreStringNode(dbname), nullptr);
        }
        if (!db_encoding.empty()) {
            h->setKeyValue("charset", new QoreStringNode(db_encoding), nullptr);
        }
        if (!hostname.empty()) {
            h->setKeyValue("host", new QoreStringNode(hostname), nullptr);
        }
        if (port) {
            h->setKeyValue("port", port, nullptr);
        }
    } else {
        // the pending values, copied with the lock held: another thread can be setting them (qore#6142)
        const qore_ds_pending_params::Values p = getPendingValues();
        if (!p.username.empty()) {
            h->setKeyValue("user", new QoreStringNode(p.username), nullptr);
        }
        if (!p.password.empty()) {
            h->setKeyValue("pass", new QoreStringNode(p.password), nullptr);
        }
        if (!p.dbname.empty()) {
            h->setKeyValue("db", new QoreStringNode(p.dbname), nullptr);
        }
        if (!p.db_encoding.empty()) {
            h->setKeyValue("charset", new QoreStringNode(p.db_encoding), nullptr);
        }
        if (!p.hostname.empty()) {
            h->setKeyValue("host", new QoreStringNode(p.hostname), nullptr);
        }
        if (p.port) {
            h->setKeyValue("port", p.port, nullptr);
        }
    }

    QoreHashNode* options = getCurrentOptionHash();
    if (options) {
        h->setKeyValue("options", options, nullptr);
    }

    return h.release();
}

QoreStringNode* qore_ds_private::getConfigString() const {
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(dsl->getName()));
    str->concat(':');

    if (private_data) {
        if (!username.empty()) {
            str->concat(username);
        }
        if (!password.empty()) {
            str->sprintf("/%s", password.c_str());
        }
        // the '@' symbol must be present even if the database name is empty
        str->concat('@');
        if (!dbname.empty()) {
            str->concat(dbname);
        }
        if (!db_encoding.empty()) {
            str->sprintf("(%s)", db_encoding.c_str());
        }
        if (!hostname.empty()) {
            str->sprintf("%%%s", hostname.c_str());
        }
        if (port) {
            str->sprintf(":%d", port);
        }
    } else {
        // the pending values, copied with the lock held: another thread can be setting them (qore#6142)
        const qore_ds_pending_params::Values p = getPendingValues();
        if (!p.username.empty()) {
            str->concat(p.username);
        }
        if (!p.password.empty()) {
            str->sprintf("/%s", p.password.c_str());
        }
        if (!p.dbname.empty()) {
            str->sprintf("@%s", p.dbname.c_str());
        }
        if (!p.db_encoding.empty()) {
            str->sprintf("(%s)", p.db_encoding.c_str());
        }
        if (!p.hostname.empty()) {
            str->sprintf("%%%s", p.hostname.c_str());
        }
        if (p.port) {
            str->sprintf(":%d", p.port);
        }
    }

    bool first = false;
    ReferenceHolder<QoreHashNode> opts(getOptionHash(), nullptr);
    ConstHashIterator hi(*opts);
    while (hi.next()) {
        QoreValue v = hi.get();
        // if we have private data, then we are dealing with runtime data
        if (private_data) {
            const QoreHashNode* ov = hi.get().get<const QoreHashNode>();
            v = ov->getKeyValue("value");
        }
        // otherwise for pending data, we already have the value in "v"
        if (v.isNothing() || (v.getType() == NT_BOOLEAN && !v.getAsBool()))
            continue;

        if (first) {
            str->concat(',');
        } else {
            str->concat('{');
            first = true;
        }
        str->concat(hi.getKey());
        if (v.getType() == NT_BOOLEAN && v.getAsBool()) {
            continue;
        }

        QoreStringValueHelper sv(v);
        str->sprintf("=%s", sv->getBuffer());
    }
    if (first) {
        str->concat('}');
    }

    return str.release();
}

//! the registry of the DBI objects whose locks are initialized again in a child process created with fork()
/** Its lock is a leaf lock (QFLR_LEAF): its holders only link and unlink objects and keep pointers.  The prepare
    handler acquires it, so that no object is being registered or removed while the process is copied, and the child
    handler initializes the locks of every registered object again (see QoreDbiForkObject).
*/
class QoreDbiForkRegistry : public QoreForkHandler {
public:
    DLLLOCAL QoreDbiForkRegistry() : QoreForkHandler(QFLR_LEAF, "dbi_objects") {
    }

    void add(QoreDbiForkObject* o) {
        AutoLocker al(l);
        assert(!o->fork_registered);
        o->fork_prev = nullptr;
        o->fork_next = head;
        if (head) {
            head->fork_prev = o;
        }
        head = o;
        o->fork_registered = true;
    }

    void remove(QoreDbiForkObject* o) noexcept {
        AutoLocker al(l);
        if (!o->fork_registered) {
            return;
        }
        if (o->fork_prev) {
            o->fork_prev->fork_next = o->fork_next;
        } else {
            head = o->fork_next;
        }
        if (o->fork_next) {
            o->fork_next->fork_prev = o->fork_prev;
        }
        o->fork_prev = o->fork_next = nullptr;
        o->fork_registered = false;
    }

    void keep(void* p) {
        AutoLocker al(l);
        if (!abandoned) {
            // never freed, so that what it points to stays reachable until the process ends
            abandoned = new std::vector<void*>;
        }
        abandoned->push_back(p);
    }

    void prepare() noexcept override {
        l.lock();
    }

    void parent() noexcept override {
        l.unlock();
    }

    void child() noexcept override {
        // only the forking thread is left, and the list is consistent, as the lock is held since prepare()
        for (QoreDbiForkObject* o = head; o; o = o->fork_next) {
            o->forkChild();
        }
        // held by this thread since prepare(): released (issue #6817)
        l.unlock();
    }

private:
    QoreThreadLock l;
    //! the registered objects
    QoreDbiForkObject* head = nullptr;
    //! memory given up by a child process; see qore_dbi_keep_abandoned()
    std::vector<void*>* abandoned = nullptr;
};

// never destroyed, like the locks that it handles (qore#8458)
static QoreNeverDestroyed<QoreDbiForkRegistry> dbi_fork_registry_storage;
static QoreDbiForkRegistry& dbi_fork_registry = dbi_fork_registry_storage.value;

QoreDbiForkObject::~QoreDbiForkObject() {
    assert(!fork_registered);
}

void QoreDbiForkObject::forkRegister() {
    dbi_fork_registry.add(this);
}

void QoreDbiForkObject::forkUnregister() {
    dbi_fork_registry.remove(this);
}

void qore_dbi_keep_abandoned(void* p) {
    if (p) {
        dbi_fork_registry.keep(p);
    }
}

void qore_dbi_raise_fork_error(ExceptionSink* xsink, const Datasource& ds, const char* reason) {
    // the user name, the password and the database name are masked (qore#6961)
    QoreString desc;
    q_ds_append_masked(desc, ds);
    xsink->raiseException("DATASOURCE-FORK-ERROR", "%s: the connection was opened by the parent of this "
        "process, which was created with fork(), and %s; the connection was given up without changing the parent's "
        "session, and the next action opens a new connection", desc.c_str(), reason);
}

void qore_ds_private::abandon() {
    assert(isInherited());
    {
        QoreDsLock al(m);
        // the containers are given up without any operation on them, as a thread of the parent can have been
        // changing them when the process was copied (qore#8331); the statements drop their inherited data themselves
        stmt_set.giveUp();
        orphan_stmts.giveUp();
    }
    qore_dbi_keep_abandoned(private_data);
    private_data = nullptr;
    isopen = false;
    connection_aborted = false;
    keep_lock = false;
    bulk_load_active = false;
    commit_in_progress = false;
    mutation_conn_lost = false;
    setInTransaction(false);
    active_transaction = false;
    tx_id.clear();
    tx_seq = 0;
    stream_declared_bytes = -1;
    stream_rejected = false;
    stream_completed = false;
    clearTypedResultHashDeclCache();
}

int qore_ds_private::forkCheck(ExceptionSink* xsink) {
    if (isInherited()) {
        abandonInherited();
        if (!fork_lost_tx.load(std::memory_order_relaxed)) {
            return ds->open(xsink);
        }
    }
    return raiseForkLostTransaction(xsink);
}

// the calling code is the creator of the datasource (qore#6142)
Datasource::Datasource(DBIDriver* ndsl, DatasourceStatementHelper* dsh)
        : priv(new qore_ds_private(this, ndsl, dsh, qore_ds_make_creators(qore_ds_option_setter::getCaller()))) {
}

// the creators of a pool connection are those of the pool, not the code that grows the pool (qore#6142)
Datasource* qore_ds_private::createPoolConnection(DBIDriver* driver, DatasourceStatementHelper* dsh,
        const qore_ds_pool_record& rec) {
    std::unique_ptr<Datasource> ds(new Datasource(driver, dsh));
    // the object is not shared yet; the creators that the constructor recorded for the calling code are replaced
    QoreDsLock al(ds->priv->m);
    qore_ds_pending_params::View v(ds->priv->pending, al);
    v.creators() = rec.creators;
    return ds.release();
}

void qore_ds_private::setChooserSource(Datasource& ds, const std::shared_ptr<const qore_ds_option_setter>& source) {
    assert(source);
    qore_ds_private* p = ds.priv;
    // the object is not shared yet; the creators that the constructor recorded for the calling code are replaced
    QoreDsLock al(p->m);
    qore_ds_pending_params::View v(p->pending, al);
    v.creators() = qore_ds_make_creators(qore_ds_option_setter::getCaller(source.get()));
    p->chooser_source = source;
}

Datasource::Datasource(const Datasource& old, DatasourceStatementHelper* dsh) : priv(new qore_ds_private(*old.priv, this, dsh)) {
}

Datasource::Datasource(DBIDriver* ndsl)
        : priv(new qore_ds_private(this, ndsl, nullptr, qore_ds_make_creators(qore_ds_option_setter::getCaller()))) {
}

Datasource::Datasource(const Datasource& old) : priv(new qore_ds_private(*old.priv, this, nullptr)) {
}

Datasource::~Datasource() {
    if (priv->isopen)
        close();

    delete priv;
}

void Datasource::setPendingConnectionValues(const Datasource* other) {
    priv->setPendingConnectionValues(other->priv);
}

void Datasource::setTransactionStatus(bool t) {
    //printd(5, "Datasource::setTS(%d) this=%p\n", t, this);
    priv->setInTransaction(t);
}

QoreListNode* Datasource::getCapabilityList() const {
    return qore_dbi_private::get(*priv->dsl)->getCapList();
}

int Datasource::getCapabilities() const {
    return qore_dbi_private::get(*priv->dsl)->getCaps();
}

void qore_ds_private::adoptStatementData(QoreSQLStatement* stmt) {
    QoreDsLock al(m);
    if (stmt_set_t* set = stmt_set.peek()) {
        set->erase(stmt);
    }
    if (!stmt->getPrivateData()) {
        // the connection's thread already closed it
        return;
    }
    // the placeholder is registered before the data is moved into it, so that the data is never left without an
    // owner
    std::unique_ptr<SQLStatement> placeholder(new SQLStatement(ds, nullptr));
    orphan_stmts.get().push_back(placeholder.get());
    placeholder.release()->setPrivateData(stmt->takePrivateData());
}

void qore_ds_private::orphansDone(bool close, ExceptionSink* xsink) {
    std::vector<SQLStatement*>* orphans = orphan_stmts.peek();
    if (!orphans || orphans->empty()) {
        return;
    }
    for (SQLStatement* stmt : *orphans) {
        if (close) {
            qore_dbi_private::get(*dsl)->stmt_close(stmt, xsink);
        } else {
            // the handles are freed before the connection is reset; the data is closed later
            qore_dbi_private::get(*dsl)->stmt_free(stmt, xsink);
        }
    }
    if (close) {
        for (SQLStatement* stmt : *orphans) {
            delete stmt;
        }
        orphans->clear();
    }
}

bool Datasource::isInTransaction() const {
    // can be called by any thread: a snapshot of the state that the thread holding the connection sets
    return priv->inTransaction();
}

bool Datasource::activeTransaction() const {
    return priv->active_transaction;
}

bool Datasource::getAutoCommit() const {
    return priv->getAutoCommit();
}

bool Datasource::isOpen() const {
    return priv->isopen;
}

Datasource* Datasource::copy() const {
    return new Datasource(*this);
}

void Datasource::setConnectionValues() {
    priv->setConnectionValues();
}

void Datasource::setAutoCommit(bool ac) {
    priv->setAutoCommit(ac);
}

QoreHashNode* qore_dbi_make_typed_select_result(Datasource* ds, const QoreHashNode* columns,
        const QoreHashNode* desc, ExceptionSink* xsink) {
    assert(xsink);
    if (!ds || !columns) {
        xsink->raiseException("DBI-TYPED-SELECT-ERROR", "typed select result creation requires a Datasource and "
            "a column result hash");
        return nullptr;
    }

    std::vector<DbiTypedColumnInfo> column_info;
    qore_dbi_typed_result_members_t members;
    column_info.reserve(columns->size());
    members.reserve(columns->size());

    ConstHashIterator i(columns);
    while (i.next()) {
        if (column_info.size() && !(column_info.size() % 100)
                && qore_check_cancel(xsink, "typed DBI column result inference")) {
            return nullptr;
        }

        QoreValue value = i.get();
        if (value.getType() != NT_LIST) {
            return columns->hashRefSelf();
        }

        const QoreListNode* source = value.get<const QoreListNode>();
        DbiTypedShape shape;
        const QoreHashNode* column_desc = dbi_get_desc_column(desc, i.getKey());
        if (dbi_shape_from_desc(column_desc, shape)) {
            shape.nullable = shape.nullable || dbi_list_has_nulls(source, xsink);
        } else {
            shape = dbi_infer_list_shape(source, xsink);
        }
        if (*xsink) {
            return nullptr;
        }

        column_info.push_back({i.getKey(), source, shape});
        members.push_back({i.getKey(), shape.getColumnType()});
    }

    std::string signature;
    if (dbi_append_signature(signature, members, xsink)) {
        return nullptr;
    }
    const TypedHashDecl* hd = qore_ds_private::get(*ds)->getTypedResultHashDecl(ds->getDriverName(), signature,
        members, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hd, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    for (size_t n = 0; n < column_info.size(); ++n) {
        if (n && !(n % 100) && qore_check_cancel(xsink, "typed DBI column result conversion")) {
            return nullptr;
        }

        ValueHolder column_value(dbi_make_column_value(column_info[n].source, column_info[n].shape, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue(column_info[n].name.c_str(), column_value.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreListNode* qore_dbi_make_typed_select_rows_result(Datasource* ds, const QoreListNode* rows,
        const QoreHashNode* desc, ExceptionSink* xsink) {
    assert(xsink);
    if (!ds || !rows) {
        xsink->raiseException("DBI-TYPED-SELECT-ERROR", "typed select row result creation requires a Datasource and "
            "a row result list");
        return nullptr;
    }

    if (rows->empty() && (!desc || desc->empty())) {
        return rows->listRefSelf();
    }

    std::vector<std::string> names;
    if (desc && !desc->empty()) {
        ConstHashIterator hi(desc);
        while (hi.next()) {
            if (names.size() && !(names.size() % 100)
                    && qore_check_cancel(xsink, "typed DBI row result column collection")) {
                return nullptr;
            }
            names.push_back(hi.getKey());
        }
    } else {
        QoreValue first = rows->retrieveEntry(0);
        if (first.getType() != NT_HASH) {
            return rows->listRefSelf();
        }

        ConstHashIterator hi(first.get<const QoreHashNode>());
        while (hi.next()) {
            if (names.size() && !(names.size() % 100)
                    && qore_check_cancel(xsink, "typed DBI row result column collection")) {
                return nullptr;
            }
            names.push_back(hi.getKey());
        }
    }

    qore_dbi_typed_result_members_t members;
    members.reserve(names.size());

    for (size_t n = 0; n < names.size(); ++n) {
        if (n && !(n % 100) && qore_check_cancel(xsink, "typed DBI row result inference")) {
            return nullptr;
        }

        DbiTypedShape shape;
        bool has_desc_shape = dbi_shape_from_desc(dbi_get_desc_column(desc, names[n].c_str()), shape);
        DbiInferredKind kind = DbiInferredKind::Unknown;
        bool nullable = has_desc_shape ? shape.nullable : false;

        ConstListIterator li(rows);
        while (li.next()) {
            if (li.index() && !(li.index() % 100) && qore_check_cancel(xsink, "typed DBI row result scan")) {
                return nullptr;
            }

            QoreValue row_value = li.getValue();
            if (row_value.getType() != NT_HASH) {
                return rows->listRefSelf();
            }

            bool exists = false;
            QoreValue value = row_value.get<const QoreHashNode>()->getKeyValueExistence(names[n].c_str(), exists);
            if (!exists || value.getType() == NT_NOTHING || value.getType() == NT_NULL) {
                nullable = true;
                continue;
            }

            if (!has_desc_shape) {
                dbi_merge_kind(kind, dbi_value_kind(value));
            }
        }

        if (has_desc_shape) {
            shape.nullable = nullable;
        } else {
            shape = dbi_shape_from_kind(kind, nullable);
        }
        members.push_back({names[n], shape.getRowType()});
    }

    std::string signature;
    if (dbi_append_signature(signature, members, xsink)) {
        return nullptr;
    }
    const TypedHashDecl* hd = qore_ds_private::get(*ds)->getTypedResultHashDecl(ds->getDriverName(), signature,
        members, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hd->getTypeInfo()), xsink);
    ConstListIterator li(rows);
    while (li.next()) {
        if (li.index() && !(li.index() % 100) && qore_check_cancel(xsink, "typed DBI row result conversion")) {
            return nullptr;
        }

        QoreValue row_value = li.getValue();
        if (row_value.getType() != NT_HASH) {
            return rows->listRefSelf();
        }

        const QoreHashNode* source = row_value.get<const QoreHashNode>();
        ReferenceHolder<QoreHashNode> row(new QoreHashNode(hd, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        for (size_t n = 0; n < names.size(); ++n) {
            if (n && !(n % 100) && qore_check_cancel(xsink, "typed DBI row result member conversion")) {
                return nullptr;
            }
            const std::string& name = names[n];
            row->setKeyValue(name.c_str(), source->getKeyValue(name.c_str()).refSelf(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }

        rv->push(row.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    return rv.release();
}

//! mutation observer admission point for a read operation
/** Reads are identified structurally by the core API used; no SQL text is inspected.

    @return 0 to continue; -1 if the observer rejected the operation, in which case an exception has
    been raised in \a xsink and the operation must not be executed
*/
static int ds_mutation_read_pre(qore_ds_private* priv, ExceptionSink* xsink) {
    if (priv->observes(SQL_MUTATION_MASK_READ)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_PRE_EXEC, SQL_STMT_CLASS_READ);
        if (int rc = priv->dispatchMutationEvent(ev, xsink)) {
            return rc;
        }
    }
    // SQL text given to a select method can also change data
    qore_thread_clear_failed_commit(priv->identity);
    return 0;
}

//! mutation observer result boundary for a read operation
static void ds_mutation_read_post(qore_ds_private* priv, bool pending, ExceptionSink* xsink) {
    if (!priv->getMutationCtx()) {
        return;
    }
    if (priv->observes(SQL_MUTATION_MASK_READ)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_POST_EXEC, SQL_STMT_CLASS_READ);
        if (priv->connection_aborted) {
            ev.outcome = SQL_MUTATION_OUTCOME_LOST_CONNECTION;
            // SQL text given to a select method can also change data
            ev.replay_safe = priv->lostWorkReplaySafe();
        } else {
            ev.outcome = *xsink ? SQL_MUTATION_OUTCOME_ERROR : SQL_MUTATION_OUTCOME_OK;
        }
        ev.driver_xsink = xsink;
        priv->dispatchMutationEvent(ev, xsink);
    }
    // a connection lost during a read still ends any open transaction
    priv->flushMutationConnectionLost(xsink);

    // in autocommit mode a standalone read is its own implicit transaction, which ds_finish_read()
    // is about to close; no commit outcome is reported for a read, but the transaction identity
    // must not leak into the next operation
    if (!pending && priv->getAutoCommit()) {
        priv->tx_id.clear();
        priv->tx_seq = 0;
    }
}

//! Capture the driver result before the observer runs, and leave the caller's transaction alone.
static void ds_finish_read(qore_ds_private* priv, bool pending, ExceptionSink* xsink) {
    const bool failed = *xsink;
    ds_mutation_read_post(priv, pending, xsink);
    if (!pending && priv->getAutoCommit() && !priv->connection_aborted) {
        priv->autoCommit(xsink, failed);
    }
}

QoreValue Datasource::select(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("select", xsink)) {
        return QoreValue();
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return QoreValue();
    }
    QoreValue rv = qore_dbi_private::get(*priv->dsl)->select(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreValue Datasource::selectTyped(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("selectTyped", xsink)) {
        return QoreValue();
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return QoreValue();
    }
    QoreValue rv = qore_dbi_private::get(*priv->dsl)->selectTyped(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreColumnarResult* Datasource::selectColumnar(const QoreString* query_str, const QoreListNode* args,
        ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("selectColumnar", xsink)) {
        return nullptr;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return nullptr;
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return nullptr;
    }
    QoreColumnarResult* rv = qore_dbi_private::get(*priv->dsl)->selectColumnar(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreValue Datasource::selectRows(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("selectRows", xsink)) {
        return QoreValue();
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return QoreValue();
    }
    QoreValue rv = qore_dbi_private::get(*priv->dsl)->selectRows(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreValue Datasource::selectRowsTyped(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("selectRowsTyped", xsink)) {
        return QoreValue();
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return QoreValue();
    }
    QoreValue rv = qore_dbi_private::get(*priv->dsl)->selectRowsTyped(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreHashNode* Datasource::selectRow(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("selectRow", xsink)) {
        return nullptr;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return nullptr;
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return nullptr;
    }
    QoreHashNode* rv = qore_dbi_private::get(*priv->dsl)->selectRow(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

QoreValue qore_datasource_ops::exec_internalImpl(Datasource* b, bool doBind, const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (b->priv->checkLostTransaction("exec", xsink)) {
        return QoreValue();
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (b->priv->forkCheck(xsink)) {
        return QoreValue();
    }

    const bool pending = b->priv->joinsPendingTransaction();
    // mutation observer admission point; delivered before any implicit transaction is started so
    // that a rejected operation can never leave an open transaction behind
    if (b->priv->observes(SQL_MUTATION_MASK_EXEC)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_PRE_EXEC, SQL_STMT_CLASS_EXEC);
        if (b->priv->dispatchMutationEvent(ev, xsink)) {
            return QoreValue();
        }
    }

    const bool tx_begin = !b->priv->getAutoCommit() && !b->priv->inTransaction();
    if (tx_begin && b->beginImplicitTransaction(xsink))
        return QoreValue();
    qore_thread_clear_failed_commit(b->priv->identity);

    if (tx_begin && b->priv->getMutationCtx() && b->priv->dispatchMutationTxBegin(xsink)) {
        // the connection was lost in the observer
        return QoreValue();
    }

    assert(b->priv->isopen && b->priv->private_data);

    b->priv->stream_completed = false;
    QoreValue rv = doBind ? qore_dbi_private::get(*b->priv->dsl)->execSQL(b, query_str, args, xsink)
        : qore_dbi_private::get(*b->priv->dsl)->execRawSQL(b, query_str, xsink);
    // the driver has executed the statement, also if an exception was raised afterwards
    const bool completed = b->priv->stream_completed;
    b->priv->stream_completed = false;
    //printd(5, "Datasource::exec_internal() this=%p, autocommit=%d, in_transaction=%d, xsink=%d\n", this,
    //    priv->getAutoCommit(), priv->inTransaction(), xsink->isException());

#ifdef DEBUG
    // the statement has been executed and no commit has been attempted: this is the replay-safe
    // boundary a test arms to prove restartable failover on a real driver
    if (!*xsink && b->priv->dbgCheckArmedFault(SQL_MUTATION_FAULT_AFTER_EXEC, xsink)) {
        rv.discard(xsink);
        rv = QoreValue();
    }
#endif

    if (b->priv->connection_aborted) {
        assert(*xsink);
        // an observer of the statement can have lost the connection after the driver had returned a result
        rv.discard(xsink);
        if (b->priv->getMutationCtx()) {
            if (b->priv->observes(SQL_MUTATION_MASK_EXEC)) {
                SqlMutationEvent ev(SQL_MUTATION_EVENT_POST_EXEC, SQL_STMT_CLASS_EXEC);
                ev.outcome = SQL_MUTATION_OUTCOME_LOST_CONNECTION;
                ev.replay_safe = b->priv->lostWorkReplaySafe();
                ev.driver_xsink = xsink;
                b->priv->dispatchMutationEvent(ev, xsink);
            }
            b->priv->flushMutationConnectionLost(xsink);
        }
        return QoreValue();
    }

    const bool stmt_ok = !*xsink;

    if (b->priv->observes(SQL_MUTATION_MASK_EXEC)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_POST_EXEC, SQL_STMT_CLASS_EXEC);
        ev.outcome = stmt_ok ? SQL_MUTATION_OUTCOME_OK : SQL_MUTATION_OUTCOME_ERROR;
        ev.driver_xsink = xsink;
        b->priv->dispatchMutationEvent(ev, xsink);
    }

    if (pending) {
        // The prepared statement's owner ends this transaction and reports its outcome.
        return rv;
    }
    if (b->priv->getAutoCommit()) {
        const bool failed = !stmt_ok && !completed;
        if (b->priv->getMutationCtx()) {
            b->priv->commit_in_progress = !(failed && b->priv->libraryAutoCommit());
        }
        if (!b->priv->isInterrupted()) {
            b->priv->autoCommit(xsink, failed);
        }
        if (b->priv->getMutationCtx()) {
            b->priv->commit_in_progress = false;
            int outcome;
            int replay_safe;
            if (failed) {
                // the statement itself failed, so in autocommit mode nothing can have been
                // committed; this is structural, not derived from the error
                outcome = SQL_MUTATION_OUTCOME_ROLLBACK;
                replay_safe = 1;
            } else if (*xsink || b->priv->connection_aborted) {
                // the commit did not demonstrably succeed; the server may still have applied it.  This is also the
                // outcome if an exception was raised after the driver had completed the stream of the statement
                outcome = SQL_MUTATION_OUTCOME_COMMIT_AMBIGUOUS;
                replay_safe = 0;
            } else {
                outcome = SQL_MUTATION_OUTCOME_COMMIT;
                replay_safe = 0;
            }
            b->priv->dispatchMutationOutcome(SQL_STMT_CLASS_COMMIT, outcome, replay_safe, xsink, xsink);
        }
    } else {
        b->priv->statementExecuted(*xsink);
    }

    return rv;
}

int Datasource::autoCommit(ExceptionSink* xsink) {
    if (!priv->getAutoCommit() || priv->connection_aborted) {
        return 0;
    }
    return priv->autoCommit(xsink);
}

QoreValue Datasource::exec(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    return qore_datasource_ops(this).exec_internal(true, query_str, args, xsink);
}

// deprecated: remove due to extraneous ignored "args" argument
QoreValue Datasource::execRaw(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(!args);
    return qore_datasource_ops(this).exec_internal(false, query_str, nullptr, xsink);
}

QoreValue Datasource::execRaw(const QoreString* query_str, ExceptionSink* xsink) {
    return qore_datasource_ops(this).exec_internal(false, query_str, nullptr, xsink);
}

int Datasource::bulkLoadBegin(const QoreString* table, const QoreListNode* columns, const QoreHashNode* options,
        ExceptionSink* xsink) {
    assert(xsink);
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("bulkLoadBegin", xsink)) {
        return -1;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    if (!table || table->empty() || !columns || columns->empty()) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "a target table and at least one target column are required");
        return -1;
    }
    // the driver writes the names into the SQL as they are: code whose sandbox refuses SQL text gives only names
    // (qore#9135)
    if (qore_check_caller_sql_names(table, columns, xsink)) {
        return -1;
    }
    if (!(getCapabilities() & DBI_CAP_HAS_BULK_LOAD)) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "the '%s' driver does not implement native bulk loading",
            getDriverName());
        return -1;
    }
    priv->endStaleBulkLoad();
    // the observer that gets the end of that load can lose a transaction itself
    if (priv->checkLostTransaction("bulkLoadBegin", xsink)) {
        return -1;
    }
    if (priv->bulk_load_active) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "a native bulk-load operation is already active on this "
            "datasource");
        return -1;
    }

    // Match ordinary mutating operations: explicitly start a transaction when the driver requires
    // it, then keep the datasource allocated until the caller commits or rolls back.
    const bool tx_begin = !priv->getAutoCommit() && !priv->inTransaction();
    if (tx_begin && beginImplicitTransaction(xsink)) {
        return -1;
    }
    qore_thread_clear_failed_commit(priv->identity);
    if (tx_begin && priv->getMutationCtx() && priv->dispatchMutationTxBegin(xsink)) {
        // the connection was lost in the observer
        return -1;
    }

    int rc = qore_dbi_private::get(*priv->dsl)->bulkLoadBegin(this, table, columns, options, xsink);
    if (*xsink) {
        rc = -1;
    } else if (rc != 0 && rc != 1) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "driver '%s' returned invalid bulk-load begin status %d",
            getDriverName(), rc);
        rc = -1;
    } else {
        priv->bulk_load_active = rc == 0;
        priv->bulk_load_conn_seq = priv->conn_seq;
    }

    // If an explicit transaction was started, record it even when the native mechanism is
    // dynamically unavailable; an automatic caller immediately continues with the ordinary insert
    // fallback in that same transaction.
    // The rows are work of a transaction that beginTransaction() started as well, so that a driver
    // that finds the connection lost does not go on without them.
    if (tx_begin || (!rc && !priv->getAutoCommit())) {
        priv->statementExecuted(rc < 0 ? -1 : 0);
    } else if (rc < 0 && priv->getAutoCommit() && !priv->joinsPendingTransaction()) {
        // the driver can have started a transaction before it failed
        priv->discardBulkLoad(xsink);
    }
    return rc;
}

int Datasource::bulkLoadRows(const QoreHashNode* rows, ExceptionSink* xsink) {
    assert(xsink);
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("bulkLoadRows", xsink)) {
        return -1;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    if (!rows) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "a native bulk-load row block is required");
        return -1;
    }
    if (!priv->bulk_load_active) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "no native bulk-load operation is active on this datasource");
        return -1;
    }
    int rc = qore_dbi_private::get(*priv->dsl)->bulkLoadRows(this, rows, xsink);
    if (rc && !*xsink) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "driver '%s' failed to send a native bulk-load row block",
            getDriverName());
        return -1;
    }
    return *xsink ? -1 : rc;
}

int Datasource::bulkLoadEnd(bool success, ExceptionSink* xsink) {
    assert(xsink);
    // a transaction of this thread that was lost with its connection must be ended first; a load that is open in a
    // connection that the driver made again itself is ended in any case, so that the next one can begin
    const bool lost = priv->hasLostTransaction();
    if (lost && !priv->bulk_load_active) {
        return priv->checkLostTransaction("bulkLoadEnd", xsink);
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    if (!priv->bulk_load_active) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "no native bulk-load operation is active on this datasource");
        return -1;
    }

    // Clear first so an exception from the driver cannot leave the core session permanently active.
    priv->bulk_load_active = false;
    int rc = qore_dbi_private::get(*priv->dsl)->bulkLoadEnd(this, success && !lost, xsink);
    if (lost && success) {
        // the rows that were loaded before are gone
        return priv->checkLostTransaction("bulkLoadEnd", xsink);
    }
    if (rc && !*xsink) {
        xsink->raiseException("DBI-BULK-LOAD-ERROR", "driver '%s' failed to end a native bulk-load operation",
            getDriverName());
        rc = -1;
    }
    if (priv->getAutoCommit() && !priv->joinsPendingTransaction()) {
        if (success && !rc && !*xsink) {
            autoCommit(xsink);
        } else {
            priv->discardBulkLoad(xsink);
        }
    }
    return *xsink ? -1 : rc;
}

QoreHashNode* Datasource::describe(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
    assert(xsink);
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return {};
    }
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("describe", xsink)) {
        return nullptr;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return nullptr;
    }
    const bool pending = priv->joinsPendingTransaction();
    if (ds_mutation_read_pre(priv, xsink)) {
        return nullptr;
    }
    QoreHashNode* rv = qore_dbi_private::get(*priv->dsl)->describe(this, query_str, args, xsink);
    ds_finish_read(priv, pending, xsink);

    // set active_transaction flag if in a transaction and the active_transaction flag
    // has not yet been set and no exception was raised
    if (priv->inTransaction() && !priv->active_transaction && !*xsink)
        priv->active_transaction = true;

    return rv;
}

int Datasource::beginImplicitTransaction(ExceptionSink* xsink) {
    //printd(5, "Datasource::beginImplicitTransaction() autocommit=%s\n", autocommit ? "true" : "false");
    if (priv->getAutoCommit()) {
        // the user name, the password and the database name are masked (qore#6961)
        QoreString desc;
        q_ds_append_masked(desc, *this);
        xsink->raiseException("AUTOCOMMIT-ERROR", "%s: transaction management is not available because "
            "autocommit is enabled for this Datasource", desc.c_str());
        return -1;
    }
    int rc = qore_dbi_private::get(*priv->dsl)->beginTransaction(this, xsink);
    if (rc && !priv->inTransaction()) {
        // the server can have started it, or have one open that the datasource does not know (qore#9799)
        priv->discardTransaction(xsink);
    }
    return rc;
}

int Datasource::beginTransaction(ExceptionSink* xsink) {
    // a transaction of this thread that was lost with its connection must be ended first
    if (priv->checkLostTransaction("beginTransaction", xsink)) {
        return -1;
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    int rc = beginImplicitTransaction(xsink);
    if (!rc && !priv->inTransaction()) {
        qore_thread_clear_failed_commit(priv->identity);
        priv->setInTransaction(true);
        assert(!priv->active_transaction);
        if (priv->getMutationCtx() && priv->dispatchMutationTxBegin(xsink)) {
            // the connection was lost in the observer
            rc = -1;
        }
    }
    return rc;
}

//! the events that this thread is reporting to mutation observers, the innermost first
static thread_local QoreDsObserverCall* qore_ds_observer_calls = nullptr;

QoreDsObserverCall::QoreDsObserverCall(const qore_ds_private* ds) : ds(ds), prev(qore_ds_observer_calls),
        conn_seq(ds->conn_seq), lost(!ds->isopen || ds->connection_aborted || ds->mutation_conn_lost) {
    // an event reported in the scope of another one of the same connection
    for (const QoreDsObserverCall* c = prev; c && !lost; c = c->prev) {
        lost = c->ds == ds && c->isLost();
    }
    qore_ds_observer_calls = this;
}

QoreDsObserverCall::~QoreDsObserverCall() {
    assert(qore_ds_observer_calls == this);
    qore_ds_observer_calls = prev;
}

bool QoreDsObserverCall::isLostInCall() const {
    return conn_seq != ds->conn_seq;
}

bool QoreDsObserverCall::isLost() const {
    return lost || isLostInCall();
}

bool QoreDsObserverCall::isNested(const qore_ds_private* ds) {
    for (const QoreDsObserverCall* c = qore_ds_observer_calls; c; c = c->prev) {
        if (c->ds == ds) {
            return true;
        }
    }
    return false;
}

bool QoreDsObserverCall::isLive(const qore_ds_private* ds) {
    // the innermost record of the connection knows the state of the others
    for (const QoreDsObserverCall* c = qore_ds_observer_calls; c; c = c->prev) {
        if (c->ds == ds) {
            return !c->isLost();
        }
    }
    return false;
}

int Datasource::commit(ExceptionSink* xsink) {
    if (priv->hasLostTransaction()) {
        // a connection opened by the parent of a child process created with fork() is not used: the next action gives
        // it up; see qore_ds_private::forkCheck()
        if (priv->isopen && priv->inTransaction() && !priv->isInherited()) {
            // the driver connected again: the transaction goes on there without the work that was lost
            priv->rollback(xsink);
        }
        return priv->endLostTransaction(true, xsink);
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    // in autocommit mode the error is that of a call that is not allowed there
    if (!priv->getAutoCommit() && priv->checkRepeatedCommit(xsink)) {
        return -1;
    }
    // An autocommit statement can still have open results. End it as before without issuing a new BEGIN.
    if (!priv->inTransaction() && !priv->autocommit_statement && beginImplicitTransaction(xsink))
        return -1;

    return priv->commit(xsink);
}

int Datasource::rollback(ExceptionSink* xsink) {
    if (priv->hasLostTransaction() && (!(priv->isopen && priv->inTransaction()) || priv->isInherited())) {
        // the transaction ended with its connection, or the connection belongs to the parent of a child process created
        // with fork(), so there is nothing to send to the server
        return priv->endLostTransaction(false, xsink);
    }
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return -1;
    }
    if (!priv->inTransaction() && !priv->autocommit_statement) {
        // a request to stop the thread does not refuse a rollback (qore#9799); no code of the application runs here
        QoreCancelDeferralHelper cdh;
        if (beginImplicitTransaction(xsink)) {
            return -1;
        }
    }

    return priv->rollback(xsink);
}

int Datasource::open(ExceptionSink* xsink) {
    assert(xsink);
    int rc;

    // a connection opened by the parent of a child process created with fork() is given up, and a new one is opened
    if (priv->isInherited()) {
        priv->abandonInherited();
    }

    if (!priv->isopen) {
        // copy pending connection values to connection values
        setConnectionValues();

        priv->connection_aborted = false;

        // code that may not choose a connection target did not choose this one (qore#8320)
        if (priv->checkRawDatasourceChoosers(xsink)) {
            return -1;
        }

        // the destinations of a connection chosen by sandboxed code are checked before the driver connects
        // (qore#5747)
        if (priv->checkConnectTargets(xsink)) {
            return -1;
        }

        rc = qore_dbi_private::get(*priv->dsl)->init(this, xsink);
        if (*xsink) {
            priv->clearCheckedTargets();
        }
        if (!*xsink) {
            assert(priv->qorecharset);
            priv->isopen = true;
            priv->open_generation = qore_fork_get_generation();
        }
    } else {
        rc = 0;
    }

    return rc;
}

int Datasource::close() {
    if (!priv->isopen) {
        return -1;
    }
    // no caller can receive an error closing the connection here
    ExceptionSink xsink;
    priv->close(&xsink);
    qore_dbi_private::reportCloseWarnings(this, xsink);
    return 0;
}

int Datasource::close(ExceptionSink* xsink) {
    return priv->close(xsink);
}

void Datasource::connectionAborted() {
    ExceptionSink xsink;
    priv->connectionAborted(&xsink);
    xsink.clear();
}

void Datasource::connectionAborted(ExceptionSink* xsink) {
    priv->connectionAborted(xsink);
}

void Datasource::connectionLost(ExceptionSink* xsink) {
    priv->connectionLost(xsink);
}

void Datasource::connectionRecovered(ExceptionSink* xsink) {
    priv->connectionRecovered(xsink);
}

bool Datasource::wasConnectionAborted() const {
    return priv->connection_aborted;
}

// forces a close and open to reset a database connection
void Datasource::reset(ExceptionSink* xsink) {
    if (priv->isopen) {
        // close the Datasource and the statements prepared on it; it is not reopened if the close raised an error
        if (priv->close(xsink)) {
            return;
        }

        // open the connection
        open(xsink);

        //printd(5, "Datasource::reset() this: %p priv: %p in_transaction: %d active_transaction: %d\n", this, priv, priv->in_transaction, priv->active_transaction);

        // close any open transaction(s)
        priv->setInTransaction(false);
        priv->active_transaction = false;
        priv->commit_in_progress = false;
        priv->tx_id.clear();
        priv->tx_seq = 0;
    }
}

void* Datasource::getPrivateData() const {
    return priv->private_data;
}

void Datasource::setPrivateData(void* data) {
    priv->private_data = data;
}

void Datasource::setPendingUsername(const char* u) {
    // the calling code is the setter of the value (qore#6142); the previous setter is released with it
    qore_ds_setter_t setter = priv->makeSetter();
    priv->setPendingParam(QDCP_USER, u, setter);
}

void Datasource::setPendingPassword(const char* p) {
    // the calling code is the setter of the value (qore#6142); the previous setter is released with it
    qore_ds_setter_t setter = priv->makeSetter();
    priv->setPendingParam(QDCP_PASS, p, setter);
}

void Datasource::setPendingDBName(const char* d) {
    // the calling code is the setter of the value (qore#6142); the previous setter is released with it
    qore_ds_setter_t setter = priv->makeSetter();
    priv->setPendingParam(QDCP_DB, d, setter);
}

void Datasource::setPendingDBEncoding(const char* c) {
    priv->setPendingString(&qore_ds_pending_params::Values::db_encoding, c);
}

void Datasource::setPendingHostName(const char* h) {
    // the calling code is the setter of the value (qore#6142); the previous setter is released with it
    qore_ds_setter_t setter = priv->makeSetter();
    priv->setPendingParam(QDCP_HOST, h, setter);
}

void Datasource::setPendingPort(int port) {
    // the calling code is the setter of the value (qore#6142); the previous setter is released with it
    qore_ds_setter_t setter = priv->makeSetter();
    priv->setPendingPort(port, setter);
}

const std::string &Datasource::getUsernameStr() const {
    return priv->username;
}

const std::string &Datasource::getPasswordStr() const {
    return priv->password;
}

const std::string &Datasource::getDBNameStr() const {
    return priv->dbname;
}

const std::string &Datasource::getDBEncodingStr() const {
    return priv->db_encoding;
}

const std::string &Datasource::getHostNameStr() const {
    return priv->hostname;
}

const char* Datasource::getUsername() const {
    return priv->username.empty() ? nullptr : priv->username.c_str();
}

const char* Datasource::getPassword() const {
    return priv->password.empty() ? nullptr : priv->password.c_str();
}

const char* Datasource::getDBName() const {
    return priv->dbname.empty() ? nullptr : priv->dbname.c_str();
}

const char* Datasource::getDBEncoding() const {
    return priv->db_encoding.empty() ? nullptr : priv->db_encoding.c_str();
}

const char* Datasource::getOSEncoding() const {
    return priv->qorecharset ? priv->qorecharset->getCode() : nullptr;
}

const char* Datasource::getHostName() const {
    return priv->hostname.empty() ? nullptr : priv->hostname.c_str();
}

int Datasource::getPort() const {
    return priv->port;
}

const QoreEncoding* Datasource::getQoreEncoding() const {
    return priv->qorecharset;
}

void Datasource::setDBEncoding(const char* name) {
    priv->db_encoding = name;
}

void Datasource::setQoreEncoding(const char* name) {
    priv->qorecharset = QEM.findCreate(name);
}

void Datasource::setQoreEncoding(const QoreEncoding* enc) {
    priv->qorecharset = enc;
}

namespace {
//! returns a new string with \a str, or nullptr if it is empty
QoreStringNode* qore_ds_pending_string(const std::string& str) {
    return str.empty() ? nullptr : new QoreStringNode(str);
}
}

QoreStringNode* Datasource::getPendingUsername() const {
    return qore_ds_pending_string(priv->getPendingString(&qore_ds_pending_params::Values::username));
}

QoreStringNode* Datasource::getPendingPassword() const {
    return qore_ds_pending_string(priv->getPendingString(&qore_ds_pending_params::Values::password));
}

QoreStringNode* Datasource::getPendingDBName() const {
    return qore_ds_pending_string(priv->getPendingString(&qore_ds_pending_params::Values::dbname));
}

QoreStringNode* Datasource::getPendingDBEncoding() const {
    return qore_ds_pending_string(priv->getPendingString(&qore_ds_pending_params::Values::db_encoding));
}

QoreStringNode* Datasource::getPendingHostName() const {
    return qore_ds_pending_string(priv->getPendingString(&qore_ds_pending_params::Values::hostname));
}

int Datasource::getPendingPort() const {
    return priv->getPendingPort();
}

int q_ds_set_connection_name(Datasource& ds, const QoreString& name, ExceptionSink* xsink) {
    return qore_ds_private::get(ds)->connection_name.set(name, xsink);
}

QoreStringNode* q_ds_get_connection_name(const Datasource& ds) {
    return qore_ds_private::get(const_cast<Datasource&>(ds))->connection_name.getReferencedName();
}

void q_ds_append_masked_pending(QoreString& str, const Datasource& ds) {
    std::string host;
    int port;
    qore_ds_private::get(const_cast<Datasource&>(ds))->getPendingHostPort(host, port);
    q_ds_append_masked(str, ds.getDriverName(), host.c_str(), port);
}

const char* Datasource::getDriverName() const {
    return priv->dsl->getName();
}

const DBIDriver* Datasource::getDriver() const {
    return priv->dsl;
}

QoreValue Datasource::getServerVersion(ExceptionSink* xsink) {
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    return qore_dbi_private::get(*priv->dsl)->getServerVersion(this, xsink);
}

QoreValue Datasource::getClientVersion(ExceptionSink* xsink) const {
    return qore_dbi_private::get(*priv->dsl)->getClientVersion(this, xsink);
}

QoreStringNode* Datasource::getDriverRealName(ExceptionSink* xsink) {
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return nullptr;
    }
    return qore_dbi_private::get(*priv->dsl)->getDriverRealName(this, xsink);
}

QoreHashNode* Datasource::getOptionHash() const {
    return priv->getOptionHash();
}

int Datasource::setOption(const char* opt, const QoreValue val, ExceptionSink* xsink) {
    // the calling code is the code that sets the option (qore#5741)
    return priv->setOption(opt, val, priv->makeSetter(), xsink);
}

const QoreHashNode* Datasource::getConnectOptions() const {
    return priv->opt;
}

bool Datasource::getOptionRestrictions(const char* opt, QoreModuleCommandRestrictions& restrictions) const {
    assert(opt);
    std::shared_ptr<const qore_ds_option_setter> setter = priv->getOptionSetter(opt);
    if (!setter) {
        return false;
    }
    restrictions = setter->getRestrictions();
    return true;
}

QoreSandboxManager* Datasource::getOptionPolicyManagerRef(const char* opt) const {
    assert(opt);
    std::shared_ptr<const qore_ds_option_setter> setter = priv->getOptionSetter(opt);
    return setter ? setter->getPolicyManagerRef() : nullptr;
}

QoreValue Datasource::getOption(const char* opt, ExceptionSink* xsink) {
    // a connection opened by the parent of a child process created with fork() is not used
    if (priv->forkCheck(xsink)) {
        return QoreValue();
    }
    if (!isOpen()) {
        xsink->raiseException("DATASOURCE-ERROR", "cannot retrieve the value for option '%s' when the datasource is " \
            "closed; use getOptionHash() to retrieve raw configuration option when the datasource is closed", opt);
        return QoreValue();
    }
    return qore_dbi_private::get(*priv->dsl)->opt_get(this, opt, xsink);
}

QoreHashNode* Datasource::getConfigHash() const {
    return priv->getConfigHash();
}

QoreHashNode* Datasource::getCurrentOptionHash() const {
    return priv->getCurrentOptionHash();
}

QoreStringNode* Datasource::getConfigString() const {
    return priv->getConfigString();
}

void Datasource::setEventQueue(Queue* q, QoreValue arg, ExceptionSink* xsink) {
    priv->setEventQueue(q, arg, xsink);
}

QoreHashNode* Datasource::getEventQueueHash(Queue*& q, int event_code) const {
    return priv->getEventQueueHash(q, event_code);
}

QoreObject* Datasource::getSQLStatementObjectForResultSet(void* stmt_private_data) {
    // the statement is the result of an operation that a driver returns to the code that called a method of the
    // datasource, pool or statement object (the current object while the driver runs): it is created for that code
    // (qore#9565); the driver calls this function only in an operation of that object
    //
    // the function takes the driver's data, also when it throws: if an allocation fails, the data is closed with the
    // driver before the exception leaves the function, so that the driver does not free it again; only if the
    // allocation of the carrier statement below fails too is the data leaked
    QoreSQLStatement* stmt;
    try {
        stmt = new QoreSQLStatement(this, stmt_private_data, priv->dsh, STMT_EXECED);
    } catch (...) {
        // no statement holds the data: it is closed with a statement that only carries it to the driver
        SQLStatement carrier(this, stmt_private_data);
        ExceptionSink xsink;
        qore_dbi_private::get(*getDriver())->stmt_close(&carrier, &xsink);
        throw;
    }
    try {
        return qore_new_caller_object(runtime_get_stack_object(), QC_SQLSTATEMENT, getProgram(), stmt);
    } catch (...) {
        // the object was not created: the statement, which closes the driver's data, is released here
        ExceptionSink xsink;
        stmt->deref(&xsink);
        throw;
    }
}

void Datasource::setMutationObserver(ResolvedCallReferenceNode* observer, int64 event_mask, QoreValue arg,
        ExceptionSink* xsink) {
    assert(observer);
    priv->getOrCreateMutationContext()->setObserver(observer, event_mask, arg, xsink);
}

void Datasource::clearMutationObserver(ExceptionSink* xsink) {
    if (SqlMutationContext* ctx = priv->getMutationCtx()) {
        ctx->clearObserver(xsink);
    }
}

bool Datasource::hasMutationObserver() const {
    SqlMutationContext* ctx = priv->getMutationCtx();
    return ctx && ctx->hasObserver();
}

int Datasource::pushMutationDeclaration(const QoreHashNode* info, ExceptionSink* xsink) {
    return priv->getOrCreateMutationContext()->pushDeclaration(info, xsink);
}

int Datasource::popMutationDeclaration(ExceptionSink* xsink) {
    SqlMutationContext* ctx = priv->getMutationCtx();
    if (!ctx) {
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "there is no active mutation declaration in this thread "
            "to remove");
        return -1;
    }
    return ctx->popDeclaration(xsink);
}

QoreHashNode* Datasource::getMutationDeclaration() const {
    SqlMutationContext* ctx = priv->getMutationCtx();
    return ctx ? ctx->getDeclaration() : nullptr;
}

bool Datasource::sqlMutationObserverActive() const {
    return priv->observes(SQL_MUTATION_MASK_STREAM);
}

int Datasource::reportMutationStreamBegin(int64 declared_bytes, ExceptionSink* xsink) {
    assert(xsink);
    if (declared_bytes <= 0) {
        // fall back to the declared growth bound, if the producer declared one
        declared_bytes = -1;
        if (SqlMutationContext* ctx = priv->getMutationCtx()) {
            ReferenceHolder<QoreHashNode> decl(ctx->getDeclaration(), xsink);
            if (decl) {
                int64 mgb = decl->getKeyValue("max_growth_bytes").getAsBigInt();
                if (mgb > 0) {
                    declared_bytes = mgb;
                }
            }
        }
    }
    priv->stream_declared_bytes = declared_bytes;
    priv->stream_rejected = false;

    if (!priv->observes(SQL_MUTATION_MASK_STREAM)) {
        return 0;
    }
    SqlMutationEvent ev(SQL_MUTATION_EVENT_STREAM_BEGIN, SQL_STMT_CLASS_STREAM);
    ev.declared_bytes = declared_bytes;
    ev.consumed_bytes = 0;
    return priv->dispatchMutationEvent(ev, xsink);
}

int Datasource::reportMutationStreamProgress(int64 consumed_bytes, ExceptionSink* xsink) {
    assert(xsink);
    if (!priv->observes(SQL_MUTATION_MASK_STREAM)) {
        return 0;
    }
    SqlMutationEvent ev(SQL_MUTATION_EVENT_STREAM_PROGRESS, SQL_STMT_CLASS_STREAM);
    ev.declared_bytes = priv->stream_declared_bytes;
    ev.consumed_bytes = consumed_bytes < 0 ? 0 : consumed_bytes;
    return priv->dispatchMutationEvent(ev, xsink);
}

int Datasource::reportMutationStreamEnd(int64 consumed_bytes, bool ok, ExceptionSink* xsink) {
    assert(xsink);
    const int64 declared_bytes = priv->stream_declared_bytes;
    priv->stream_declared_bytes = -1;
    const bool rejected = priv->stream_rejected;
    priv->stream_rejected = false;

    if (!priv->observes(SQL_MUTATION_MASK_STREAM)) {
        return 0;
    }
    SqlMutationEvent ev(SQL_MUTATION_EVENT_STREAM_END, SQL_STMT_CLASS_STREAM);
    ev.declared_bytes = declared_bytes;
    ev.consumed_bytes = consumed_bytes < 0 ? 0 : consumed_bytes;
    if (ok) {
        ev.outcome = SQL_MUTATION_OUTCOME_OK;
    } else if (rejected) {
        // the consumer stopped the stream at an admission point; this is distinct from a driver
        // failure, and no commit can have been attempted, so the operation can be replayed
        ev.outcome = SQL_MUTATION_OUTCOME_NOT_EXECUTED;
        ev.replay_safe = 1;
    } else {
        ev.outcome = SQL_MUTATION_OUTCOME_ERROR;
    }
    ev.driver_xsink = xsink;
    // stream end is a notification: it cannot reject anything that has already been streamed
    priv->dispatchMutationEvent(ev, xsink);
    // set after the event, in which the observer can have executed a statement of its own
    priv->stream_completed = ok;
    return 0;
}

SqlMutationContext* qore_datasource_ops::getMutationContextImpl(Datasource* b) {
    return b->priv->getMutationCtx();
}

void qore_datasource_ops::setMutationContextImpl(Datasource* b, SqlMutationContext* ctx, ExceptionSink* xsink) {
    b->priv->setMutationContext(ctx, xsink);
}

SqlMutationContext* qore_datasource_ops::getOrCreateMutationContextImpl(Datasource* b) {
    return b->priv->getOrCreateMutationContext();
}
