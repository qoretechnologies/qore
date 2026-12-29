/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    EnumList.cpp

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
#include "qore/intern/EnumList.h"
#include "qore/intern/QoreClassList.h"
#include "qore/intern/QoreNamespaceList.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/QoreNamespaceIntern.h"

#include <cassert>

void EnumList::remove(hm_qen_t::iterator i) {
    QoreEnumDecl* ed = i->second;
    hm.erase(i);
    auto* priv = qore_enum_decl_private::get(*ed);
    priv->namespaceDeleted(priv->getNamespace());
    priv->deref();
}

void EnumRedeclarationList::clear() {
    // the list is emptied first, so that it does not refer to an enum that is released
    std::vector<QoreEnumDecl*> old;
    old.swap(entries);
    for (QoreEnumDecl* ed : old) {
        qore_enum_decl_private* priv = qore_enum_decl_private::get(*ed);
        priv->namespaceDeleted(priv->getNamespace());
        priv->deref();
    }
}

void EnumList::deleteAll() {
    for (hm_qen_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i) {
        auto* priv = qore_enum_decl_private::get(*i->second);
        priv->namespaceDeleted(priv->getNamespace());
        priv->deref();
    }
    hm.clear();
}

EnumList::~EnumList() {
    deleteAll();
}

void EnumList::addInternal(QoreEnumDecl* ed) {
    assert(!find(ed->getName()));
    hm[ed->getName()] = ed;
}

int EnumList::add(QoreEnumDecl* ed) {
    // Ensure that enums always have a namespace set before adding to the namespace enum list
    assert(qore_enum_decl_private::get(*ed)->getNamespace());

    if (find(ed->getName())) {
        return -1;
    }

    hm[ed->getName()] = ed;
    return 0;
}

QoreEnumDecl* EnumList::find(const char* name) {
    hm_qen_t::iterator i = hm.find(name);
    return i != hm.end() ? i->second : nullptr;
}

const QoreEnumDecl* EnumList::find(const char* name) const {
    hm_qen_t::const_iterator i = hm.find(name);
    return i != hm.end() ? i->second : nullptr;
}

//! Adds a new copy of an enum to the list, which owns it; the copy is released if it cannot be added (qore#8772)
void EnumList::addCopy(QoreEnumDecl* ed) {
    try {
        QORE_CLASS_COPY_FAULT_POINT();
        addInternal(ed);
    } catch (...) {
        auto* priv = qore_enum_decl_private::get(*ed);
        priv->namespaceDeleted(priv->getNamespace());
        priv->deref();
        throw;
    }
}

EnumList::EnumList(const EnumList& old, const QoreParseOptions& po, qore_ns_private* ns) {
    // the destructor is not called if the constructor throws, so the enums added are released here (qore#8772)
    try {
        for (auto& i : old.hm) {
            if (!i.second->isSystem()) {
                // a user enum is a user constant: PO_NO_INHERIT_USER_CONSTANTS also keeps it out (qore#8910)
                // (the option wins over q_inherit_all_user_code, as it does for the constants)
                if ((po & (PO_NO_ENUM|PO_NO_INHERIT_USER_CONSTANTS))
                    || (!q_inherit_all_user_code && !qore_enum_decl_private::get(*i.second)->isPublic())) {
                    continue;
                }
            } else {
                if (po & PO_NO_ENUM) {
                    continue;
                }
            }

            QoreEnumDecl* ed = new QoreEnumDecl(*i.second);
            qore_enum_decl_private* p = qore_enum_decl_private::get(*ed);
            p->setNamespaceCopy(ns, *qore_enum_decl_private::get(*i.second));
            // the Program that the namespace is copied into does not export the public user enums that it
            // inherited, as it does not export the classes that it inherited (qore#8994); the copy is the list's own
            if (p->isUserPublic()) {
                p->setModuleImported();
            }
            addCopy(ed);
        }
    } catch (...) {
        deleteAll();
        throw;
    }
}

void EnumList::mergeUserPublic(const EnumList& old, qore_ns_private* ns, const EnumList& target) {
    for (auto& i : old.hm) {
        if (!qore_enum_decl_private::get(*i.second)->isUserPublic()) {
            continue;
        }

        if (target.find(i.first) || find(i.first)) {
            continue;
        }
        QoreEnumDecl* ed = new QoreEnumDecl(*i.second);
        qore_enum_decl_private* p = qore_enum_decl_private::get(*ed);
        p->setNamespace(ns);
        // the importing Program uses the enum but does not export it in turn
        p->setModuleImported();
        addCopy(ed);
    }
}

void EnumList::reserveMerged(const EnumList& merged) {
    // an empty list takes the whole map (q_take_nodes())
    if (!hm.empty()) {
        q_reserve_nodes(hm, merged.hm.size());
    }
}

void EnumList::takeMerged(EnumList& merged) noexcept {
    q_take_nodes(hm, merged.hm);
}

int EnumList::importSystemEnums(const EnumList& source, qore_ns_private* ns, ExceptionSink* xsink) {
    int cnt = 0;
    for (auto& i : source.hm) {
        if (!i.second->isSystem()) {
            continue;
        }
        hm_qen_t::const_iterator ci = hm.find(i.second->getName());
        if (ci != hm.end()) {
            // a Program can have the system enums already: no inheritance option keeps only them out of a Program, so
            // they are missing only if the Program was created without the whole tree of system namespaces
            if (ci->second->isSystem()) {
                continue;
            }
            xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system enum %s::%s due to the " \
                "presence of an existing enum with the same name in the target namespace", ns->name.c_str(),
                ci->second->getName());
            break;
        }
        QoreEnumDecl* ed = new QoreEnumDecl(*i.second);
        qore_enum_decl_private::get(*ed)->setNamespaceCopy(ns, *qore_enum_decl_private::get(*i.second));
        addCopy(ed);
        ++cnt;
    }
    return cnt;
}

int EnumList::parseInit() {
    int err = 0;
    for (auto& i : hm) {
        if (qore_enum_decl_private::get(*(i.second))->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void EnumList::reset() {
    deleteAll();
}

void EnumList::namespaceDeleted(const qore_ns_private* ns) {
    // Teardown must invalidate every back-pointer even when cancellation has been requested.
    for (auto& i : hm) {
        qore_enum_decl_private::get(*i.second)->namespaceDeleted(ns);
    }
}

void EnumList::assimilate(EnumList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names, std::vector<std::string>* pending_exports) {
    hm_qen_t::iterator i = n.hm.begin();
    while (i != n.hm.end()) {
        if (ns.classList.find(i->first)) {
            parse_error(*qore_enum_decl_private::get(*i->second)->getParseLocation(), "class '%s' has already " \
                "been defined in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else if (ns.hashDeclList.find(i->first)) {
            parse_error(*qore_enum_decl_private::get(*i->second)->getParseLocation(), "hashdecl '%s' has already " \
                "been defined in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else if (QoreEnumDecl* existing = ns.enumList.find(i->first)) {
            qore_enum_decl_private* existing_priv = qore_enum_decl_private::get(*existing);
            qore_enum_decl_private* new_priv = qore_enum_decl_private::get(*i->second);
            // A child Program can parse a user module that redeclares public API enums inherited from the parent
            // Program: the inherited enum is kept and the parsed declaration dropped, as given by
            // q_inherited_api_redeclaration() (#5331, qore#8948, qore#9136)
            QoreInheritedRedeclaration redecl = (ns.imported && existing_priv->isPublic() && new_priv->isPublic())
                ? q_inherited_api_redeclaration(existing_priv->getModuleName(), new_priv->getModuleName())
                : QoreInheritedRedeclaration::DUPLICATE;
            if (redecl == QoreInheritedRedeclaration::DUPLICATE) {
                parse_error(*new_priv->getParseLocation(), "enum '%s' has already been defined in namespace '%s'",
                    i->first, ns.name.c_str());
            } else if (redecl == QoreInheritedRedeclaration::KEEP_IF_EQUAL) {
                // the enum of another module: the redeclaration must have its base type and its members with their
                // values, in their order, or the code of the parse would use other values than the ones that it
                // declares (qore#9159).  Its values are expressions that are resolved and evaluated when the enums of
                // the parse are initialized, with the declarations of the whole parse (qore#9207), so it is kept in
                // the namespace until then and compared with the enum then
                // (qore_ns_private::parseCheckEnumRedeclarations()); the list takes the reference of this list
                ns.pending_enum_redecls.reserveOne();
                QoreEnumDecl* ed = i->second;
                n.hm.erase(i);
                new_priv->setNamespace(&ns);
                ns.pending_enum_redecls.add(ed);
                i = n.hm.begin();
                continue;
            } else if (redecl == QoreInheritedRedeclaration::KEEP_EXPORT) {
                // the Program declares the enum, so it exports the inherited one as its own from now on; the copy of
                // the enum is the Program's own.  The record for the rollback is allocated before the setting is
                // changed, so that the change is always recorded
                std::string export_name(i->first);
                if (pending_exports) {
                    q_reserve_one(*pending_exports);
                }
                if (existing_priv->setModuleImported(false) && pending_exports) {
                    pending_exports->push_back(std::move(export_name));
                }
            }
            n.remove(i);
        } else if (find(i->first)) {
            parse_error(*qore_enum_decl_private::get(*i->second)->getParseLocation(), "enum '%s' is already " \
                "pending in namespace '%s'", i->first, ns.name.c_str());
            n.remove(i);
        } else {
            // "move" data to new list
            hm[i->first] = i->second;
            qore_enum_decl_private::get(*(i->second))->setNamespace(&ns);
            // track the new enum name for rollback support
            if (pending_names) {
                pending_names->push_back(i->first);
            }
            n.hm.erase(i);
        }
        i = n.hm.begin();
    }
}

void EnumList::runtimeAssimilate(EnumList& n, qore_ns_private& ns) {
    // the enums that are added; one that conflicts with a declaration of the namespace stays in the list that is
    // merged, which is kept with the namespace that was added, as the other declarations of that namespace can use its
    // type (qore_ns_private::runtimeAssimilate(), qore#7530)
    std::vector<const char*> added;
    for (hm_qen_t::iterator i = n.hm.begin(), e = n.hm.end(); i != e; ++i) {
        if (!ns.classList.find(i->first) && !ns.hashDeclList.find(i->first) && !ns.enumList.find(i->first)
            && !find(i->first)) {
            added.push_back(i->first);
        }
    }
    for (const char* name : added) {
        hm_qen_t::iterator i = n.hm.find(name);
        assert(i != n.hm.end());
        QoreEnumDecl* ed = i->second;
        n.hm.erase(i);
        // "move" data to new list
        hm[ed->getName()] = ed;
        qore_enum_decl_private::get(*ed)->setNamespace(&ns);
    }
}

QoreHashNode* EnumList::getInfo() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    for (auto& i : hm) {
        ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), nullptr);
        const QoreEnumDecl* ed = i.second;

        // Add base type
        info->setKeyValue("base_type", new QoreStringNode(QoreTypeInfo::getName(ed->getBaseTypeInfo())), nullptr);

        // Add members
        ReferenceHolder<QoreHashNode> members(new QoreHashNode(autoTypeInfo), nullptr);
        QoreEnumMemberIterator mi(*ed);
        while (mi.next()) {
            members->setKeyValue(mi.getName(), mi.getValue().refSelf(), nullptr);
        }
        info->setKeyValue("members", members.release(), nullptr);

        rv->setKeyValue(i.first, info.release(), nullptr);
    }
    return rv.release();
}

bool EnumListIterator::isPublic() const {
    assert(started && i < v.size());
    return qore_enum_decl_private::get(*v[i].second)->isPublic();
}

bool EnumListIterator::isUserPublic() const {
    assert(started && i < v.size());
    return qore_enum_decl_private::get(*v[i].second)->isUserPublic();
}

bool ConstEnumListIterator::isPublic() const {
    assert(started && i < v.size());
    return qore_enum_decl_private::get(*v[i].second)->isPublic();
}

bool ConstEnumListIterator::isUserPublic() const {
    assert(started && i < v.size());
    return qore_enum_decl_private::get(*v[i].second)->isUserPublic();
}

std::vector<std::pair<const char*, QoreEnumDecl*>> EnumList::getInDeclarationOrder() const {
    std::vector<std::pair<const char*, QoreEnumDecl*>> v;
    v.reserve(hm.size());
    for (auto& i : hm) {
        v.emplace_back(i.first, i.second);
    }
    std::stable_sort(v.begin(), v.end(), [](const std::pair<const char*, QoreEnumDecl*>& a,
            const std::pair<const char*, QoreEnumDecl*>& b) {
        return qore_enum_decl_private::get(*a.second)->getDeclSeq()
            < qore_enum_decl_private::get(*b.second)->getDeclSeq();
    });
    return v;
}

void EnumList::parseTake(const char* name, std::vector<QoreEnumDecl*>& removed) {
    hm_qen_t::iterator i = hm.find(name);
    if (i != hm.end()) {
        removed.push_back(i->second);
        hm.erase(i);
    }
}
