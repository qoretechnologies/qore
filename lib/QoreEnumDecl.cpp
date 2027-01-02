/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreEnumDecl.cpp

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

#include <functional>
#include <qore/Qore.h>

#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/qore_program_private.h"

#include <algorithm>
#include <optional>

// QoreTypeSpec::getType() implementation
qore_type_t QoreTypeSpec::getType() const {
    switch (typespec) {
        case QTS_TYPE:
        case QTS_EMPTYLIST:
        case QTS_EMPTYHASH:
            return uT();
        case QTS_CLASS:
        case QTS_PARAMCLASS:
            return NT_OBJECT;
        case QTS_COMPLEXHASH:
        case QTS_HASHDECL:
            return NT_HASH;
        case QTS_COMPLEXLIST:
        case QTS_COMPLEXSOFTLIST:
            return NT_LIST;
        case QTS_COMPLEXBUFFER:
            return NT_BUFFER;
        case QTS_HARDREF:
        case QTS_COMPLEXHARDREF:
        case QTS_COMPLEXREF:
            return NT_REFERENCE;
        case QTS_ENUM:
            // Enum types return the base type of the enum
            return QoreTypeInfo::getBaseType(uEd()->getBaseTypeInfo());
        case QTS_TYPEPARAM:
        case QTS_WILDCARD:
        case QTS_INITIALIZER_FILTER:
            // Keep type parameters distinct from untyped auto/any in internal type checks.
            return NT_NOTHING;
    }
    assert(false);
    return NT_NOTHING;
}

// QoreEnumTypeInfo constructor implementation
// Only accepts enum type - base type values require explicit cast
QoreEnumTypeInfo::QoreEnumTypeInfo(const QoreEnumDecl* ed, const char* name, const char* path, uint64_t serial)
        : QoreTypeInfo(q_accept_vec_t {
            {ed, nullptr, true},
        }, q_return_vec_t {{ed, true}},
        QoreStringMaker("enum<%s>", name)) {
    assert(path && *path);
    assert(serial);
    identity_serial = serial;
    pname = "enum<";
    pname.append(path);
    pname.append(">");
}

// QoreEnumOrNothingTypeInfo constructor implementation
// Only accepts enum type or NOTHING - base type values require explicit cast
QoreEnumOrNothingTypeInfo::QoreEnumOrNothingTypeInfo(const QoreEnumDecl* ed, const char* name, const char* path,
        uint64_t serial)
        : QoreEnumTypeInfo(q_accept_vec_t {
            {ed, nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); }},
        }, q_return_vec_t {{ed}, {NT_NOTHING}}, QoreStringMaker("*enum<%s>", name), path) {
    assert(serial);
    identity_serial = serial;
    pname = "*enum<";
    pname.append(path);
    pname.append(">");
}

// QoreEnumTypeInfo::getDefaultQoreValueImpl() implementation
QoreValue QoreEnumTypeInfo::getDefaultQoreValueImpl() const {
    const QoreEnumDecl* ed = getNamingSpec().getEnum();
    // Return a TAG_ENUM value of the first member if there are any
    if (ed->getMemberCount() > 0) {
        QoreEnumMemberIterator it(*ed);
        if (it.next()) {
            return QoreValue::makeEnum(it.getMember());
        }
    }
    // Otherwise return the default value for the base type
    return QoreTypeInfo::getDefaultQoreValue(ed->getBaseTypeInfo());
}

// QoreEnumMember implementation
QoreEnumMember::QoreEnumMember(const char* name, QoreValue val, const QoreEnumDecl* parent)
        : QoreEnumMember(name, val, parent, qore_get_next_class_instance_serial()) {
}

QoreEnumMember::QoreEnumMember(const char* name, QoreValue val, const QoreEnumDecl* parent, uint64_t identity)
        : priv(new qore_enum_member_private(name, val, parent)), identity(identity) {
    assert(identity);
}

QoreEnumMember::~QoreEnumMember() {
    delete priv;
}

const char* QoreEnumMember::getName() const {
    return priv->getName();
}

QoreValue QoreEnumMember::getValue() const {
    return priv->getValue();
}

const QoreEnumDecl* QoreEnumMember::getEnumDecl() const {
    return priv->getEnumDecl();
}

void QoreEnumMember::ref() const {
    qore_enum_decl_private::get(*priv->getEnumDecl())->ref();
}

void QoreEnumMember::deref() const {
    qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(priv->getEnumDecl()))->deref();
}

// qore_enum_decl_private implementation
qore_enum_decl_private::qore_enum_decl_private(const QoreProgramLocation* loc, const char* n, const char* p,
        const QoreTypeInfo* baseType, QoreEnumDecl* ed)
        : loc(loc), name(n), path(p), ed(ed), orig(this), baseTypeInfo(baseType),
          typeInfo(new QoreEnumTypeInfo(ed, n, p, instance_serial)),
          orNothingTypeInfo(new QoreEnumOrNothingTypeInfo(ed, n, p, instance_serial)) {
    setParseLocation(loc);
    assignModule();
}

qore_enum_decl_private::qore_enum_decl_private(const qore_enum_decl_private& old, QoreEnumDecl* ed)
        : loc(old.loc), name(old.name), path(old.getPath()), ed(ed),
          from_module(old.from_module), orig(old.orig), decl_seq(old.decl_seq), baseTypeInfo(old.baseTypeInfo),
          pub(old.pub), sys(old.sys),
          // a copy is never a builtin type owner (isTypeOwnerSystem()); kept as its source's (qore#7533)
          not_module_decl(old.not_module_decl), mod_imported(old.mod_imported),
          // the values of a copy are those of its source
          parse_init_done(old.parse_init_done), pwo(old.pwo) {
    // the destructor does not run if the constructor throws, so what it has made is freed here (qore#8772)
    try {
        setParseLocation(old.loc);
        QORE_CLASS_COPY_FAULT_POINT();
        typeInfo = new QoreEnumTypeInfo(ed, name.c_str(), path.c_str(), instance_serial);
        QORE_CLASS_COPY_FAULT_POINT();
        orNothingTypeInfo = new QoreEnumOrNothingTypeInfo(ed, name.c_str(), path.c_str(), instance_serial);
        // Copy members - must ref the value since constructor takes ownership
        for (auto* member : old.members) {
            QoreValue val = member->getValue().refSelf();
            QoreEnumMember* new_member;
            try {
                QORE_CLASS_COPY_FAULT_POINT();
                // a copy of a member is the same member: it keeps the identity
                new_member = new QoreEnumMember(member->getName(), val, ed, member->getIdentity());
            } catch (...) {
                // the member owns the value only once it has been made
                val.discard(nullptr);
                throw;
            }
            try {
                QORE_CLASS_COPY_FAULT_POINT();
                members.push_back(new_member);
            } catch (...) {
                delete new_member;
                throw;
            }
            QORE_CLASS_COPY_FAULT_POINT();
            member_map[new_member->getName()] = new_member;
        }
    } catch (...) {
        member_map.clear();
        for (auto* member : members) {
            delete member;
        }
        members.clear();
        delete orNothingTypeInfo;
        orNothingTypeInfo = nullptr;
        delete typeInfo;
        typeInfo = nullptr;
        throw;
    }
    // last, as nothing is thrown from here on: the copy keeps a binary module's original, which its module can free
    // before the copy (qore#7533), and an original that a binary module added to a Program at run time, which is
    // freed with its Program (qore#7680)
    if (orig->type_owner.isTypeOwnerModule() || (orig->sys && orig->program_local.load(std::memory_order_acquire))) {
        orig->ref();
        orig_ref = true;
    }
}

qore_enum_decl_private::~qore_enum_decl_private() {
    assert(!refs.reference_count());
    // the original that it held without a reference as a member of a group is referenced again, as it is released
    // below (qore#8817)
    qore_type_owner_destroying(&type_owner);
    // the next enum allocated can reuse these addresses
    qore_purge_derived_types(nullptr, typeInfo, orNothingTypeInfo);
    delete typeInfo;
    delete orNothingTypeInfo;
    delete location_path.load(std::memory_order_relaxed);
    for (auto* member : members) {
        delete member;
    }
    qore_type_owner_destroyed(&type_owner);
    // last, after everything that uses it (qore#7533)
    if (orig_ref) {
        orig_ref = false;
        const_cast<qore_enum_decl_private*>(orig)->deref();
    }
}

const QoreTypeInfo* qore_enum_decl_private::getTypeOwnerType() const {
    return typeInfo;
}

const QoreTypeInfo* qore_enum_decl_private::getTypeOwnerOrNothingType() const {
    return orNothingTypeInfo;
}

void qore_enum_decl_private::freeTypeOwner() {
    assert(!refs.reference_count());
    delete ed;
}

QoreEnumDecl* qore_enum_decl_private::newEnumDecl(const char* n, const QoreTypeInfo* baseType) {
    assert(name.empty());
    assert(!ed);
    name = n;
    path = get_ns_path(n);
    baseTypeInfo = baseType;
    ed = new QoreEnumDecl(this);
    typeInfo = new QoreEnumTypeInfo(ed, name.c_str(), path.c_str(), instance_serial);
    orNothingTypeInfo = new QoreEnumOrNothingTypeInfo(ed, name.c_str(), path.c_str(), instance_serial);
    return ed;
}

bool qore_enum_decl_private::equal(const qore_enum_decl_private& other, bool redeclaration) const {
    // copies of the same declaration share its serial number, which no other declaration ever has
    if (decl_seq == other.decl_seq) {
        return true;
    }
    if (name != other.name || strcmp(getPath(), other.getPath()) || members.size() != other.members.size()) {
        return false;
    }
    if (!QoreTypeInfo::equal(baseTypeInfo, other.baseTypeInfo)) {
        return false;
    }
    for (size_t i = 0; i < members.size(); ++i) {
        if (strcmp(members[i]->getName(), other.members[i]->getName()) != 0) {
            return false;
        }
        if (redeclaration) {
            // the rule of the redeclaration of a constant, in which a value that is not a number is the same as
            // another of its type (qore#9159); the values of an initialized enum are scalars
            if (!qore_redeclaration_values_same(members[i]->getValue(), other.members[i]->getValue())) {
                return false;
            }
        } else if (!members[i]->getValue().isEqualHard(other.members[i]->getValue())) {
            // the run-time comparison of the types, for which a value that is not a number is not equal to itself
            return false;
        }
    }
    return true;
}

const QoreTypeInfo* qore_enum_decl_private::getBaseTypeForValueType(qore_type_t t) {
    switch (t) {
        case NT_INT:
            return bigIntTypeInfo;
        case NT_STRING:
            return stringTypeInfo;
        case NT_FLOAT:
            return floatTypeInfo;
        case NT_NUMBER:
            return numberTypeInfo;
        default:
            return nullptr;
    }
}

int qore_enum_decl_private::parseCheckMemberValueType(const char* mname, const QoreValue& val,
        const QoreProgramLocation* mloc) const {
    const QoreTypeInfo* memberType = getBaseTypeForValueType(val.getType());
    if (memberType == baseTypeInfo) {
        return 0;
    }
    parse_error(mloc ? *mloc : *loc, "enum member '%s' value type '%s' does not match enum base type '%s'", mname,
        memberType ? QoreTypeInfo::getName(memberType) : val.getFullTypeName(), QoreTypeInfo::getName(baseTypeInfo));
    return -1;
}

namespace {
//! the enum whose member value is initialized in this thread (innermost)
thread_local constinit const qore_enum_decl_private* enum_member_init_current = nullptr;
//! the number of enum members in progress in this thread whose initialization was not caused by a reference to them:
//! they are declared before a member that is read, or a value is searched among them (parseInitMembers())
thread_local constinit unsigned enum_member_init_indirect = 0;
//! the number of enum member values evaluated in this thread at the moment (qore_enum_member_eval_refuses_user_code())
thread_local constinit unsigned enum_member_eval_depth = 0;

//! counts the evaluation of the value of an enum member in this thread
struct EnumMemberEvalHelper {
    EnumMemberEvalHelper() {
        ++enum_member_eval_depth;
    }
    ~EnumMemberEvalHelper() {
        assert(enum_member_eval_depth);
        --enum_member_eval_depth;
    }
};
}

const char* qore_value_user_code_access(const QoreValue& val) {
    // deeper values are not searched: they are refused (fail closed)
    static constexpr unsigned MaxDepth = 64;
    std::function<const char*(const QoreValue&, unsigned)> search = [&search](const QoreValue& v, unsigned depth)
            -> const char* {
        if (depth > MaxDepth) {
            return "a value nested too deeply to be checked";
        }
        switch (v.getType()) {
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                return "a call reference or a closure";
            case NT_OBJECT: {
                const QoreObject* o = v.get<const QoreObject>();
                return o->getClass()->isSystem() ? nullptr : "an object of a user class";
            }
            case NT_LIST: {
                const QoreListNode* l = v.get<const QoreListNode>();
                for (size_t i = 0, e = l->size(); i < e; ++i) {
                    if (const char* rv = search(l->retrieveEntry(i), depth + 1)) {
                        return rv;
                    }
                }
                return nullptr;
            }
            case NT_HASH: {
                const QoreHashNode* h = v.get<const QoreHashNode>();
                ConstHashIterator hi(h);
                while (hi.next()) {
                    if (const char* rv = search(hi.get(), depth + 1)) {
                        return rv;
                    }
                }
                return nullptr;
            }
        }
        return nullptr;
    };
    return search(val, 0);
}

bool qore_enum_member_eval_refuses_value(ExceptionSink* xsink, const QoreValue& val, const char* what) {
    if (!enum_member_eval_depth) {
        return false;
    }
    if (const char* access = qore_value_user_code_access(val)) {
        xsink->raiseException("ENUM-MEMBER-USER-CODE", "%s returns %s, which gives access to user code; enum member "
            "values must be constant expressions, which cannot use user code", what, access);
        return true;
    }
    return false;
}

bool qore_enum_member_eval_refuses_user_code(ExceptionSink* xsink, const char* what) {
    if (!enum_member_eval_depth) {
        return false;
    }
    xsink->raiseException("ENUM-MEMBER-USER-CODE", "%s would run user code; enum member values must be constant "
        "expressions, which cannot use user code", what);
    return true;
}

int qore_enum_decl_private::parseInitMemberReference(const QoreProgramLocation* loc, const QoreEnumMember* member) {
    qore_enum_decl_private* priv = get(*const_cast<QoreEnumDecl*>(member->getEnumDecl()));
    if (priv->sys || priv->parse_init_done) {
        return 0;
    }
    // the index of the member in the declaration
    size_t i = 0;
    for (size_t e = priv->members.size(); i < e; ++i) {
        if (priv->members[i] == member) {
            break;
        }
    }
    assert(i < priv->members.size());
    // a member whose initialization has ended can be read, unless it failed (its error is reported)
    if (i < priv->parse_init_count) {
        return priv->parse_member_states[i] == MemberInitState::Done ? 0 : -1;
    }
    // the member whose value is being initialized: it is referenced by its own value, through those of other enums
    // or through constants
    const bool in_progress = priv->parse_init_count < priv->parse_member_states.size()
        && priv->parse_member_states[priv->parse_init_count] == MemberInitState::InProgress;
    if (in_progress) {
        const char* current = priv->members[priv->parse_init_count]->getName();
        assert(enum_member_init_current);
        if (i == priv->parse_init_count && enum_member_init_indirect == priv->parse_init_indirect_mark) {
            // read through references alone from its own value: directly, or through constants or the values of
            // members of other enums
            parse_error(*loc, "recursive reference to enum member '%s::%s' in the initialization of its own value",
                priv->name.c_str(), member->getName());
        } else if (i == priv->parse_init_count) {
            // read through the value of a member that is initialized because a member declared after it is read or
            // a value is searched in its enum, as the members of an enum are initialized in their order of
            // declaration
            parse_error(*loc, "enum member '%s::%s' is referenced while its value is initialized, by the value of "
                "enum member '%s::%s', which is initialized first as the members of an enum are initialized in their "
                "order of declaration: its value references a member of that enum declared after it, or searches that "
                "enum for a value",
                priv->name.c_str(), member->getName(), enum_member_init_current->name.c_str(),
                enum_member_init_current->members[enum_member_init_current->parse_init_count]->getName());
        } else if (enum_member_init_current == priv) {
            parse_error(*loc, "enum member '%s::%s' is referenced before its value is initialized; the value of an "
                "enum member can reference only the members of its enum declared before it", priv->name.c_str(),
                member->getName());
        } else {
            // the members of an enum are initialized in their order of declaration: a member declared after the one
            // being initialized cannot be initialized before it
            parse_error(*loc, "enum member '%s::%s' is referenced while the value of enum member '%s::%s', declared "
                "before it, is initialized; the members of an enum are initialized in their order of declaration",
                priv->name.c_str(), member->getName(), priv->name.c_str(), current);
        }
        return -1;
    }
    // the members of the enum are initialized up to and including the member read, as a constant referenced before
    // its own initialization is
    priv->parseInitMembers(i + 1, i);
    assert(i < priv->parse_init_count || priv->parse_init_done);
    if (priv->parse_init_done) {
        // an enum whose values are all literals
        return 0;
    }
    return priv->parse_member_states[i] == MemberInitState::Done ? 0 : -1;
}

namespace {
//! the enum of another module and the redeclaration of it whose member values are initialized in this thread
struct EnumRedeclarationInit {
    const qore_enum_decl_private* existing = nullptr;
    const qore_enum_decl_private* redecl = nullptr;
};
thread_local constinit EnumRedeclarationInit enum_redecl_init;
}

int qore_enum_decl_private::parseInitRedeclaration(const qore_enum_decl_private& existing) {
    struct RedeclarationInitHelper {
        EnumRedeclarationInit prev = enum_redecl_init;
        RedeclarationInitHelper(const qore_enum_decl_private& existing, const qore_enum_decl_private& redecl) {
            enum_redecl_init = {&existing, &redecl};
        }
        ~RedeclarationInitHelper() {
            enum_redecl_init = prev;
        }
    } rih(existing, *this);
    return parseInit();
}

const QoreEnumMember* qore_enum_decl_private::parseGetRedeclaredMember(const QoreEnumMember* member) {
    if (!enum_redecl_init.existing
        || get(*const_cast<QoreEnumDecl*>(member->getEnumDecl())) != enum_redecl_init.existing) {
        return member;
    }
    return enum_redecl_init.redecl->findMember(member->getName());
}

QoreValue qore_enum_decl_private::parseResolveMemberBareword(const QoreProgramLocation* loc, const char* bword,
        const QoreTypeInfo*& typeInfo, bool& found) const {
    assert(!found);
    const QoreEnumMember* member = findMember(bword);
    if (!member) {
        return QoreValue();
    }
    found = true;
    if (parseInitMemberReference(loc, member)) {
        typeInfo = nothingTypeInfo;
        return QoreValue();
    }
    // in a module's redeclaration of another module's enum, whose own value namespace is not added to the
    // namespace of the parse, the value read is that of the member of the enum, as for a qualified name
    // (parseGetRedeclaredMember()), if it has a member of that name (else the redeclaration is not the same enum)
    if (enum_redecl_init.redecl == this) {
        if (const QoreEnumMember* existing_member = enum_redecl_init.existing->findMember(bword)) {
            typeInfo = enum_redecl_init.existing->getTypeInfo();
            return QoreValue::makeEnumBorrowed(existing_member);
        }
    }
    typeInfo = getTypeInfo();
    return QoreValue::makeEnumBorrowed(member);
}

void qore_enum_decl_private::parseInitInferredBaseType() {
    // only while the members of an enum are initialized can the base type of an enum of the parse be read before all
    // the enums of the parse are initialized (parseInitEnums()); the first member is not initialized again while it is
    // being initialized (parseInitMembers())
    if (!enum_member_init_current || parse_init_done || sys || parse_init_count) {
        return;
    }
    // the base type is that of the value of the first member, which is read as by a reference to it
    parseInitMembers(1);
}

bool qore_enum_decl_private::parseInitForValueLookup(size_t i) {
    // only a value evaluated while the members of an enum are initialized can be searched before all the enums of the
    // parse are initialized (parseInitEnums())
    if (sys || parse_init_done || !enum_member_init_current || i < parse_init_count) {
        return true;
    }
    // while a member is initialized, only the members declared before it have their values (parseInitMembers())
    if (parse_init_count < parse_member_states.size()
        && parse_member_states[parse_init_count] == MemberInitState::InProgress) {
        return false;
    }
    // the members are initialized up to the one searched, as a member read by another enum is
    // (parseInitMemberReference()), so that a search that finds a value does not initialize the members after it;
    // the errors are those of the members, which are parse exceptions
    parseInitMembers(i + 1, i + 1);
    assert(i < parse_init_count);
    return true;
}

int qore_enum_decl_private::parseInit() {
    if (parse_init_done || sys) {
        return 0;
    }
    return parseInitMembers(members.size());
}

int qore_enum_decl_private::parseInitMembers(size_t end, size_t first_direct) {
    if (parse_init_done || sys) {
        return 0;
    }
    assert(end <= members.size());

    if (parse_member_states.empty()) {
        // nothing is done for an enum whose values are all literals, as that of a copy is (it can be initialized by
        // a type comparison that is made at run time; see parseEqual())
        if (!infer_base_type && std::all_of(members.begin(), members.end(), [](const QoreEnumMember* m) {
                return m->priv->val.isValue();
            })) {
            parse_init_done = true;
            // the locations are those of the parse
            parse_member_locs.clear();
            return 0;
        }
        parse_member_states.assign(members.size(), MemberInitState::NotStarted);
        // the literal values are checked when the enum is parsed, unless its base type is taken from the value of
        // its first member, which is an expression
        parse_check_literals = infer_base_type;
        parse_check_types = true;
    }
    // no member is initialized while another one is: a reference to a member is an error then
    // (parseInitMemberReference()), and an enum entered again in another way (ex: compared by a type comparison,
    // parseEqual()) is left as it is, with the members that are initialized
    if (parse_init_count < members.size() && parse_member_states[parse_init_count] == MemberInitState::InProgress) {
        return -1;
    }

    QoreProgram* pgm = getProgram();
    assert(pgm);

    // the values are resolved as the initializer of a constant is: in the namespace of the enum, with no class or
    // local variable context, with the parse options of the declaration, and as expressions evaluated at parse time,
    // which cannot reference variables (PF_CONST_EXPRESSION); the members can also be initialized from a reference
    // to a member made in another context (parseInitMemberReference())
    std::optional<QoreParseClassHelper> qpch;
    if (qore_ns_private* n = const_cast<qore_ns_private*>(getNamespace())) {
        qpch.emplace(nullptr, n);
    }
    VariableBlockHelper vbh;
    ParseWarnHelper pwh(pwo);
    // as when a constant is initialized, a declaration of the build group that is already loaded is used: the value
    // is evaluated now
    AOTPreloadedSourceSymbolResolutionHelper apssrh;
    // the enum whose member is initialized (parseInitMemberReference())
    struct CurrentEnumHelper {
        const qore_enum_decl_private* prev = enum_member_init_current;
        explicit CurrentEnumHelper(const qore_enum_decl_private* priv) {
            enum_member_init_current = priv;
        }
        ~CurrentEnumHelper() {
            enum_member_init_current = prev;
        }
    } ceh(this);

    int err = 0;
    while (parse_init_count < end) {
        size_t i = parse_init_count;
        // while the value is initialized, a reference to a member reads only those already initialized
        parse_member_states[i] = MemberInitState::InProgress;
        struct IndirectHelper {
            bool indirect;
            explicit IndirectHelper(bool indirect) : indirect(indirect) {
                if (indirect) {
                    ++enum_member_init_indirect;
                }
            }
            ~IndirectHelper() {
                if (indirect) {
                    --enum_member_init_indirect;
                }
            }
        } ih(i < first_direct);
        // a member read again while it is initialized is read through references alone if no member whose
        // initialization was not caused by a reference has started since (parseInitMemberReference())
        parse_init_indirect_mark = enum_member_init_indirect;
        int rc = parseInitMember(i, pgm);
        parse_member_states[i] = rc ? MemberInitState::Failed : MemberInitState::Done;
        if (rc) {
            err = -1;
        }
        ++parse_init_count;
    }
    if (parse_init_count == members.size()) {
        infer_base_type = false;
        parse_init_done = true;
        parse_member_states.clear();
        parse_member_states.shrink_to_fit();
        // the locations are those of the parse
        parse_member_locs.clear();
    }
    return err;
}

int qore_enum_decl_private::parseInitMember(size_t i, QoreProgram* pgm) {
    QoreEnumMember* member = members[i];
    const QoreProgramLocation* mloc = getMemberParseLocation(i);
    QoreValue& val = member->priv->val;
    if (val.isValue()) {
        if (parse_check_literals && parse_check_types && parseCheckMemberValueType(member->getName(), val, mloc)) {
            return -1;
        }
        return 0;
    }
    std::string mpath = name + "::" + member->getName();
    // the exceptions that the initialization of the value raises are those after the last one of the parse sink
    // now; they are described as raised while initializing the member, as those of a constant are
    const QoreException* prev_tail = qore_parse_exception_tail();
    QoreParseContext parse_context;
    parse_context.setFlags(PF_CONST_EXPRESSION);
    // a bare member name of the enum in the value names its member (BarewordNode::parseInitImpl())
    parse_context.enum_ctx = this;
    // the value is a constant expression, which cannot use user code: the value is evaluated while the Program is
    // parsed, and user code that it ran then could keep the code of the parse, which a rollback of the parse
    // releases (ex: a closure stored in a global variable); the first use of user code is recorded by the nodes of
    // the expression when they are initialized
    std::string user_code;
    parse_context.user_code = &user_code;
    int rc = parse_init_value(val, parse_context);
    assert(!parse_context.lvids);
    // the errors can be raised without a failure of the parse initialization (ex: a reference to a member that is
    // not initialized, which resolves to no value)
    if (ExceptionSink* psink = qore_program_ops(pgm).getParseExceptionSink()) {
        qore_describe_init_exceptions(*psink, prev_tail, "enum member", mpath.c_str(), mloc);
    }
    if (!user_code.empty()) {
        parse_error(*mloc, "enum member '%s': value %s; enum member values must be constant expressions, which cannot "
            "use user code", mpath.c_str(), user_code.c_str());
        rc = -1;
    }
    // the expression is evaluated unless the parse has failed, as the constant expression of a switch case is
    bool evaluated = false;
    if (!rc && !qore_program_ops(pgm).parseExceptionRaised()) {
        ExceptionSink xsink;
        {
            // the value is evaluated with the parse options of the declaration, as the initializer of a
            // constant is (qore#6189, qore#6205), not with those of the code that parses it
            SourceValueInitParseOptionsHelper init_po(pwo.parse_options);
            // the code that the value runs by name (qore_enum_member_eval_refuses_user_code())
            EnumMemberEvalHelper emeh;
            ValueEvalOptimizedRefHolder v(val, &xsink);
            if (!xsink) {
                QoreValue nv = v.takeReferencedValue();
                // the value of a member of an enum is its base value
                if (nv.isEnum()) {
                    QoreValue bv = nv.getEnumMember()->getValue().refSelf();
                    nv.discard(nullptr);
                    nv = bv;
                }
                val.discard(&xsink);
                val = nv;
            }
        }
        if (xsink) {
            // the exceptions raised by the evaluation are parse exceptions
            qore_describe_init_exceptions(xsink, nullptr, "enum member", mpath.c_str(), mloc);
            qore_program_private::addParseException(pgm, xsink);
            rc = -1;
        } else {
            evaluated = true;
        }
    }
    if (evaluated) {
        if (infer_base_type && !i) {
            // the base type of an enum with no explicit base type is that of its first member value
            if (const QoreTypeInfo* bt = getBaseTypeForValueType(val.getType())) {
                baseTypeInfo = bt;
            } else {
                parse_error(*mloc, "enum base type must be 'int', 'string', 'float', or 'number'; got '%s' "
                    "from the value of enum member '%s'", val.getFullTypeName(), mpath.c_str());
                rc = -1;
                parse_check_types = false;
            }
        } else if (parse_check_types && parseCheckMemberValueType(member->getName(), val, mloc)) {
            // a value that is not of the base type, such as an object, is a parse error
            rc = -1;
        }
    } else {
        // the expression was not evaluated, as the parse has failed
        assert(rc || qore_program_ops(pgm).parseExceptionRaised());
        rc = -1;
        if (infer_base_type && !i) {
            parse_check_types = false;
        }
    }
    if (rc) {
        // no value is left to a member whose initialization failed: neither an expression nor a value that is not
        // of the base type (ex: an object), as it can be read before the parse is rolled back, nor a reference to
        // a member of the enum, which would keep the enum from being freed (QoreValue::makeEnum())
        if (!val.isNothing()) {
            // releasing an object runs its destructor, which can raise exceptions: they are parse exceptions
            ExceptionSink xsink;
            val.discard(&xsink);
            if (xsink) {
                qore_describe_init_exceptions(xsink, nullptr, "enum member", mpath.c_str(), mloc);
                qore_program_private::addParseException(pgm, xsink);
            }
        }
    } else {
        // the value of an initialized member is a plain value of the base type
        assert(val.isValue() && !val.isEnum());
    }
    return rc ? -1 : 0;
}

void qore_enum_decl_private::parseAddMember(const char* name, QoreValue val, const QoreProgramLocation* mloc) {
    // the value is released if the member is not added
    ValueHolder holder(val, nullptr);
    if (hasMember(name)) {
        parse_error(mloc ? *mloc : *loc, "enum member '%s' is declared more than once in enum '%s'", name,
            this->name.c_str());
        return;
    }
    parse_member_locs.resize(members.size(), nullptr);
    parse_member_locs.push_back(mloc);
    QoreEnumMember* member = new QoreEnumMember(name, holder.release(), ed);
    try {
        members.push_back(member);
    } catch (...) {
        delete member;
        throw;
    }
    // the members are owned by the vector
    member_map[name] = member;
}

void qore_enum_decl_private::addMember(const char* name, QoreValue val) {
    assert(!hasMember(name));
    QoreEnumMember* member = new QoreEnumMember(name, val, ed);
    members.push_back(member);
    member_map[name] = member;
}

const QoreEnumMember* qore_enum_decl_private::findMember(const char* name) const {
    auto it = member_map.find(name);
    if (it != member_map.end()) {
        return it->second;
    }
    return nullptr;
}

const QoreEnumMember* qore_enum_decl_private::findMemberByValue(const QoreValue& val) const {
    // Handle TAG_ENUM input: compare member pointers first
    if (val.isEnum()) {
        const QoreEnumMember* input_member = val.getEnumMember();
        // If from the same enum, find by pointer
        if (input_member->getEnumDecl() == ed) {
            return input_member;
        }
        // Different enum: compare by base value
        return findMemberByValue(input_member->getValue());
    }
    // the members of an enum of the parse are initialized when a value is searched while the members of an enum are
    // initialized (ex: by a cast to the enum in a member value, or in a function that it calls; qore#9207): one by
    // one, up to the first with the value
    const bool init = !sys && !parse_init_done;
    for (size_t i = 0, e = members.size(); i < e; ++i) {
        if (init && !const_cast<qore_enum_decl_private*>(this)->parseInitForValueLookup(i)) {
            // a member declared after the one being initialized, or that member itself, could have the value
            parse_error(*getMemberParseLocation(i), "enum '%s' is searched for the member with a value while the "
                "value of its member '%s::%s' is initialized, and no member declared before it has the value; the "
                "members of an enum are initialized in their order of declaration", name.c_str(), name.c_str(),
                members[i]->getName());
            return nullptr;
        }
        // the first member with the value is returned
        if (members[i]->getValue().isEqualHard(val)) {
            return members[i];
        }
    }
    return nullptr;
}

bool qore_enum_decl_private::isValidValue(const QoreValue& val) const {
    // Handle TAG_ENUM input
    if (val.isEnum()) {
        const QoreEnumMember* member = val.getEnumMember();
        if (member->getEnumDecl() == ed) {
            return true;
        }
        // Different enum: check the base value
        return findMemberByValue(member->getValue()) != nullptr;
    }
    return findMemberByValue(val) != nullptr;
}

// QoreEnumDecl public API implementation
QoreEnumDecl::QoreEnumDecl(const char* name, const char* path, const QoreTypeInfo* baseType)
        : priv(new qore_enum_decl_private(&loc_builtin, name, path, baseType, this)) {
}

QoreEnumDecl::QoreEnumDecl(const QoreEnumDecl& old)
        : priv(new qore_enum_decl_private(*old.priv, this)) {
}

QoreEnumDecl::QoreEnumDecl(qore_enum_decl_private* p) : priv(p) {
}

QoreEnumDecl::~QoreEnumDecl() {
    delete priv;
}

const QoreTypeInfo* QoreEnumDecl::getTypeInfo(bool or_nothing) const {
    return priv->getTypeInfo(or_nothing);
}

const QoreTypeInfo* QoreEnumDecl::getBaseTypeInfo() const {
    return priv->getBaseTypeInfo();
}

void QoreEnumDecl::addMember(const char* name, QoreValue val) {
    priv->addMember(name, val);
}

const char* QoreEnumDecl::getName() const {
    return priv->getName();
}

bool QoreEnumDecl::isSystem() const {
    return priv->isSystem();
}

bool QoreEnumDecl::isPublic() const {
    return priv->isPublic();
}

const QoreEnumMember* QoreEnumDecl::findMember(const char* name) const {
    return priv->findMember(name);
}

const QoreEnumMember* QoreEnumDecl::findMemberByValue(const QoreValue& val) const {
    return priv->findMemberByValue(val);
}

size_t QoreEnumDecl::getMemberCount() const {
    return priv->getMemberCount();
}

const QoreExternalProgramLocation* QoreEnumDecl::getSourceLocation() const {
    return reinterpret_cast<const QoreExternalProgramLocation*>(priv->getParseLocation());
}

QoreProgram* QoreEnumDecl::getProgram() const {
    // read under the lock that is taken before the namespace is destroyed (qore#8591)
    QoreProgram* pgm = nullptr;
    priv->withNamespaceLocked([&pgm](const qore_ns_private& n) {
        pgm = n.getProgram();
    });
    return pgm;
}

void qore_enum_decl_private::setLocationPath(const std::string& ns_path) {
    assert(ns_path.rfind("::", 0) == 0);
    std::string decl_path = ns_path;
    if (decl_path.size() > 2) {
        decl_path += "::";
    }
    decl_path += name;
    bool updated = false;
    if (!location_path.load(std::memory_order_acquire) && decl_path != path) {
        std::unique_ptr<std::string> np(new std::string(decl_path));
        const std::string* expected = nullptr;
        if (location_path.compare_exchange_strong(expected, np.get(),
                std::memory_order_release, std::memory_order_acquire)) {
            np.release();
            updated = true;
        }
    }
    if (typeInfo) {
        typeInfo->setLocationPath(decl_path, false);
    }
    if (orNothingTypeInfo) {
        orNothingTypeInfo->setLocationPath(decl_path, true);
    }
    if (updated) {
        qore_decl_location_generation.fetch_add(1, std::memory_order_release);
    }
}

void qore_enum_decl_private::recordNamespaceInfoIntern(const qore_ns_private* n) {
    assert(n);
    n->getPath(decl_ns_path);
    decl_ns_visible = n->isExportedPath();
    has_decl_ns_info = true;
}

void qore_enum_decl_private::updateNamespaceVisibilityOnDeleteIntern(const qore_ns_private* n) noexcept {
    assert(n);
    decl_ns_visible = n->isExportedPath();
    has_decl_ns_info = true;
}

bool qore_enum_decl_private::getNamespaceInfo(std::string& out_path, bool& visible) const {
    std::lock_guard<std::mutex> al(nsLock());
    if (const qore_ns_private* n = ns.load(std::memory_order_relaxed)) {
        n->getPath(out_path);
        visible = n->isExportedPath();
        return true;
    }
    if (!has_decl_ns_info) {
        return false;
    }
    out_path = decl_ns_path;
    visible = decl_ns_visible;
    return true;
}

std::string QoreEnumDecl::getNamespacePath(bool anchored) const {
    std::string path;
    if (priv->hasNamespace()) {
#ifdef DEBUG
        qore_decl_path_test_hook(priv->getName(), 10);
#endif
        // the path is read under the lock that is taken before the namespace is destroyed: no Program is entered, and
        // the thread can be one that Qore does not know (qore#8591)
        bool found = false;
        priv->withNamespaceLocked([&path, &found, anchored](const qore_ns_private& n) {
            n.getPath(path, anchored);
            found = true;
        });
        if (found) {
            path += "::";
            path += priv->getName();
            return path;
        }
    }
    // after the namespace is cleared, keep the stored namespace path (qore#8784)
    if (priv->getStoredNamespacePath(path)) {
        if (!path.empty()) {
            path += "::";
        }
        if (anchored) {
            path.insert(0, "::");
        }
        path += priv->getName();
        return path;
    }
    // an enum without a namespace has the path that it was declared with
    path = priv->getPath();
    if (path.compare(0, 2, "::") == 0) {
        path.erase(0, 2);
    }
    return anchored ? std::string("::") + path : path;
}

bool QoreEnumDecl::equal(const QoreEnumDecl* other) const {
    if (!other) {
        return false;
    }
    return priv->equal(*other->priv);
}

const char* QoreEnumDecl::getModuleName() const {
    return priv->getModuleName();
}

const QoreNamespace* QoreEnumDecl::getNamespace() const {
    // the wrapper is read under the lock that is taken before the namespace is destroyed (qore#8591)
    const QoreNamespace* rv = nullptr;
    priv->withNamespaceLocked([&rv](const qore_ns_private& n) {
        rv = n.ns;
    });
    return rv;
}

std::mutex& qore_enum_decl_private::nsLock() const {
    return qore_class_data_lock(this);
}

qore_ns_private* qore_enum_decl_private::enterNamespace(QoreNamespaceEntry& h) const {
    return h.enterDeclNamespace(nsLock(), ns, name.c_str());
}

bool QoreEnumDecl::isValidValue(const QoreValue& val) const {
    return priv->isValidValue(val);
}

// QoreEnumMemberIterator implementation
QoreEnumMemberIterator::QoreEnumMemberIterator(const QoreEnumDecl& ed)
        : priv(new qore_enum_member_iterator_private(ed)) {
}

QoreEnumMemberIterator::~QoreEnumMemberIterator() {
    delete priv;
}

bool QoreEnumMemberIterator::next() {
    return priv->next();
}

const QoreEnumMember* QoreEnumMemberIterator::getMember() const {
    return priv->getMember();
}

const char* QoreEnumMemberIterator::getName() const {
    return priv->getName();
}

QoreValue QoreEnumMemberIterator::getValue() const {
    return priv->getValue();
}

// QoreEnumDeclHolder implementation
QoreEnumDeclHolder::~QoreEnumDeclHolder() {
    if (e) {
        qore_enum_decl_private::get(*e)->deref();
    }
}
