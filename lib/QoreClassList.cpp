/*
    QoreClassList.cpp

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
#include "qore/intern/QoreClassList.h"
#include "qore/intern/HashDeclList.h"
#include "qore/intern/QoreNamespaceList.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/qore_var_rwlock_priv.h"

#include <cassert>

namespace {
//! Holds a copy of a class (QoreClass::copy()) until a class list takes it over, and releases it as a class list
//! releases a class if it is not taken over (the entry cannot be inserted: std::bad_alloc) (qore#7841)
/** The release runs while the exception unwinds: it allocates nothing, as its sink, made before the copies, is given
    (the release of the last references to the constants or the values of the class, if another Program released
    its own meanwhile, uses it)
*/
class ClassCopyHolder {
public:
    ClassCopyHolder(QoreClass* qc, ExceptionSink& xsink) : qc(qc), xsink(xsink) {
    }

    ~ClassCopyHolder() {
        if (qc) {
            qore_class_private::derefClass(*qc, true, false, true, &xsink);
        }
    }

    ClassCopyHolder(const ClassCopyHolder&) = delete;
    ClassCopyHolder& operator=(const ClassCopyHolder&) = delete;

    QoreClass* operator*() const {
        return qc;
    }

    //! the entry of the copy has been inserted in a class list, which releases it
    void release() {
        qc = nullptr;
    }

private:
    QoreClass* qc;
    ExceptionSink& xsink;
};
}

QoreClassList::QoreClassList(const QoreClassList& old, const QoreParseOptions& po, qore_ns_private* ns)
        : ns_const(false), ns_vars(false) {
    // the sink of the release of the copies if the copy fails, made before any copy, so that the release allocates
    // nothing while the exception unwinds (qore#7841)
    QORE_CLASS_COPY_FAULT_POINT();
    ExceptionSink xsink;
    // the destructor does not run if the constructor throws: the classes copied are released here
    try {
        copyFrom(old, po, xsink);
    } catch (...) {
        deleteAll(&xsink);
        throw;
    }
}

void QoreClassList::copyFrom(const QoreClassList& old, const QoreParseOptions& po, ExceptionSink& xsink) {
    for (hm_qc_t::const_iterator i = old.hm.begin(), e = old.hm.end(); i != e; ++i) {
        if (!i->second.cls->isSystem()) {
            //printd(5, "QoreClassList::QoreClassList() this: %p c: %p '%s' po & PO_NO_INHERIT_USER_CLASSES: %s
            //    pub: %s\n", this, i->second.cls, i->second.cls->getName(), po & PO_NO_INHERIT_USER_CLASSES ? "true": "false",
            //    qore_class_private::isPublic(*i->second.cls) ? "true": "false");
            if (po & PO_NO_INHERIT_USER_CLASSES
                || (!qore_class_private::isPublic(*i->second.cls) && !q_inherit_all_user_code)) {
                continue;
            }
        } else {
            if (po & PO_NO_INHERIT_SYSTEM_CLASSES) {
                continue;
            }
        }
        ClassCopyHolder qc(i->second.cls->copy(), xsink);
        // we cannot update the namespace in the class because classes are immutable; the class always points to the
        // original namespace
        // the list holds the copy once its entry is inserted, also if the rest of the addition fails
        cl_rec_t& rec = insertInternal(*qc, true);
        qc.release();
        finishInternal(rec, old.sharesVars(i->second));
    }
}

bool QoreClassList::sharesVars(const cl_rec_t& rec) const {
    // a Program created from a Program whose data is being cleared does not share the values, nor does a copy of an
    // entry that does not share them; the copy does not have a reference if the values have been released
    return !ns_vars && rec.vars;
}

QoreClassList::~QoreClassList() {
    deleteAll();
}

void QoreClassList::deleteAll(ExceptionSink* xsink) {
    for (auto& i : hm) {
        //printd(5, "QoreClassList::deleteAll() this: %p cls: '%s' %p priv: %p ns_const: %d ns_vars: %d\n", this,
        //  i.second.cls->getName(), i.second.cls, qore_class_private::get(*i.second.cls), ns_const, ns_vars);
        qore_class_private::derefClass(*i.second.cls, i.second.consts, i.second.vars, i.second.data, xsink);
    }
    hm.clear();
    ns_const = false;
    ns_vars = false;
}

void QoreClassList::releaseAdded(cl_rec_t& rec) {
    // each sink is made before the flag of the entry is cleared: if it cannot be made (std::bad_alloc), the entry still
    // holds the reference and the list releases it (qore#7840)
    if (ns_const && rec.consts) {
        QORE_CLASS_COPY_FAULT_POINT();
        ExceptionSink xsink;
        rec.consts = false;
        qore_class_private::get(*rec.cls)->clearConstants(&xsink);
    }
    if (ns_vars && rec.vars) {
        QORE_CLASS_COPY_FAULT_POINT();
        ExceptionSink xsink;
        rec.vars = false;
        qore_class_private::get(*rec.cls)->clear(&xsink);
    }
}

cl_rec_t& QoreClassList::insertInternal(QoreClass* oc, bool priv) {
    printd(5, "QCL::insertInternal() this: %p '%s' (%p)\n", this, oc->getName(), oc);

    assert(!find(oc->getName()));
    // the entry is inserted first, which can throw std::bad_alloc, so that a failed insertion leaves the copy with its
    // reference to the values (qore#7841); the entry then takes it over, which allocates nothing
    QORE_CLASS_COPY_FAULT_POINT();
    cl_rec_t& rec = hm.insert(hm_qc_t::value_type(oc->getName(), cl_rec_t(oc, priv, false))).first->second;
    rec.vars = qore_class_private::get(*oc)->takeWrapperVarRef(*oc);
    return rec;
}

void QoreClassList::finishInternal(cl_rec_t& rec, bool vars) {
    // the sink is made before the flag of the entry is cleared, as in releaseAdded(): if it cannot be made
    // (std::bad_alloc), the entry still holds the reference and the list releases it (qore#7841)
    if (rec.vars && !vars) {
        QORE_CLASS_COPY_FAULT_POINT();
        ExceptionSink xsink;
        rec.vars = false;
        qore_class_private::get(*rec.cls)->clear(&xsink);
    }
    releaseAdded(rec);
}

int QoreClassList::add(QoreClass* oc) {
    printd(5, "QCL::add() this: %p '%s' (%p)\n", this, oc->getName(), oc);

    if (find(oc->getName())) {
        return 1;
    }

    // the entry is inserted first, which can throw std::bad_alloc, and then takes over the reference to the values that
    // the class (or the copy) holds, so that a failed insertion leaves the class with it (qore#7840)
    cl_rec_t& rec = hm.insert(hm_qc_t::value_type(oc->getName(), cl_rec_t(oc, false, false))).first->second;
    rec.vars = qore_class_private::get(*oc)->takeWrapperVarRef(*oc);
    releaseAdded(rec);
    return 0;
}

QoreClassList::reserved_t QoreClassList::reserve() {
#ifdef HAVE_QORE_HASH_MAPX
    // the table must not grow when the entry is inserted
    hm.reserve(hm.size() + 1);
#endif
    // the node is allocated in a list of its own and taken out of it; its key is set when it is inserted
    hm_qc_t tmp;
    return tmp.extract(tmp.emplace("", cl_rec_t()).first);
}

void QoreClassList::addReserved(reserved_t&& entry, QoreClass* oc) {
    printd(5, "QCL::addReserved() this: %p '%s' (%p)\n", this, oc->getName(), oc);
    assert(!entry.empty());
    assert(!find(oc->getName()));
#ifdef HAVE_QORE_HASH_MAPX
    // reserve() made room for the entry, and nothing can be added to the list meanwhile
    assert(hm.size() + 1 <= hm.max_load_factor() * hm.bucket_count());
#endif
    entry.key() = oc->getName();
    entry.mapped() = cl_rec_t(oc, false, false);
    // inserting a node allocates nothing
    hm_qc_t::insert_return_type r = hm.insert(std::move(entry));
    assert(r.inserted);
    r.position->second.vars = qore_class_private::get(*oc)->takeWrapperVarRef(*oc);
}

const cl_rec_t* QoreClassList::findEntry(const char* name) const {
    hm_qc_t::const_iterator i = hm.find(name);
    return i != hm.end() ? &i->second : nullptr;
}

void QoreClassList::finishAdd(QoreClass& oc) {
    hm_qc_t::iterator i = hm.find(oc.getName());
    assert(i != hm.end() && i->second.cls == &oc);
    releaseAdded(i->second);
}

QoreClass* QoreClassList::find(const char* name) {
    hm_qc_t::iterator i = hm.find(name);
    return i != hm.end() ? i->second.cls : nullptr;
}

const QoreClass* QoreClassList::find(const char* name) const {
    hm_qc_t::const_iterator i = hm.find(name);
    return i != hm.end() ? i->second.cls : nullptr;
}

void QoreClassList::mergeUserPublic(const QoreClassList& old, const qore_ns_private* src, const QoreClassList& target,
        ExceptionSink& xsink) {
    // a class added to a list whose data has been released releases its references (see releaseAdded())
    ns_const = target.ns_const;
    ns_vars = target.ns_vars;
    for (hm_qc_t::const_iterator i = old.hm.begin(), e = old.hm.end(); i != e; ++i) {
        if (i->second.priv || !qore_class_private::isUserPublic(*i->second.cls)
                || (src && !src->isExportedClass(*i->second.cls))) {
            continue;
        }

        const QoreClass* qc = target.find(i->first);
        if (!qc) {
            qc = find(i->first);
        }
        if (qc) {
            // the class must be injected, already imported (same pointer), or a copy of the same
            // original class (same classID)
            assert(qore_class_private::injected(*qc)
                || qore_class_private::get(*qc) == qore_class_private::get(*i->second.cls)
                || qore_class_private::get(*qc)->classID == qore_class_private::get(*i->second.cls)->classID);
            continue;
        }

        ClassCopyHolder nc(i->second.cls->copy(), xsink);
        // we cannot update the namespace in the class because classes are immutable; the class always points to the
        // original namespace; a class added to a list whose values have been released does not share them
        cl_rec_t& rec = insertInternal(*nc, true);
        nc.release();
        finishInternal(rec, !ns_vars && old.sharesVars(i->second));
    }
}

void QoreClassList::takeMerged(QoreClassList& merged) noexcept {
    assert(merged.hm.empty() || (merged.ns_const == ns_const && merged.ns_vars == ns_vars));
    q_take_nodes(hm, merged.hm);
}

int QoreClassList::importSystemClasses(const QoreClassList& source, qore_ns_private* ns, ExceptionSink* xsink) {
    int cnt = 0;
    for (hm_qc_t::const_iterator i = source.hm.begin(), e = source.hm.end(); i != e; ++i) {
        if (i->second.cls->isSystem()) {
            hm_qc_t::const_iterator ci = hm.find(i->second.cls->getName());
            if (ci != hm.end()) {
                if (!qore_class_private::injected(*ci->second.cls)) {
                    // a class of a binary module that the Program loaded itself, imported from the parent that has
                    // the module too, is the class to import (qore#8863)
                    if (qore_import_is_own_module_definition(i->second.cls->getModuleName(),
                            ci->second.cls->getModuleName())) {
                        continue;
                    }
                    xsink->raiseException("IMPORT-SYSTEM-API-ERROR", "cannot import system class %s::%s due to the " \
                        "presence of an existing class without the injection flag set", ns->name.c_str(),
                        ci->second.cls->getName());
                    break;
                }
                continue;
            }
            //printd(5, "QoreClassList::importSystemClasses() this: %p importing %p %s::'%s'\n", this, i->second,
            //  ns->name.c_str(), i->second->getName());
            ClassCopyHolder qc(i->second.cls->copy(), *xsink);
            // we cannot update the namespace in the class because classes are immutable; the class always points to the
            // original namespace
            cl_rec_t& rec = insertInternal(*qc, true);
            qc.release();
            finishInternal(rec, !ns_vars && source.sharesVars(i->second));
            ++cnt;
        }
    }
    return cnt;
}

int QoreClassList::resolveCopy(ExceptionSink* xsink) {
    // all copies are checked before any is resolved (qore#7704)
    for (auto& i : hm) {
        if (qore_class_private::get(*i.second.cls)->checkResolveCopy(xsink)) {
            return -1;
        }
    }
    for (auto& i : hm) {
        qore_class_private::resolveCopy(*(i.second.cls));
    }
    return 0;
}

int QoreClassList::parseInit() {
    int err = 0;
    // the iterators stay valid when classes are added meanwhile, as hm_qc_t is a std::map
    for (auto& i : hm) {
        printd(5, "QoreClassList::parseInit() this: %p initializing %p '%s' (%s)\n", this, i.second.cls, i.first,
            i.second.cls->getName());

        if (qore_class_private::get(*(i.second.cls))->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void QoreClassList::parseResolveHierarchy() {
    for (auto& i : hm) {
        qore_class_private::get(*(i.second.cls))->parseResolveHierarchy();
    }
}

void QoreClassList::parseResolveClassMembers() {
    for (auto& i : hm) {
        qore_class_private::get(*(i.second.cls))->initializeMembers();
    }
}

void QoreClassList::parseResolveAbstract() {
    for (auto& i : hm) {
        qore_class_private::get(*(i.second.cls))->parseResolveAbstract();
    }
}

void QoreClassList::parseRollback(std::vector<QoreClass*>& changed) {
    for (auto& i : hm) {
        // the pending classes have been taken out, and a committed class cannot be changed; a class of an AOT object
        // that a compile loaded is committed with the source only: its values are released later
        if (qore_class_private::get(*i.second.cls)->has_new_user_changes) {
            changed.push_back(i.second.cls);
            continue;
        }
        qore_class_private::parseRollback(*(i.second.cls), nullptr);
    }
}

void QoreClassList::parseTake(const char* name, std::vector<cl_rec_t>& removed) {
    hm_qc_t::iterator i = hm.find(name);
    if (i != hm.end()) {
        removed.push_back(i->second);
        hm.erase(i);
    }
}

void QoreClassList::parseCommit() {
    for (auto& i : hm) {
        //printd(5, "QoreClassList::parseCommit() this: %p qc: %p '%s' pub: %d\n", this, i.second,
        //  i.second->getName(), qore_class_private::isPublic(*i.second));
        qore_class_private::parseCommit(*(i.second.cls));
    }
}

void QoreClassList::parseCommitRuntimeInit(ExceptionSink* xsink) {
    // the classes are listed first, by name, as an initializer can change this map (see
    // QoreNamespaceList::parseCommitRuntimeInit())
    std::vector<std::string> l;
    for (auto& i : hm) {
        if (qore_class_private::needsParseCommitRuntimeInit(*(i.second.cls))) {
            l.push_back(i.first);
        }
    }
    for (const std::string& name : l) {
        hm_qc_t::iterator i = hm.find(name.c_str());
        if (i != hm.end()) {
            qore_class_private::parseCommitRuntimeInit(*(i->second.cls), xsink);
        }
    }
}

void QoreClassList::reset() {
    deleteAll();
}

void QoreClassList::markSourceClosed(const QoreProgram* pgm) {
    for (auto& i : hm) {
        qore_class_private* qc = qore_class_private::get(*i.second.cls);
        // only the classes that the Program owns: a copy of a class of another Program keeps that Program
        if (qc->spgm.load(std::memory_order_acquire) == pgm) {
            qc->source_closed.store(true, std::memory_order_release);
        }
    }
}

void QoreClassList::namespaceDeleted(const qore_ns_private* ns) {
    for (auto& i : hm) {
        qore_class_private* qc = qore_class_private::get(*i.second.cls);
        // only the namespace that declared the class holds the wrapper that created it; a copy shared with another
        // Program does not touch the class, which the other Programs can use or release at the same time in other
        // threads
        if (i.second.cls == qc->cls) {
            qc->namespaceDeleted(ns);
        }
    }
}

bool QoreClassList::setExported(const char* name, bool exported) {
    hm_qc_t::iterator i = hm.find(name);
    if (i == hm.end() || i->second.priv != exported) {
        return false;
    }
    i->second.priv = !exported;
    return true;
}

void QoreClassList::assimilate(QoreClassList& n, qore_ns_private& ns,
        std::vector<std::string>* pending_names, std::vector<std::string>* pending_exports) {
    for (auto& i : n.hm) {
        if (ns.hashDeclList.find(i.first)) {
            parse_error(*qore_class_private::get(*i.second.cls)->loc, "hashdecl '%s' has already been defined in " \
                "namespace '%s'", i.first, ns.name.c_str());
            qore_class_private::derefClass(*i.second.cls, i.second.consts, i.second.vars, i.second.data);
        } else if (QoreClass* existing = ns.classList.find(i.first)) {
            // A child Program can parse a user module that redeclares public API classes inherited from the parent
            // Program: the inherited class is kept and the parsed declaration dropped, as given by
            // q_inherited_api_redeclaration() (#5331, qore#8948, qore#9136); a class of another module
            // (QoreInheritedRedeclaration::KEEP_IF_EQUAL) cannot be compared with the parsed one (an equal API can
            // have other code), so its redeclaration is an error, as in Qore 2.2.1 (qore#9159)
            QoreInheritedRedeclaration redecl = (ns.imported && qore_class_private::isPublic(*existing)
                    && qore_class_private::isPublic(*i.second.cls))
                ? q_inherited_api_redeclaration(existing->getModuleName(), i.second.cls->getModuleName())
                : QoreInheritedRedeclaration::DUPLICATE;
            if (redecl == QoreInheritedRedeclaration::KEEP_EXPORT) {
                // the Program declares the class, so it exports the inherited one as its own from now on; the record
                // for the rollback is allocated before the setting is changed, so that the change is always recorded
                std::string export_name(i.first);
                if (pending_exports) {
                    q_reserve_one(*pending_exports);
                }
                if (ns.classList.setExported(i.first, true) && pending_exports) {
                    pending_exports->push_back(std::move(export_name));
                }
            } else if (redecl == QoreInheritedRedeclaration::KEEP_IF_EQUAL
                && !qore_class_private::injected(*existing)) {
                const char* existing_module = existing->getModuleName();
                // only the class of a module is KEEP_IF_EQUAL (q_inherited_api_redeclaration())
                assert(existing_module);
                const char* new_module = i.second.cls->getModuleName();
                std::string by(new_module ? std::string("module \"") + new_module + "\"" : "code outside a module");
                std::string nspath;
                ns.getPath(nspath, true);
                parse_error(*qore_class_private::get(*i.second.cls)->loc, "class \"%s\" has already been defined in "
                    "namespace \"%s\" by module \"%s\"; %s cannot declare it again (a class of another module is not "
                    "compared; use the class of module \"%s\")", i.first, nspath.c_str(), existing_module, by.c_str(),
                    existing_module);
            } else if (redecl == QoreInheritedRedeclaration::DUPLICATE && !qore_class_private::injected(*existing)) {
                parse_error(*qore_class_private::get(*i.second.cls)->loc,
                    "class '%s' has already been defined in namespace '%s'", i.first, ns.name.c_str());
            }
            qore_class_private::derefClass(*i.second.cls, i.second.consts, i.second.vars, i.second.data);
        } else if (find(i.first)) {
            parse_error(*qore_class_private::get(*i.second.cls)->loc, "class '%s' is already pending in namespace " \
                "'%s'", i.first, ns.name.c_str());
            qore_class_private::derefClass(*i.second.cls, i.second.consts, i.second.vars, i.second.data);
        } else if (ns.nsl.find(i.first)) {
            parse_error(*qore_class_private::get(*i.second.cls)->loc, "cannot add class '%s' to existing " \
                "namespace '%s' because a subnamespace has already been defined with this name", i.first,
                ns.name.c_str());
            qore_class_private::derefClass(*i.second.cls, i.second.consts, i.second.vars, i.second.data);
        } else {
            printd(5, "QoreClassList::assimilate() this: %p adding: %p '%s::%s'\n", this, i.second.cls,
                ns.name.c_str(), i.second.cls->getName());
            // "move" data to new list
            releaseAdded(hm[i.first] = i.second);
            // move the class to the new namespace; a copy that shares the data of a class declared in another
            // namespace (an imported class) leaves the class in the namespace that declared it, as namespaceDeleted()
            // does: that namespace clears it when it is destroyed (qore#8592)
            qore_class_private::move_namespace(*i.second.cls, ns);
            // track the new class name for rollback support
            if (pending_names) {
                pending_names->push_back(i.first);
            }
        }
    }
    n.hm.clear();
}

void QoreClassList::runtimeAssimilate(QoreClassList& n, qore_ns_private& ns) {
    for (hm_qc_t::iterator i = n.hm.begin(); i != n.hm.end();) {
        // a class that conflicts with a declaration of the namespace is not added; it stays in the list that is merged,
        // which is kept with the namespace that was added, as the other declarations of that namespace can use its type
        // (qore_ns_private::runtimeAssimilate(), qore#7530)
        if (ns.hashDeclList.find(i->first) || ns.classList.find(i->first) || find(i->first) || ns.nsl.find(i->first)) {
            ++i;
            continue;
        }
        // "move" data to new list
        releaseAdded(hm[i->first] = i->second);
        // move the class to the new namespace, unless it is a copy of a class declared in another namespace (see
        // above; qore#8708)
        qore_class_private::move_namespace(*i->second.cls, ns);
        i = n.hm.erase(i);
    }
}

QoreHashNode* QoreClassList::getInfo() {
    // the hash is held while its lists are made, so that a failed allocation (std::bad_alloc) loses nothing; a list
    // whose member cannot be created is released by setKeyValue() (qore#8071)
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    for (hm_qc_t::iterator i = hm.begin(), e = hm.end(); i != e; ++i) {
        h->setKeyValue(i->first, i->second.cls->getMethodList(), nullptr);
    }
    return h.release();
}

void QoreClassList::clearConstants(ConstantReleaseList& l) {
    ns_const = true;
    for (auto& i : hm) {
        if (i.second.consts) {
            i.second.consts = false;
            qore_class_private::get(*i.second.cls)->clearConstants(l);
        }
    }
}

void QoreClassList::collectConstantValues(std::vector<QoreValue>& l) const {
    for (auto& i : hm) {
        if (i.second.consts) {
            qore_class_private::get(*i.second.cls)->collectConstantValues(l);
        }
    }
}

void QoreClassList::clearConstants(ExceptionSink* xsink) {
    ns_const = true;
    for (auto& i : hm) {
        if (i.second.consts) {
            i.second.consts = false;
            qore_class_private::get(*i.second.cls)->clearConstants(xsink);
        }
    }
}

// clears static class vars
void QoreClassList::clear(ExceptionSink* xsink, const QoreProgram* pgm) {
    // a namespace without a Program (QoreNamespace::clear()) still releases the values of the classes it defines
    qore_program_id_t owner_id = pgm ? pgm->getProgramId() : 0;
    ns_vars = true;
    for (auto& i : hm) {
        if (i.second.vars) {
            i.second.vars = false;
            qore_class_private* qc = qore_class_private::get(*i.second.cls);
            // the Program that defines the class (its declaring namespace holds the wrapper that created it) releases
            // the values even if other Programs share them; see qore_class_private::var_refs
            bool defines = i.second.cls == qc->cls;
            qc->clear(xsink, defines, defines ? owner_id : 0);
        }
    }
}

int QoreClassList::getStaticVarValuesForCheck(QoreListNode& rv) const {
    for (auto& i : hm) {
        const qore_class_private* qc = qore_class_private::get(*i.second.cls);
        // the static variables of a builtin class hold the values that the host gave them
        if (qc->sys) {
            continue;
        }
        for (auto& vi : qc->vars.member_list) {
            const QoreVarInfo* var = vi.second;
            // a value kept in the storage of a module cannot be read without running its code
            if (var->get_cb) {
                return -1;
            }
            QoreValue v;
            {
                QoreAutoVarRWReadLocker al(var->rwl);
                v = var->val.getReferencedValue();
            }
            // a value without a node (a number or a boolean) holds nothing to check
            if (v.hasNode()) {
                rv.push(v, nullptr);
            }
        }
    }
    return 0;
}

void QoreClassList::deleteClassData(const QoreProgram* pgm, ExceptionSink* xsink) {
    ns_vars = true;
    // each reference is released only once
    for (auto& i : hm) {
        bool deref_vars = i.second.vars;
        bool deref_data = i.second.data;
        i.second.vars = false;
        i.second.data = false;
        qore_class_private* qc = qore_class_private::get(*i.second.cls);
        qc->deleteClassData(deref_vars, deref_data, pgm, xsink, i.second.cls == qc->cls);
    }
}

bool ClassListIterator::isPublic() const {
    return !i->second.priv && qore_class_private::isPublic(*i->second.cls);
}

bool ConstClassListIterator::isPublic() const {
    return !i->second.priv && qore_class_private::isPublic(*i->second.cls);
}

bool ClassListIterator::isUserPublic() const {
    return !i->second.priv && qore_class_private::isUserPublic(*i->second.cls);
}

bool ConstClassListIterator::isUserPublic() const {
    return !i->second.priv && qore_class_private::isUserPublic(*i->second.cls);
}
