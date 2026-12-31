/*
    FunctionList.cpp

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
#include "qore/intern/FunctionList.h"
#include "qore/intern/QoreNamespaceIntern.h"

#include <cstring>

ResolvedCallReferenceNode* FunctionEntry::makeCallReference(const QoreProgramLocation* loc) const {
    LocalFunctionCallReferenceNode* ref = new LocalFunctionCallReferenceNode(loc, func);
    // the entry says which namespace the function is in, which names it in AOT code (\step() in namespace Other is
    // Other::step())
    ref->setFunctionEntry(this);
    return ref;
}

FunctionEntry* FunctionEntry::newModuleImport(const FunctionEntry& old, qore_ns_private* ns) {
    // the entry owns the function only once it has been made (qore#9292)
    SimpleRefHolder<QoreFunction> f(new QoreFunction(*old.getFunction(), PO_NO_SYSTEM_FUNC_VARIANTS));
    QORE_CLASS_COPY_FAULT_POINT();
    FunctionEntry* fe = new FunctionEntry(old.getName(), *f, ns);
    f.release();
    fe->setDeclSeq(old.getDeclSeq());
    return fe;
}

void FunctionList::mergeUserPublic(const FunctionList& src, qore_ns_private* ns, const FunctionList& target) {
    for (const auto& i : src) {
        if (!i.second->isUserPublic()) {
            continue;
        }

        // If an entry with this name already exists in the target, it's a benign
        // same-origin duplicate — scanMergeCommittedNamespace already accepted it
        // (same QoreFunction pointer or same from_module). Skip the copy to avoid
        // re-inserting the entry and to preserve the original's ownership/refcount.
        if (target.findNode(i.first) || findNode(i.first)) {
            continue;
        }
        FunctionEntry* fe = FunctionEntry::newModuleImport(*i.second, ns);
        assert(!fe->isUserPublic());
        // the entry is released if it cannot be added
        try {
            QORE_CLASS_COPY_FAULT_POINT();
            insert(fl_map_t::value_type(fe->getName(), fe));
        } catch (...) {
            fe->deref();
            throw;
        }
    }
}

void FunctionList::reserveMerged(const FunctionList& merged) {
    // an empty list takes the whole map (q_take_nodes())
    if (!empty()) {
        q_reserve_nodes(*static_cast<fl_map_t*>(this), merged.size());
    }
}

void FunctionList::takeMerged(FunctionList& merged) noexcept {
    q_take_nodes(*static_cast<fl_map_t*>(this), static_cast<fl_map_t&>(merged));
}

std::vector<FunctionEntry*> FunctionList::getEntriesInDeclarationOrder() const {
    return qore_decl_ordered<fl_map_t, FunctionEntry*>(*this, [](const FunctionEntry* fe) {
        return fe->getDeclSeq();
    });
}

FunctionList::FunctionList(const FunctionList& old, qore_ns_private* ns, const QoreParseOptions& po) {
    bool no_user = static_cast<bool>(po & PO_NO_INHERIT_USER_FUNC_VARIANTS);
    bool no_builtin = static_cast<bool>(po & PO_NO_SYSTEM_FUNC_VARIANTS);
    // adds an entry copied from \a old; the Program that the namespace is copied into does not export the public user
    // functions that it inherited, as it does not export the classes that it inherited (qore#9051): the entry is the
    // list's own.  The entry is released if it cannot be added
    auto add_inherited = [this](FunctionEntry* fe, const QoreFunction* f) {
        fe->inherited = f->hasUserPublic();
        try {
            QORE_CLASS_COPY_FAULT_POINT();
            insert(std::make_pair(fe->getName(), fe));
        } catch (...) {
            fe->deref();
            throw;
        }
    };
    // makes an entry that shares the given function with the entry that it is a copy of; the function is referenced
    // once the entry holds it, so that nothing is left referenced if the entry cannot be made
    auto new_shared_entry = [ns](const char* name, QoreFunction* f) -> FunctionEntry* {
        QORE_CLASS_COPY_FAULT_POINT();
        FunctionEntry* fe = new FunctionEntry(name, f, ns);
        f->ref();
        return fe;
    };
    // the destructor is not called if the constructor throws, so the entries added are released here
    try {
        for (fl_map_t::const_iterator i = old.begin(), e = old.end(); i != e; ++i) {
            QoreFunction* f = i->second->getFunction();
            // all user functions with all of their variants are shared for a debugger
            if (q_inherit_all_user_code && !f->hasBuiltin()) {
                if (no_user) {
                    continue;
                }
                FunctionEntry* fe = new_shared_entry(i->first, f);
                fe->setSharedUnowned(i->second->isSharedUnowned() || !i->second->getNamespace()->ownedByProgram());
                // both entries share the function (qore#7588)
                fe->setSharesFunction();
                i->second->setSharesFunction();
                fe->setDeclSeq(i->second->getDeclSeq());
                add_inherited(fe, f);
                continue;
            }
            if (f->allPrivate()) {
                continue;
            }
            if (!f->hasBuiltin()) {
                if (no_user || !f->hasUserPublic()) {
                    continue;
                }
            } else if (no_builtin && !f->hasUserPublic()) {
                continue;
            }

            // copy by reference if possible
            FunctionEntry* fe;
            if (!f->hasPrivate() && (!no_user || !f->hasUser()) && (!no_builtin || !f->hasBuiltin())
                && (f->getModuleName() || !get_module_context_name())) {
                fe = new_shared_entry(i->first, f);
                // a variant that a binary module adds to the function at run time is added to the namespaces that
                // share it (qore#7540)
                fe->setSharedUnowned(i->second->isSharedUnowned() || !i->second->getNamespace()->ownedByProgram());
                // both entries share the function (qore#7588)
                fe->setSharesFunction();
                i->second->setSharesFunction();
            } else {
                // otherwise we have to make a new function object with only the desired visible variants
                // pass po.getLo() until QoreFunction is migrated to QoreParseOptions
                QoreFunction* nf = new QoreFunction(*f, po.getLo());
                try {
                    QORE_CLASS_COPY_FAULT_POINT();
                    fe = new FunctionEntry(i->first, nf, ns);
                } catch (...) {
                    nf->deref();
                    throw;
                }
            }
            fe->setDeclSeq(i->second->getDeclSeq());
            add_inherited(fe, f);
        }
    } catch (...) {
        del();
        throw;
    }
}

void FunctionList::del() {
    for (auto& i : *this) {
        i.second->deref();
    }
    /*
    for (fl_map_t::iterator i = begin(), e = end(); i != e; ++i)
        delete i->second;
    */
    clear();
    assert(empty());
}

FunctionEntry* FunctionList::add(QoreFunction* func, qore_ns_private* ns) {
    QORE_TRACE("FunctionList::add()");
    assert(!findNode(func->getName()));

    FunctionEntry* n = new FunctionEntry(func, ns);
    insert(std::make_pair(func->getName(), n));
    return n;
}

FunctionEntry* FunctionList::addImported(QoreFunction* func, const char* name, qore_ns_private* ns) {
    SimpleRefHolder<QoreFunction> f(func);
    // the other Program can be deleted as soon as the function can be found here
    f->refImportedDecls();
    FunctionEntry* fe = new FunctionEntry(name, *f, ns);
    f.release();
    try {
        insert(fl_map_t::value_type(fe->getName(), fe));
    } catch (...) {
        fe->deref();
        throw;
    }
    return fe;
}

FunctionEntry* FunctionList::import(QoreFunction* func, qore_ns_private* ns) {
    QORE_TRACE("FunctionList::import()");
    assert(!findNode(func->getName()));

    // copy function entry for import and insert into map
    return addImported(new QoreFunction(*func, 0), func->getName(), ns);
}

FunctionEntry* FunctionList::import(const char* new_name, QoreFunction* func, qore_ns_private* ns, bool inject) {
    QORE_TRACE("FunctionList::import()");

    assert(!findNode(new_name));

    // copy function entry for import and insert into map
    return addImported(new QoreFunction(*func, 0, true, inject), new_name, ns);
}

FunctionEntry* FunctionList::findNode(const char* name, bool runtime) const {
    printd(5, "FunctionList::findNode(%s)\n", name);

    fl_map_t::const_iterator i = fl_map_t::find(name);
    if (i != end()) {
        if (runtime && i->second->getFunction()->committedEmpty()) {
            return nullptr;
        }

        return i->second;
    }
    return nullptr;
}

QoreFunction* FunctionList::find(const char* name, bool runtime) const {
    printd(5, "FunctionList::findFunction(%s) (QoreFunction)\n", name);

    fl_map_t::const_iterator i = fl_map_t::find(name);
    if (i != end())
        return i->second->getFunction(runtime);

    return nullptr;
}

QoreListNode* FunctionList::getList() {
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);

    for (fl_map_t::iterator i = begin(), e = end(); i != e; ++i) {
        l->push(new QoreStringNode(i->first), nullptr);
    }

    return l.release();
}

int FunctionList::parseInit() {
    int err = 0;
    // a copy of the entries: functions can be added meanwhile, which are initialized already
    std::vector<FunctionEntry*> entries;
    for (auto& i : *this) {
        // every commit comes here with all the functions of the namespace, and most of them are initialized
        if (!i.second->getFunction()->parseInitDone()) {
            entries.push_back(i.second);
        }
    }
    for (FunctionEntry* entry : entries) {
        if (entry->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void FunctionList::parseCommit() {
    // commit pending variants in all functions
    for (fl_map_t::iterator i = begin(), e = end(); i != e; ++i)
        i->second->parseCommit();
}

void FunctionList::parseRollback(std::vector<FunctionEntry*>& removed) {
    for (fl_map_t::iterator i = begin(), e = end(); i != e;) {
        if (i->second->parseRollback()) {
            removed.push_back(i->second);
            erase(i++);
            continue;
        }

        ++i;
    }
}

void FunctionList::parseRemove(const char* name) {
    fl_map_t::iterator i = fl_map_t::find(name);
    if (i != end()) {
        i->second->deref();
        erase(i);
    }
}

void FunctionList::assimilate(FunctionList& fl, qore_ns_private* ns,
        std::vector<std::string>* pending_names) {
    for (fl_map_t::iterator i = fl.begin(), e = fl.end(); i != e;) {
        fl_map_t::const_iterator li = fl_map_t::find(i->first);
        if (li == end()) {
            insert(fl_map_t::value_type(i->first, i->second));
            i->second->updateNs(ns);
            // track the new function name for rollback support
            if (pending_names) {
                pending_names->push_back(i->first);
            }
        } else {
            li->second->getFunction()->parseAssimilate(*(i->second->getFunction()));
            i->second->deref();
        }

        fl.erase(i++);
    }
}

void FunctionList::runtimeAssimilate(FunctionList& fl, qore_ns_private* ns) {
    for (fl_map_t::iterator i = fl.begin(), e = fl.end(); i != e;) {
        // a function that the namespace has is kept as it is, and the new one stays in the list of the namespace that
        // was added, which is kept with the namespace (qore_ns_private::runtimeAssimilate()): not the parse-time merge
        // (QoreFunction::parseAssimilate()), which raises a parse error for a variant that conflicts with the function
        // and reads the parse location of a user variant, which a builtin variant does not have (qore#7530)
        if (fl_map_t::find(i->first) != end()) {
            ++i;
            continue;
        }
        insert(fl_map_t::value_type(i->first, i->second));
        i->second->updateNs(ns);
        fl.erase(i++);
    }
}

int FunctionList::importSystemFunctions(const FunctionList& src, qore_ns_private* ns, ExceptionSink* xsink) {
    int cnt = 0;
    for (fl_map_t::const_iterator i = src.begin(), e = src.end(); i != e; ++i) {
        if (i->second->hasBuiltin()) {
            fl_map_t::const_iterator ci = fl_map_t::find(i->second->getName());
            if (ci != fl_map_t::end()) {
                // an injected function stays in place of the system function, as an injected class does; a function of
                // a binary module that the Program loaded itself, imported from the parent that has the module too, is
                // the function to import (qore#8863)
                if (ci->second->getFunction()->injected()
                    || qore_import_is_own_module_definition(i->second->getFunction()->getModuleName(),
                        ci->second->getFunction()->getModuleName())) {
                    continue;
                }
                xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system function %s::%s() due to an " \
                    "existing function without the injection flag set", ns->name.c_str(), ci->second->getName());
                break;
            }

            import(i->second->getFunction(), ns);
            ++cnt;
        }
    }
    return cnt;
}
