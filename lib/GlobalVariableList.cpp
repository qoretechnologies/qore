/*
    GlobalVariableList.cpp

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
#include "qore/intern/GlobalVariableList.h"
#include "qore/intern/QoreTeardownIteration.h"

#include <cassert>

#ifdef DEBUG
// the fault point of the copy chains of a namespace (see qore_class_copy_fault_point() in Function.h), for the
// fault-injection test of their exception safety (qore#9051)
DLLLOCAL void qore_class_copy_fault_point();
#define QORE_GLOBAL_VAR_COPY_FAULT_POINT() qore_class_copy_fault_point()
#else
#define QORE_GLOBAL_VAR_COPY_FAULT_POINT()
#endif

GlobalVariableList::GlobalVariableList(const GlobalVariableList& old, const QoreParseOptions& po) {
    // don't inherit any global vars if the appropriate flag is not already set
    if ((po & PO_NO_INHERIT_GLOBAL_VARS))
        return;

    // the destructor does not run if the constructor throws: the references added are released here
    try {
        map_var_t::iterator last = vmap.begin();
        for (map_var_t::const_iterator i = old.vmap.begin(), e = old.vmap.end(); i != e; ++i) {
            //printd(5, "GlobalVariableList::GlobalVariableList() this: %p v: %p '%s' pub: %d\n", this, i->second,
            //    i->second->getName(), i->second->isPublic());
            // all global variables are inherited for a debugger, except thread-local ones, such as the local
            // variables of the top-level code, whose values are those of each thread
            if (!i->second->isPublic() && (!q_inherit_all_user_code || i->second->isThreadLocal())) {
                continue;
            }
            // the reference holds a reference to the variable, which is released with it if it cannot be added
            QORE_GLOBAL_VAR_COPY_FAULT_POINT();
            Var* v = new Var(const_cast<Var*>(i->second));
            try {
                QORE_GLOBAL_VAR_COPY_FAULT_POINT();
                last = vmap.insert(last, map_var_t::value_type(v->getName(), v));
            } catch (...) {
                v->deref(nullptr);
                throw;
            }
        }
    } catch (...) {
        reset();
        throw;
    }
}

void GlobalVariableList::mergePublic(const GlobalVariableList& old, QoreProgram* module_var_importer,
        const char* module_name, const std::string& ns_path) {
    map_var_t::iterator last = vmap.begin();
    for (map_var_t::const_iterator i = old.vmap.begin(), e = old.vmap.end(); i != e; ++i) {
        if (!i->second->isUserPublic()) {
            continue;
        }
        QORE_GLOBAL_VAR_COPY_FAULT_POINT();
        Var* v = new Var(const_cast<Var*>(i->second));
        // the new reference holds a reference to the variable, which is released with it if it cannot be added; the
        // references added before stay in the list, which releases them (qore#9051)
        try {
            // recorded before the reference is published in the importer's namespace
            if (module_var_importer) {
                const char* mod = i->second->getModuleName();
                v->setTrustedModuleVarImport(module_var_importer, mod ? mod : module_name, ns_path);
            }
            QORE_GLOBAL_VAR_COPY_FAULT_POINT();
            last = vmap.insert(last, map_var_t::value_type(v->getName(), v));
        } catch (...) {
            v->deref(nullptr);
            throw;
        }
    }
}

void GlobalVariableList::reserveMerged(const GlobalVariableList& merged) {
    // an empty list takes the whole container
    if (!vmap.empty() && !merged.vmap.empty()) {
        QORE_GLOBAL_VAR_COPY_FAULT_POINT();
        vmap.reserveMore(merged.vmap.size());
    }
}

void GlobalVariableList::takeMerged(GlobalVariableList& merged) noexcept {
    if (vmap.empty()) {
        vmap.swap(merged.vmap);
        return;
    }
    assert(vmap.size() + merged.vmap.size() <= vmap.capacity());
    for (auto& i : merged.vmap) {
        // scanMergeCommittedNamespace() refuses a module with a variable that the importer has
        assert(!parseFindVar(i.first));
        vmap.append(i);
    }
    merged.vmap.clear();
}

// adds directly to committed list
Var* GlobalVariableList::import(Var* v, ExceptionSink* xsink, bool readonly, const char* import_as) {
    const char* name = import_as ? import_as : v->getName();
    map_var_t::iterator i = vmap.find(name);
    if (i != vmap.end()) {
        xsink->raiseException("PROGRAM-IMPORTGLOBALVARIABLE-EXCEPTION", "'%s' already exists in the target namespace",
            name);
        return nullptr;
    }

    Var* var = new Var(v, readonly, false, import_as);
    // the type of the variable can name declarations of the other Program, which can be deleted before this one is
    // parsed with it (qore#7680)
    try {
        var->refTypeDecls();
    } catch (...) {
        var->deref(xsink);
        throw;
    }
    // vmap keys are raw const char*, so they must outlive every entry.  The
    // new Var's name is a std::string copied from import_as/v->getName() and
    // lives as long as the Var itself — use var->getName() instead of the
    // caller-supplied `import_as` pointer (which is typically a transient
    // TempEncodingHelper buffer that becomes dangling after the call).
    vmap[var->getName()] = var;

    printd(5, "GlobalVariableList::import(): reference to %s (%p) added\n", var->getName(), var);
    return var;
}

// sets all non-imported variables to NULL (dereferences contents if any)
void GlobalVariableList::clearAll(ExceptionSink* xsink) {
    //printd(5, "GlobalVariableList::clear_all() this: %p (size: %d)\n", this, vmap.size());
    // releasing a value can run a destructor, which can add variables to the list (ex: by loading a module), so no
    // iterator is held while a value is released (qore#9792); new variables are added at the end, so those added
    // meanwhile are cleared as well, up to a limit, as each value released can add another variable
    size_t end = vmap.size() + QORE_MAX_TEARDOWN_ADDITIONS;
    for (size_t i = 0; i < vmap.size() && i < end; ++i) {
        // the variable is kept while its value is released, as it can be replaced in the list
        Var* var = (vmap.begin() + i)->second;
        var->ref();
        var->clearLocal(xsink);
        var->deref(xsink);
    }
}

void GlobalVariableList::deleteAll(ExceptionSink* xsink) {
    for (auto& i : vmap) {
        i.second->deref(xsink);
    }
    vmap.clear();
}

Var* GlobalVariableList::runtimeCreateVar(const char* name, const QoreTypeInfo* typeInfo, bool builtin) {
    if (parseFindVar(name))
        return nullptr;

    Var* var = new Var(get_runtime_location(), name, typeInfo, builtin);
    vmap[var->getName()] = var;

    printd(5, "GlobalVariableList::runtimeCreateVar(): %s (%p) added (resolved type %s)\n", name, var, QoreTypeInfo::getName(typeInfo));
    return var;
}

Var* GlobalVariableList::runtimeCreateOwnVar(const char* name, const QoreTypeInfo* typeInfo, bool builtin,
        Var*& replaced) {
    replaced = nullptr;
    map_var_t::iterator i = vmap.find(name);
    if (i != vmap.end()) {
        if (!i->second->isRef()) {
            return nullptr;
        }
        replaced = i->second;
        vmap.erase(i);
    }

    Var* var = new Var(get_runtime_location(), name, typeInfo, builtin);
    vmap[var->getName()] = var;
    return var;
}

Var* GlobalVariableList::parseCreatePendingVar(const QoreProgramLocation* loc, const char* name, const QoreTypeInfo* typeInfo) {
    assert(!parseFindVar(name));

    Var* var = new Var(loc, name, typeInfo);
    vmap[var->getName()] = var;

    //printd(5, "GlobalVariableList::parseCreatePendingVar(): %s (%p) added (resolved type %s)\n", name, var, QoreTypeInfo::getName(typeInfo));
    return var;
}

Var* GlobalVariableList::parseCreateAOTImportVar(const QoreProgramLocation* loc, const char* name) {
    assert(!parseFindVar(name));

    Var* var = new Var(loc, name, autoTypeInfo);
    var->setAOTImport();
    vmap[var->getName()] = var;

    return var;
}

Var* GlobalVariableList::parseFindVar(const char* name) {
    map_var_t::iterator i = vmap.find(name);
    if (i != vmap.end())
        return i->second;
    return nullptr;
}

const Var* GlobalVariableList::parseFindVar(const char* name) const {
    map_var_t::const_iterator i = vmap.find(name);
    if (i != vmap.end())
        return i->second;
    return nullptr;
}

int GlobalVariableList::parseInit() {
    int err = 0;
    for (auto& i : vmap) {
        if (i.second->parseInit() && !err) {
            err = -1;
        }
    }
    return err;
}

void GlobalVariableList::reset() {
    //printd(5, "GlobalVariableList::reset() this: %p\n", this);
    for (auto& i : vmap) {
        i.second->deref(nullptr);
    }
    vmap.clear();
}

QoreListNode* GlobalVariableList::getVarList() const {
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);

    for (map_var_t::const_iterator i = vmap.begin(); i != vmap.end(); i++) {
        l->push(new QoreStringNode(i->first), nullptr);
    }

    return l.release();
}

void GlobalVariableList::parseAdd(Var* v) {
    assert(!parseFindVar(v->getName()));
    vmap[v->getName()] = v;
}

void GlobalVariableList::parseTake(const char* name, std::vector<Var*>& removed) {
    map_var_t::iterator i = vmap.find(name);
    if (i != vmap.end()) {
        removed.push_back(i->second);
        vmap.erase(i);
    }
}

void GlobalVariableList::getThreadVars(const std::string& path,
        std::vector<std::pair<std::string, Var*>>& vars) const {
    for (map_var_t::const_iterator i = vmap.begin(); i != vmap.end(); i++) {
        if (!i->second->isThreadLocal()) {
            continue;
        }
        std::string n = path;
        if (!n.empty()) {
            n.append("::");
        }
        n.append(i->first);
        vars.emplace_back(std::move(n), i->second);
    }
}

void GlobalVariableList::getGlobalVars(const std::string& path, QoreHashNode& h) const {
    for (map_var_t::const_iterator i = vmap.begin(); i != vmap.end(); i++) {
        std::string n = path;
        if (!n.empty())
            n.append("::");
        n.append(i->first);
        h.setKeyValue(n.c_str(), i->second->eval(), nullptr);
    }
}
