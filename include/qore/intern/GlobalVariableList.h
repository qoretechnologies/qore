/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreProgram.h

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

#ifndef _QORE_GLOBALVARIABLELIST_H

#define _QORE_GLOBALVARIABLELIST_H

#include "qore/intern/Variable.h"

#include <string>

class Var;

// we use a vector map as the number of constants is generally relatively small
#include <qore/vector_map>
typedef vector_map_t<const char*, Var*> map_var_t;
/*
#ifdef HAVE_QORE_HASH_MAP
//#warning compiling with hash_map
#include <qore/hash_map_include.h>
#include "qore/intern/xxhash.h"

typedef HASH_MAP<const char*, Var*, qore_hash_str, eqstr> map_var_t;
#else
#include <map>
typedef std::map<const char*, Var*, ltstr> map_var_t;
#endif
*/

// this is a "grow-only" container
// all reading and writing is done within the parse lock on the containing program object
class GlobalVariableList {
protected:

public:
    map_var_t vmap;

    DLLLOCAL GlobalVariableList() {
    }

    DLLLOCAL GlobalVariableList(const GlobalVariableList& old, const QoreParseOptions& po);

    //! Adds references to the public variables of a module's namespace
    /** @param old the variables of the module's namespace
        @param module_var_importer the importing Program if the module is trusted, whose references to the variables
        are then read-only when it is restricted (qore#5664), otherwise nullptr
        @param module_name the name of the module for the variables that do not record it, or nullptr
        @param ns_path the namespace path of the variables in the importer
    */
    DLLLOCAL void mergePublic(const GlobalVariableList& old, QoreProgram* module_var_importer,
            const char* module_name, const std::string& ns_path);

    //! Makes room for the variables of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const GlobalVariableList& merged);

    //! Moves the variables of \a merged, none of which the list has, to the list; reserveMerged() must have been
    //! called
    DLLLOCAL void takeMerged(GlobalVariableList& merged) noexcept;

    DLLLOCAL ~GlobalVariableList() {
        reset();
        assert(vmap.empty());
    }

    //! Releases the values of the variables of the list's own, also of those that destructors add meanwhile
    DLLLOCAL void clearAll(ExceptionSink *xsink);
    DLLLOCAL void deleteAll(ExceptionSink* xsink);

    // called at runtime
    // returns a non-0 Var* if a new variable was created, 0 if not (because it already existed - exception raised)
    DLLLOCAL Var* import(Var* var, ExceptionSink* xsink, bool readonly = false, const char* import_as = nullptr);

    DLLLOCAL Var* runtimeCreateVar(const char* name, const QoreTypeInfo* typeInfo, bool builtin = false);

    //! creates a variable of the list's own at runtime, also in place of a reference to a variable of another Program
    //! that the list inherited (a Program created for a debugger inherits all variables as references)
    /** @param replaced set to the reference that the new variable replaces, which the caller releases, if any

        @return the new variable, or nullptr if the list has a variable of its own with this name
    */
    DLLLOCAL Var* runtimeCreateOwnVar(const char* name, const QoreTypeInfo* typeInfo, bool builtin, Var*& replaced);

    DLLLOCAL Var* parseFindVar(const char* name);
    DLLLOCAL Var* parseCreatePendingVar(const QoreProgramLocation* loc, const char* name, const QoreTypeInfo* typeInfo);
    DLLLOCAL Var* parseCreateAOTImportVar(const QoreProgramLocation* loc, const char* name);
    DLLLOCAL const Var* parseFindVar(const char* name) const;

    DLLLOCAL void parseAdd(Var* v);

    //! Takes a variable out of the list, if the list has it, and adds it with its reference to \a removed
    DLLLOCAL void parseTake(const char* name, std::vector<Var*>& removed);

    // xxx DLLLOCAL Var* parseFindCreateVar(const char* name, QoreParseTypeInfo* typeInfo, bool& new_var);
    // xxx DLLLOCAL Var* parseFindCreateVar(const char* name, const QoreTypeInfo* typeInfo, bool& new_var);

    DLLLOCAL Var* runtimeFindVar(const char* name) const {
        map_var_t::const_iterator i = vmap.find(name);
        return i != vmap.end() ? i->second : nullptr;
    }

    DLLLOCAL QoreListNode* getVarList() const;

    DLLLOCAL void getGlobalVars(const std::string& path, QoreHashNode& h) const;

    //! adds the thread_local variables of the list with their namespace-qualified names (qore#2685)
    DLLLOCAL void getThreadVars(const std::string& path, std::vector<std::pair<std::string, Var*>>& vars) const;

    DLLLOCAL int parseInit();
    DLLLOCAL void reset();
};

#endif
