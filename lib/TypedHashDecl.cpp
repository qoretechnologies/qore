/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TypedHashDecl.cpp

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
#include <optional>
#include "qore/intern/QoreStatementTemps.h"

#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/Function.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QorePseudoMethods.h"

#include <algorithm>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

static thread_local const typed_hash_decl_private* parse_hashdecl_type_param_context = nullptr;

#ifdef DEBUG
//! the test hook of a new instance of a generic hashdecl (qore#8866)
static std::atomic<qore_dbg_hashdecl_instance_hook_t> qore_dbg_hashdecl_instance_hook{nullptr};

void qore_dbg_set_hashdecl_instance_hook(qore_dbg_hashdecl_instance_hook_t hook) {
    qore_dbg_hashdecl_instance_hook.store(hook, std::memory_order_release);
}
#endif

HashDeclTypeParamContextHelper::HashDeclTypeParamContextHelper(const typed_hash_decl_private* n_context)
        : old_context(parse_hashdecl_type_param_context) {
    parse_hashdecl_type_param_context = n_context;
}

HashDeclTypeParamContextHelper::~HashDeclTypeParamContextHelper() {
    parse_hashdecl_type_param_context = old_context;
}

static thread_local const DeclarationTypeParamScopeHelper* parse_declaration_scope = nullptr;

DeclarationTypeParamScopeHelper::DeclarationTypeParamScopeHelper(const QoreClass* shared_owner, const char* kind,
        const char* name) : previous(parse_declaration_scope), shared_owner(shared_owner), kind(kind), name(name),
        signature_context(nullptr), hashdecl_context(nullptr) {
    parse_declaration_scope = this;
}

DeclarationTypeParamScopeHelper::~DeclarationTypeParamScopeHelper() {
    parse_declaration_scope = previous;
}

const DeclarationTypeParamScopeHelper* DeclarationTypeParamScopeHelper::getSharedDeclaration(const QoreClass* cls) {
    return cls && parse_declaration_scope && parse_declaration_scope->shared_owner == cls
        ? parse_declaration_scope : nullptr;
}

const typed_hash_decl_private* parse_get_hashdecl_type_param_context() {
    return parse_hashdecl_type_param_context;
}

const TypedHashDecl* TypedHashDecl::getParameterizedHashDecl(const type_vec_t& type_args) const {
    return typed_hash_decl_private::get(*this)->getParameterizedHashDecl(type_args);
}

const QoreTypeInfo* TypedHashDecl::getTypeInfo(const type_vec_t& type_args, bool or_nothing) const {
    return typed_hash_decl_private::get(*this)->getParameterizedTypeInfo(type_args, or_nothing);
}

void TypedHashDecl::addTypeParameter(const char* param) {
    typed_hash_decl_private::get(*this)->addTypeParameter(param);
}

void TypedHashDecl::addTypeParameter(const char* param, const char* default_type) {
    typed_hash_decl_private::get(*this)->addTypeParameter(param, default_type);
}

void TypedHashDecl::addTypeParameter(const char* param, const char* default_type, const char* bound_type) {
    typed_hash_decl_private::get(*this)->addTypeParameter(param, default_type, bound_type);
}

const char* TypedHashDecl::getTypeParameterDefaultType(size_t index) const {
    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*this);
    return index < hp->getTypeParamCount() ? hp->getTypeParamDefaultType(index) : nullptr;
}

const char* TypedHashDecl::getTypeParameterBoundType(size_t index) const {
    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*this);
    return index < hp->getTypeParamCount() ? hp->getTypeParamBoundType(index) : nullptr;
}

bool TypedHashDecl::hasTypeParameters() const {
    return typed_hash_decl_private::get(*this)->hasTypeParams();
}

size_t TypedHashDecl::getTypeParameterCount() const {
    return typed_hash_decl_private::get(*this)->getTypeParamCount();
}

const char* TypedHashDecl::getTypeParameterName(size_t index) const {
    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*this);
    return index < hp->getTypeParamCount() ? hp->getTypeParamName(index) : nullptr;
}

size_t TypedHashDecl::getTypeParameterRequiredCount() const {
    return typed_hash_decl_private::get(*this)->getTypeParamRequiredCount();
}

const QoreTypeInfo* TypedHashDecl::getTypeParameterType(size_t index, const char* name, bool or_nothing) const {
    return qore_get_hashdecl_type_parameter_type(this, index, name, or_nothing);
}

bool HashDeclMemberInfo::equal(const HashDeclMemberInfo& other) const {
    return QoreTypeInfo::equal(typeInfo, other.typeInfo);
}

namespace {
//! The comparison of two hashdecls that is made in this thread, with the pairs of hashdecls that their members name
/** The types of the members can name other hashdecls, also the hashdecl itself or one that leads back to it, so the
    pairs that are met while the members of a pair are compared are not compared there: they are taken to be equal and
    added to a list, which the outermost comparison works off.  Each pair is compared once, so the comparison ends for
    hashdecls that refer to themselves, and neither its stack nor its time grows with the paths between them.

    This is right as a pair can only be met where a difference decides the result: the comparison of two types
    (QoreTypeInfo::equal() and all that it calls) compares their parts in order and gives false for the first part that
    differs.  The result is therefore true exactly if no pair of the list differs.  A result of true given for a pair
    met inside is provisional; only that of the outermost comparison is final.
*/
class HashDeclComparison {
public:
    typedef std::pair<const typed_hash_decl_private*, const typed_hash_decl_private*> pair_t;

    HashDeclComparison(const typed_hash_decl_private& a, const typed_hash_decl_private& b) : first(key(a, b)) {
        assert(!current);
        current = this;
    }

    ~HashDeclComparison() {
        assert(current == this);
        current = nullptr;
    }

    HashDeclComparison(const HashDeclComparison&) = delete;
    HashDeclComparison& operator=(const HashDeclComparison&) = delete;

    //! returns the comparison made in this thread, if any
    static HashDeclComparison* get() {
        return current;
    }

    //! returns true if the pair is in the comparison already
    bool has(const typed_hash_decl_private& a, const typed_hash_decl_private& b) const {
        pair_t k = key(a, b);
        return k == first || seen.count(k);
    }

    //! adds a pair to be compared; returns false if there is no memory for it: the hashdecls are not equal then
    bool add(const typed_hash_decl_private& a, const typed_hash_decl_private& b) noexcept {
        try {
            todo.emplace_back(&a, &b);
            seen.insert(key(a, b));
            return true;
        } catch (const std::bad_alloc&) {
            return false;
        }
    }

    //! takes the next pair to be compared; returns false if there is none
    bool next(pair_t& p) {
        if (todo.empty()) {
            return false;
        }
        p = todo.back();
        todo.pop_back();
        return true;
    }

private:
    static thread_local constinit HashDeclComparison* current;

    //! the pair that the comparison was made for
    const pair_t first;
    //! the other pairs met
    std::set<pair_t> seen;
    //! those not compared yet
    std::vector<pair_t> todo;

    //! the order of the hashdecls of a pair makes no difference
    static pair_t key(const typed_hash_decl_private& a, const typed_hash_decl_private& b) {
        return std::less<const typed_hash_decl_private*>()(&b, &a) ? pair_t(&b, &a) : pair_t(&a, &b);
    }
};

thread_local constinit HashDeclComparison* HashDeclComparison::current = nullptr;
}

bool typed_hash_decl_private::equalHead(const typed_hash_decl_private& other) const {
    // a runtime hashdecl is a declaration of its own (qore#2152): the same label and the same members do not make
    // another one the same type, nor the same as a hashdecl that was declared in source
    if (runtime_decl || other.runtime_decl) {
        return false;
    }
    if (name != other.name || strcmp(getPath(), other.getPath()) || members.size() != other.members.size()
            || !parentHashDecl != !other.parentHashDecl) {
        return false;
    }
    // members whose types are not known yet do not tell declarations for different type arguments apart
    if (unfinished || other.unfinished) [[unlikely]] {
        return type_args.size() == other.type_args.size()
            && std::equal(type_args.begin(), type_args.end(), other.type_args.begin(),
                [](const QoreTypeInfo* a, const QoreTypeInfo* b) { return QoreTypeInfo::equal(a, b); });
    }
    return true;
}

bool typed_hash_decl_private::equalMembers(const typed_hash_decl_private& other) const {
    assert(HashDeclComparison::get());
    assert(members.size() == other.members.size());
    assert(!parentHashDecl == !other.parentHashDecl);
    // the inherited members are members, too: the parents are another pair of the comparison, as the hashdecls that
    // the members name are, so a chain of parents is not followed here
    if (parentHashDecl && !get(*parentHashDecl)->equal(*get(*other.parentHashDecl))) {
        return false;
    }
    for (HashDeclMemberMap::const_iterator ti = members.member_list.begin(),
        oi = other.members.member_list.begin(),
        te = members.member_list.end(); ti != te; ++ti, ++oi) {
        // if the member's name is different, return false
        if (strcmp(oi->first, ti->first)) {
            return false;
        }
        // if the member's type is different, return false
        if (!ti->second->equal(*oi->second)) {
            return false;
        }
    }
    return true;
}

bool typed_hash_decl_private::equalDeclaration(const typed_hash_decl_private& other) const {
    assert(orig != other.orig);
    if (HashDeclComparison* c = HashDeclComparison::get()) {
        // met in the types of the members of another pair: compared by the outermost call (see HashDeclComparison)
        return c->has(*this, other) || (equalHead(other) && c->add(*this, other));
    }

    if (!equalHead(other)) {
        return false;
    }
    HashDeclComparison c(*this, other);
    HashDeclComparison::pair_t p(this, &other);
    do {
        if (!p.first->equalMembers(*p.second)) {
            return false;
        }
    } while (c.next(p));
    return true;
}

int HashDeclMemberInfo::parseInit(const char* name, bool priv) {
    // AOT-deserialized members are marked parse-initialized by the deserializer; their
    // default-value expression trees are already in post-parse-init form and must not be
    // parse-initialized again (see HashDeclMemberInfo::setParseInitDone())
    if (init) {
        return 0;
    }
    init = true;
    // the type and the default value are final only when this returns
    struct InitializingHelper {
        bool& flag;

        InitializingHelper(bool& flag) : flag(flag) {
            flag = true;
        }

        ~InitializingHelper() {
            flag = false;
        }
    } initializing_helper(initializing);

    int err = 0;
    if (!typeInfo) {
        typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
        parseTypeInfo = nullptr;
    }
#ifdef DEBUG
    else assert(!parseTypeInfo);
#endif
    refreshInitializationFilter();

    // Warn under QP_WARN_LANGUAGE_TRAPS when a hashdecl declares a code member with the same name as a built-in hash
    // pseudo-method, since h.<name>() calls the built-in method rather than the member (qore#9710)
    if (typeInfo && QoreTypeInfo::hasType(typeInfo) && pseudo_classes_hash_has_method(name)) {
        const QoreTypeInfo* val_type = qore_get_value_type(typeInfo);
        bool is_code_member = (val_type == codeTypeInfo || QoreTypeInfo::getComplexCodeType(val_type) != nullptr);
        if (is_code_member) {
            QoreProgram* pgm = getProgram();
            if (pgm && pgm->checkWarning(QP_WARN_LANGUAGE_TRAPS)) {
                QoreStringMaker suggestion("h{\"%s\"}()", name);
                QoreDiagnosticMetadata metadata("HASHDECL-CODE-MEMBER-SHADOWS-HASH-METHOD",
                    "a hashdecl code member with the name of a built-in hash method is shadowed by the built-in "
                    "method in h.<name>() calls; use h{\"<name>\"}() to invoke the member");
                metadata.addFact("member", name);
                metadata.addFact("type", QoreTypeInfo::getName(typeInfo));
                metadata.addSuggestion(suggestion.c_str());
                metadata.addFix("rename the member or invoke it via h{\"<name>\"}()", "review-required");
                QoreStringNode* desc = new QoreStringNodeMaker("hashdecl member '%s' has code type '%s' and the same "
                    "name as a built-in hash method; calling h.%s() calls the built-in hash method, not this member "
                    "(use h{\"%s\"}() to call the member)", name, QoreTypeInfo::getName(typeInfo), name, name);
                qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc,
                    metadata);
            }
        }
    }

    if (!exp) {
        return err;
    }

    // the initializer is code of the hashdecl, whatever code makes the hashdecl parse it (qore#6268)
    std::optional<ParseWarnHelper> pwh;
    if (has_decl_po) {
        pwh.emplace(decl_pwo);
    }
    DeclarationParseScopeHelper declaration_scope;
    QoreParseContext parse_context;
    {
        // the expression can be parsed on demand while an initialization expression is parsed; it runs when the hash
        // is created (qore#526)
        QoreParseInitializerTargetBarrier init_barrier;
        // the hashdecl names the declarations of the types of the initializer (issue #6419)
        QoreDerivedTypeCapture capture;
        if (parse_init_value(exp, parse_context) && !err) {
            err = -1;
        }
        capture.getBaseOwners(init_base_owners);
    }
    const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
    if (parse_context.lvids) {
        parse_error(*loc, "illegal local variable declaration in initialization expression for hashdecl member '%s'",
            name);
        while (parse_context.lvids--) {
            pop_local_var();
        }
        if (!err) {
            err = -1;
        }
    }
    // throw a type exception only if parse exceptions are enabled
    if (!QoreTypeInfo::parseAccepts(typeInfo, argTypeInfo)) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNode("initialization expression for ");
            desc->sprintf("hashdecl member '%s' returns ", name);
            QoreTypeInfo::describeTypeComparison(*desc, argTypeInfo, ", but the member was declared as ", typeInfo);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        if (!err) {
            err = -1;
        }
    }
    return err;
}

HashDeclMemberInfo* HashDeclMemberInfo::instantiate(const QoreTypeInfo* receiver_type_info) const {
    std::unique_ptr<HashDeclMemberInfo> rv(new HashDeclMemberInfo(*this));
    rv->typeInfo = qore_substitute_type_params_if_needed(typeInfo, receiver_type_info);
    rv->refreshInitializationFilter();
    // the default value is evaluated with the type of the instantiation as the receiver, which substitutes the type
    // parameters of the hashdecl in its types (qore#6240)
    if (exp) {
        rv->default_receiver_type_info = receiver_type_info;
    }
    return rv.release();
}

HashDeclMemberInfo::HashDeclMemberInfo(const HashDeclMemberInfo& base, const QoreTypeInfo* receiver_type_info)
        : QoreMemberInfoBase(base, false), init(true), unfinished(true), unfinished_default(static_cast<bool>(base.exp)) {
    typeInfo = qore_substitute_type_params_if_needed(typeInfo, receiver_type_info);
    refreshInitializationFilter();
}

HashDeclMemberInfo* HashDeclMemberInfo::instantiateUnfinished(const QoreTypeInfo* receiver_type_info) const {
    assert(isInitPending());
    return new HashDeclMemberInfo(*this, receiver_type_info);
}

void HashDeclMemberInfo::finish(const HashDeclMemberInfo& base, const QoreTypeInfo* receiver_type_info,
        bool take_default) {
    assert(unfinished);
    assert(!base.isInitPending() && !base.unfinished);
    assert(!exp && !parseTypeInfo);
    std::vector<QoreTypeOwner*> owners;
    if (take_default) {
        owners = base.init_base_owners;
    }
    typeInfo = qore_substitute_type_params_if_needed(base.typeInfo, receiver_type_info);
    refreshInitializationFilter();
    // nothing is thrown from here on
    if (take_default && base.exp) {
        init_base_owners.swap(owners);
        init_needs_object = base.init_needs_object;
        // as in instantiate()
        default_receiver_type_info = receiver_type_info;
        exp = base.exp.refSelf();
    }
    unfinished = false;
    unfinished_default = false;
}

bool HashDeclMemberInfo::isParsePending() const {
    if (unfinished) {
        return true;
    }
    // the members of builtin hashdecls are never initialized, and have resolved types and values
    return !init && (parseTypeInfo
        || (exp.hasNode() && dynamic_cast<const ParseNode*>(exp.getInternalNode())));
}

namespace {
//! Sets the receiver for the evaluation of the default value of a hashdecl member
/** The default value of a member of an instantiation of a generic hashdecl is evaluated with the type of the
    instantiation as the receiver, so that the type parameters of the hashdecl in its types are its type arguments
    (qore#6240); for any other member, nothing is changed
*/
class HashDeclDefaultReceiverHelper {
public:
    HashDeclDefaultReceiverHelper(const HashDeclMemberInfo& mi)
            : options(mi.has_decl_po ? &mi.decl_pwo.parse_options : nullptr), set(mi.getDefaultReceiverTypeInfo()) {
        if (set) {
            old = runtime_set_receiver_type_info(mi.getDefaultReceiverTypeInfo());
            // generic code: the frame holds types read through derived types (issue #6419)
            qore_type_unsafe_frame_add(1);
        }
    }

    ~HashDeclDefaultReceiverHelper() {
        if (set) {
            runtime_set_receiver_type_info(old);
            qore_type_unsafe_frame_add(-1);
        }
    }

private:
    DefaultExpressionOptions options;
    const QoreTypeInfo* old = nullptr;
    bool set;
};
}

int typed_hash_decl_private::resolveParseParent() {
    if (!parse_parent) {
        return 0;
    }

    int err = 0;
    {
        HashDeclTypeParamContextHelper hashdecl_type_param_context(this);
        // issue #6710: the parent is resolved in the namespace of the hashdecl, as its members are (see parseInit()),
        // and not in the namespace that is current when the hashdecl is initialized, so that an unqualified name does
        // not find a hashdecl of the same name in another namespace first; a hashdecl cannot inherit itself, so a
        // parent with its own name names another hashdecl of the name, which is resolved without the hashdecl's
        // namespace, as it was before (ex: "namespace N { hashdecl H inherits H {...} }" inherits a hashdecl H of the
        // root namespace)
        qore_ns_private* root_ns = qore_ns_private::get(*getRootNS());
        const bool own_name = parse_parent->cscope->size() == 1 && name == parse_parent->cscope->ostr;
        // the parser holds the parse lock of the Program that owns the namespace
        qore_ns_private* ns = ns_cell->ns.load(std::memory_order_acquire);
        QoreParseClassHelper qpch(nullptr, ns && !own_name ? ns : root_ns);
        qore_root_ns_private* rns = qore_root_ns_private::get(*getRootNS());
        const bool known_parent_name = parse_parent->getRefusedText()
            || rns->parseTryFindHashDecl(*parse_parent->cscope)
            || qore_root_ns_private::parseFindScopedClass(loc, *parse_parent->cscope, false)
            || qore_root_ns_private::parseFindTypedef(*parse_parent->cscope)
            || rns->parseTryFindEnum(*parse_parent->cscope);
        const QoreTypeInfo* parent_type = nullptr;
        if (known_parent_name) {
            parent_type = QoreParseTypeInfo::resolveAny(parse_parent, loc, err);
        } else {
            rns->parseFindHashDecl(loc, *parse_parent->cscope);
            err = -1;
        }
        if (!err) {
            const TypedHashDecl* parent = QoreTypeInfo::getUniqueReturnHashDecl(parent_type);
            if (parent) {
                setParentHashDecl(parent);
            } else {
                parseException(*loc, "PARSE-TYPE-ERROR", "hashdecl '%s' inherits from '%s', which does not "
                    "resolve to a hashdecl", name.c_str(), QoreParseTypeInfo::getName(parse_parent));
                err = -1;
            }
        }
    }

    delete parse_parent;
    parse_parent = nullptr;
    return err;
}

bool typed_hash_decl_private::hasUnresolvedMembers(const TypedHashDecl* hd) {
    for (; hd; hd = get(*hd)->parentHashDecl) {
        const typed_hash_decl_private* p = get(*hd);
        if (p->parse_parent || p->unfinished
                || std::any_of(p->members.member_list.begin(), p->members.member_list.end(),
                    [](const auto& i) { return i.second && i.second->isParsePending(); })) {
            return true;
        }
    }
    return false;
}

int typed_hash_decl_private::parseCheckShadowedMembers() const {
    int err = 0;
    if (parentHashDecl) {
        for (auto& i : members.member_list) {
            if (get(*parentHashDecl)->findMember(i.first)) {
                parse_error(*loc, "hashdecl member '%s' in '%s' shadows member in parent hashdecl '%s'",
                    i.first, name.c_str(), parentHashDecl->getName());
                err = -1;
            }
        }
    }
    return err;
}

//! the number of hashdecls that this thread initializes now, each for the one before
static thread_local constinit unsigned hashdecl_inits = 0;

bool typed_hash_decl_private::initInProgress() {
    return hashdecl_inits;
}

//! Marks a hashdecl as being initialized for the scope of the object; see typed_hash_decl_private::InitPhase
class HashDeclInitHelper {
public:
    HashDeclInitHelper(typed_hash_decl_private& hd) : hd(hd) {
        assert(hd.init_phase == typed_hash_decl_private::InitPhase::None);
        hd.init_phase = typed_hash_decl_private::InitPhase::Parent;
        ++hashdecl_inits;
    }

    //! Also if an exception passes: a declaration that is not complete then accepts no value
    ~HashDeclInitHelper() {
        hd.init_phase = typed_hash_decl_private::InitPhase::None;
        std::vector<typed_hash_decl_private*> forms, children;
        forms.swap(hd.unfinished_forms);
        children.swap(hd.unfinished_children);
        for (typed_hash_decl_private* p : forms) {
            if (p->unfinished) {
                p->refuseParameterizedHashDecl();
                // it gets no parent any more: a hashdecl that inherits a child of it and is initialized later, as the
                // parse goes on after an error, must not wait for one (see noteUnfinishedParent())
                p->unfinished_parent = false;
            }
            p->deref();
        }
        for (typed_hash_decl_private* p : children) {
            p->deref();
        }
        --hashdecl_inits;
    }

    HashDeclInitHelper(const HashDeclInitHelper&) = delete;
    HashDeclInitHelper& operator=(const HashDeclInitHelper&) = delete;

    void setPhase(typed_hash_decl_private::InitPhase phase) {
        hd.init_phase = phase;
    }

private:
    typed_hash_decl_private& hd;
};

int typed_hash_decl_private::parseInitLoaded() {
    if (!parse_init_done) {
        return parseInit();
    }
    if (!parse_init_failed && parseCheckShadowedMembers()) {
        parse_init_failed = true;
    }
    return parse_init_failed ? -1 : 0;
}

int typed_hash_decl_private::parseInit() {
    if (parse_init_done || sys) {
        return 0;
    }
#ifdef DEBUG
    // the loader of an AOT binary initializes its hashdecls, which the importers of the module share
    assert(!aot_load_init || QoreAOTLoadSignatureResolveHelper::active());
#endif
    parse_init_done = true;
    HashDeclInitHelper init_helper(*this);

    // the hashdecl names only its own type parameters (set below), also when it is first used in generic code: a
    // non-generic hashdecl's member declared as *T named the type parameter T of a generic function that used it
    // first (qore#7136)
    DeclarationTypeParamScopeHelper type_param_scope;

    int err = 0;

    // Resolve parent hashdecl if specified
    if (parse_parent) {
        if (resolveParseParent()) {
            err = -1;
        }
        // the parent is initialized first, which recurses to the most distant parent that is not yet initialized: a
        // long chain of inheritance stops while enough stack remains, and the hashdecl is initialized without its
        // parent, as for a parent that cannot be resolved (issue #6047)
        if (parentHashDecl && parse_check_stack(loc)) {
            releaseParentHashDecl();
            err = -1;
        }
        if (parentHashDecl) {
            const_cast<typed_hash_decl_private*>(get(*parentHashDecl))->parseInit();
        }
    }

    // Check for circular inheritance, also if the loader of an AOT binary set the parent: a parent declared in the
    // source that is compiled can inherit the hashdecl; the lookups in the parents below end only without a cycle
    if (parentHashDecl) {
        const typed_hash_decl_private* current = get(*parentHashDecl);
        while (current) {
            if (current == this || current->orig == orig) {
                parse_error(*loc, "circular hashdecl inheritance detected in hashdecl '%s'", name.c_str());
                releaseParentHashDecl();
                err = -1;
                break;
            }
            current = current->parentHashDecl ? get(*current->parentHashDecl) : nullptr;
        }
    }

    if (parseCheckShadowedMembers()) {
        err = -1;
    } else {
        noteUnfinishedParent();
    }
    init_helper.setPhase(InitPhase::Members);

    {
        HashDeclTypeParamContextHelper hashdecl_type_param_context(this);
        // the members are parsed in the namespace of the hashdecl and in no class context, as the members of a
        // namespace are, also when the hashdecl is first used in a class's code (a closure in a member initializer
        // keeps the class that it is parsed in; issue #5961)
        // the parser holds the parse lock of the Program that owns the namespace
        qore_ns_private* ns = ns_cell->ns.load(std::memory_order_acquire);
        QoreParseClassHelper qpch(nullptr, ns ? ns : qore_ns_private::get(*getRootNS()));

        // Initialize own members
        for (auto& i : members.member_list) {
            if (i.second) {
                if (i.second->parseInit(i.first, true) && !err) {
                    err = -1;
                }
            }
        }
    }
    // the declarations for type arguments made from now on are complete, and those made above are completed
    init_helper.setPhase(InitPhase::None);
    if (finishParameterizedHashDecls(!err)) {
        err = -1;
    }
    // kept for the loader of an AOT binary, which asks for it also when the hashdecl was initialized earlier in the
    // load (by a parameterized form made from it; see parseInitLoaded())
    parse_init_failed = err != 0;
    return err;
}

static const TypedHashDecl* instantiate_parent_hashdecl(const TypedHashDecl* parent,
        const QoreTypeInfo* receiver_type_info) {
    if (!parent || !receiver_type_info) {
        return parent;
    }

    const QoreTypeInfo* parent_type = parent->getTypeInfo();
    const QoreTypeInfo* instantiated_type = qore_substitute_type_params_if_needed(parent_type, receiver_type_info);
    const TypedHashDecl* instantiated_parent = QoreTypeInfo::getUniqueReturnHashDecl(instantiated_type);
    return instantiated_parent ? instantiated_parent : parent;
}

static std::string make_parameterized_hashdecl_name(const std::string& base,
        const std::vector<const QoreTypeInfo*>& args, bool path) {
    QoreString rv(base);
    rv += "<";
    for (size_t i = 0, e = args.size(); i < e && rv.size() <= QORE_MAX_TYPE_NAME_LEN; ++i) {
        if (i) {
            rv += ", ";
        }
        rv += path ? QoreTypeInfo::getPath(args[i]) : QoreTypeInfo::getName(args[i]);
    }
    rv += ">";
    qore_limit_type_name(rv);
    return rv.c_str();
}

bool typed_hash_decl_private::setProgramLocal(type_vec_t& marked_types, std::vector<QoreTypeOwner*>& marked_owners) {
    if (!sys || copied || program_local.load(std::memory_order_relaxed)) {
        return false;
    }
    // the instances of a generic hashdecl have no other owner: they are freed with it, so they are mortal as it is,
    // also those made before it was marked (a module can name an instance in a signature before the namespace is
    // added); getParameterizedHashDecl() reads the flag of the base for a new instance under the same lock
    std::lock_guard<std::mutex> lock(cacheLock());
    marked_types.reserve(marked_types.size() + 2 * (parameterized_hashdecl_cache.size() + 1));
    marked_owners.reserve(marked_owners.size() + parameterized_hashdecl_cache.size() + 1);
    program_local.store(true, std::memory_order_release);
    marked_types.push_back(getTypeInfo(false));
    marked_types.push_back(getTypeInfo(true));
    marked_owners.push_back(&type_owner);
    for (auto& i : parameterized_hashdecl_cache) {
        typed_hash_decl_private* ipriv = get(*i.second);
        ipriv->program_local.store(true, std::memory_order_release);
        marked_types.push_back(ipriv->getTypeInfo(false));
        marked_types.push_back(ipriv->getTypeInfo(true));
        marked_owners.push_back(&ipriv->type_owner);
    }
    return true;
}

namespace {
//! Thrown when the stack is used while declarations of generic hashdecls that name each other are made
struct HashDeclStackException {
};

//! true while a declaration of a generic hashdecl is made in this thread
thread_local constinit bool making_hashdecl = false;

//! Sets making_hashdecl for the scope of the object
class MakingHashDeclHelper {
public:
    MakingHashDeclHelper(bool making) : old(making_hashdecl) {
        making_hashdecl = making;
    }

    ~MakingHashDeclHelper() {
        making_hashdecl = old;
    }

private:
    bool old;
};
}

const TypedHashDecl* qore_get_new_hash_hashdecl(const QoreTypeInfo* ti, ExceptionSink* xsink) {
    if (QoreTypeInfo::isRefused(ti)) [[unlikely]] {
        qore_raise_type_limit_error(xsink, "make", "hash", ti);
        return nullptr;
    }
    return QoreTypeInfo::getUniqueReturnHashDecl(ti);
}

void qore_raise_hashdecl_stack_error(ExceptionSink* xsink, const TypedHashDecl* hd) {
    // a type argument can be refused as well
    const QoreTypeInfo* ti = qore_substitute_type_params_if_needed(hd->getTypeInfo());
    qore_raise_type_limit_error(xsink, "use hashdecl", hd->getName(),
        QoreTypeInfo::isRefused(ti) ? ti : qore_get_type_beyond_stack());
}

const TypedHashDecl* typed_hash_decl_private::getParameterizedHashDecl(
        const std::vector<const QoreTypeInfo*>& args) const {
    const typed_hash_decl_private* base = parameterized_base ? get(*parameterized_base) : this;
    if (base != this) {
        return base->getParameterizedHashDecl(args);
    }

    if (args.size() != type_params.size()) {
        return nullptr;
    }

    // the type arguments are live, so their identities can be read; they are compared with the cached keys as they
    // are, without making a key; see parameterized_hashdecl_key_t and parameterized_hashdecl_key_less_t
    {
        std::lock_guard<std::mutex> lock(cacheLock());
        auto i = parameterized_hashdecl_cache.lower_bound(args);
        if (i != parameterized_hashdecl_cache.end()
                && !(parameterized_hashdecl_cache.key_comp()(args, i->first))) {
            return i->second;
        }
    }

    // a declaration that the members of another one name: the stack is checked, and all of them are released if it is
    // used, up to the outermost one
    if (making_hashdecl) {
        if (qore_type_stack_used()) {
            throw HashDeclStackException();
        }
        return makeParameterizedHashDecl(args);
    }
    try {
        return makeParameterizedHashDecl(args);
    } catch (const HashDeclStackException&) {
        return nullptr;
    }
}

void typed_hash_decl_private::instantiateMembers(const typed_hash_decl_private& base) {
    const QoreTypeInfo* receiver_type_info = thd->getTypeInfo();
    // what is not resolved yet is taken over when the initialization of the generic hashdecl ends; the parent is
    // usable only after the check for a cycle
    const bool initializing = base.init_phase != InitPhase::None;
    if (base.init_phase == InitPhase::Parent) {
        unfinished = unfinished_parent = true;
    } else {
        setParentHashDecl(instantiate_parent_hashdecl(base.parentHashDecl, receiver_type_info));
    }
    for (auto& mi : base.members.member_list) {
        HashDeclMemberInfo* member = nullptr;
        if (mi.second) {
            if (initializing && mi.second->isInitPending()) {
                unfinished = true;
                member = mi.second->instantiateUnfinished(receiver_type_info);
            } else {
                member = mi.second->instantiate(receiver_type_info);
            }
        }
        members.addNoCheck(strdup(mi.first), member);
    }
}

bool typed_hash_decl_private::checkTypeLimits() {
    if (std::any_of(type_args.begin(), type_args.end(), QoreTypeInfo::isBeyondLimit)
            || (parentHashDecl && QoreTypeInfo::isBeyondLimit(parentHashDecl->getTypeInfo()))
            || std::any_of(members.member_list.begin(), members.member_list.end(),
                [](const auto& mi) { return mi.second && QoreTypeInfo::isBeyondLimit(mi.second->getTypeInfo()); })) {
        typeInfo->setBeyondLimit();
        orNothingTypeInfo->setBeyondLimit();
    } else {
        qore_check_type_limits(typeInfo);
        qore_check_type_limits(orNothingTypeInfo);
    }
    return !QoreTypeInfo::isBeyondLimit(typeInfo) && !QoreTypeInfo::isBeyondLimit(orNothingTypeInfo);
}

bool typed_hash_decl_private::isInParentCycle() const {
    // the second pointer follows the first one at half its speed, so that they meet in any cycle
    const typed_hash_decl_private* p = this;
    const typed_hash_decl_private* behind = this;
    bool step = false;
    do {
        p = p->parentHashDecl ? get(*p->parentHashDecl) : nullptr;
        if (!p) {
            return false;
        }
        if (step) {
            behind = get(*behind->parentHashDecl);
        }
        step = !step;
    } while (p != behind);
    // a hashdecl whose parents lead into a cycle is not in it itself
    do {
        if (p == this) {
            return true;
        }
        p = get(*p->parentHashDecl);
    } while (p != behind);
    return false;
}

const TypedHashDecl* typed_hash_decl_private::releaseCyclicParents() noexcept {
    const TypedHashDecl* rv = nullptr;
    // the parent is a hashdecl of the load or a form of one, which its namespace or the cache keeps
    auto release = [&rv] (typed_hash_decl_private& p) {
        if (p.isInParentCycle()) {
            p.releaseParentHashDecl();
            p.hier_code_init.store(-1, std::memory_order_relaxed);
            if (!rv) {
                rv = p.thd;
            }
        }
    };
    release(*this);
    std::lock_guard<std::mutex> lock(cacheLock());
    for (auto& c : parameterized_hashdecl_cache) {
        release(*get(*c.second));
    }
    return rv;
}

bool typed_hash_decl_private::completeParameterizedHashDecls(
        std::vector<const typed_hash_decl_private*>& completed) {
    assert(load_state == LoadState::Completing);
    assert(!copied);
    // the forms get all their members here; see finishParameterizedHashDecls() for those made in parseInit()
    assert(init_phase == InitPhase::None);
    // a form made from now on has its members, so the forms to complete are read once
    size_t i = completed.size();
    {
        std::lock_guard<std::mutex> lock(cacheLock());
        completed.reserve(completed.size() + parameterized_hashdecl_cache.size());
        for (auto& c : parameterized_hashdecl_cache) {
            const typed_hash_decl_private* p = get(*c.second);
            if (p->incomplete) {
                p->ref();
                completed.push_back(p);
            }
        }
    }
    // the types of the members are made as for a new form
    QoreTypeLimitRefusalHelper refusal(false);
    MakingHashDeclHelper making(true);
    try {
        for (size_t e = completed.size(); i < e; ++i) {
            typed_hash_decl_private* p = const_cast<typed_hash_decl_private*>(completed[i]);
            // nothing has read the members of the form: it has no value, and only its type is named
            assert(!p->parentHashDecl && !p->members.size());
            assert(p->typeInfo->hasNoConversionCache() && p->orNothingTypeInfo->hasNoConversionCache());
            p->instantiateMembers(*this);
            // it keeps what it names, as a new form does; what it keeps already is not added again
            type_vec_t types;
            types.reserve(p->members.size());
            for (auto& mi : p->members.member_list) {
                if (mi.second) {
                    types.push_back(mi.second->getTypeInfo());
                }
            }
            qore_type_owner_keep_names(&p->type_owner, types, &type_owner);
            p->code_init.store(-1, std::memory_order_relaxed);
            p->hier_code_init.store(-1, std::memory_order_relaxed);
            p->incomplete = false;
        }
    } catch (const HashDeclStackException&) {
        return false;
    }
    return true;
}

void typed_hash_decl_private::refuseParameterizedHashDecls() noexcept {
    std::lock_guard<std::mutex> lock(cacheLock());
    for (auto& c : parameterized_hashdecl_cache) {
        typed_hash_decl_private* p = get(*c.second);
        p->refuseParameterizedHashDecl();
        p->incomplete = false;
    }
}

void typed_hash_decl_private::noteUnfinishedParent() {
    for (const typed_hash_decl_private* p = this; p->parentHashDecl;) {
        p = get(*p->parentHashDecl);
        if (!p->unfinished_parent) {
            continue;
        }
        typed_hash_decl_private* generic = const_cast<typed_hash_decl_private*>(get(*p->parameterized_base));
        // the generic hashdecl completes its declarations now or later in this thread
        assert(generic->init_phase != InitPhase::None || !generic->unfinished_forms.empty());
        generic->unfinished_children.push_back(this);
        ref();
        return;
    }
}

int typed_hash_decl_private::finishParameterizedHashDecl(typed_hash_decl_private& form, bool take_defaults) const {
    assert(form.unfinished);
    assert(!form.copied);
    assert(form.members.size() == members.size());
    // nothing was stored that depends on what the declaration gets now
    assert(form.typeInfo->hasNoConversionCache() && form.orNothingTypeInfo->hasNoConversionCache());

    int rc = 0;
    const QoreTypeInfo* receiver_type_info = form.thd->getTypeInfo();
    const bool was_beyond_limit = QoreTypeInfo::isBeyondLimit(form.typeInfo);
    if (form.unfinished_parent) {
        form.setParentHashDecl(instantiate_parent_hashdecl(parentHashDecl, receiver_type_info));
        form.unfinished_parent = false;
        // the parent can inherit the declaration; the lookups in the parents end only without a cycle
        if (form.isInParentCycle()) {
            parse_error(*loc, "circular hashdecl inheritance detected in hashdecl '%s'", form.name.c_str());
            form.releaseParentHashDecl();
            rc = -1;
        }
    }
    type_vec_t types;
    types.reserve(members.size());
    auto bi = members.member_list.begin();
    for (auto& i : form.members.member_list) {
        assert(!strcmp(i.first, bi->first));
        if (i.second) {
            if (i.second->isUnfinished()) {
                i.second->finish(*bi->second, receiver_type_info, take_defaults);
            }
            types.push_back(i.second->getTypeInfo());
        }
        ++bi;
    }
    // it keeps what it names, as a new one does; what it keeps already is not added again
    qore_type_owner_keep_names(&form.type_owner, types, &const_cast<typed_hash_decl_private*>(this)->type_owner);
    form.invalidateCodeInitCache();
    form.hier_code_init.store(-1, std::memory_order_relaxed);
    form.parent_code_init.store(-1, std::memory_order_relaxed);
    form.unfinished = false;
    // types that were made of the declaration meanwhile do not have the mark, so the parse fails
    if (!form.checkTypeLimits() && !was_beyond_limit) {
        rc = qore_parse_raise_type_limit_error(loc, form.name.c_str());
    }
    return rc;
}

int typed_hash_decl_private::finishParameterizedHashDecls(bool take_defaults) {
    assert(init_phase == InitPhase::None);
    int err = 0;
    if (!unfinished_forms.empty()) {
        // the types of the members are made as for a new declaration
        QoreTypeLimitRefusalHelper refusal(false);
        MakingHashDeclHelper making(true);
        // declarations made here are complete, so none is added
        const size_t size = unfinished_forms.size();
        try {
            for (size_t i = 0; i < size; ++i) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, "hashdecl initialization")) {
                    parse_error(*loc, "the initialization of hashdecl '%s' was cancelled", name.c_str());
                    return -1;
                }
                if (finishParameterizedHashDecl(*unfinished_forms[i], take_defaults)) {
                    err = -1;
                }
            }
        } catch (const HashDeclStackException&) {
            // HashDeclInitHelper refuses those that are left
            parse_raise_stack_error(loc);
            return -1;
        }
        assert(unfinished_forms.size() == size);
    }

    // the parents that were missing can have members with the names of those of the hashdecls that inherit them
    while (!unfinished_children.empty()) {
        typed_hash_decl_private* child = unfinished_children.back();
        unfinished_children.pop_back();
        // noted again if another parent is missing
        try {
            child->noteUnfinishedParent();
        } catch (...) {
            child->deref();
            throw;
        }
        // after another error, as for a circular parent, the inherited members can be those of the hashdecl itself
        if (!err && !child->parse_init_failed && child->parseCheckShadowedMembers()) {
            child->parse_init_failed = true;
            err = -1;
        }
        child->deref();
    }
    return err;
}

void typed_hash_decl_private::refuseParameterizedHashDecl() noexcept {
    typeInfo->setBeyondLimit();
    orNothingTypeInfo->setBeyondLimit();
    try {
        typeInfo->setRefused();
        orNothingTypeInfo->setRefused();
    } catch (const std::bad_alloc&) {
        // there is no memory for the mark: the form stays beyond a limit, with the members that it has, which a type
        // that is named by a text is not made of
    }
}

int typed_hash_decl_private::raiseUnfinished(ExceptionSink* xsink) const {
    if (xsink) {
        xsink->raiseException("HASHDECL-INIT-ERROR", "a hash of hashdecl '%s' cannot be made while the declaration of "
            "the hashdecl is being initialized", name.c_str());
    }
    return -1;
}

const TypedHashDecl* typed_hash_decl_private::makeParameterizedHashDecl(
        const std::vector<const QoreTypeInfo*>& args) const {
    // the declaration and the types of its members are made as a whole
    QoreTypeLimitRefusalHelper refusal(false);
    // the loader of an AOT binary initializes the hashdecl when it has its members and all forms have theirs
    if (load_state == LoadState::Done) {
        // declarations that are made while the members are resolved are not made for this one
        MakingHashDeclHelper making(false);
        const_cast<typed_hash_decl_private*>(this)->parseInit();
    }

    uint64_t init_gen = qore_decl_location_generation.load(std::memory_order_acquire);
    // if the type arguments name declarations of Programs, and one that can be freed before library cleanup
    bool deletable_args = false;
    bool user_args = qore_types_name_user_decl(args, deletable_args);

    typed_hash_decl_private* priv = new typed_hash_decl_private(loc);
    priv->path_generation.store(init_gen, std::memory_order_relaxed);
    priv->dynamic_path_frozen.store(false, std::memory_order_relaxed);
    priv->name = make_parameterized_hashdecl_name(name, args, false);
    priv->path = make_parameterized_hashdecl_name(getPath(), args, true);
    priv->from_module = from_module;
    // the instantiated members share the base's initializers, which are the code of the base's Program
    priv->src_pgm = src_pgm;
    priv->src_pgm_id = src_pgm_id;
    priv->src_pgm_module_lifetime.store(src_pgm_module_lifetime.load(std::memory_order_acquire),
        std::memory_order_relaxed);
    priv->copied = copied;
    priv->orig = priv;
    priv->pub = pub;
    priv->sys = sys;
    // the concrete declaration of a hashdecl that belongs to no binary module (of the static system namespace or a
    // tombstone) is not a binary module's either; the flag is copied
    priv->not_module_decl = not_module_decl;
    priv->reexport = reexport;
    priv->parse_init_done = true;
    priv->parameterized_base = thd;
    // counted while it lives, for the debug checks of the cache eviction (issue #5765)
    qore_live_parameterized_hashdecls.fetch_add(1, std::memory_order_relaxed);
    priv->type_args = args;
    // the concrete declaration shares the namespace of its generic hashdecl, which is set and cleared for both at once
    // (qore#8591)
    priv->ns_cell = ns_cell;

    // it is freed with its generic hashdecl or with what its type arguments name, also if another Program makes it; set
    // before any type is derived from it
    if (type_owner.isTypeOwnerSystem()) {
        // the concrete declaration of a builtin generic hashdecl is a builtin one as well, except if its type
        // arguments name declarations of Programs: it then has a lifetime as they do, and what names it keeps it.  The
        // one of a binary module's hashdecl stays a module declaration, as what names it references the module's
        // declarations through it
        if (user_args && not_module_decl) {
            priv->type_owner.type_owner_deletable_pgm = deletable_args;
            priv->program_local.store(true, std::memory_order_release);
        }
    } else if (deletable_args || type_owner.type_owner_deletable_pgm) {
        priv->type_owner.type_owner_deletable_pgm = true;
    }

    priv->thd = new TypedHashDecl(priv);
    try {
        if (load_state == LoadState::Pending) {
            // completed by the loader (see completeParameterizedHashDecls())
            priv->incomplete = true;
        } else {
            MakingHashDeclHelper making(true);
            priv->instantiateMembers(*this);
        }
    } catch (...) {
        // the unpublished declaration is released
        get(*priv->thd)->deref();
        throw;
    }
    // the types of the declaration are marked before it is published
    priv->checkTypeLimits();
    // the declaration would have the same type for all type arguments that are refused
    if (std::any_of(args.begin(), args.end(), QoreTypeInfo::isRefused)) {
        priv->typeInfo->setRefused();
        priv->orNothingTypeInfo->setRefused();
    }
    // a type that is named by a text is not made if it is beyond a limit
    if (refusal.outerRefuses() && (QoreTypeInfo::isBeyondLimit(priv->typeInfo)
            || QoreTypeInfo::isBeyondLimit(priv->orNothingTypeInfo))) {
        get(*priv->thd)->deref();
        refusal.checkOuter();
    }
    // the concrete declaration of a copy names the module declarations that the copy's members name (qore#7533)
    if (copied) {
        priv->keepCopyModuleNames(nullptr);
    }

    // an instance of a generic hashdecl that a binary module added to a Program at run time is mortal, as its base is:
    // it references the binary module declarations and the declarations of other Programs that it names before it is
    // published, not at its Program's teardown (qore#7680); a failed allocation fails the call with no reference taken
    bool refs_taken = false;
    // the declaration for the take below, if its base is marked while it is made; allocated before it is published
    std::vector<QoreTypeOwner*> late_owners;
    if (program_local.load(std::memory_order_acquire)) {
        try {
            std::vector<QoreTypeOwner*> owners = {&priv->type_owner};
#ifdef DEBUG
            // the root of the generic's namespace is read next (qore#8591)
            if (hasNamespace()) {
                qore_decl_path_test_hook(name.c_str(), 11);
            }
#endif
            // the root namespace is used while the Program that owns it cannot destroy it; nullptr once it is deleted
            // (qore#8591)
            QoreNamespaceEntry ns_entry;
            const qore_ns_private* gns = enterNamespace(ns_entry);
#ifdef DEBUG
            // the namespace has been entered and its root is read next (qore#8591)
            if (gns) {
                qore_decl_path_test_hook(name.c_str(), 14);
            }
#endif
            // a thread unknown to Qore cannot enter the namespace: the ID of the Program that owns it, read under the
            // lock of the namespace, tells the declarations of that Program, which the instance does not reference
            // either (qore#8866)
            qore_program_id_t own_pgm_id = !gns && !is_valid_qore_thread() ? getNamespaceProgramId() : 0;
            if (!qore_type_owner_take_runtime_refs(owners, gns ? gns->getRoot() : nullptr, own_pgm_id)) {
                throw std::bad_alloc();
            }
        } catch (...) {
            // the unpublished declaration is released with the references that it took
            typed_hash_decl_private::get(*priv->thd)->deref();
            throw;
        }
        refs_taken = true;
    } else if (sys && !copied) {
        // only a builtin generic hashdecl can be marked
        try {
            late_owners.push_back(&priv->type_owner);
        } catch (...) {
            typed_hash_decl_private::get(*priv->thd)->deref();
            throw;
        }
    }
    // it keeps what its type checks compare, without references (qore_type_owner_keep_names()): its generic hashdecl
    // and the declarations that own its type arguments and the types of its own members are retired, not freed, while
    // it lives; every declaration that is published has its keeps
    try {
        type_vec_t types(args);
        types.reserve(args.size() + priv->members.size());
        for (auto& i : priv->members.member_list) {
            if (i.second) {
                types.push_back(i.second->getTypeInfo());
            }
        }
        qore_type_owner_keep_names(&priv->type_owner, types, &const_cast<typed_hash_decl_private*>(this)->type_owner);
    } catch (...) {
        // the unpublished declaration is released with what it keeps
        typed_hash_decl_private::get(*priv->thd)->deref();
        throw;
    }
    // noted below without an allocation once it is published
    if (priv->unfinished) {
        try {
            if (unfinished_forms.size() == unfinished_forms.capacity()) {
                unfinished_forms.reserve(2 * unfinished_forms.size() + 1);
            }
        } catch (...) {
            typed_hash_decl_private::get(*priv->thd)->deref();
            throw;
        }
    }
#ifdef DEBUG
    qore_type_dbg_retirement_hold(QTRH_INSTANCE_KEPT);
    // the instance has been made and is published next (qore#8866)
    if (qore_dbg_hashdecl_instance_hook_t hook = qore_dbg_hashdecl_instance_hook.load(std::memory_order_acquire)) {
        hook(this, priv, refs_taken);
    }
#endif

    TypedHashDecl* existing = nullptr;
    // true if this hashdecl has been retired: its cache is closed
    bool closed = false;
    ParameterizedHashDeclCache* registration;
    {
        std::lock_guard<std::mutex> lock(cacheLock());
        if (!parameterized_hashdecl_registration) {
            parameterized_hashdecl_registration.reset(new ParameterizedHashDeclCache(*this));
        }
        registration = parameterized_hashdecl_registration.get();
    }
    // issue #5765: the declaration is added with the registry locked, so it is removed from the cache when one of its
    // type arguments is destroyed
    try {
        qore_generic_cache_insert(registration, args, [&] () {
            std::lock_guard<std::mutex> lock(cacheLock());
            // the instance of a generic hashdecl added to a Program at run time is mortal as its base is, also if no
            // cache takes it; read under the lock with which setProgramLocal() marks the base and the instances
            // already made (qore#7540)
            if (program_local.load(std::memory_order_relaxed)) {
                priv->program_local.store(true, std::memory_order_release);
            }
            if (parameterized_hashdecl_cache_closed) {
                closed = true;
                return;
            }
            auto i = parameterized_hashdecl_cache.lower_bound(args);
            if (i != parameterized_hashdecl_cache.end()
                    && !(parameterized_hashdecl_cache.key_comp()(args, i->first))) {
                existing = i->second;
            } else {
                // only a new declaration makes the key that the cache owns
                parameterized_hashdecl_key_t key;
                key.reserve(args.size());
                for (const QoreTypeInfo* arg : args) {
                    key.emplace_back(arg, qore_get_type_identity_serial(arg));
                }
                parameterized_hashdecl_cache.insert(i,
                    decltype(parameterized_hashdecl_cache)::value_type(std::move(key), priv->thd));
            }
        });
    } catch (...) {
        // the unpublished declaration is released
        typed_hash_decl_private::get(*priv->thd)->deref();
        throw;
    }
#ifdef DEBUG
    qore_type_dbg_retirement_hold(QTRH_INSTANCE_ADDED);
#endif
    if (existing) {
        // another thread made the declaration first; the unpublished one is released outside the lock, as its
        // destruction purges the derived types of its own type
        typed_hash_decl_private::get(*priv->thd)->deref();
        return existing;
    }
    if (priv->unfinished) {
        // the initialization of this hashdecl runs in this thread, and completes the declaration at its end
        assert(init_phase != InitPhase::None && initInProgress());
        assert(unfinished_forms.capacity() > unfinished_forms.size());
        priv->ref();
        unfinished_forms.push_back(priv);
    }
    // the base was marked while the instance was made: the instance is mortal, and the marking event did not see it; if
    // an allocation fails, the completion of the next marking event of its Program takes them (qore#7680)
    // (an instance of a builtin base that is mortal only for its type arguments keeps what it names without references)
    if (!refs_taken && program_local.load(std::memory_order_acquire)) {
        // as above (qore#8591)
        QoreNamespaceEntry ns_entry;
        qore_ns_private* gns = enterNamespace(ns_entry);
        qore_root_ns_private* rns = gns ? gns->getRoot() : nullptr;
        // as above (qore#8866)
        qore_program_id_t own_pgm_id = !gns && !is_valid_qore_thread() ? getNamespaceProgramId() : 0;
        // without the root namespace (the Program has been deleted, or the thread is unknown to Qore), a failed take is
        // not recorded for a retry: the instance then references neither the module declarations nor the declarations
        // of other Programs that it names (after an allocation failure only)
        if (!qore_type_owner_take_runtime_refs(late_owners, rns, own_pgm_id) && rns) {
            rns->addPendingRuntimeRefs(late_owners);
        }
    }
    if (closed) {
        // no cache holds it: it is retired now, and freed once no thread, value or type has it
        const TypedHashDecl* rv = priv->thd;
        // a declaration that could not be retired (at library cleanup) is not released
        if (qore_type_owner_set_retire_always(&priv->type_owner)) {
            priv->deref();
        }
        return rv;
    }
    return priv->thd;
}

void typed_hash_decl_private::closeCaches() {
    decltype(parameterized_hashdecl_cache) cache;
    ParameterizedHashDeclCache* registration;
    {
        std::lock_guard<std::mutex> lock(cacheLock());
        parameterized_hashdecl_cache_closed = true;
        cache.swap(parameterized_hashdecl_cache);
        registration = parameterized_hashdecl_registration.get();
    }
    // the registration itself is destroyed with the hashdecl
    if (registration) {
        qore_generic_cache_unregister(registration);
    }
    // a retired concrete declaration is no longer live
    if (parameterized_base && !parameterized_released) {
        parameterized_released = true;
        qore_live_parameterized_hashdecls.fetch_sub(1, std::memory_order_relaxed);
    }
    for (auto& i : cache) {
        typed_hash_decl_private* ipriv = get(*i.second);
        ipriv->freezeDynamicPath();
        // it stays valid for every thread that got it from the cache
        qore_type_owner_set_retire_always(&ipriv->type_owner);
        ipriv->deref();
    }
}

qore_ns_private* typed_hash_decl_private::enterNamespace(QoreNamespaceEntry& h) const {
    return h.enterDeclNamespace(nsLock(), ns_cell->ns, name.c_str());
}

std::mutex& typed_hash_decl_private::cacheLock() const {
    return qore_cache_stripe_lock(this);
}

//! Returns true if a type argument that a cache gives up is kept until library cleanup all the same
/** A derived type that is not freed with a declaration is.  The own type of a declaration is destroyed with it; the
    declaration is not read, as it can be partly destroyed
*/
static bool hashdecl_type_arg_is_kept(const QoreTypeInfo* ti) {
    return !QoreTypeInfo::isMortal(ti) && !dynamic_cast<const QoreClassTypeInfo*>(ti)
        && !dynamic_cast<const QoreHashDeclTypeInfo*>(ti) && !dynamic_cast<const QoreEnumTypeInfo*>(ti);
}

bool typed_hash_decl_private::ParameterizedHashDeclCache::evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
        qore_generic_cache_release_list_t& release) {
    bool complete = true;
    std::lock_guard<std::mutex> lock(hd.cacheLock());
    for (auto i = hd.parameterized_hashdecl_cache.begin(), e = hd.parameterized_hashdecl_cache.end(); i != e;) {
        bool is_dead = false;
        for (auto ti = i->first.begin(), te = i->first.end(); !is_dead && ti != te; ++ti) {
            is_dead = dead.count(ti->first);
        }
        if (is_dead) {
            const typed_hash_decl_private* hp = typed_hash_decl_private::get(*i->second);
            if (hp->not_module_decl && hp->type_owner.isTypeOwnerSystem()
                    && std::none_of(i->first.begin(), i->first.end(), [&dead] (const auto& arg) {
                        return dead.count(arg.first) && !hashdecl_type_arg_is_kept(arg.first);
                    })) {
                // it is never retired and has no other owner than this cache, and types that are kept until library
                // cleanup can name it (a tombstone, for example: see QoreTypeTombstone.cpp): it stays until its
                // generic hashdecl is destroyed, and its type arguments are kept as long; the declarations that they
                // name are not, so its path is not made from them any more
                hp->freezeDynamicPath();
                ++i;
                continue;
            }
            // none has a type argument that is freed before it (see QoreTombstoneBuilder::tombType())
            assert(!hp->not_module_decl || !hp->type_owner.isTypeOwnerSystem()
                || std::none_of(i->first.begin(), i->first.end(), [&dead] (const auto& arg) {
                    return dead.count(arg.first) && QoreTypeInfo::isMortal(arg.first);
                }));
            // the cache's reference is released after the locks are released: hash values of the declaration hold
            // their own references, and the last release destroys it, which purges its types
            if (!release.add(i->second, [] (void* p) {
                    typed_hash_decl_private* hp = typed_hash_decl_private::get(*static_cast<TypedHashDecl*>(p));
                    // it stays valid for every thread that got it from the cache
                    qore_type_owner_set_retire_always(&hp->type_owner);
                    hp->deref();
                })) {
                complete = false;
                ++i;
                continue;
            }
            typed_hash_decl_private::get(*i->second)->freezeDynamicPath();
            i = hd.parameterized_hashdecl_cache.erase(i);
        } else {
            ++i;
        }
    }
    return complete;
}

// NOTE: the new namespace will be set manually after this call
typed_hash_decl_private::typed_hash_decl_private(const typed_hash_decl_private& old, TypedHashDecl* thd) :
        loc(old.loc),
        name(old.name),
        path(old.getPath()),
        thd(thd),
        from_module(old.from_module),
        // the member initializers are copied with the members: they are still the code of the original's Program
        src_pgm(old.src_pgm),
        src_pgm_id(old.src_pgm_id),
        // a Program's own hashdecl is copied while the Program exists, so whether it has module lifetime can be
        // read from it
        src_pgm_module_lifetime(old.src_pgm_module_lifetime.load(std::memory_order_acquire)
            || (!old.copied && old.src_pgm && qore_program_has_module_lifetime(old.src_pgm))),
        // a copy of an unfinished declaration stays unfinished: no hash of it can be made
        unfinished(old.unfinished),
        copied(true),
        orig(old.orig),
        parentHashDecl(old.parentHashDecl),
        // Store parent path while old.parentHashDecl is still valid to avoid use-after-free
        // Use getPath() to get the full namespace path for cross-namespace inheritance
        parentHashDeclName(old.parentHashDecl ? get(*old.parentHashDecl)->getPath() : old.parentHashDeclName),
        // Preserve the source's public flag so cross-program imports done with
        // CSP_UNCHANGED (the documented "leave visibility as-is" mode) actually
        // do leave it as-is — symmetric with qore_class_private's import ctor.
        pub(old.pub),
        sys(old.sys),
        // a copy is never a builtin type owner (isTypeOwnerSystem()); kept as its source's (qore#7533)
        not_module_decl(old.not_module_decl),
        // Preserve the source's reexport marker so inheritParseImports's
        // child-Program propagation continues through transitive %requires
        // chains: A → B (via reexport) → C will reach C.
        reexport(old.reexport),
        parse_init_done(old.parse_init_done) {
    // a hashdecl is not copied to another Program while it is being initialized
    assert(old.init_phase == InitPhase::None && !old.unfinished);
    // the destructor does not run if the constructor throws, so what it has made is freed here (qore#9292)
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        typeInfo = new QoreHashDeclTypeInfo(thd, name.c_str(), path.c_str(), instance_serial);
        QORE_CLASS_COPY_FAULT_POINT();
        orNothingTypeInfo = new QoreHashDeclOrNothingTypeInfo(thd, name.c_str(), path.c_str(), instance_serial);
        type_params = old.type_params;
        type_args = old.type_args;
        parse_parent = old.parse_parent ? old.parse_parent->copy() : nullptr;
        // copy member list
        for (auto& i : old.members.member_list) {
            QORE_CLASS_COPY_FAULT_POINT();
            std::unique_ptr<HashDeclMemberInfo> new_member(i.second ? new HashDeclMemberInfo(*i.second) : nullptr);
            // the key is freed with free() (see QoreMemberMapBase)
            std::unique_ptr<char, decltype(&free)> key(strdup(i.first), free);
            if (!key) {
                throw std::bad_alloc();
            }
            QORE_CLASS_COPY_FAULT_POINT();
            members.addNoCheck(key.get(), new_member.get());
            key.release();
            new_member.release();
        }
        // the member types and the parent are the source's: the module declarations that they name are kept for the
        // copy (qore#7533)
        QORE_CLASS_COPY_FAULT_POINT();
        keepCopyModuleNames(&old);
    } catch (...) {
        delete parse_parent;
        delete orNothingTypeInfo;
        delete typeInfo;
        throw;
    }
    // nothing is thrown from here on
    // the copy uses the types of the source's members (issue #5790)
    old.ref();
    copy_source = const_cast<typed_hash_decl_private*>(&old);
    parameterized_base = old.parameterized_base;
    // a copy of a concrete declaration is counted as the destructor uncounts it (issue #5765)
    if (parameterized_base) {
        qore_live_parameterized_hashdecls.fetch_add(1, std::memory_order_relaxed);
    }
    // the copy keeps the parent too (see releaseParentHashDecl())
    if (parentHashDecl) {
        get(*parentHashDecl)->ref();
    }
}

void typed_hash_decl_private::keepCopyModuleNames(const typed_hash_decl_private* src) {
    assert(copy_module_names.empty());
    std::vector<QoreTypeOwner*> names;
    if (src && src->copied) {
        // a copy of a copy names what its source names, which it keeps until it is destroyed
        names = src->copy_module_names;
    } else if (src && src->type_owner.isTypeOwnerSystem()) {
        // a builtin source's list is computed once (a Program copies every builtin hashdecl)
        names = src->getBuiltinModuleNames();
    } else {
        addMemberModuleNames(names);
        addBuiltinParentModuleNames(names);
        // and what the module classes that they name name in their own types (qore#7533)
        qore_type_owner_add_module_class_names(names);
    }
    // nothing is thrown from here on: every reference taken is released by the destructor
    for (QoreTypeOwner* o : names) {
        o->refTypeOwner();
    }
    copy_module_names.swap(names);
}

const std::vector<QoreTypeOwner*>& typed_hash_decl_private::getBuiltinModuleNames() const {
    assert(type_owner.isTypeOwnerSystem());
    // the members of a builtin hashdecl are complete when it is first copied; an exception leaves the list to the next
    // call
    builtin_module_names_once.call([this] () {
        std::vector<QoreTypeOwner*> names;
        addMemberModuleNames(names);
        addBuiltinParentModuleNames(names);
        qore_type_owner_add_module_class_names(names);
        builtin_module_names.swap(names);
        return true;
    });
    return builtin_module_names;
}

const TypedHashDecl* typed_hash_decl_private::findInitializationCode(const QoreTypeInfo* type_info,
        std::string& reason, bool empty_hash) {
    if (!type_info) {
        return nullptr;
    }
    // a hashdecl can name itself in the type of a member, so each type is searched once
    std::vector<const QoreTypeInfo*> types = {type_info};
    std::unordered_set<const void*> found;
    // the type of the values is left out only for the empty hash itself: if a member or an element leads back to the
    // type, it is searched once more as a whole
    if (!empty_hash) {
        found.insert(type_info);
    }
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
            if (!empty_hash) {
                add(accept.spec.getComplexHash());
            }
            add(accept.spec.getComplexList());
            const TypedHashDecl* hd = accept.spec.getHashDecl();
            if (!hd || !found.insert(hd).second) {
                continue;
            }
            // the initializers and the types of the members are known once the hashdecl is parse-initialized, which
            // initializes its parents as well
            const_cast<typed_hash_decl_private*>(get(*hd))->parseInit();
            for (const TypedHashDecl* decl = hd; decl; decl = get(*decl)->getParentHashDecl()) {
                // the initializers of a builtin hashdecl are not user code; the types of the members of a form of a
                // builtin generic hashdecl can name user hashdecls
                const bool builtin = decl->isSystem();
                // a declaration for type arguments can be complete only later than its generic hashdecl: the types and
                // the initializers that it does not have yet cannot be searched
                if (!unresolved && get(*decl)->isUnfinished()) {
                    unresolved = hd;
                    reason = ", which is still being initialized";
                }
                for (auto& i : get(*decl)->getMembers().member_list) {
                    if (!i.second) {
                        continue;
                    }
                    // also an initializer that is not parse-initialized yet, in a hashdecl that is being initialized
                    if (!builtin && i.second->exp.hasNode() && !i.second->exp.isValue()) {
                        reason = ", whose member '";
                        reason.append(i.first);
                        reason.append("' has an initialization expression");
                        return hd;
                    }
                    // a member without a type has no parse type either
                    if (!i.second->getTypeInfo() && i.second->parseTypeInfo && !unresolved) {
                        unresolved = hd;
                        reason = ", whose member '";
                        reason.append(i.first);
                        reason.append("' has a type that is not resolved yet");
                    }
                    add(i.second->getTypeInfo());
                }
                if (!unresolved && get(*decl)->hasUnresolvedParent()) {
                    unresolved = hd;
                    reason = ", whose parent is not resolved yet";
                }
            }
        }
        // only the first type is that of the value itself
        empty_hash = false;
    }
    return unresolved;
}

void typed_hash_decl_private::parseRecordUserCode(const QoreTypeInfo* type_info, QoreParseContext& parse_context) {
    if (!parse_context.user_code || !parse_context.user_code->empty()) {
        return;
    }
    std::string reason;
    if (const TypedHashDecl* hd = findInitializationCode(type_info, reason)) {
        parse_context.recordUserCode("instantiates hashdecl", hd->getName());
        parse_context.user_code->append(reason);
    }
}

void typed_hash_decl_private::parseRecordReceiverUserCode(const QoreTypeInfo* receiver,
        QoreParseContext& parse_context) {
    if (!receiver || !parse_context.user_code || !parse_context.user_code->empty()) {
        return;
    }
    if (const QoreParameterizedClassTypeInfo* pcti = QoreTypeInfo::getParameterizedClassType(receiver)) {
        for (const QoreTypeInfo* arg : pcti->getTypeArgs()) {
            parseRecordUserCode(arg, parse_context);
        }
    }
}

int typed_hash_decl_private::parseInitHashDeclInitialization(const QoreProgramLocation* loc,
        QoreParseContext& parse_context, QoreParseListNode* args, bool& runtime_check) const {
    // A constructor can be the first use of the declaration, before the parent has been resolved.
    if (const_cast<typed_hash_decl_private*>(this)->parseInit()) {
        return -1;
    }
    // the member initializers that are code run when the hash is created (qore#9207)
    parseRecordUserCode(thd->getTypeInfo(), parse_context);
    runtime_check = false;

    parse_context.typeInfo = nullptr;
    QoreValue arg{};
    int err = 0;
    const QoreTypeInfo* prev_expected = parse_context.expected_type_info;
    parse_context.expected_type_info = getTypeInfo();
    int init_rc = qore_hash_private::parseInitHashInitialization(loc, parse_context, args, arg, err);
    parse_context.expected_type_info = prev_expected;
    if (!init_rc) {
        if (parseCheckHashDeclInitialization(loc, parse_context.typeInfo, arg, "initializer value", runtime_check,
            false) && !err) {
            err = -1;
        }
    }
    return err;
}

int typed_hash_decl_private::parseCheckHashDeclInitialization(const QoreProgramLocation* loc,
        const QoreTypeInfo* expTypeInfo, QoreValue exp, const char* context_action, bool& runtime_check,
        bool strict_check) const {
    const TypedHashDecl* hd2 = QoreTypeInfo::getUniqueReturnHashDecl(expTypeInfo);
    if (hd2) {
        return parseCheckHashDeclAssignment(loc, *hd2->priv, context_action, runtime_check, strict_check);
    }

    return parseCheckHashDeclAssignment(loc, exp, context_action, runtime_check, strict_check);
}

// see if the assignment is valid
int typed_hash_decl_private::parseCheckHashDeclAssignment(const QoreProgramLocation* loc,
        const typed_hash_decl_private& hd, const char* context, bool& needs_runtime_check, bool strict_check) const {
    // The source can be a global whose declaration has not yet been initialized either.
    if (const_cast<typed_hash_decl_private&>(hd).parseInit()) {
        return -1;
    }
    int err = 0;
    unsigned possible_matches = 0;
    // the members of the source hashdecl include its inherited members, as the target's findMember() does
    hd.forEachMember([&] (const char* mname, const HashDeclMemberInfo* minfo) -> int {
        const HashDeclMemberInfo* m = findMember(mname);
        if (!m) {
            if (!strict_check) {
                return 0;
            }
            parse_error(*loc, "hashdecl '%s' cannot be initialized from %s with hashdecl '%s' due to key '%s' " \
                "present in hashdecl '%s' but not in the target hashdecl '%s'", name.c_str(), context,
                hd.name.c_str(), mname, hd.name.c_str(), name.c_str());
            if (!err) {
                err = -1;
            }
        } else {
            bool may_not_match = false;
            qore_type_result_e res = QoreTypeInfo::parseAccepts(m->getTypeInfo(), minfo->getTypeInfo(),
                may_not_match);
            if (res && (res == QTI_IDENT || !strict_check || !may_not_match)) {
                ++possible_matches;
                return 0;
            }
            if ((res == QTI_WILDCARD || res == QTI_AMBIGUOUS || res == QTI_NEAR) && may_not_match) {
                parse_error(*loc, "hashdecl '%s' initializer value for key '%s' from hashdecl '%s' from %s has " \
                    "incompatible type '%s'; expecting '%s'; types may not be compatible at runtime; use " \
                    "cast<hash<%s>>() to force a runtime check", name.c_str(), mname, hd.name.c_str(), context,
                    QoreTypeInfo::getName(minfo->getTypeInfo()), QoreTypeInfo::getName(m->getTypeInfo()),
                    name.c_str());
                if (!err) {
                    err = -1;
                }
            } else {
                if (strict_check) {
                    parse_error(*loc, "hashdecl '%s' initializer value for key '%s' from hashdecl '%s' from %s has " \
                        "incompatible type '%s'; expecting '%s'", name.c_str(), mname, hd.name.c_str(), context,
                        QoreTypeInfo::getName(minfo->getTypeInfo()), QoreTypeInfo::getName(m->getTypeInfo()));
                    if (!err) {
                        err = -1;
                    }
                }
            }
        }
        return 0;
    });
    if (!err && !possible_matches) {
        parse_error(*loc, "hashdecl '%s' cannot be assigned from hashdecl '%s' as there are no common keys with " \
            "compatible types", name.c_str(), hd.name.c_str());
        err = -1;
    }
    return err;
}

// see if the assignment is valid
int typed_hash_decl_private::parseCheckHashDeclAssignment(const QoreProgramLocation* loc, QoreValue n,
        const char* context, bool& runtime_check, bool strict_check) const {
    assert(!runtime_check);

    int err = 0;

    switch (n.getType()) {
        case NT_HASH: {
            ConstHashIterator i(n.get<const QoreHashNode>());
            while (i.next()) {
                const HashDeclMemberInfo* m = findMember(i.getKey());
                if (!m) {
                    parse_error(*loc, "hashdecl '%s' initializer value from %s contains unknown key '%s'",
                        name.c_str(), context, i.getKey());
                    err = -1;
                } else {
                    const QoreTypeInfo* kti = i.getTypeInfo();
                    bool may_not_match = false;
                    qore_type_result_e res = QoreTypeInfo::parseAccepts(m->getTypeInfo(), kti, may_not_match);
                    if (may_not_match && !runtime_check)
                        runtime_check = true;
                    if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                        continue;
                    // a container whose elements the fold path can convert is decided at runtime, where
                    // each element is either converted or reported against the key that failed; see
                    // design/container-element-folding.md
                    if (QoreTypeInfo::mayFoldContainerValueTo(m->getTypeInfo(), kti)) {
                        if (!runtime_check) {
                            runtime_check = true;
                        }
                        continue;
                    }
                    parse_error(*loc, "hashdecl '%s' initializer value from %s cannot be assigned from key '%s' " \
                        "with incompatible value type '%s'; expecting '%s'", name.c_str(), context, i.getKey(),
                        QoreTypeInfo::getName(kti), QoreTypeInfo::getName(m->getTypeInfo()));
                    if (!err) {
                        err = -1;
                    }
                }
            }
            break;
        }
        case NT_PARSE_HASH: {
            const QoreParseHashNode* phn = n.get<const QoreParseHashNode>();
            // do not check or raise errors if the parse hash node failed in parsing already
            if (!phn->hasParseError()) {
                const QoreParseHashNode::nvec_t& keys = phn->getKeys();
                const QoreParseHashNode::tvec_t& vtypes = phn->getValueTypes();
                const QoreParseHashNode::nvec_t& vals = phn->getValues();
                assert(keys.size() == vtypes.size());

                for (unsigned i = 0; i < keys.size(); ++i) {
                    // check key
                    QoreValue kn = keys[i];
                    // a key that cannot be converted to the default encoding raises an error when the hash is
                    // evaluated
                    std::string key;
                    if (kn.getType() == NT_STRING && !QoreHashKeyHelper::getConstKey(kn, key)) {
                        const HashDeclMemberInfo* m = findMember(key.c_str());
                        if (!m) {
                            parse_error(*loc, "hashdecl '%s' hash initializer value from %s contains unknown key '%s'",
                                name.c_str(), context, key.c_str());
                            if (!err) {
                                err = -1;
                            }
                            continue;
                        }
                        // check value type
                        const QoreTypeInfo* vti = vtypes[i];
                        bool may_not_match = false;
                        qore_type_result_e res = QoreTypeInfo::parseAccepts(m->getTypeInfo(), vti, may_not_match);
                        if (may_not_match && !runtime_check)
                            runtime_check = true;
                        if (res && (res == QTI_IDENT || (!strict_check || !may_not_match)))
                            continue;

                        // When the type is definitively incompatible (res == 0) but we're in a
                        // cast<> context (strict_check=false), check if the value is a narrowed
                        // auto variable. If so, the narrowed type may not reflect the actual
                        // runtime type (e.g., inside switch(rv.typeCode()) where rv was assigned
                        // a complex type but is constrained to simpler types by the switch).
                        // Defer to runtime check rather than emitting a false parse error.
                        if (!strict_check && !res && i < vals.size()) {
                            const QoreValue& val = vals[i];
                            if (val.getType() == NT_VARREF) {
                                const VarRefNode* vrn = val.get<const VarRefNode>();
                                if (vrn) {
                                    qore_var_t vtype = vrn->getType();
                                    if ((vtype == VT_LOCAL || vtype == VT_CLOSURE
                                            || vtype == VT_LOCAL_TS) && vrn->ref.id
                                            && vrn->ref.id->isAutoType()) {
                                        if (!runtime_check) {
                                            runtime_check = true;
                                        }
                                        continue;
                                    }
                                }
                            }
                        }

                        // a container whose elements the fold path can convert is decided at runtime,
                        // where each element is either converted or reported against the key that
                        // failed; see design/container-element-folding.md
                        if (QoreTypeInfo::mayFoldContainerValueTo(m->getTypeInfo(), vti)) {
                            if (!runtime_check) {
                                runtime_check = true;
                            }
                            continue;
                        }

                        if ((res == QTI_WILDCARD || res == QTI_AMBIGUOUS || res == QTI_NEAR) && may_not_match) {
                            parse_error(*loc, "hashdecl '%s' initializer value for key '%s' from %s has incompatible " \
                                "type '%s'; expecting '%s'; types may not be compatible at runtime; use " \
                                "cast<hash<%s>>() to force a runtime check", name.c_str(), key.c_str(), context,
                                QoreTypeInfo::getName(vti), QoreTypeInfo::getName(m->getTypeInfo()), name.c_str());
                        } else {
                            parse_error(*loc, "hashdecl '%s' initializer value for key '%s' from %s has incompatible " \
                                "type '%s'; expecting '%s'; types may not be compatible at runtime", name.c_str(),
                                key.c_str(), context, QoreTypeInfo::getName(vti),
                                QoreTypeInfo::getName(m->getTypeInfo()), name.c_str());
                        }
                        if (!err) {
                            err = -1;
                        }
                    } else if (!runtime_check) {
                        runtime_check = true;
                    }
                }
            }
            break;
        }
        default:
            runtime_check = true;
            break;
    }
    return err;
}

int typed_hash_decl_private::parseCheckComplexHashAssignment(const QoreProgramLocation* loc,
        const QoreTypeInfo* vti) const {
    if (!QoreTypeInfo::hasType(vti)) {
        return 0;
    }
    if (const_cast<typed_hash_decl_private*>(this)->parseInit()) {
        return -1;
    }
    int err = 0;
    // inherited members are values of the hash too
    forEachMember([&] (const char* mname, const HashDeclMemberInfo* minfo) -> int {
        if (!QoreTypeInfo::parseAccepts(vti, minfo->getTypeInfo())) {
            parse_error(*loc, "cannot initialize a hash<string, %s> value from hashdecl '%s' due to member '%s' " \
                "with incompatible type '%s'", QoreTypeInfo::getName(vti), name.c_str(), mname,
                QoreTypeInfo::getName(minfo->getTypeInfo()));
            if (!err) {
                err = -1;
            }
        }
        return 0;
    });
    return err;
}

int typed_hash_decl_private::parseCheckMemberAccess(const QoreProgramLocation* loc, const char* mem,
        const QoreTypeInfo*& memberTypeInfo, int pflag) const {
    const_cast<typed_hash_decl_private*>(this)->parseInit();
    const HashDeclMemberInfo* m = findMember(mem);

    if (!m) {
        parse_error(*loc, "illegal access to unknown member '%s' in hashdecl '%s'", mem, name.c_str());
        return -1;
    }

    memberTypeInfo = m->getTypeInfo();
    return 0;
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreParseListNode* args, bool runtime_check,
        ExceptionSink* xsink) const {
    assert(!args || args->empty() || args->size() == 1);
    ValueEvalOptimizedRefHolder a(args && !args->empty() ? args->get(0) : QoreValue(), xsink);
    if (*xsink)
        return nullptr;

    const QoreHashNode* init = nullptr;
    if (a->getType() != NT_NOTHING) {
        if (runtime_check && a->getType() != NT_HASH) {
            xsink->raiseException("HASHDECL-INIT-ERROR", "hashdecl '%s' hash initializer value must be a hash; got type '%s' instead", name.c_str(), a->getTypeName());
            return nullptr;
        }

        init = a->get<const QoreHashNode>();
    }

    return newHash(init, runtime_check, xsink);
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreParseListNode* args, bool runtime_check,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) const {
    assert(!args || args->empty() || args->size() == 1);
    ValueEvalOptimizedRefHolder a(args && !args->empty() ? args->get(0) : QoreValue(), xsink);
    if (*xsink)
        return nullptr;

    const QoreHashNode* init = nullptr;
    if (a->getType() != NT_NOTHING) {
        if (runtime_check && a->getType() != NT_HASH) {
            xsink->raiseException("HASHDECL-INIT-ERROR", "hashdecl '%s' hash initializer value must be a hash; got type '%s' instead", name.c_str(), a->getTypeName());
            return nullptr;
        }

        init = a->get<const QoreHashNode>();
    }

    return newHash(init, runtime_check, xsink, policy);
}

//! calls \a f with a copy of \a init, the initializer of a typed hash that weak references designate
template <typename F>
static QORE_INTERN_NOINLINE __attribute__((cold)) QoreHashNode* with_designated_init(const QoreHashNode* init,
        ExceptionSink* xsink, F&& f) {
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> copy(init, xsink);
    return f(*copy);
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreHashNode* init, bool runtime_check, ExceptionSink* xsink,
        QoreHashNode* rv) const {
    // the initializer is read more than once, and conversions and default values can run code meanwhile; the copy is
    // made in a function of its own, as this function recurses with the nesting of the value (qore#9670)
    if (init && qore_hash_private::get(*init)->isDesignated()) [[unlikely]] {
        return with_designated_init(init, xsink, [&](const QoreHashNode* init_copy) {
            return newHash(init_copy, runtime_check, xsink, rv);
        });
    }
    if (runtime_check) {
        ConstHashIterator i(init);
        while (i.next()) {
            if (!findMember(i.getKey())) {
                xsink->raiseException("HASHDECL-INIT-ERROR", "hashdecl '%s' hash initializer value contains unknown key '%s'", name.c_str(), i.getKey());
                return nullptr;
            }
        }
    }

    ReferenceHolder<QoreHashNode> h(xsink);
    if (rv) {
        qore_hash_private::get(*rv)->setHashDecl(thd);
        // An in-place target is borrowed; failed member initialization must not consume its owner's reference.
        h = rv->hashRefSelf();
    } else {
        h = qore_hash_private::newHashDecl(thd);
    }
    initHash(*h, init, xsink);
    return *xsink ? nullptr : h.release();
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreHashNode* init, const QoreHashNode* overrides,
        bool runtime_check, ExceptionSink* xsink) const {
    return newHashWithOverridesImpl<false>(init, overrides, runtime_check, xsink, {});
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreHashNode* init, const QoreHashNode* overrides,
        bool runtime_check, ExceptionSink* xsink, LexicalSemanticPolicy policy) const {
    return newHashWithOverridesImpl<true>(init, overrides, runtime_check, xsink, policy);
}

template <bool Lexical>
QoreHashNode* typed_hash_decl_private::newHashWithOverridesImpl(const QoreHashNode* init,
        const QoreHashNode* overrides, bool runtime_check, ExceptionSink* xsink, LexicalSemanticPolicy policy) const {
    // the initializer is read more than once, and conversions and default values can run code meanwhile (qore#9670)
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> init_copy(init, xsink);
    init = *init_copy;
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> overrides_copy(overrides, xsink);
    overrides = *overrides_copy;
    if (runtime_check) {
        for (const QoreHashNode* source : {init, overrides}) {
            ConstHashIterator i(source);
            size_t key_count = 0;
            while (i.next()) {
                if (++key_count % 100 == 0
                        && qore_check_cancel(xsink, "typed hash override initializer validation")) {
                    return nullptr;
                }
                if (!findMember(i.getKey())) {
                    xsink->raiseException("HASHDECL-INIT-ERROR",
                        "hashdecl '%s' hash initializer value contains unknown key '%s'", name.c_str(), i.getKey());
                    return nullptr;
                }
            }
        }
    }

    ReferenceHolder<QoreHashNode> h(qore_hash_private::newHashDecl(thd), xsink);
    if constexpr (Lexical) {
        QoreDeclaringProgramHelper src_pgm_helper;
        bool entered = false;
        if (parentHashDecl && needsInitEntry()) {
            if (enterSourcePrograms(src_pgm_helper, init, overrides, xsink)) {
                xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
                return nullptr;
            }
            entered = true;
        }
        if (initHashIntern(*h, init, overrides, xsink, policy, entered)) {
            if (*xsink) {
                xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
            }
            return nullptr;
        }
    } else {
        initHash(*h, init, overrides, xsink);
    }
    return *xsink ? nullptr : h.release();
}

QoreHashNode* typed_hash_decl_private::newHashFromTemporary(QoreHashNode* init, bool runtime_check,
        ExceptionSink* xsink, bool values_prechecked, bool layout_prechecked) const {
    // a hash that weak references designate is not given a type in place: they can change it meanwhile (qore#9670);
    // they are tested before the count (see q_apply_no_narrow_hash_type())
    if (!init || qore_hash_private::weakShared(*init) || !init->is_unique()) {
        return newHash(init, runtime_check, xsink);
    }

    if (runtime_check) {
        ConstHashIterator i(init);
        size_t key_count = 0;
        while (i.next()) {
            if (key_count++ && !(key_count % 100)
                    && qore_check_cancel(xsink,
                        "temporary hashdecl initializer validation")) {
                return nullptr;
            }
            if (!findMember(i.getKey())) {
                xsink->raiseException("HASHDECL-INIT-ERROR",
                    "hashdecl '%s' hash initializer value contains unknown key '%s'",
                    name.c_str(), i.getKey());
                return nullptr;
            }
        }
    }

    assert(!layout_prechecked || !unfinished);
    if (!layout_prechecked
            && initHashInPlace(init, xsink, values_prechecked)) {
        return nullptr;
    }
    qore_hash_private::get(*init)->setHashDecl(thd);
    return static_cast<QoreHashNode*>(init->refSelf());
}

bool typed_hash_decl_private::matchesLiteralMemberOrder(
        const std::vector<std::string>& keys) const {
    if (parentHashDecl || unfinished || keys.size() != members.size()) {
        return false;
    }
    size_t offset = 0;
    size_t member_count = 0;
    for (const auto& member : members.member_list) {
        if (++member_count % 100 == 0
                && qore_check_cancel(nullptr,
                    "hashdecl literal member order analysis")) {
            return false;
        }
        if (keys[offset] != member.first) {
            return false;
        }
        ++offset;
    }
    return true;
}

int typed_hash_decl_private::getDirectMemberOffset(const char* key) const {
    if (!key || parentHashDecl || unfinished) {
        return -1;
    }
    int offset = 0;
    for (const auto& member : members.member_list) {
        if (offset && !(offset % 100)
                && qore_check_cancel(nullptr,
                    "hashdecl direct member offset analysis")) {
            return -1;
        }
        if (!strcmp(member.first, key)) {
            return offset;
        }
        ++offset;
    }
    return -1;
}

QoreHashNode* typed_hash_decl_private::newHashFromType(const QoreHashNode* init, ExceptionSink* xsink) const {
    // the initializer is read more than once, and conversions and default values can run code meanwhile; the copy is
    // made in a function of its own, as this function recurses with the nesting of the value (qore#9670)
    if (init && qore_hash_private::get(*init)->isDesignated()) [[unlikely]] {
        return with_designated_init(init, xsink, [&](const QoreHashNode* init_copy) {
            return newHashFromType(init_copy, xsink);
        });
    }
    QoreDeclaringProgramHelper src_pgm_helper;
    if (enterSourceProgramsForApi(src_pgm_helper, init, nullptr, xsink)) {
        if (xsink && *xsink) {
            xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
        }
        return nullptr;
    }
    return newHash(init, true, xsink);
}

QoreHashNode* typed_hash_decl_private::newHashFromType(const QoreHashNode* init, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) const {
    // the initializer is read more than once, and conversions and default values can run code meanwhile; the copy is
    // made in a function of its own, as this function recurses with the nesting of the value (qore#9670)
    if (init && qore_hash_private::get(*init)->isDesignated()) [[unlikely]] {
        return with_designated_init(init, xsink, [&](const QoreHashNode* init_copy) {
            return newHashFromType(init_copy, xsink, policy);
        });
    }
    // Like the canonical API entry, keep every declaring Program before evaluating any default initializer.
    QoreDeclaringProgramHelper src_pgm_helper;
    if (enterSourceProgramsForApi(src_pgm_helper, init, nullptr, xsink)) {
        if (xsink && *xsink) {
            xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
        }
        return nullptr;
    }
    return newHash(init, true, xsink, policy);
}

QoreHashNode* typed_hash_decl_private::newHash(const QoreHashNode* init, bool runtime_check, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) const {
    // the initializer is read more than once, and conversions and default values can run code meanwhile; the copy is
    // made in a function of its own, as this function recurses with the nesting of the value (qore#9670)
    if (init && qore_hash_private::get(*init)->isDesignated()) [[unlikely]] {
        return with_designated_init(init, xsink, [&](const QoreHashNode* init_copy) {
            return newHash(init_copy, runtime_check, xsink, policy);
        });
    }
    ConstHashIterator i(init);
    size_t count = 0;
    while (runtime_check && i.next()) {
        if (++count % 100 == 0 && qore_check_cancel(xsink, "typed hash initializer key validation")) {
            return nullptr;
        }
        if (!findMember(i.getKey())) {
            if (xsink) {
                xsink->raiseException("HASHDECL-INIT-ERROR",
                    "hashdecl '%s' hash initializer value contains unknown key '%s'", name.c_str(), i.getKey());
            }
            return nullptr;
        }
    }
    ReferenceHolder<QoreHashNode> h(qore_hash_private::newHashDecl(thd), xsink);
    QoreDeclaringProgramHelper src_pgm_helper;
    bool entered = false;
    if (parentHashDecl && needsInitEntry()) {
        if (enterSourcePrograms(src_pgm_helper, init, nullptr, xsink)) {
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
            }
            return nullptr;
        }
        entered = true;
    }
    int rc = initHashIntern(*h, init, nullptr, xsink, policy, entered);
    if (rc && xsink && *xsink) {
        xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
    }
    return rc || (xsink && *xsink) ? nullptr : h.release();
}

int typed_hash_decl_private::enterSourcePrograms(QoreDeclaringProgramHelper& h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink) const {
    // the code of the current Program can run: its hashdecls need nothing
    QoreProgram* current_pgm = ::getProgram();
    // the members of a parent hashdecl are initialized with the code of the parent's Program
    for (const typed_hash_decl_private* hd = this; hd;
            hd = hd->parentHashDecl ? get(*hd->parentHashDecl) : nullptr) {
        if (!hd->src_pgm || !hd->hasCodeInit()
                || (hd->src_pgm == current_pgm && current_pgm->getProgramId() == hd->src_pgm_id)) {
            continue;
        }
        if (hd->enterSourceProgramForInitSlow(h, init, overrides, xsink)) {
            return -1;
        }
    }
    return 0;
}

int typed_hash_decl_private::initHashChecked(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, bool in_place, bool values_prechecked, ExceptionSink* xsink) const {
    // When there is a parent hashdecl, keep all declaring Programs up front so a deleted child Program fails
    // before any parent initializer runs (qore#9404). When there is no parent, runInSourceProgram() enters this
    // hashdecl's declaring Program once, avoiding a duplicate QoreDeclaringProgramHelper::enter() + member scan.
    QoreDeclaringProgramHelper src_pgm_helper;
    bool entered = false;
    if (parentHashDecl && needsInitEntry()) {
        if (enterSourcePrograms(src_pgm_helper, in_place ? h : init, overrides, xsink)) {
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
            }
            return -1;
        }
        entered = true;
    }
    return in_place
        ? initHashInPlaceDirect(h, xsink, values_prechecked, entered)
        : initHashDirect(h, init, overrides, xsink, entered);
}

int typed_hash_decl_private::initHashDirect(QoreHashNode* h, const QoreHashNode* init, ExceptionSink* xsink) const {
    int rc = initHashIntern(h, init, xsink);
    // xsink may be nullptr when being executed in a try block
    // only annotate if initHashIntern actually failed; xsink may have pre-existing exceptions
    if (rc && xsink && *xsink) {
        xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
    }
    return rc;
}

int typed_hash_decl_private::initHashDirect(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink, bool source_programs_entered) const {
    int rc = initHashIntern(h, init, overrides, xsink, source_programs_entered);
    if (rc && xsink && *xsink) {
        xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
    }
    return rc;
}

int typed_hash_decl_private::initHashInPlaceDirect(QoreHashNode* h, ExceptionSink* xsink,
        bool values_prechecked, bool source_programs_entered) const {
    int rc = initHashInternInPlace(h, xsink, values_prechecked, source_programs_entered);
    if (rc && xsink && *xsink) {
        xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
    }
    return rc;
}

int typed_hash_decl_private::enterSourceProgramForInitSlow(QoreDeclaringProgramHelper& h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink) const {
    assert(src_pgm);
    // a member whose initializer is code and that the hashes given do not set is initialized with that code
    bool needed = false;
    if (!init && !overrides) {
        needed = true;
    } else {
        size_t member_count = 0;
        for (const char* key : getCodeInitMembers()) {
            if (++member_count % 100 == 0 && qore_check_cancel(xsink, "typed hash initialization")) {
                return -1;
            }
            if ((overrides && qore_hash_private::get(*overrides)->existsKey(key))
                    || (init && qore_hash_private::get(*init)->existsKey(key))) {
                continue;
            }
            needed = true;
            break;
        }
    }
    if (!needed) {
        return 0;
    }
    // tested before the Program is entered: entering it can wait (qore#9670)
    if (qore_conversion_code_refused()) [[unlikely]] {
        return qore_refuse_conversion_code(xsink);
    }
    if (enterSourceProgram(h, xsink)) {
        // the caller describes an exception raised in its sink (see initHash())
        if (!xsink) {
            // the hash is created with no sink when Qore fills it itself (see initHashIntern()): the exception is
            // reported as unhandled when the local sink is destroyed
            ExceptionSink local_xsink;
            QoreDeclaringProgramHelper::raiseDeleted(src_pgm_id, &local_xsink);
            local_xsink.appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
        }
        return -1;
    }
    return 0;
}

int typed_hash_decl_private::initHashIntern(QoreHashNode* h, const QoreHashNode* init, ExceptionSink* xsink) const {
    return initHashIntern(h, init, nullptr, xsink, false);
}

QORE_INTERN_ALWAYS_INLINE int typed_hash_decl_private::checkInitCall(ExceptionSink* xsink, bool in_call) const {
    if (unfinished) [[unlikely]] {
        return raiseUnfinished(xsink);
    }
    if (!xsink) {
        return 0;
    }
    // all check the stack; a hash whose members are code, its own or a parent's, counts as one call for the limits of
    // the sandbox, and not also as a container of a nested value, which could refuse what the calls after a limit are
    // for
    if (!in_call) {
        if (hasCodeInit()) {
            return check_user_call(xsink);
        }
        // a parent makes the check of the call
        if (!parentHasCodeInit()) {
            return q_check_stack(xsink);
        }
    }
    return check_stack(xsink);
}

int typed_hash_decl_private::initHashIntern(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink, bool source_programs_entered,
        bool in_call) const {
    return initHashInternImpl<false>(h, init, overrides, xsink, {}, source_programs_entered, in_call);
}

int typed_hash_decl_private::initHashIntern(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink, LexicalSemanticPolicy policy,
        bool source_programs_entered, bool in_call) const {
    return initHashInternImpl<true>(h, init, overrides, xsink, policy, source_programs_entered, in_call);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int typed_hash_decl_private::initHashInternImpl(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink, LexicalSemanticPolicy policy,
        bool source_programs_entered, bool in_call) const {
    if (checkInitCall(xsink, in_call)) {
        return -1;
    }

    // Initialize parent members first
    if (parentHashDecl) {
        int rc;
        bool parent_in_call = in_call || hasCodeInit();
        if constexpr (Lexical) {
            rc = get(*parentHashDecl)->initHashIntern(h, init, overrides, xsink, policy, source_programs_entered,
                parent_in_call);
        } else {
            rc = get(*parentHashDecl)->initHashIntern(h, init, overrides, xsink, source_programs_entered,
                parent_in_call);
        }
        if (rc) {
            return -1;
        }
    }

    // the member initializers that are code are the code of the Program that declared the hashdecl: they run in it
    // when the hash is created by the code of another Program (qore#9153); each parent's run in its own Program, which
    // its own call above enters from the code that creates the hash
    if (src_pgm && hasCodeInit() && !inSourceProgram()) [[unlikely]] {
        // only if an initializer that is code is evaluated: a member that the hashes given set is not initialized
        if ((!init && !overrides) || codeInitNeeded([init, overrides] (const char* key) {
                    return (overrides && qore_hash_private::get(*overrides)->existsKey(key))
                        || (init && qore_hash_private::get(*init)->existsKey(key));
                })) {
            return runInSourceProgram(xsink, source_programs_entered, [&] () {
                return initMembersImpl<Lexical>(h, init, overrides, xsink, policy);
            });
        }
    }
    return initMembersImpl<Lexical>(h, init, overrides, xsink, policy);
}

#ifdef DEBUG
std::atomic<int> qore_dbg_code_init_lists_invalidated{0};
#endif

QORE_INTERN_NOINLINE const std::vector<const char*>& typed_hash_decl_private::makeCodeInitMembers() const {
    std::lock_guard<QoreForkSafeMutex> lg(code_init_members_lock);
    if (const CodeInitMembers* made = code_init_members.load(std::memory_order_relaxed)) {
        return made->names;
    }
    std::unique_ptr<CodeInitMembers> l(new CodeInitMembers{{}, code_init_lists.load(std::memory_order_relaxed)});
    for (const auto& i : members.member_list) {
        if (i.second && i.second->initIsCode()) {
            l->names.push_back(i.first);
        }
    }
#ifdef DEBUG
    qore_dbg_prepare_point("hashdecl_code_init");
#endif
    const CodeInitMembers* rv = l.release();
    code_init_lists.store(rv, std::memory_order_release);
    code_init_members.store(rv, std::memory_order_release);
    return rv->names;
}

bool typed_hash_decl_private::inSourceProgram() const {
    const QoreProgram* current = runtime_get_program_with_current_options(rc_get_tls_ref());
    return current == src_pgm && current->getProgramId() == src_pgm_id;
}

template <typename HasMember>
QORE_INTERN_ALWAYS_INLINE bool typed_hash_decl_private::codeInitNeeded(HasMember has_member) const {
    for (const char* key : getCodeInitMembers()) {
        if (!has_member(key)) {
            return true;
        }
    }
    return false;
}

template <typename Init>
QORE_INTERN_NOINLINE int typed_hash_decl_private::runInSourceProgram(ExceptionSink* xsink,
        bool source_program_entered, Init init) const {
    // tested before the Program is entered: entering it can wait (qore#9670)
    if (qore_conversion_code_refused()) [[unlikely]] {
        return qore_refuse_conversion_code(xsink);
    }
    // the hash is created with no sink when Qore fills it itself (see initHashIntern()): an exception is then reported
    // as unhandled when the local sink is destroyed, after the Program has been left
    std::optional<ExceptionSink> local_xsink;
    ExceptionSink* sink = xsink ? xsink : &local_xsink.emplace();
    auto describe_local = [&]() {
        if (!xsink && *local_xsink) {
            local_xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
        }
    };
    // the Program is kept while the initializers run, and entered as a call of its code
    QoreDeclaringProgramHelper src_pgm_helper;
    if (!source_program_entered && enterSourceProgram(src_pgm_helper, sink)) {
        describe_local();
        return -1;
    }
    QoreMemberInitProgramHolder entry;
    if (qore_enter_program_for_member_init_checked(entry, src_pgm, sink)) {
        describe_local();
        return -1;
    }
    return init();
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int typed_hash_decl_private::initMembersImpl(QoreHashNode* h, const QoreHashNode* init,
        const QoreHashNode* overrides, ExceptionSink* xsink, LexicalSemanticPolicy policy) const {
    size_t member_count = 0;
    for (auto& i : members.member_list) {
        if (++member_count % 100 == 0
                && qore_check_cancel(xsink, "typed hash initialization")) {
            return -1;
        }
        // First try the override hash, then the base initializer.
        bool initialized = false;
        for (const QoreHashNode* source : {overrides, init}) {
            if (!source) {
                continue;
            }
            const qore_hash_private* hi = qore_hash_private::get(*source);
            bool exists;
            ValueHolder val(hi->getReferencedKeyValueIntern(i.first, exists), xsink);
            if (exists) {
                // the outcome must reflect only this type check; see ScopedTypeCheckSink.  Without this a caller
                // reusing a long-lived sink gets an unpopulated hashdecl with no failure of its own
                ScopedTypeCheckSink ts(xsink);
                if constexpr (Lexical) {
                    QoreTypeInfo::acceptInputKey(i.second->getTypeInfo(), i.first, *val, *ts, policy);
                } else {
                    QoreTypeInfo::acceptInputKey(i.second->getTypeInfo(), i.first, *val, *ts);
                }
                if (ts.raised()) {
                    return -1;
                }
                qore_hash_private* h_priv = qore_hash_private::get(*h);
                QoreValue& v = h_priv->getValueRef(i.first);
                assert(v.isNothing());
                v = val.release();
                // issue #3481: maintain DGC counts
                if (needs_scan(v)) {
                    h_priv->incScanCount(1);
                }
                // the hash is a new owner of a list or hash that it shares with the initializer, which this store
                // does not test (qore#7342); it is recorded (qore#9615)
                qore_weak_source_share(v);
                initialized = true;
                break;
            }
        }

        if (initialized) {
            continue;
        }

        if (!i.second) {
            continue;
        }

        if (i.second->exp) {
            // no code runs with the lock of the changes through weak references held: a store converts its operand
            // without it (qore#9670)
            if (qore_conversion_code_refused() && i.second->initIsCode()) [[unlikely]] {
                return qore_refuse_conversion_code(xsink);
            }
            // the probes of the store are suspended for the code of an initializer only: the value of a constant one is
            // converted for the member's type as any other value of the store
            std::optional<QoreConversionCodeScope> code_scope;
            if (qore_conversion_probe && i.second->initIsCode()) [[unlikely]] {
                code_scope.emplace();
            }
            qore_hash_private* h_priv = qore_hash_private::get(*h);
            QoreValue& v = h_priv->getValueRef(i.first);
            assert(v.isNothing());

            // the caller can give no sink, as QoreHashNode(hd, nullptr) does for the builtin hashdecls that Qore
            // fills itself (CallStackInfo for a new exception, for example): the initializer is then evaluated with a
            // local sink, and an exception that it raises is reported as unhandled when the local sink is destroyed.
            // The local sink is created only here, so that the initialization of a hashdecl without initializers
            // (such as CallStackInfo while a stack limit exception is raised) runs no stack check of its own.
            std::optional<ExceptionSink> local_xsink;
            ExceptionSink* sink = xsink ? xsink : &local_xsink.emplace();
            // describes an exception that has no caller sink to be described in (see initHash())
            auto describe_local = [&]() {
                if (!xsink && *local_xsink) {
                    local_xsink->appendLastDescription(" (while initializing hashdecl '%s')", name.c_str());
                }
            };
            // the initializer is evaluated as a statement of its own: a value that it reads or creates is not a
            // temporary of the statement that creates the hash (see design/temporary-lifetime.md); in an
            // instantiation of a generic hashdecl, with its type as the receiver (qore#6240)
            if (enumMemberValueRefusesInit(*i.second, sink)) [[unlikely]] {
                describe_local();
                return -1;
            }
            HashDeclDefaultReceiverHelper receiver_helper(*i.second);
            ++q_user_code_runs;
            QoreUncheckedConversionHelper checked(false);
            QoreScopedEvalHolder val(i.second->exp, true, sink);
            checked.restore();
            if (*sink) {
                describe_local();
                return -1;
            }

            // ensure the value is referenced before type acceptance, since the accept handler
            // may discard the old value during type conversion; this includes complex type
            // handling (e.g. list<string> from list, hash<string, int> from hash) where
            // acceptInputComplexList/Hash creates a copy and discards the original, not just
            // explicit filter maps
            val.ensureReferencedValue();
            // see the acceptInputKey() call above
            {
                ScopedTypeCheckSink ts(sink);
                QoreTypeInfo::acceptInputMember(i.second->getInitializerTypeInfo(), i.first, *val, *ts);
                if (ts.raised()) {
                    describe_local();
                    return -1;
                }
            }

            v = val.takeReferencedValue();
            // issue #3481: maintain DGC counts
            if (needs_scan(v)) {
                h_priv->incScanCount(1);
            }
            // the hash is a new owner of a list or hash that the default value expression gives it, which this store
            // does not test (qore#7342); it is recorded (qore#9615)
            qore_weak_source_share(v);
        }
    }

    return 0;
}

int typed_hash_decl_private::initHashInternInPlace(QoreHashNode* h, ExceptionSink* xsink,
        bool values_prechecked, bool source_programs_entered, bool in_call) const {
    if (checkInitCall(xsink, in_call)) {
        return -1;
    }

    if (parentHashDecl
            && get(*parentHashDecl)->initHashInternInPlace(
                h, xsink, values_prechecked, source_programs_entered, in_call || hasCodeInit())) {
        return -1;
    }

    // the member initializers that are code run in the Program that declared the hashdecl, as when the hash is
    // initialized from another (see initHashInternImpl())
    if (src_pgm && hasCodeInit() && !inSourceProgram()) [[unlikely]] {
        const qore_hash_private* hp = qore_hash_private::get(*h);
        if (hp->empty() || codeInitNeeded([hp] (const char* key) { return hp->existsKey(key); })) {
            return runInSourceProgram(xsink, source_programs_entered,
                [&] () { return initMembersInPlace(h, xsink, values_prechecked); });
        }
    }
    return initMembersInPlace(h, xsink, values_prechecked);
}

int typed_hash_decl_private::initMembersInPlace(QoreHashNode* h, ExceptionSink* xsink, bool values_prechecked) const {
    // tested once for the hash: the initializers leave both as they are.  A hash that is made outside of a store runs
    // code without the scopes of one (qore#9670)
    if (qore_weak_lock_depth || qore_conversion_probe) [[unlikely]] {
        return initMembersInPlaceIntern<true>(h, xsink, values_prechecked);
    }
    return initMembersInPlaceIntern<false>(h, xsink, values_prechecked);
}

template <bool InStore>
int typed_hash_decl_private::initMembersInPlaceIntern(QoreHashNode* h, ExceptionSink* xsink,
        bool values_prechecked) const {
    qore_hash_private* hp = qore_hash_private::get(*h);
    // Match newHash()'s declaration-order iteration without reallocating members.
    auto move_member_to_back = [&](const char* key) {
        HashMember* member = hp->findMember(key);
        assert(member);
        hp->member_list.moveToBack(member);
    };
    size_t member_count = 0;
    for (auto& i : members.member_list) {
        if (member_count++ && !(member_count % 100)
                && qore_check_cancel(xsink,
                    "temporary hashdecl initialization")) {
            return -1;
        }
        if (values_prechecked && hp->findMember(i.first)) {
            move_member_to_back(i.first);
            continue;
        }
        bool exists;
        ValueHolder val(hp->swapKeyValueIfExists(
            i.first, QoreValue(), nullptr, exists), xsink);
        if (exists) {
            QoreTypeInfo::acceptInputKey(i.second->getTypeInfo(), i.first, *val, xsink);
            if (*xsink) {
                return -1;
            }
            [[maybe_unused]] QoreValue old = hp->swapKeyValue(i.first, val.release(), nullptr);
            assert(old.isNothing());
            move_member_to_back(i.first);
            continue;
        }

        if (!i.second || !i.second->exp) {
            continue;
        }

        // as in initMembersImpl() (qore#9670)
        [[maybe_unused]] std::conditional_t<InStore, std::optional<QoreConversionCodeScope>, std::monostate>
            code_scope;
        if constexpr (InStore) {
            if (i.second->initIsCode()) {
                if (qore_conversion_code_refused()) {
                    return qore_refuse_conversion_code(xsink);
                }
                code_scope.emplace();
            }
        }
        if (enumMemberValueRefusesInit(*i.second, xsink)) [[unlikely]] {
            return -1;
        }
        // the initializer is evaluated as a statement of its own (see design/temporary-lifetime.md); in an
        // instantiation of a generic hashdecl, with its type as the receiver (qore#6240)
        HashDeclDefaultReceiverHelper receiver_helper(*i.second);
        ++q_user_code_runs;
        QoreUncheckedConversionHelper checked(false);
        QoreScopedEvalHolder default_val(i.second->exp, true, xsink);
        checked.restore();
        if (*xsink) {
            return -1;
        }
        default_val.ensureReferencedValue();
        QoreTypeInfo::acceptInputMember(i.second->getInitializerTypeInfo(), i.first, *default_val, xsink);
        if (*xsink) {
            return -1;
        }

        [[maybe_unused]] QoreValue old = hp->swapKeyValue(i.first,
            default_val.takeReferencedValue(), nullptr);
        assert(old.isNothing());
        move_member_to_back(i.first);
    }

    return 0;
}

TypedHashDecl::TypedHashDecl(const char* name, const char* path)
        : priv(new typed_hash_decl_private(get_runtime_location(), name, path, this)) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);
}

TypedHashDecl::TypedHashDecl(typed_hash_decl_private* p) : priv(p) {
    assert(!priv->typeInfo);
    assert(!priv->orNothingTypeInfo);

    priv->typeInfo = new QoreHashDeclTypeInfo(this, priv->getName(), priv->getPath(), priv->instance_serial);
    priv->orNothingTypeInfo = new QoreHashDeclOrNothingTypeInfo(this, priv->getName(), priv->getPath(),
        priv->instance_serial);
}

TypedHashDecl::TypedHashDecl(const TypedHashDecl& old) : priv(new typed_hash_decl_private(*old.priv, this)) {
    assert(priv->typeInfo);
    assert(priv->orNothingTypeInfo);
}

__attribute__((noinline)) bool typed_hash_decl_private::derefLast() {
    assert(thd->priv == this);
    // a hashdecl whose types are still named is retired, not freed (issue #5790)
    QoreTypeOwnerRelease r = qore_type_owner_release_last(&type_owner, refs);
    if (r == QoreTypeOwnerRelease::Free) {
        delete thd;
    }
    return r != QoreTypeOwnerRelease::Referenced;
}

TypedHashDecl::~TypedHashDecl() {
    delete priv;
}

void TypedHashDecl::addMember(const char* name, const QoreTypeInfo* memberTypeInfo, QoreValue init_val) {
    priv->addMember(name, memberTypeInfo, init_val);
}

std::atomic<uint64_t> qore_runtime_hashdecl_count{0};

std::shared_ptr<std::atomic<uint64_t>> qore_program_runtime_hashdecl_counter(QoreProgram* pgm) {
    return pgm ? qore_program_private::get(*pgm)->getRuntimeHashDeclCounter() : nullptr;
}

int TypedHashDecl::addRuntimeMember(const char* name, const QoreTypeInfo* memberTypeInfo, ExceptionSink* xsink) {
    return priv->addRuntimeMember(name, memberTypeInfo, xsink);
}

TypedHashDecl* TypedHashDecl::createRuntime(const char* label) {
    // the identity is allocated here: no caller can make two declarations the same
    static std::atomic<uint64_t> serial{0};
    std::string path = "$runtime-hashdecl-" + std::to_string(++serial) + "::" + (label ? label : "");
    TypedHashDecl* thd = new TypedHashDecl(label ? label : "", path.c_str());
    thd->priv->markRuntime();
    return thd;
}

int TypedHashDecl::sealRuntime(ExceptionSink* xsink) {
    return priv->sealRuntime(xsink);
}

bool TypedHashDecl::isRuntime() const {
    return priv->isRuntime();
}

uint64_t TypedHashDecl::getRuntimeCount() {
    return qore_runtime_hashdecl_count;
}

uint64_t TypedHashDecl::getProgramRuntimeCount(const QoreProgram* pgm) {
    if (!pgm) {
        return 0;
    }
    return *qore_program_private::get(*const_cast<QoreProgram*>(pgm))->getRuntimeHashDeclCounter();
}

void TypedHashDecl::ref() const {
    priv->ref();
}

void TypedHashDecl::deref() const {
    const_cast<typed_hash_decl_private*>(priv)->deref();
}

const QoreTypeInfo* TypedHashDecl::getTypeInfo(bool or_nothing) const {
    return priv->getTypeInfo(or_nothing);
}

const char* TypedHashDecl::getName() const {
    return priv->getName();
}

bool TypedHashDecl::isSystem() const {
    return priv->isSystem();
}

bool TypedHashDecl::isPublic() const {
    return priv->isPublic();
}

const QoreExternalMemberBase* TypedHashDecl::findLocalMember(const char* name) const {
    return reinterpret_cast<const QoreExternalMemberBase*>(priv->findLocalMember(name));
}

const QoreExternalProgramLocation* TypedHashDecl::getSourceLocation() const {
    return reinterpret_cast<const QoreExternalProgramLocation*>(priv->getParseLocation());
}

QoreProgram* TypedHashDecl::getProgram() const {
    // read under the lock that is taken before the namespace is destroyed (qore#8591)
    QoreProgram* pgm = nullptr;
    priv->withNamespaceLocked([&pgm](const qore_ns_private& n) {
        pgm = n.getProgram();
    });
#ifdef DEBUG
    if (pgm) {
        // the Program has been read and is not retained (qore#8591)
        qore_decl_path_test_hook(getName(), 13);
    }
#endif
    return pgm;
}

QoreProgram* TypedHashDecl::getProgramDepRef() const {
    // the reference is taken under the lock that the namespace's destruction takes: the namespaces of a Program hold a
    // dependency reference to it until qore_program_private::del() has destroyed them (qore#8902), so a Program found
    // here has not been freed and cannot be until the caller releases the reference (qore#8591); a Program released
    // with the deref() that does not clear it keeps its namespaces and stays allocated
    QoreProgram* pgm = nullptr;
    priv->withNamespaceLocked([&pgm](const qore_ns_private& n) {
        pgm = n.getProgram();
        if (pgm) {
            pgm->depRef();
        }
    });
#ifdef DEBUG
    if (pgm) {
        // the Program has been read and is retained (qore#8591)
        qore_decl_path_test_hook(getName(), 13);
    }
#endif
    return pgm;
}

std::atomic<uint64_t> qore_decl_location_generation{0};

const char* qore_hashdecl_type_info_get_dynamic_path(const TypedHashDecl* hd, bool or_nothing) {
    if (!hd) {
        return nullptr;
    }
    return typed_hash_decl_private::get(*hd)->getDynamicTypeInfoPath(or_nothing);
}

void typed_hash_decl_private::setLocationPath(const std::string& ns_path) {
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

void typed_hash_decl_private::refreshParameterizedPath() const {
    assert(parameterized_base);
    std::lock_guard<QoreForkSafeMutex> lck(path_lock);
    if (dynamic_path_frozen.load(std::memory_order_acquire)) {
        return;
    }
    uint64_t cur_gen = qore_decl_location_generation.load(std::memory_order_acquire);
    if (path_generation.load(std::memory_order_relaxed) == cur_gen) {
        return;
    }
    const typed_hash_decl_private* base_priv = get(*parameterized_base);
    std::string new_path = make_parameterized_hashdecl_name(base_priv->getPath(), type_args, true);
    const std::string* cur_loc = location_path.load(std::memory_order_relaxed);
    const std::string& cur_str = cur_loc ? *cur_loc : path;
    if (new_path != cur_str) {
        std::unique_ptr<DynamicPath> p(new DynamicPath{new_path, "hash<" + new_path + ">", "*hash<" + new_path + ">",
            dynamic_paths});
        const DynamicPath* published = p.get();
        dynamic_paths = p.release();
        // the path that is compared above last: if a thread does not get there because it does not exist in this child
        // process of fork(), the next one publishes all three
        type_info_path.store(&published->type, std::memory_order_release);
        or_nothing_type_info_path.store(&published->or_nothing_type, std::memory_order_release);
        location_path.store(&published->decl, std::memory_order_release);
    }
    path_generation.store(cur_gen, std::memory_order_release);
}

void typed_hash_decl_private::freezeDynamicPath() const {
    std::lock_guard<QoreForkSafeMutex> lck(path_lock);
    dynamic_path_frozen.store(true, std::memory_order_release);
}

void typed_hash_decl_private::recordNamespaceInfoIntern(const qore_ns_private* n) {
    assert(n);
    n->getPath(ns_cell->ns_path);
    ns_cell->ns_visible = n->isExportedPath();
    ns_cell->has_ns_info = true;
}

void typed_hash_decl_private::updateNamespaceVisibilityOnDeleteIntern(const qore_ns_private* n) noexcept {
    assert(n);
    ns_cell->ns_visible = n->isExportedPath();
    ns_cell->has_ns_info = true;
}

bool typed_hash_decl_private::getNamespaceInfo(std::string& out_path, bool& visible) const {
    std::lock_guard<std::mutex> al(nsLock());
    if (const qore_ns_private* n = ns_cell->ns.load(std::memory_order_relaxed)) {
        n->getPath(out_path);
        visible = n->isExportedPath();
        return true;
    }
    if (!ns_cell->has_ns_info) {
        return false;
    }
    out_path = ns_cell->ns_path;
    visible = ns_cell->ns_visible;
    return true;
}

std::string TypedHashDecl::getNamespacePath(bool anchored) const {
    std::string path;
    // when called during construction, this is nullptr
    if (priv) {
        bool found = false;
        if (priv->hasNamespace()) {
#ifdef DEBUG
            qore_decl_path_test_hook(getName(), 9);
#endif
            // the path is read under the lock that is taken before the namespace is destroyed: no Program is entered,
            // and the thread can be one that Qore does not know (qore#8591)
            priv->withNamespaceLocked([&path, &found](const qore_ns_private& n) {
                n.getPath(path);
                found = true;
            });
        }
        if (!found) {
            found = priv->getStoredNamespacePath(path);
        }
        if (!path.empty()) {
            path += "::";
        }
        if (found && anchored) {
            path.insert(0, "::");
        }
        path += getName();
    }
    return path;
}

bool TypedHashDecl::equal(const TypedHashDecl* other) const {
    if (!other) {
        return false;
    }

    return other->priv->orig == priv->orig;
}

const char* TypedHashDecl::getModuleName() const {
    return priv->getModuleName();
}

const QoreNamespace* TypedHashDecl::getNamespace() const {
    // the wrapper is read under the lock that is taken before the namespace is destroyed (qore#8591)
    const QoreNamespace* rv = nullptr;
    priv->withNamespaceLocked([&rv](const qore_ns_private& n) {
        rv = n.ns;
    });
    return rv;
}

QoreHashNode* TypedHashDecl::doRuntimeCast(const QoreHashNode* h, ExceptionSink* xsink) const {
    auto policy = qore_get_native_semantic_policy();
    return policy.needsFilter() ? priv->newHashFromType(h, xsink, policy) : priv->newHashFromType(h, xsink);
}

QoreHashNode* TypedHashDecl::doRuntimeCastWithOverrides(const QoreHashNode* h, const QoreHashNode* overrides,
        ExceptionSink* xsink) const {
    // see doRuntimeCast()
    QoreDeclaringProgramHelper src_pgm_helper;
    if (priv->enterSourceProgramsForApi(src_pgm_helper, h, overrides, xsink)) {
        return nullptr;
    }
    auto policy = qore_get_native_semantic_policy();
    return policy.needsFilter() ? priv->newHash(h, overrides, true, xsink, policy)
        : priv->newHash(h, overrides, true, xsink);
}

const TypedHashDecl* TypedHashDecl::getParentHashDecl() const {
    return priv->getParentHashDecl();
}

bool TypedHashDecl::inheritsFrom(const TypedHashDecl* parent) const {
    if (!parent) {
        return false;
    }
    return priv->isDescendantOf(*typed_hash_decl_private::get(*parent));
}

void TypedHashDecl::setParent(const TypedHashDecl* parent) {
    priv->setParentHashDecl(parent);
}

TypedHashDeclHolder::~TypedHashDeclHolder() {
    if (thd) {
        typed_hash_decl_private::get(*thd)->deref();
    }
}

TypedHashDecl* TypedHashDeclHolder::operator=(TypedHashDecl* nhd) {
    if (thd)
        typed_hash_decl_private::get(*thd)->deref();
    return thd = nhd;
}

class typed_hash_decl_member_iterator : public PrivateMemberIteratorBase<HashDeclMemberMap, QoreExternalMemberBase> {
public:
    DLLLOCAL typed_hash_decl_member_iterator(const typed_hash_decl_private& obj)
            : PrivateMemberIteratorBase<HashDeclMemberMap, QoreExternalMemberBase>(obj.members.member_list) {
    }
};

TypedHashDeclMemberIterator::TypedHashDeclMemberIterator(const TypedHashDecl& thd) :
    priv(new typed_hash_decl_member_iterator(*typed_hash_decl_private::get(thd))) {
}

TypedHashDeclMemberIterator::~TypedHashDeclMemberIterator() {
    delete priv;
}

bool TypedHashDeclMemberIterator::next() {
    return priv->next();
}

const QoreExternalMemberBase& TypedHashDeclMemberIterator::getMember() const {
    return priv->getMember();
}

const char* TypedHashDeclMemberIterator::getName() const {
    return priv->getName();
}
