/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreNamespaceIntern.h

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

#ifndef _QORE_QORENAMESPACEINTERN_H
#define _QORE_QORENAMESPACEINTERN_H

#include "qore/intern/QoreClassList.h"
#include "qore/intern/DeclSeq.h"
#include "qore/intern/QoreDebugLiveCount.h"
#include "qore/intern/HashDeclList.h"
#include "qore/intern/EnumList.h"
#include "qore/intern/QoreNamespaceList.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/FunctionList.h"
#include "qore/intern/GlobalVariableList.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/vector_map"
#include "qore/QoreRWLock.h"

#include <functional>

#include <algorithm>
#include <atomic>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <list>
#include <memory>

//! the guidance given when a module declares a public thread_local variable or an AOT module image holds one
/** A module's public variable is one variable shared by every Program that imports the module (qore#5662).
*/
#define QORE_MODULE_PUBLIC_THREAD_LOCAL_HELP "a module's public variable is one variable shared by every Program " \
    "that imports the module, so any importer could set a value on a thread that any other importer reads on the " \
    "same thread; keep it private (declare it without 'public') and export public functions or methods that read " \
    "and set it"

class qore_root_ns_private;
class qore_ns_private;

//! How a public declaration that a parse makes again relates to the one that an imported namespace inherited
/** A Program created by code that has loaded modules or declared public namespaces inherits their public classes,
    constants, enums, hashdecls, typedefs and functions from its parent (qore#5331), and does not export them
    (qore#8994, qore#9051).  When a parse in it declares an inherited class, constant, enum or typedef again as public
    (qore#8975 for typedefs):
    - the inherited declaration has no module (the parent Program's own code declared it): the inherited one is kept
      and the parsed one dropped, and the redeclaration adds no export (#5331);
    - the inherited declaration is of the module that the parse declares it in (the module is loaded or reinjected
      into the Program, also a module of the same name loaded again from another source): the inherited one is kept
      and the parsed one dropped, and the Program exports it as its own declaration, so the module exports its API
      (qore#8948);
    - otherwise (another module, or code outside a module redeclaring a module's declaration): it is a duplicate
      declaration, and the parse fails (qore#8948); classes, constants and enums use
      q_inherited_api_redeclaration() instead, which keeps them when they are the same declaration (qore#9136,
      qore#9159).
*/
enum class QoreInheritedRedeclaration {
    KEEP,           //!< keep the inherited declaration; the redeclaration adds no export
    KEEP_EXPORT,    //!< keep the inherited declaration; exported as the Program's own
    DUPLICATE,      //!< a duplicate declaration
    //! keep the inherited declaration of another module without an export if the redeclaration is the same
    //! declaration; one with another value is an error (qore#9159)
    KEEP_IF_EQUAL,
};

//! Returns how a public redeclaration of an inherited public declaration is handled
/** @param existing_module the module of the inherited declaration, if any
    @param new_module the module of the declaration that the parse makes, if any
*/
DLLLOCAL inline QoreInheritedRedeclaration q_inherited_redeclaration(const char* existing_module,
        const char* new_module) {
    if (!existing_module) {
        return QoreInheritedRedeclaration::KEEP;
    }
    if (new_module && !strcmp(existing_module, new_module)) {
        return QoreInheritedRedeclaration::KEEP_EXPORT;
    }
    return QoreInheritedRedeclaration::DUPLICATE;
}

//! Returns how a public redeclaration of a public class, constant or enum that an imported namespace has is handled
/** As q_inherited_redeclaration(), except that a declaration of another module, or of code outside a module, is not
    a duplicate: a module that requires another module, or whose Program inherited the other module's declarations,
    and declares one of them again loads, and the declaration of the other module is the one used (qore#9136); the
    module does not export it, as it is not its own (qore#8948).  A constant or an enum declared again must have the
    value, or the members and values, of the other module's: the redeclaration is compared with it, and one that
    differs is an error, as the code of the parse would use another value than the one that it declares (qore#9159).
    A class cannot be compared (its API can be the same with other code), so the redeclaration of another module's
    class is an error, as in Qore 2.2.1 (qore#9159).

    @param existing_module the module of the declaration that the namespace has, if any
    @param new_module the module of the declaration that the parse makes, if any

    @return QoreInheritedRedeclaration::KEEP if the declaration that the namespace has has no module,
    QoreInheritedRedeclaration::KEEP_EXPORT if both are of the same module, else
    QoreInheritedRedeclaration::KEEP_IF_EQUAL
*/
DLLLOCAL inline QoreInheritedRedeclaration q_inherited_api_redeclaration(const char* existing_module,
        const char* new_module) {
    QoreInheritedRedeclaration rv = q_inherited_redeclaration(existing_module, new_module);
    return rv == QoreInheritedRedeclaration::DUPLICATE ? QoreInheritedRedeclaration::KEEP_IF_EQUAL : rv;
}

//! Returns true while the redeclaration of another module's constant is initialized for its comparison (qore#9159)
/** A pure builtin pseudo-method call on values in its initializer is folded to its value then (see
    QoreDotEvalOperatorNode::parseFoldPureCall()); the redeclaration is dropped after the comparison, so no parse tree
    that is compiled or stored is changed
*/
DLLLOCAL bool qore_parse_redeclaration_fold_active();

//! Marks the initialization of a redeclaration of another module's constant for its comparison (qore#9159)
class QoreRedeclarationFoldHelper {
public:
    DLLLOCAL QoreRedeclarationFoldHelper();
    DLLLOCAL ~QoreRedeclarationFoldHelper();
    QoreRedeclarationFoldHelper(const QoreRedeclarationFoldHelper&) = delete;
    QoreRedeclarationFoldHelper& operator=(const QoreRedeclarationFoldHelper&) = delete;
};

//! Makes room for one more element in a vector, growing its capacity geometrically
/** Called before a change that must be recorded in the vector, so that the record cannot fail once the change is
    made (q_inherited_redeclaration(), qore#8948); a growth of one element at a time would copy the vector on each
    call
*/
template <typename T>
DLLLOCAL inline void q_reserve_one(std::vector<T>& v) {
    if (v.size() == v.capacity()) {
        v.reserve(v.empty() ? 4 : v.size() * 2);
    }
}

//! Makes room for \a count more elements in a vector, growing its capacity geometrically (see q_reserve_one())
template <typename T>
DLLLOCAL inline void q_reserve_more(std::vector<T>& v, size_t count) {
    size_t needed = v.size() + count;
    if (needed > v.capacity()) {
        v.reserve(std::max(needed, v.capacity() * 2));
    }
}

//! Makes room for \a count more nodes in a hash map, so that q_take_nodes() allocates nothing (qore#9292)
/** The map is only given more buckets if it needs them, as reserve() can also give it fewer.  An empty map can report a
    bucket that it does not have yet, so the number of elements must stay below the number of buckets
*/
template <typename M>
DLLLOCAL inline void q_reserve_nodes(M& m, size_t count) {
    if (!count) {
        return;
    }
    size_t needed = m.size() + count;
    if (needed >= m.bucket_count() * m.max_load_factor()) {
        QORE_CLASS_COPY_FAULT_POINT();
        m.reserve(needed * 2);
    }
}

//! Returns the number of buckets of a hash map, and 0 for a map without buckets
template <typename M>
DLLLOCAL inline auto q_bucket_count(const M& m, int) noexcept -> decltype(m.bucket_count()) {
    return m.bucket_count();
}

template <typename M>
DLLLOCAL inline size_t q_bucket_count(const M&, long) noexcept {
    return 0;
}

//! Moves the nodes of the map \a source, whose keys \a target does not have, to \a target (qore#9292)
/** Allocates nothing: an empty map takes the whole of \a source, a hash map that is not empty has room for the nodes
    (see q_reserve_nodes()), and other maps need none
*/
template <typename M>
DLLLOCAL inline void q_take_nodes(M& target, M& source) noexcept {
    if (target.empty()) {
        target.swap(source);
        return;
    }
#ifdef DEBUG
    // more buckets would be an allocation, which must have been made before (q_reserve_nodes())
    const size_t buckets = q_bucket_count(target, 0);
#endif
    while (!source.empty()) {
        auto rv = target.insert(source.extract(source.begin()));
        assert(rv.inserted);
        (void)rv;
    }
#ifdef DEBUG
    assert(q_bucket_count(target, 0) == buckets);
#endif
}

#ifdef DEBUG
//! calls the test hook of the readers of the namespace of a class (qore#8155); see qore_dbg_set_class_ns_hook()
DLLLOCAL void qore_class_ns_test_hook(const QoreClass* cls, int point);

//! calls the test hook of the destruction of the root namespace of a Program (qore#8155); see
//! qore_dbg_set_root_ns_hook()
DLLLOCAL void qore_root_ns_test_hook(const QoreProgram* pgm, int point);
//! calls the test hook of the destruction of the root namespace of a Program with point 9 if a reader holds the read
//! lock \a rwl of its runtime namespace, which the root namespace waits for (qore#8591); see
//! qore_dbg_set_root_ns_hook()
DLLLOCAL void qore_root_ns_reader_test_hook(const QoreProgram* pgm, QoreRWLock& rwl);
//! calls the test hook of the readers of the namespace of a hashdecl or an enum (points 9 to 11 and 13 to 17, with the
//! name of the declaration) or of the walk of a namespace of a declaration in a Program (point 12, with the name of
//! the namespace; qore#8591, qore#8592); see qore_dbg_set_decl_path_hook() for the points
DLLLOCAL void qore_decl_path_test_hook(const char* name, int point);
#endif

//! Returns true if a definition of the system API that a run-time import (Program::importSystemApi() and the like)
//! finds in the target namespace is the definition to import (qore#8863)
/** True if both come from the same binary module, which the importing Program merged itself by loading it (a Program
    that is not given the system API gets a module's API from the load); a definition that the Program copied from its
    parent or that no module owns is not, so that an import into a Program that has the system API still fails

    @param source_module the module of the definition to import, or nullptr
    @param target_module the module of the definition in the target namespace, or nullptr
*/
DLLLOCAL bool qore_import_is_own_module_definition(const char* source_module, const char* target_module);

class qore_class_private;
class QoreModuleContext;
class BuiltinFunctionVariantBase;

typedef std::list<const qore_ns_private*> nslist_t;

//! Entry for a type alias (typedef)
struct TypedefEntry {
    const QoreProgramLocation* loc;
    QoreParseTypeInfo* parseTypeInfo = nullptr;  //!< parse-time type info (before resolution)
    //! resolved type info (after resolution); a copy in another Program (inheritance, import) can outlive the
    //! Program that made a derived type, which it holds a reference to (issue #6419)
    QoreTypeRefSlot typeInfo;
    bool pub = false;                            //!< is this typedef public?
    bool mod_imported = false;                   //!< copied in by importing a module; never exported again
    //! copied into a Program from its parent, which does not export it (qore#9051); not copied: set by the namespace
    //! copy that makes the copy
    bool inherited = false;
    //! the Program's own source declares the typedef again, so the Program exports it although it was copied in
    //! (\c inherited or \c mod_imported, qore#8975); not copied
    bool redeclared_export = false;
    std::string from_module;                     //!< module that defined this typedef
    //! the namespace that declares the typedef while the Program that declares it is parsed, in which its type is
    //! resolved; not copied: a copy imported into another Program has the resolved type
    qore_ns_private* parse_ns = nullptr;
    //! Check for shadowing once the complete namespace tree is available (declaration-time opt-in).
    bool check_shadow = false;
    //! true while the type is being resolved, so that a typedef that refers to itself is an error
    bool resolving = false;

    //! Constructor for parse-time type info only
    DLLLOCAL TypedefEntry(const QoreProgramLocation* loc, QoreParseTypeInfo* pti, bool p = false)
            : loc(loc), parseTypeInfo(pti), pub(p) {
        assignModule();
    }

    //! Constructor for both resolved type info and parse-time type info
    DLLLOCAL TypedefEntry(const QoreProgramLocation* loc, const QoreTypeInfo* ti, QoreParseTypeInfo* pti,
            bool p = false)
            : loc(loc), parseTypeInfo(pti), typeInfo(ti), pub(p) {
        assignModule();
    }

    DLLLOCAL TypedefEntry(const TypedefEntry& old)
            : loc(old.loc), typeInfo(old.typeInfo.get()), pub(old.pub), mod_imported(old.mod_imported),
              from_module(old.from_module) {
        // copied last, once every other member is made: the destructor does not run if the constructor throws, so
        // an allocation made in the initializers would leak if a later initializer threw (ex: from_module)
        if (old.parseTypeInfo) {
            QORE_CLASS_COPY_FAULT_POINT();
            parseTypeInfo = new QoreParseTypeInfo(*old.parseTypeInfo);
        }
    }

    //! Returns true if the typedef is exported when the Program it belongs to is imported as a module
    /** A public typedef the Program received by importing another module or inherited from its parent is not: a
        module exports only its own declarations and the modules it reexports (qore#9051), unless the Program's own
        source declares it again (qore#8975)
    */
    DLLLOCAL bool isUserPublic() const {
        return pub && (redeclared_export || (!mod_imported && !inherited));
    }

    DLLLOCAL ~TypedefEntry() {
        delete parseTypeInfo;
    }

    //! Returns the type of the typedef, resolving it in the namespace that declares it the first time
    /** The type of a typedef is resolved in the context of its declaration, as the types of classes and hashdecls
        are: a name in it refers to what it refers to in the namespace of the typedef, wherever the typedef is used.
        The Program that declares a typedef resolves it at the start of its 2nd stage of parsing (see
        qore_ns_private::parseInitTypedefs()), so that a module exports, and an AOT module serializes, the resolved
        type of each of its typedefs; a use of a typedef before then resolves it here.

        @param name the name of the typedef, for errors
        @param err set to -1 if the type cannot be resolved, or if the typedef refers to itself

        @return the type of the typedef
    */
    DLLLOCAL const QoreTypeInfo* parseResolve(const char* name, int& err);

    //! Returns the module name where this typedef was defined
    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Sets the module name from the current module context
    DLLLOCAL void assignModule() {
        const char* mod_name = get_module_context_name();
        if (mod_name) {
            from_module = mod_name;
        }
    }

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_TYPEDEF);
};

//! Map of type aliases
typedef std::map<std::string, TypedefEntry*> typedef_map_t;

//! Adds a builtin constant whose value depends on the state of the running library
/** Code referencing the constant reads it from the process it runs in, including AOT-compiled code; see
    ConstantEntry::setRuntimeDependent().  qpp generates calls to this for constants declared with a
    <tt>qore_runtime(<value>, <value in compiled code>)</tt> or <tt>qore_domain(<value>, <domain>)</tt> value.

    @param ns the namespace to add the constant to
    @param ns_path the namespace's fully-qualified path without a leading "::" (ex: "Qore::Option")
    @param name the name of the constant
    @param value the constant's value in this process; ownership is taken
    @param compiled_define the value of the constant's parse define in code compiled ahead of time, where the
    compiler cannot know the state of the library the code will run with; ownership is taken
    @param domain the functional domain required to read the constant
*/
DLLLOCAL void qore_ns_add_runtime_constant(QoreNamespace& ns, const char* ns_path, const char* name,
        QoreValue value, QoreValue compiled_define, int64 domain = 0);

//! returns the namespaces of a namespace map in the order in which they were declared (issue #7171)
DLLLOCAL std::vector<QoreNamespace*> qore_namespaces_in_declaration_order(const nsmap_t& m);

//! The redeclarations of public enums of other modules that a parse makes in a namespace (qore#9159)
/** Each is kept with its namespace set to the namespace that keeps the other module's enum in its place, until the
    enums of the parse are initialized, and compared with that enum then
    (qore_ns_private::parseCheckEnumRedeclarations()); the list holds a reference to each
*/
class EnumRedeclarationList {
public:
    DLLLOCAL EnumRedeclarationList() = default;
    EnumRedeclarationList(const EnumRedeclarationList&) = delete;
    EnumRedeclarationList& operator=(const EnumRedeclarationList&) = delete;

    DLLLOCAL ~EnumRedeclarationList() {
        // the redeclarations of a parse that was neither initialized nor rolled back
        clear();
    }

    //! Makes room for one more redeclaration, so that add() cannot fail
    DLLLOCAL void reserveOne() {
        q_reserve_one(entries);
    }

    //! Takes the reference of the caller to the enum; reserveOne() must have been called first
    DLLLOCAL void add(QoreEnumDecl* ed) {
        assert(ed);
        assert(entries.size() < entries.capacity());
        entries.push_back(ed);
    }

    //! Releases the redeclarations
    DLLLOCAL void clear();

    DLLLOCAL bool empty() const {
        return entries.empty();
    }

    DLLLOCAL std::vector<QoreEnumDecl*>::const_iterator begin() const {
        return entries.begin();
    }

    DLLLOCAL std::vector<QoreEnumDecl*>::const_iterator end() const {
        return entries.end();
    }

private:
    std::vector<QoreEnumDecl*> entries;
};

//! The declarations that the rollback of a parse takes out of the namespaces of a Program
/** No value is released while the namespaces are gone through: the declarations are moved here first, then
    releaseValues() is called without the lock of the namespaces, and deleteEntries() deletes the declarations, which
    exist until all the values are released.
*/
class QoreRollbackRemoval {
public:
    ExceptionSink* const xsink;
    std::vector<Var*> vars;
    std::vector<FunctionEntry*> functions;
    std::vector<cl_rec_t> classes;
    //! the classes that stay in their lists but are not committed (of an AOT object that a compile loaded)
    std::vector<QoreClass*> changed_classes;
    std::vector<ConstantEntry*> constants;
    std::vector<TypedHashDecl*> hashdecls;
    std::vector<QoreEnumDecl*> enums;
    std::vector<TypedefEntry*> typedefs;
    std::vector<QoreNamespace*> namespaces;

    //! @param pgm the Program that is rolled back
    //! @param xsink for the exceptions that the release of the values raises
    DLLLOCAL QoreRollbackRemoval(QoreProgram* pgm, ExceptionSink* xsink) : xsink(xsink), pgm(pgm), released(xsink) {
    }

    //! Releases and deletes what is left, if the rollback ends with a C++ exception
    /** releaseValues() can run here and can allocate memory: if that fails, the process ends, as an exception cannot
        leave the destructor
    */
    DLLLOCAL ~QoreRollbackRemoval() {
        releaseValues();
        deleteEntries();
    }

    //! Releases the values of the pending code; the declarations exist until deleteEntries() is called
    DLLLOCAL void releaseValues();

    //! Deletes the declarations; the entries of the constants are deleted with this object, after the code, which
    //! refers to them without references (RuntimeConstantRefNode)
    DLLLOCAL void deleteEntries();

private:
    QoreProgram* pgm;
    //! the constants whose values are released
    ConstantReleaseList released;
    //! set when releaseValues() has been called
    bool values_released = false;

    QoreRollbackRemoval(const QoreRollbackRemoval&) = delete;
    QoreRollbackRemoval& operator=(const QoreRollbackRemoval&) = delete;
};

class qore_ns_private {
    friend class QoreNamespaceMerge;

public:
    const QoreProgramLocation* loc;
    std::string name;
    // the fully-justified reference including the namespace name
    std::string path;
    //! the order in which the namespace was declared; a copy has the number of the namespace that it is a copy of
    //! (issue #7171)
    uint64_t decl_seq = qore_next_decl_seq();

    QoreNamespace* ns = nullptr;

    //! The mortal declarations of the parent Program that the copy of its namespaces for a child Program did not copy,
    //! referenced (qore#7607); set only in the root namespace of a child Program
    /** The code, constants, typedefs and global variables that the child inherits can name declarations that it does
        not inherit (PO_NO_INHERIT_USER_CLASSES, PO_NO_INHERIT_SYSTEM_CLASSES for the declarations that a binary module
        added to the parent at run time, ...; a public function naming a class that is not public), which are freed
        with the parent, which the child can outlive; also those that the parent kept so, which a child of the child
        inherits as well; released when the namespace is destroyed, after its content (declared before it; see
        qore_root_ns_private::refLeftOutDecls())
    */
    std::unique_ptr<QoreTypeDeclRefs> left_out_decl_refs;

    // The members that isExportedPath() reads are declared before the lists: a list whose copy fails releases its entries
    // while the namespace is constructed, and an entry reads them then (namespaceDeleted(); qore#8784)

    // 0 = root namespace, ...
    unsigned depth = 0;

    bool root = false,   // is this the root namespace?
        pub = false,      // is this namespace public (inherited by child programs or programs importing user modules)
        builtin = false,  // is this namespace builtin?
        imported = false; // was this namespace imported?

    // pointer to parent namespace (nullptr if this is the root namespace or an unattached namespace)
    const qore_ns_private* parent = nullptr;

    QoreClassList classList;       // class map
    HashDeclList hashDeclList;     // hashdecl map
    EnumList enumList;             // enum map
    //! The namespaces added at run time whose declarations conflicted with those of this namespace (qore#7530)
    /** qore_ns_private::runtimeAssimilate() leaves a declaration that conflicts in the namespace that is added, and
        keeps that namespace here, unnamed, as the other declarations that it added can use the types of those that
        were not added; they are released with this namespace, in each of the steps in which its own are, and copied
        with it (the copy of a Program's namespaces for a child Program).  A namespace that is added again and again
        with declarations that the namespace has keeps one such namespace for each addition
    */
    std::vector<QoreNamespace*> retained_ns;
    ConstantList constant;         // constant map
    typedef_map_t typedefMap;      // typedef map
    QoreNamespaceList nsl;         // namespace map
    FunctionList func_list;        // function map
    GlobalVariableList var_list;   // global variable map
    gvblist_t pend_gvblist;        // global variable declaration list

    // Pending names for atomic rollback support
    // These track names of items added in the current parse transaction
    // so they can be selectively removed on parseRollback()
    std::vector<std::string> pending_var_names;      // Global vars added in pending parse
    std::vector<std::string> pending_func_names;     // Functions added in pending parse
    std::vector<std::string> pending_class_names;    // Classes added in pending parse
    std::vector<std::string> pending_const_names;    // Constants added in pending parse
    std::vector<std::string> pending_hashdecl_names; // Hashdecls added in pending parse
    std::vector<std::string> pending_enum_names;     // Enums added in pending parse
    std::vector<std::string> pending_typedef_names;  // Typedefs added in pending parse
    std::vector<std::string> pending_ns_names;       // Child namespaces added in pending parse
    // the names of the inherited classes, constants and enums that the pending parse declares too and that are
    // exported as the Program's own declarations from then on (qore#8948)
    std::vector<std::string> pending_class_exports;
    std::vector<std::string> pending_const_exports;
    std::vector<std::string> pending_enum_exports;
    // the same for typedefs (qore#8975)
    std::vector<std::string> pending_typedef_exports;
    //! the redeclarations of public constants of other modules that the pending parse makes in this namespace and
    //! that the constants are kept in place of: compared with them once their values are initialized, as one with
    //! another value is an error (parseCheckConstantRedeclarations(); qore#9159)
    ConstantRedeclarationList pending_const_redecls;
    //! the redeclarations of public enums of other modules that the pending parse makes in this namespace and that
    //! the enums are kept in place of: compared with them once the enums of the parse are initialized, as one with
    //! another base type or other members or values is an error (parseCheckEnumRedeclarations(); qore#9159)
    EnumRedeclarationList pending_enum_redecls;
    //! the redeclarations of inherited typedefs that the pending parse makes and that the inherited typedefs are kept
    //! in place of, with their names: compared with them once their types are resolved, as a redeclaration of
    //! another type is an error (see parseInitTypedefs(); qore#8975)
    std::vector<std::pair<std::string, std::unique_ptr<TypedefEntry>>> pending_typedef_redecls;

    //! set for the namespace that a binary module registered with QoreModuleInfo::ns
    /** Its content is released when the module is deleted (see QoreNamespace::purge()), never by a C++ static
        destructor; debug builds assert that it is empty if it is destroyed after the types were freed
    */
    bool module_owned = false;

    //! True if this namespace or a descendant may hold a user-declared item or subnamespace that module merge could
    //! export (qore#8708)
    /** Conservative cache used by isExportedNamespace() to skip scanning unmodified builtin namespaces (such as
        Qore::) on every module import; never false when hasUserExports() is true.
    */
    bool may_have_user_exports = false;

    //! the root namespace whose pending function map indexed a function of this namespace while it was in no tree
    //! (a namespace block being parsed); the namespace releases the entries when it is destroyed in no tree (qore#9784)
    qore_root_ns_private* pend_func_root = nullptr;

    //! the namespace that this namespace is a copy of, if that one was not in the tree of a root namespace when it was
    //! copied (qore#8665)
    /** A binary module creates its namespaces in its initialization and adds a copy of them to each Program
        (QoreNamespace::copy()); the builtin classes of a copy refer to the namespace that the module created, which
        takes the location of the copy when the copy is added to the tree of a root namespace (see setLocation()).
        For a copy of a copy, this is the namespace that the module created.  Only read when the copy is added (see
        claimLocations()); the namespace that the module created lives as long as its classes, which the copy holds
    */
    const qore_ns_private* copied_from = nullptr;

    //! the location of a namespace that is not in the tree of a root namespace, set once (qore#8665)
    /** Set when the first copy of the namespace is added to the tree of a root namespace (setLocation()), to the path
        of the copy there, and read with acquire semantics by getPath(): threads that add copies of a module's
        namespaces to their Programs and threads that read the paths of the module's builtin classes run at the same
        time.  The string is never changed once set and is freed with the namespace
    */
    mutable std::atomic<const std::string*> location{nullptr};
    q_ns_class_handler_t class_handler = nullptr;

    // namespace key-value store
    mutable QoreThreadLock kvlck;
    typedef std::map<std::string, QoreValue> kvmap_t;
    kvmap_t kvmap;

    // used with builtin namespaces
    DLLLOCAL qore_ns_private(QoreNamespace* n_ns, const char* n) : name(n), ns(n_ns), pub(true),
            builtin(true), constant(this) {
        size_t i = name.rfind("::");
        path = name;
        if (i == std::string::npos) {
            // add the root '::' prefix to the path
            path.insert(0, "::");
        } else {
            if (!i) {
                name.erase(0, 2);
            } else {
                name.erase(0, i + 2);
                // add the root '::' prefix to the path
                path.insert(0, "::");
            }
        }
        const char* mod_name = get_module_context_name();
        if (mod_name) {
            from_modules.emplace_back(mod_name);
        }
        assert(name.rfind("::") == std::string::npos);
        assert(path.rfind("::::", 0) == std::string::npos);
    }

    // called when assimilating
    DLLLOCAL qore_ns_private(const char* n, const qore_ns_private& old)
        : name(n),
            path(old.getPathString()),
            decl_seq(old.decl_seq),
            pub(old.pub),
            builtin(old.builtin),
            constant(this),
            from_modules(old.from_modules) {
        assert(name.rfind("::") == std::string::npos);
        assert(path.rfind("::", 0) == 0);
        assert(path.rfind("::::", 0) == std::string::npos);
        // made last: the QoreNamespace, which owns this object, is not released if the constructor throws (qore#9292)
        QORE_CLASS_COPY_FAULT_POINT();
        ns = new QoreNamespace(this);
    }

    // called when parsing
    DLLLOCAL qore_ns_private(const QoreProgramLocation* loc);

    DLLLOCAL qore_ns_private(const qore_ns_private& old, const QoreParseOptions& po, QoreNamespace* ns)
        : name(old.name),
            // the location of a namespace that has one (qore#8665)
            path(old.getPathString()),
            decl_seq(old.decl_seq),
            ns(ns),
            depth(old.depth),
            root(old.root),
            pub(old.builtin ? true : false),
            builtin(old.builtin),
            imported(old.imported || (!old.root && !old.builtin)),
            classList(old.classList, po, this),
            hashDeclList(old.hashDeclList, po, this),
            enumList(old.enumList, po, this),
            constant(old.constant, po, this),
            nsl(old.nsl, po, *this),
            func_list(old.func_list, this, po),
            var_list(old.var_list, po),
            may_have_user_exports(old.may_have_user_exports),
            class_handler(old.class_handler) {
        // the copy of a namespace that is not in the tree of a root namespace (one that a binary module created)
        // refers to it, so that the namespace takes the location of the copy when the copy is added to such a tree
        // (qore#8665)
        if (!old.root && !old.getRoot()) {
            copied_from = old.copied_from ? old.copied_from : &old;
        }
        if (!old.from_modules.empty()) {
            from_modules = old.from_modules;
        }
        // the destructor does not run if the constructor throws: the members are destroyed, but the typedef entries
        // and the retained namespaces that they hold as raw pointers are released here
        try {
            // copy public typedefs if not disabled by parse options; all typedefs for a debugger; every typedef is
            // a user typedef (no system typedefs exist), and one can name a user class, hashdecl or enum, so it is
            // not inherited when any of them is not: the options win over q_inherit_all_user_code, as they do for
            // the classes, hashdecls and constants themselves (qore#8910)
            if (!(po & (PO_NO_TYPEDEF|PO_NO_INHERIT_USER_CLASSES|PO_NO_INHERIT_USER_HASHDECLS
                        |PO_NO_INHERIT_USER_CONSTANTS))) {
                for (const auto& i : old.typedefMap) {
                    if (i.second->pub || q_inherit_all_user_code) {
                        QORE_CLASS_COPY_FAULT_POINT();
                        std::unique_ptr<TypedefEntry> td(new TypedefEntry(*i.second));
                        // the Program that the namespace is copied into does not export the public typedefs that it
                        // inherited, as it does not export the classes that it inherited (qore#9051)
                        td->inherited = td->pub;
                        // the map holds the entry once the slot is made; a slot that cannot be made leaves the entry
                        // to the holder
                        TypedefEntry*& slot = typedefMap[i.first];
                        assert(!slot);
                        // a failure after the slot is made leaves it empty
                        QORE_CLASS_COPY_FAULT_POINT();
                        slot = td.release();
                    }
                }
            }
            // the namespaces kept by runtimeAssimilate(), whose types the declarations copied above can use, are
            // copied with all of their declarations (they are not visible), so that the copy holds references to
            // those types (qore#7530)
            for (const QoreNamespace* rns : old.retained_ns) {
                QORE_CLASS_COPY_FAULT_POINT();
                std::unique_ptr<QoreNamespace> copy(new QoreNamespace(*rns, QoreParseOptions()));
                copy->priv->parent = this;
                QORE_CLASS_COPY_FAULT_POINT();
                retained_ns.push_back(copy.get());
                copy.release();
            }
        } catch (...) {
            for (auto& i : typedefMap) {
                delete i.second;
            }
            typedefMap.clear();
            deleteRetained();
            throw;
        }
        assert(name.rfind("::") == std::string::npos);
        assert(path.rfind("::", 0) == 0);
        assert(path.rfind("::::", 0) == std::string::npos);
    }

    DLLLOCAL ~qore_ns_private();

    //! returns the full namespace path with the leading "::": its location if it has one (qore#8665)
    /** A namespace that a binary module created and that is not in the tree of a root namespace has the location of
        its first copy added to such a tree once one is (see setLocation()); otherwise its path
    */
    DLLLOCAL const std::string& getPathString() const {
        const std::string* loc = location.load(std::memory_order_acquire);
        return loc ? *loc : path;
    }

    // get the full namespace path with the leading "::"
    DLLLOCAL const char* getPath() const {
        assert(!getPathString().empty());
        return getPathString().c_str();
    }

    DLLLOCAL void getPath(std::string& str, bool anchored = false, bool need_next = false) const {
        str = getPathString();
        if (!anchored) {
            str.erase(0, 2);
        }
        if (need_next && !root) {
            str.append("::");
        }
    }

    //! Returns true if this namespace and every ancestor namespace up to the root is exported
    //! (root, builtin, public, or imported) (qore#8784)
    DLLLOCAL bool isExportedPath() const {
        for (const qore_ns_private* i = this; i; i = i->parent) {
            if (!i->root && !i->builtin && !i->pub && !i->imported) {
                return false;
            }
        }
        return true;
    }

    DLLLOCAL const char* getModuleName() const {
        if (from_modules.empty()) {
            return nullptr;
        }
        // Prefer the contributor whose module name matches the namespace name —
        // that contributor is the namespace's canonical declarer; other contributors
        // are extenders that added classes/symbols into a namespace they did not
        // originally declare.  This preserves the public API contract that
        // getModuleName() reports the "owning" module of a namespace, not just
        // whichever module happened to touch it first.
        for (const auto& m : from_modules) {
            if (m == name) {
                return m.c_str();
            }
        }
        return from_modules.front().c_str();
    }

    //! Override the module attribution of this namespace.
    /** Used by the AOT deserializer to repair cases where a namespace was first
        created under a different module's context (as a dependency-induced
        extension) and is later re-encountered by the owning module itself.
        Mirrors the parseAssimilate() repair at qore_ns_private::parseAssimilate().
    */
    DLLLOCAL void overrideFromModule(const char* mod_name) {
        if (mod_name) {
            addModuleName(mod_name);
        } else {
            from_modules.clear();
        }
    }

    //! Sets a key value in the namespace's key-value store
    /** @param key the key to store
        @param value the value to store

        @return any value previously stored in that key; must be dereferenced by the caller

        @since %Qore 1.0.13
    */
    DLLLOCAL QoreValue setKeyValue(const std::string& key, QoreValue val);

    //! Sets a key value in the namespace's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param value the value to store; must be already referenced for storage

        @return returns \a value if another value already exists for that key, otherwise returns no value

        @note if \a value is returned, the caller must dereference it

        @since %Qore 1.0.13
    */
    DLLLOCAL QoreValue setKeyValueIfNotSet(const std::string& key, QoreValue val);

    //! Sets a key value in the namespace's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param value the string to store; will be converted to a QoreStringNode if stored

        @note All namespace key-value operations are atomic

        @since %Qore 1.0.13
    */
    DLLLOCAL bool setKeyValueIfNotSet(const std::string& key, const char* str);

    //! Returns a referenced key value from the namespace's key-value store
    /** @param key the key to check

        @return the value corersponding to the key; the caller is responsible for dereferencing the value returned

        @since %Qore 1.0.13
    */
    DLLLOCAL QoreValue getReferencedKeyValue(const std::string& key) const;

    //! Returns a referenced key value from the namespace's key-value store
    /** @param key the key to check

        @return the value corersponding to the key; the caller is responsible for dereferencing the value returned

        @since %Qore 1.0.13
    */
    DLLLOCAL QoreValue getReferencedKeyValue(const char* key) const;

    DLLLOCAL void getNsList(nslist_t& nsl) const {
        //printd(5, "qore_ns_private::getNsList() this: %p '%s::' root: %d\n", this, name.c_str(), root);
        if (root)
            return;

        const qore_ns_private* w = this;
        while (w && w->parent) {
            nsl.push_front(w);
            w = w->parent;
        }
    }

    //! releases all content of the namespace, leaving it empty; see QoreNamespace::purge()
    DLLLOCAL void purgeAll(ExceptionSink* xsink);

    //! returns true if the namespace holds nothing, including key-value properties
    DLLLOCAL bool isReleased() const {
        AutoLocker al(kvlck);
        return isEmpty() && kvmap.empty();
    }

    // destroys the object and frees all associated memory
    DLLLOCAL void purge() {
        constant.reset();

        // Invalidate the parent-namespace back-pointers first: classes, hashdecls, and enums are reference
        // counted independently of the namespace that declares them and routinely outlive it (an
        // object holds only a dependency reference to its Program, so the class survives
        // qore_program_private::del() destroying the namespace tree).  Leaving the back-pointer set
        // makes every later use — QoreClass::getProgram(), getMethodForEval() — read freed memory.
        classList.namespaceDeleted(this);
        hashDeclList.namespaceDeleted(this);
        enumList.namespaceDeleted(this);

        classList.reset();

        hashDeclList.reset();

        enumList.reset();

        nsl.reset();

        deleteRetained();
    }

    //! Deletes the namespaces that runtimeAssimilate() kept (qore#7530)
    DLLLOCAL void deleteRetained() {
        for (QoreNamespace* rns : retained_ns) {
            delete rns;
        }
        retained_ns.clear();
    }

    //! Returns true iff this namespace has no content.
    /** Used to drop empty module-tagged stubs that arise when a child
        Program inherits a parent namespace tree under parse options
        (PO_NO_INHERIT_USER_CLASSES etc.) that strip every member of the
        copied namespace.  Such empty stubs would otherwise shadow the
        real module's namespace during get_module_root_ns lookup and
        cause Java/Kotlin compiles to see 0 classes for the package.
    */
    DLLLOCAL bool isEmpty() const {
        return classList.empty()
            && hashDeclList.empty()
            && enumList.empty()
            && constant.empty()
            && func_list.empty()
            && var_list.vmap.empty()
            && typedefMap.empty()
            && nsl.empty()
            && class_handler == nullptr;
    }

    //! Recursively resolves cross-namespace parent hashdecl pointers in this namespace and all child namespaces
    /** This must be called after the entire namespace tree is constructed.
        @param root the root namespace to use for lookups
    */
    DLLLOCAL void resolveExternalParentHashDeclsRecursive(qore_root_ns_private* root) {
        hashDeclList.resolveExternalParentHashDecls(root);
        nsl.resolveExternalParentHashDeclsRecursive(root);
    }

    DLLLOCAL qore_root_ns_private* getRoot() {
        qore_ns_private* w = this;
        while (w->parent) {
            w = (qore_ns_private*)w->parent;
        }

        return w->root ? reinterpret_cast<qore_root_ns_private*>(w) : nullptr;
    }

    DLLLOCAL const qore_root_ns_private* getRoot() const {
        const qore_ns_private* w = this;
        while (w->parent) {
            w = (qore_ns_private*)w->parent;
        }

        return w->root ? reinterpret_cast<const qore_root_ns_private*>(w) : nullptr;
    }

    DLLLOCAL QoreProgram* getProgram() const;

    DLLLOCAL void setClassHandler(q_ns_class_handler_t n_class_handler);

    // finds a local class in the committed class list, if not found executes the class handler
    DLLLOCAL QoreClass* findLoadClass(const char* cname) {
        //printd(5, "qore_ns_private::findLoadClass('%s') this: %p ('%s') class_handler: %p found: %d\n", cname, this,
        //  name.c_str(), class_handler, classList.find(cname));
        QoreClass* qc = classList.find(cname);
        if (!qc && class_handler)
            qc = class_handler(ns, cname);
        return qc;
    }

    DLLLOCAL void getGlobalVars(QoreHashNode& h) const {
        std::string path;
        getPath(path);
        var_list.getGlobalVars(path, h);
        nsl.getGlobalVars(h);
    }

    //! appends the values of the static variables of the classes of the namespace and its subnamespaces to \a rv,
    //! referenced (qore#6948); see QoreClassList::getStaticVarValuesForCheck()
    DLLLOCAL int getStaticVarValuesForCheck(QoreListNode& rv) const {
        if (classList.getStaticVarValuesForCheck(rv)) {
            return -1;
        }
        return nsl.getStaticVarValuesForCheck(rv);
    }

    //! adds the thread_local variables of the namespace and its subnamespaces with their namespace-qualified names
    //! (qore#2685)
    DLLLOCAL void getThreadVars(std::vector<std::pair<std::string, Var*>>& vars) const {
        std::string path;
        getPath(path);
        var_list.getThreadVars(path, vars);
        nsl.getThreadVars(vars);
    }

    DLLLOCAL void clearConstants(ConstantReleaseList& l);
    //! Releases the values of the constants and of the properties that clearConstants() clears, at once and without
    //! allocating, for a Program whose construction fails, whose code has not run (qore#8772)
    DLLLOCAL void releaseConstants(ExceptionSink* xsink);
    //! Adds the references to the constants of classes that the class lists of the namespace tree hold to \a holds
    DLLLOCAL void countClassConstantHolds(class_const_holds_t& holds) const;
    //! Appends references to the values of the constants that clearConstants() would clear, leaving them (qore#8590)
    /** @param l the values
        @param holds the references of the whole Program, given by countClassConstantHolds(); see
        qore_class_private::collectConstantValues()
    */
    DLLLOCAL void collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const;
    DLLLOCAL void clearData(ExceptionSink* xsink);
    DLLLOCAL void deleteData(ExceptionSink* xsink);

    //! Adds the user class, hashdecl and enum declarations of the namespace and its subnamespaces (issue #5790)
    DLLLOCAL void getTypeOwners(std::vector<QoreTypeOwner*>& owners);
    //! Adds the user declarations that a rollback of the pending parse removes: the pending ones of the namespace tree
    //! and every one of the namespaces it added (issue #6419)
    DLLLOCAL void getRollbackTypeOwners(std::vector<QoreTypeOwner*>& owners);
    //! marks the class lists of the namespace tree as owned by a Program releasing its values; see QoreClassList::setVarsReleased()
    DLLLOCAL void setVarsReleased();
    //! marks the classes of the namespace tree whose source Program is \a pgm as closed by its teardown; see
    //! qore_class_private::source_closed
    DLLLOCAL void markSourceClosed(const QoreProgram* pgm);
    //DLLLOCAL void deleteClearData(ExceptionSink* xsink);

    DLLLOCAL void parseAssimilate(QoreNamespace* ns);
    DLLLOCAL void runtimeAssimilate(QoreNamespace* ns);

    DLLLOCAL void updateDepthRecursive(unsigned ndepth);

    //! sets the path of this namespace and of the namespaces below it from the path of its parent (qore#8785)
    /** A namespace that a binary module creates with a short path (<tt>new QoreNamespace("Option")</tt>, path
        \c "::Option") is at the path of the namespace that it is added to followed by its name, as a namespace created
        with its full path is: each place that gives a namespace a parent calls this, so that the stored path of every
        namespace is its location in its tree.  A path is written only if it changes; the namespaces below are visited
        in any case, as one of them can have been given a parent while this namespace had another path.
    */
    DLLLOCAL void updatePathRecursive();

    //! returns true if the namespace has its location: it is in the tree of a root namespace, or it is a namespace
    //! that a binary module created whose copy was added to such a tree (qore#8665)
    DLLLOCAL bool hasLocation() const {
        return root || location.load(std::memory_order_acquire) || getRoot();
    }

    //! gives the namespaces that the namespaces of this tree are copies of the locations of their copies (qore#8665)
    /** Called when the tree is added to the tree of a root namespace, with the paths of its namespaces updated (see
        updatePathRecursive()): each namespace of the tree that is a copy of a namespace that a binary module created
        (copied_from) gives it its path (setLocation()).

        @param err the error if a namespace has another location already

        @return 0 for OK, -1 if a namespace has another location; the namespaces before it in the tree keep the
        locations set
    */
    DLLLOCAL int claimLocations(std::string& err) const;

    //! sets the location of this namespace, which is not in the tree of a root namespace, once (qore#8665)
    /** @param loc the path of a copy of the namespace in the tree of a root namespace
        @param err the error if the namespace has another location already

        @return 0 for OK (also if the namespace has this location already), -1 if it has another location
    */
    DLLLOCAL int setLocation(const std::string& loc, std::string& err) const;

    //! Updates the located type paths of this namespace's hashdecls and enums (lock-free, qore#8847)
    DLLLOCAL void updateDeclLocationPaths(const std::string& loc) const;

    //! Recursively updates the located type paths of hashdecls and enums in this newly attached tree (qore#8847)
    DLLLOCAL void updateDeclLocationPathsRecursive() const;

    DLLLOCAL int parseAddPendingClass(const QoreProgramLocation* loc, const NamedScope& n, QoreClass* oc);
    DLLLOCAL int parseAddPendingClass(const QoreProgramLocation* loc, QoreClass* oc);

    DLLLOCAL int parseAddPendingHashDecl(const QoreProgramLocation* loc, const NamedScope& n,
            TypedHashDecl* hashdecl);
    DLLLOCAL int parseAddPendingHashDecl(const QoreProgramLocation* loc, TypedHashDecl* hashdecl);

    DLLLOCAL int parseAddPendingEnum(const QoreProgramLocation* loc, const NamedScope& n,
            QoreEnumDecl* enumdecl);
    DLLLOCAL int parseAddPendingEnum(const QoreProgramLocation* loc, QoreEnumDecl* enumdecl);

    //! Registers an enum's members as constants of this namespace, the enum's member-access namespace
    /** Every path that makes an enum's members addressable as \c Enum::Member comes here: a parsed
        declaration, a module merge, a system enum and a deserialized <tt>.qo</tt> shell.

        Each member is declared where its enum is declared.  A compile that folds \c Enum::Member leaves no
        trace of it in the emitted object, so the constant's location is the only record of the provider -- a
        builtin location drops the build dependency altogether.  A system enum's declaration location is
        builtin, so its members stay builtin.

        Members already present are left alone.
    */
    DLLLOCAL void addEnumMemberConstants(const qore_enum_decl_private& enum_priv) {
        addEnumMemberConstants(constant, nullptr, enum_priv);
    }

    //! Adds the members of an enum that neither \a dest nor \a target has to \a dest as constants
    /** see addEnumMemberConstants(const qore_enum_decl_private&); there is no cancellation check, as an enum would have
        only a part of its members in its namespace

        @param dest the list that the constants are added to
        @param target the list that a merge moves the constants of \a dest to, or nullptr (qore#9292)
        @param enum_priv the enum
    */
    DLLLOCAL static void addEnumMemberConstants(ConstantList& dest, const ConstantList* target,
            const qore_enum_decl_private& enum_priv);

    DLLLOCAL bool addGlobalVars(qore_root_ns_private& rns);

    DLLLOCAL cnemap_t::iterator parseAddConstant(const QoreProgramLocation* loc, const char* name, QoreValue value,
            bool pub, const QoreTypeInfo* typeInfo = nullptr, QoreParseTypeInfo* parseTypeInfo = nullptr);

    DLLLOCAL void parseAddConstant(const QoreProgramLocation* loc, const NamedScope& name, QoreValue value,
            bool pub, const QoreTypeInfo* typeInfo = nullptr, QoreParseTypeInfo* parseTypeInfo = nullptr);

    //! Adds a typedef to the namespace; returns the TypedefEntry* on success, nullptr on error
    DLLLOCAL TypedefEntry* parseAddTypedef(const QoreProgramLocation* loc, const char* name,
            const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub);

    //! Adds a typedef to the namespace (scoped version for use inside unattached namespaces)
    DLLLOCAL void parseAddTypedef(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub);

    //! Finds a typedef in this namespace
    DLLLOCAL const TypedefEntry* findLocalTypedef(const char* name) const;

    DLLLOCAL int parseAddMethodToClass(const QoreProgramLocation* loc, const NamedScope& name,
            MethodVariantBase* qcmethod, bool static_flag);

    //! Returns true if the class was declared by the code of a parse that is not committed yet
    /** Such a declaration can still be removed, and its code may not be initialized: it is not copied into another
        Program
    */
    DLLLOCAL bool isPendingClass(const char* name) const {
        return std::find(pending_class_names.begin(), pending_class_names.end(), name) != pending_class_names.end();
    }

    //! as isPendingClass() for a hashdecl
    DLLLOCAL bool isPendingHashDecl(const char* name) const {
        return std::find(pending_hashdecl_names.begin(), pending_hashdecl_names.end(), name)
            != pending_hashdecl_names.end();
    }

    //! as isPendingClass() for a global variable
    DLLLOCAL bool isPendingGlobalVar(const char* name) const {
        return std::find(pending_var_names.begin(), pending_var_names.end(), name) != pending_var_names.end();
    }

    DLLLOCAL int checkImportFunction(const char* name, ExceptionSink* xsink) {
        //printd(5, "qore_ns_private::checkImportFunction(%s) this: %p\n", name, this);

        if (func_list.findNode(name)) {
            xsink->raiseException("FUNCTION-IMPORT-ERROR", "function '%s' already exists in this namespace", name);
            return -1;
        }

        return 0;
    }

    DLLLOCAL FunctionEntry* runtimeImportFunction(ExceptionSink* xsink, QoreFunction* u,
            const char* new_name = nullptr, bool inject = false) {
        const char* fn = new_name ? new_name : u->getName();
        if (checkImportFunction(fn, xsink))
            return 0;

        return func_list.import(fn, u, this, inject);
    }

    DLLLOCAL int checkImportClass(const char* cname, ExceptionSink* xsink) {
        //printd(5, "qore_ns_private::checkImportClass(%s) this: %p\n", name, this);

        if (classList.find(cname)) {
            xsink->raiseException("CLASS-IMPORT-ERROR", "class '%s' already exists in namespace '%s'", cname,
                name.c_str());
            return -1;
        }
        if (hashDeclList.find(cname)) {
            xsink->raiseException("CLASS-IMPORT-ERROR", "hashdecl '%s' already exists in namespace '%s'", cname,
                name.c_str());
            return -1;
        }
        if (nsl.find(cname)) {
            xsink->raiseException("CLASS-IMPORT-ERROR", "a subnamespace named '%s' already exists in namespace '%s'",
                cname, name.c_str());
            return -1;
        }

        return 0;
    }

    DLLLOCAL int checkImportHashDecl(const char* hdname, ExceptionSink* xsink) {
        //printd(5, "qore_ns_private::checkImportHashDecl(%s) this: %p\n", hdname, this);

        if (hashDeclList.find(hdname)) {
            xsink->raiseException("HASHDECL-IMPORT-ERROR", "hashdecl '%s' already exists in namespace '%s'", hdname,
                name.c_str());
            return -1;
        }
        if (classList.find(hdname)) {
            xsink->raiseException("HASHDECL-IMPORT-ERROR", "class '%s' already exists in namespace '%s'", hdname,
                name.c_str());
            return -1;
        }

        return 0;
    }

    DLLLOCAL QoreClass* runtimeImportClass(ExceptionSink* xsink, const QoreClass* c, QoreProgram* spgm,
            q_setpub_t set_pub, const char* new_name = nullptr, bool inject = false,
            const qore_class_private* injectedClass = nullptr, bool reexport = false);

    DLLLOCAL TypedHashDecl* runtimeImportHashDecl(ExceptionSink* xsink, const TypedHashDecl* hd, QoreProgram* spgm,
            q_setpub_t set_pub, const char* new_name = nullptr, bool reexport = false);

    DLLLOCAL const FunctionEntry* runtimeFindFunctionEntry(const char* name) {
        return func_list.findNode(name, true);
    }

    DLLLOCAL const QoreFunction* runtimeFindFunction(const char* name) {
        return func_list.find(name, true);
    }

    DLLLOCAL const QoreFunction* findAnyFunction(const char* name) {
        return func_list.find(name, false);
    }

    DLLLOCAL QoreNamespace* findCreateNamespace(const char* nme, bool user, bool& is_new, qore_root_ns_private* rns);
    DLLLOCAL QoreNamespace* findCreateNamespacePath(const nslist_t& nsl, bool user, bool& is_new, bool pub = false);
    DLLLOCAL QoreNamespace* findCreateNamespacePath(const NamedScope& nspath, bool pub, bool user, bool& is_new,
            int ignore_end = 1);

    DLLLOCAL TypedHashDecl* parseFindLocalHashDecl(const char* name) {
        return hashDeclList.find(name);
    }

    DLLLOCAL QoreEnumDecl* parseFindLocalEnum(const char* name) {
        return enumList.find(name);
    }

    DLLLOCAL QoreValue getConstantValue(const char* name, const QoreTypeInfo*& typeInfo, bool& found,
            const QoreProgramLocation* consumer_loc = nullptr);
    DLLLOCAL QoreClass* parseFindLocalClass(const char* name);
    DLLLOCAL qore_ns_private* parseAddNamespace(QoreNamespace* nns);

    DLLLOCAL void addModuleNamespace(qore_ns_private* nns, QoreModuleContext& qmc);
    DLLLOCAL void addCommitNamespaceIntern(qore_ns_private* nns);

    //! Returns true if a declaration added to this namespace is owned by a Program: it is attached to a Program's
    //! root namespace, and it is not the namespace of a module (qore#7540)
    DLLLOCAL bool ownedByProgram() const;

    //! Marks the original builtin declarations of the namespace tree \a tree as Program-local, if this namespace, to
    //! which it is added, is owned by a Program (ownedByProgram(); qore#7540)
    /** Called before the tree is published, under the runtime namespace write lock: a class whose own namespace is in
        the tree, a hashdecl that is not a copy and an enum that is the original are marked; copies of declarations of a
        module or of the static system namespace, which share their private data, are not.
    */
    DLLLOCAL void markProgramLocal(qore_ns_private& tree) const;

    //! Throws a QoreStandardException (\c RUNTIME-DECLARATION-ERROR) if the signature of a builtin variant that is
    //! added to a namespace that no Program owns names a mortal declaration
    //! (qore#7680)
    DLLLOCAL void checkSharedVariant(const char* fname, const BuiltinFunctionVariantBase& bv) const;
    DLLLOCAL void addNamespace(qore_ns_private* nns);

    DLLLOCAL int parseInit();
    DLLLOCAL void parseResolveHierarchy();
    DLLLOCAL void parseResolveClassMembers();
    DLLLOCAL void parseResolveAbstract();
    //! resolves the typedefs declared in this parse, each in the namespace that declares it
    DLLLOCAL int parseInitTypedefs();

    //! Compares the redeclarations of inherited typedefs that the pending parse made with the typedefs kept in their
    //! place, and raises a parse error for each of another type (qore#8975); releases the redeclarations
    /** @return 0 if every redeclaration has the type of its typedef, -1 otherwise
    */
    DLLLOCAL int parseCheckTypedefRedeclarations();

    //! initializes the enums of this namespace and of the namespaces in it (qore#9207)
    DLLLOCAL int parseInitEnums();

    //! Initializes the redeclarations of public enums of other modules that the pending parse made in this namespace
    //! and compares them with the enums kept in their place; raises a parse error for each with another base type or
    //! other members or values (qore#9159); releases the redeclarations
    /** Called once the enums of the parse are initialized (parseCheckEnumRedeclarationTree()), so that the values of a
        redeclaration are resolved with the declarations of the whole parse; a redeclaration whose initialization
        fails is not compared, and none is initialized once the parse has failed

        @return 0 if every redeclaration has the members and values of its enum, -1 otherwise
    */
    DLLLOCAL int parseCheckEnumRedeclarations();

    //! Calls parseCheckEnumRedeclarations() in this namespace and in its subnamespaces
    DLLLOCAL int parseCheckEnumRedeclarationTree();
    DLLLOCAL int parseInitConstants();

    //! Compares the redeclarations of public constants of other modules that the pending parse made in this namespace
    //! with the constants kept in their place, and raises a parse error for each with another value (qore#9159);
    //! releases the redeclarations
    /** Called once all the constants of the parse are initialized (parseCheckConstantRedeclarationTree()), so that
        initializing a redeclaration initializes no other constant

        @return 0 if every redeclaration has the value of its constant, -1 otherwise
    */
    DLLLOCAL int parseCheckConstantRedeclarations();

    //! Calls parseCheckConstantRedeclarations() in this namespace and in its subnamespaces
    DLLLOCAL int parseCheckConstantRedeclarationTree();
    //! Moves what the pending parse added to the namespace and its subnamespaces to \a removed
    /** What was committed before stays.  No value is released here; see QoreRollbackRemoval
    */
    DLLLOCAL void parseRollback(QoreRollbackRemoval& removed);
    //! Deletes everything in a namespace that is deleted afterwards (QoreNamespaceList::parseRemove())
    DLLLOCAL void parseReset(ExceptionSink* xsink);
    DLLLOCAL void parseCommit();
    //! Initializes the constants and static variables of the namespace that no commit has initialized yet
    /** Called for the root namespace only by qore_root_ns_private::parseCommitRuntimeInit()
    */
    DLLLOCAL void parseCommitRuntimeInit(ExceptionSink* xsink);

    DLLLOCAL Var* runtimeMatchGlobalVar(const NamedScope& nscope, const qore_ns_private*& rns) const;
    DLLLOCAL const ConstantEntry* runtimeMatchNamespaceConstant(const NamedScope& nscope,
            const qore_ns_private*& rns) const;
    DLLLOCAL const QoreClass* runtimeMatchScopedClassWithMethod(const NamedScope& nscope) const;
    DLLLOCAL const QoreClass* runtimeMatchClass(const NamedScope& nscope, const qore_ns_private*& rns) const;
    DLLLOCAL const qore_ns_private* runtimeMatchNamespace(const NamedScope& nscope, int offset = 0) const;
    DLLLOCAL const qore_ns_private* runtimeMatchAddClass(const NamedScope& nscope, bool& fnd) const;

    DLLLOCAL const TypedHashDecl* runtimeMatchHashDecl(const NamedScope& nscope, const qore_ns_private*& rns) const;

    DLLLOCAL const QoreEnumDecl* runtimeMatchEnum(const NamedScope& nscope, const qore_ns_private*& rns) const;

    DLLLOCAL const FunctionEntry* runtimeMatchFunctionEntry(const NamedScope& nscope) const;
    DLLLOCAL const qore_ns_private* runtimeMatchAddFunction(const NamedScope& nscope, bool& fnd) const;

    //DLLLOCAL const QoreFunction* parseMatchFunction(const NamedScope& nscope, unsigned& match) const;

    DLLLOCAL const FunctionEntry* parseMatchFunctionEntry(const NamedScope& nscope, unsigned& match) const;

    DLLLOCAL QoreNamespace* resolveNameScope(const QoreProgramLocation* loc, const NamedScope& name) const;
    DLLLOCAL QoreNamespace* parseMatchNamespace(const NamedScope& nscope, unsigned& matched) const;

    DLLLOCAL TypedHashDecl* parseMatchScopedHashDecl(const NamedScope& name, unsigned& matched);
    DLLLOCAL const QoreEnumDecl* parseMatchScopedEnum(const NamedScope& name, unsigned& matched);
    DLLLOCAL TypedefEntry* parseMatchScopedTypedef(const NamedScope& name, unsigned& matched);

    DLLLOCAL QoreClass* parseMatchScopedClass(const NamedScope& name, unsigned& matched);
    DLLLOCAL QoreClass* parseMatchScopedClassWithMethod(const NamedScope& nscope, unsigned& matched);

    DLLLOCAL QoreValue parseCheckScopedReference(const QoreProgramLocation* loc, const NamedScope& ns, unsigned& m,
            const QoreTypeInfo*& typeInfo, bool& found, bool abr) const;

    DLLLOCAL QoreValue parseFindLocalConstantValue(const QoreProgramLocation* loc, const NamedScope& ns, unsigned& m,
            const QoreTypeInfo*& typeInfo, bool& found, bool abr) const;

    DLLLOCAL QoreValue parseFindLocalConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
            const QoreProgramLocation* consumer_loc = nullptr);
    DLLLOCAL QoreNamespace* parseFindLocalNamespace(const char* nname);

    DLLLOCAL QoreValue parseMatchScopedConstantValue(const NamedScope& name, unsigned& matched,
            const QoreTypeInfo*& typeInfo, bool& found, const QoreProgramLocation* consumer_loc = nullptr);

    DLLLOCAL FunctionEntry* addPendingVariantIntern(const char* fname, AbstractQoreFunctionVariant* v, bool& new_func);

    DLLLOCAL void addBuiltinVariant(const char* name, AbstractQoreFunctionVariant* v);
    DLLLOCAL void addBuiltinModuleVariant(const char* name, AbstractQoreFunctionVariant* v, QoreModuleContext& qmc);
    DLLLOCAL void addBuiltinVariantIntern(const char* name, AbstractQoreFunctionVariant* v);

    template <typename T, class B>
    DLLLOCAL void addBuiltinVariant(const char* name, T f, int64 flags, int64 functional_domain,
            const QoreTypeInfo* returnTypeInfo, unsigned num_params, va_list args) {
        //printd(5, "qore_ns_private::addBuiltinVariant('%s', %p, flags=%lld) BEFORE\n", name, f, flags);
        type_vec_t typeList;
        arg_vec_t defaultArgList;
        name_vec_t nameList;
        if (num_params)
            qore_process_params(num_params, typeList, defaultArgList, nameList, args);

        //printd(5, "qore_ns_private::addBuiltinVariant('%s', %p, flags=%lld, domain=%lld, ret=%s, num_params=%d, "
        //    "...)\n", name, f, flags, functional_domain, QoreTypeInfo::getName(returnTypeInfo), num_params);
        addBuiltinVariant(name, B::create(f, flags, functional_domain, returnTypeInfo, typeList, defaultArgList,
            nameList));
    }

    template <typename T, class B>
    DLLLOCAL void addBuiltinVariant(void* ptr, const char* name, T f, int64 flags, int64 functional_domain,
            const QoreTypeInfo* returnTypeInfo, unsigned num_params, va_list args) {
        //printd(5, "qore_ns_private::addBuiltinVariant('%s', %p, flags=%lld) BEFORE\n", name, f, flags);
        type_vec_t typeList;
        arg_vec_t defaultArgList;
        name_vec_t nameList;
        if (num_params)
            qore_process_params(num_params, typeList, defaultArgList, nameList, args);

        //printd(5, "qore_ns_private::addBuiltinVariant('%s', %p, flags=%lld, domain=%lld, ret=%s, num_params=%d, "
        //    "...)\n", name, f, flags, functional_domain, QoreTypeInfo::getName(returnTypeInfo), num_params);
        addBuiltinVariant(name, new B(ptr, f, flags, functional_domain, returnTypeInfo, typeList, defaultArgList,
            nameList));
    }

    DLLLOCAL void scanMergeCommittedNamespace(const qore_ns_private& mns, QoreModuleContext& qmc) const;
    //! Merges the exported declarations of a module's namespace into this namespace of an importing Program
    /** All or nothing: if std::bad_alloc is thrown, this namespace, its subnamespaces and the indexes of the root
        namespace are as they were (qore#9292; see QoreNamespaceMerge)

        @param mns the module's namespace
        @param module_var_importer the importing Program if the module is trusted, whose references to the module's
        public variables are then read-only when it is restricted (qore#5664), otherwise nullptr
    */
    DLLLOCAL void copyMergeCommittedNamespace(const qore_ns_private& mns, QoreProgram* module_var_importer);

    //! Marks the references to trusted modules' public variables that a new Program got with this namespace
    /** Called for each namespace of a new Program's root namespace copied from \a src_pgm (qore#5664)
        @param importer the new Program
        @param src_trusted_module true if the namespace was copied from the Program of a trusted module
    */
    DLLLOCAL void markCopiedModuleVarImports(QoreProgram* importer, bool src_trusted_module);

    DLLLOCAL int parseInitGlobalVars();

    DLLLOCAL int checkGlobalVarDecl(Var* v, const NamedScope& vname);

    //! raises a parse exception if a public thread_local variable is declared in a module
    /** A module's public variable is one variable shared by every Program that imports the module, so a public
        thread_local variable would let any importer set a value on a thread that any other importer reads on the same
        thread (qore#5662).  A public thread_local variable of a Program, which the Program passes to the child Programs
        it creates, is allowed.

        @return 0 if the declaration is allowed, -1 if a parse exception was raised
    */
    DLLLOCAL static int checkPublicThreadLocalDecl(const Var& v);

    //! appends the path of each public thread_local variable in an exported namespace tree to a list
    /** A module parsed from source cannot declare one (see checkPublicThreadLocalDecl()); an AOT module image compiled
        before the declaration was refused, by a qcc with the same AOT runtime identity, can still hold one, and the
        module merge refuses it (see qore_root_ns_private::scanMergeCommittedNamespace()).

        The check is not made when the image's GLOBALS section is deserialized: the deserializer is an AOT runtime
        identity input, and with a changed identity every image compiled before the change is refused anyway, so a
        check there could never see such an image.

        @param mns the namespace to scan, with its exported subnamespaces
        @param path the namespace path of \a mns, ending with \c "::", or empty for the root namespace
        @param list the list to append to: each path is quoted and separated from the previous one by \c ", "
    */
    DLLLOCAL static void scanExportedThreadLocals(const qore_ns_private& mns, const std::string& path,
            std::string& list);

    DLLLOCAL void parseAddGlobalVarDecl(const QoreProgramLocation* loc, char* name, const QoreTypeInfo* typeInfo,
            QoreParseTypeInfo* parseTypeInfo, bool pub, qore_var_t type);

    DLLLOCAL void setPublic();

    DLLLOCAL void runtimeImportSystemClasses(const qore_ns_private& source, qore_root_ns_private& rns,
            ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemHashDecls(const qore_ns_private& source, qore_root_ns_private& rns,
            ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemConstants(const qore_ns_private& source, qore_root_ns_private& rns,
            ExceptionSink* xsink);
    DLLLOCAL void runtimeImportSystemFunctions(const qore_ns_private& source, qore_root_ns_private& rns,
            ExceptionSink* xsink);

    DLLLOCAL static void addNamespace(QoreNamespace& ns, QoreNamespace* nns) {
        ns.priv->addNamespace(nns->priv);
    }

    DLLLOCAL static QoreValue parseResolveReferencedClassConstant(const QoreProgramLocation* loc, QoreClass* qc,
            const char* name, const QoreTypeInfo*& typeInfo, bool& found);

    DLLLOCAL static ConstantList& getConstantList(const QoreNamespace* ns) {
        return ns->priv->constant;
    }

    DLLLOCAL static const QoreFunction* runtimeFindFunction(QoreNamespace& ns, const char* name) {
        return ns.priv->runtimeFindFunction(name);
    }

    DLLLOCAL static const FunctionEntry* runtimeFindFunctionEntry(QoreNamespace& ns, const char* name) {
        return ns.priv->runtimeFindFunctionEntry(name);
    }

    DLLLOCAL static QoreListNode* getUserFunctionList(QoreNamespace& ns) {
        return ns.priv->func_list.getList();
    }

    DLLLOCAL static void parseAddPendingClass(QoreNamespace& ns, const QoreProgramLocation* loc, const NamedScope& n,
            QoreClass* oc) {
        ns.priv->parseAddPendingClass(loc, n, oc);
    }

    DLLLOCAL static void parseAddNamespace(QoreNamespace& ns, QoreNamespace* nns) {
        ns.priv->parseAddNamespace(nns);
    }

    DLLLOCAL static void parseAddConstant(QoreNamespace& ns, const QoreProgramLocation* loc, const NamedScope& name,
            QoreValue value, bool pub, const QoreTypeInfo* typeInfo = nullptr) {
        ns.priv->parseAddConstant(loc, name, value, pub, typeInfo);
    }

    DLLLOCAL static void parseCommit(QoreNamespace& ns) {
        ns.priv->parseCommit();
    }

    DLLLOCAL static void purge(QoreNamespace& ns) {
        ns.priv->purge();
    }

    DLLLOCAL static qore_ns_private* get(QoreNamespace& ns) {
        return ns.priv;
    }

    DLLLOCAL static const qore_ns_private* get(const QoreNamespace& ns) {
        return ns.priv;
    }

    DLLLOCAL static bool isPublic(const QoreNamespace& ns) {
        return ns.priv->pub;
    }

    DLLLOCAL static bool isUserPublic(const QoreNamespace& ns) {
        return ns.priv->pub && !ns.priv->builtin;
    }

    //! Marks this namespace and its ancestor chain as possibly holding user declarations (qore#8708)
    DLLLOCAL void markMayHaveUserExports() {
        for (qore_ns_private* p = this; p && !p->may_have_user_exports;
                p = const_cast<qore_ns_private*>(p->parent)) {
            p->may_have_user_exports = true;
        }
    }

    //! Returns true if importing the namespace's Program as a module would export anything from the namespace
    /** Only the namespace's own exportable declarations count, and those of its subnamespaces; declarations the
        Program received by importing modules are not exported again.
    */
    DLLLOCAL bool hasUserExports() const;

    //! Returns true if a public user class of this namespace is exported when its Program is imported as a module
    /** A class injected into a builtin namespace below the root namespace (Program::importClass() with \a inject)
        replaces a system class in the Program that injected it only, so it is not exported: the Program that imports
        the module has the system class or its own injection.  Only the declarations of a module in such a namespace
        are exported (qore#8708).  The root namespace exports the classes injected into it.
    */
    DLLLOCAL bool isExportedClass(const QoreClass& qc) const;

    //! Returns true if a subnamespace is exported when this namespace's Program is imported as a module
    /** A namespace created only to hold declarations imported from modules has nothing of its own to export, so
        it is not exported either.  A builtin namespace is exported only when a user module has added exportable
        declarations or subnamespaces to it (never its own builtin contents); the conservative
        \a may_have_user_exports flag avoids scanning unmodified builtin namespaces on every module import
        (qore#8708).  Namespaces the Program declared itself are always exported when public.
    */
    DLLLOCAL static bool isExportedNamespace(const QoreNamespace& ns) {
        if (!ns.priv->pub) {
            return false;
        }
        if (!ns.priv->builtin && !ns.priv->imported) {
            return true;
        }
        if (ns.priv->builtin && !ns.priv->may_have_user_exports) {
            return false;
        }
        return ns.priv->hasUserExports();
    }

private:
    // not implemented
    DLLLOCAL qore_ns_private(const qore_ns_private&) = delete;
    // not implemented
    DLLLOCAL qore_ns_private& operator=(const qore_ns_private&) = delete;

protected:
    // modules that contributed to this namespace, in insertion order (deduplicated)
    /** A namespace can host content from multiple modules — for example, two modules each
        declaring `public namespace HttpServer { ... }` and exporting different classes.
        Tracking all contributors prevents lookups by module name from failing because the
        single-string `from_module` slot was overwritten by a later contributor with a
        different name from the original.

        Lookups should use isFromModule(name); getModuleName() returns the first
        contributor for backward compatibility (used in error messages, serialization,
        and the public DLLEXPORT QoreNamespace::getModuleName() API).
    */
    std::vector<std::string> from_modules;

    // called from the root namespace constructor only
    DLLLOCAL qore_ns_private(QoreNamespace* n_ns) : path("::"), ns(n_ns), root(true), pub(true), builtin(true),
            constant(this) {
    }

    DLLLOCAL void setModuleName() {
        assert(from_modules.empty());
        const char* mod_name = get_module_context_name();
        if (mod_name) {
            from_modules.emplace_back(mod_name);
        }
    }

public:
    //! Adds a module to this namespace's contributor set if not already present
    DLLLOCAL void addModuleName(const std::string& mod) {
        for (const auto& m : from_modules) {
            if (m == mod) {
                return;
            }
        }
        from_modules.push_back(mod);
    }

    DLLLOCAL void addModuleName(const char* mod) {
        if (!mod || !*mod) {
            return;
        }
        for (const auto& m : from_modules) {
            if (m == mod) {
                return;
            }
        }
        from_modules.emplace_back(mod);
    }

    //! Returns true iff this namespace has the given module as one of its contributors
    DLLLOCAL bool isFromModule(const char* mod) const {
        if (!mod) {
            return false;
        }
        for (const auto& m : from_modules) {
            if (m == mod) {
                return true;
            }
        }
        return false;
    }

    //! Returns the full list of contributing modules (in insertion order)
    DLLLOCAL const std::vector<std::string>& getModuleNames() const {
        return from_modules;
    }

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_NAMESPACE);
};

struct namespace_iterator_element {
    qore_ns_private* ns;
    nsmap_t::iterator i;

    DLLLOCAL namespace_iterator_element(qore_ns_private* ns) : ns(ns) {
        assert(ns);

        i = ns->nsl.nsmap.begin();
    }

    DLLLOCAL bool atEnd() const {
        return i == ns->nsl.nsmap.end();
    }

    DLLLOCAL QoreNamespace* next() {
        ++i;
        if (atEnd()) {
            return nullptr;
        }
        return i->second;
    }
};

class QorePrivateNamespaceIterator {
protected:
    typedef std::vector<namespace_iterator_element> nsv_t;
    nsv_t nsv;             // stack of namespaces
    qore_ns_private* root; // for starting over when done

    DLLLOCAL void set(qore_ns_private* rns) {
        nsv.push_back(namespace_iterator_element(rns));

        //printd(5, "QorePrivateNamespaceIterator::set() %p:%s committed: %d\n", rns, rns->name.c_str(), committed);
        while (!(rns->nsl.empty())) {
            rns = qore_ns_private::get(*((rns->nsl.nsmap.begin()->second)));
            //printd(5, "QorePrivateNamespaceIterator::set() -> %p:%s committed: %d\n", rns, rns->name.c_str(),
            //  committed);
            nsv.push_back(namespace_iterator_element(rns));
        }
    }

public:
    DLLLOCAL QorePrivateNamespaceIterator(qore_ns_private* rns) : root(rns) {
        assert(rns);
    }

    DLLLOCAL bool next() {
        // reset when starting over
        if (nsv.empty()) {
            set(root);
            return true;
        }

        namespace_iterator_element* nie = &(nsv.back());

        // if the last element of the current namespace list has been iterated, take it off the stack
        if (nie->atEnd()) {
            nsv.pop_back();
            if (nsv.empty())
                return false;

            nie = &(nsv.back());
        }

        QoreNamespace* next = nie->next();
        if (next)
            set(qore_ns_private::get(*next));

        return true;
    }

    DLLLOCAL qore_ns_private* operator->() {
        return nsv.back().ns;
    }

    DLLLOCAL qore_ns_private* operator*() {
        return nsv.back().ns;
    }

    DLLLOCAL qore_ns_private* get() {
        return nsv.back().ns;
    }
};

struct NSOInfoBase {
    qore_ns_private* ns = nullptr;

    DLLLOCAL NSOInfoBase() {
    }

    DLLLOCAL NSOInfoBase(qore_ns_private* n_ns) : ns(n_ns) {
    }

    DLLLOCAL unsigned depth() const {
        return ns->depth;
    }
};

template <typename T>
struct NSOInfo : public NSOInfoBase {
    // object
    T* obj = nullptr;

    DLLLOCAL NSOInfo() {
    }

    DLLLOCAL NSOInfo(qore_ns_private* n_ns, T* n_obj) : NSOInfoBase(n_ns), obj(n_obj) {
    }

    DLLLOCAL void assign(qore_ns_private* n_ns, T* n_obj) {
        ns = n_ns;
        obj = n_obj;
    }
};

// cannot use vector_map here for performance reasons
template <typename T>
class RootMap : public std::map<const std::string, NSOInfo<T>> {
private:
    // not implemented
    DLLLOCAL RootMap(const RootMap& old);
    // not implemented
    DLLLOCAL RootMap& operator=(const RootMap& m);

public:
    typedef NSOInfo<T> info_t;
    typedef std::map<const std::string, NSOInfo<T>> map_t;

    DLLLOCAL RootMap() {
    }

    DLLLOCAL void update(const std::string& name, qore_ns_private* ns, T* obj) {
        // get current lookup map entry for this object
        typename map_t::iterator i = this->lower_bound(name);
        if (i == this->end() || i->first != name) {
            this->insert(i, typename map_t::value_type(name, info_t(ns, obj)));
        } else { // if the old depth is > the new depth, then replace
            if (i->second.depth() > ns->depth) {
                i->second.assign(ns, obj);
            }
        }
    }

    //! an entry allocated before the object that it is for is made (see reserve(); qore#7840)
    typedef typename map_t::node_type reserved_t;

    //! allocates an entry for an object with the given name that updateReserved() adds; can throw std::bad_alloc
    DLLLOCAL static reserved_t reserve(const std::string& name) {
        // the node is allocated in a map of its own and taken out of it
        map_t tmp;
        return tmp.extract(tmp.emplace(name, info_t()).first);
    }

    //! as update(), with an entry allocated by reserve() for the name of the object; allocates nothing
    DLLLOCAL void updateReserved(reserved_t&& entry, qore_ns_private* ns, T* obj) {
        assert(!entry.empty());
        assert(entry.key() == obj->getName());
        typename map_t::iterator i = this->lower_bound(entry.key());
        if (i == this->end() || i->first != entry.key()) {
            entry.mapped() = info_t(ns, obj);
            this->insert(i, std::move(entry));
        } else if (i->second.depth() > ns->depth) {
            // if the old depth is > the new depth, then replace
            i->second.assign(ns, obj);
        }
    }

    //! as update() for each entry of \a merged, whose nodes are moved to this map; allocates nothing (qore#9292)
    DLLLOCAL void takeMerged(RootMap& merged) noexcept {
        while (!merged.empty()) {
            reserved_t entry = merged.extract(merged.begin());
            typename map_t::iterator i = this->lower_bound(entry.key());
            if (i == this->end() || i->first != entry.key()) {
                this->insert(i, std::move(entry));
            } else if (i->second.depth() > entry.mapped().depth()) {
                // if the old depth is > the new depth, then replace
                i->second = entry.mapped();
            }
        }
    }

    DLLLOCAL void update(typename map_t::const_iterator ni) {
        // get current lookup map entry for this object
        typename map_t::iterator i = this->lower_bound(ni->first);
        if (i == this->end() || i->first != ni->first) {
            //printd(5, "RootMap::update(iterator) inserting '%s' new depth: %d\n", ni->first, ni->second.depth());
            this->insert(i, typename map_t::value_type(ni->first, ni->second));
        } else {
            // if the old depth is > the new depth, then replace
            if (i->second.depth() > ni->second.depth()) {
                //printd(5, "RootMap::update(iterator) replacing '%s' current depth: %d new depth: %d\n", ni->first,
                //  i->second.depth(), ni->second.depth());
                i->second = ni->second;
            }
            //else
            //printd(5, "RootMap::update(iterator) ignoring '%s' current depth: %d new depth: %d\n", ni->first,
            //  i->second.depth(), ni->second.depth());
        }
    }

    T* findObj(const std::string& name) {
        typename map_t::iterator i = this->find(name);
        return i == this->end() ? nullptr : i->second.obj;
    }
};

struct FunctionEntryInfo {
    FunctionEntry* obj = nullptr;

    DLLLOCAL FunctionEntryInfo() {
    }

    DLLLOCAL FunctionEntryInfo(FunctionEntry* o) : obj(o) {
    }

    DLLLOCAL unsigned depth() const {
        return getNamespace()->depth;
    }

    DLLLOCAL qore_ns_private* getNamespace() const {
        return obj->getNamespace();
    }

    DLLLOCAL void assign(FunctionEntry* n_obj) {
        obj = n_obj;
    }
};

// cannot use vector_map here for performance reasons
typedef std::map<const char*, FunctionEntryInfo, ltstr> femap_t;
class FunctionEntryRootMap : public femap_t {
private:
    // not implemented
    DLLLOCAL FunctionEntryRootMap(const FunctionEntryRootMap& old);
    // not implemented
    DLLLOCAL FunctionEntryRootMap& operator=(const FunctionEntryRootMap& m);

public:
    DLLLOCAL FunctionEntryRootMap() {
    }

    //! the function \a gone is released: an entry whose key is its name gets the name of the function that the
    //! entry gives (which is another one) as its key; allocates nothing (qore#9784)
    /** The key of an entry is the name of the function for which it was made; the entry can give another function of
        the same name since then
    */
    DLLLOCAL void rekeyReleased(const FunctionEntry* gone) noexcept {
        femap_t::iterator i = find(gone->getName());
        if (i == end() || i->first != gone->getName()) {
            return;
        }
        assert(i->second.obj != gone);
        femap_t::node_type n = extract(i);
        n.key() = n.mapped().obj->getName();
        insert(std::move(n));
    }

    DLLLOCAL void update(const char* name, FunctionEntry* obj) {
        // get current lookup map entry for this object
        femap_t::iterator i = find(name);
        if (i == end())
            insert(femap_t::value_type(name, FunctionEntryInfo(obj)));
        else // if the old depth is > the new depth, then replace
            if (i->second.depth() > obj->getNamespace()->depth)
                i->second.assign(obj);
    }

    DLLLOCAL void update(femap_t::const_iterator ni) {
        // get current lookup map entry for this object
        femap_t::iterator i = find(ni->first);
        if (i == end()) {
            //printd(5, "FunctionEntryRootMap::update(iterator) inserting '%s' new depth: %d\n", ni->first,
            //  ni->second.depth());
            insert(femap_t::value_type(ni->first, ni->second));
        } else {
            // if the old depth is > the new depth, then replace
            if (i->second.depth() > ni->second.depth()) {
                //printd(5, "FunctionEntryRootMap::update(iterator) replacing '%s' current depth: %d new depth: %d\n",
                //  ni->first, i->second.depth(), ni->second.depth());
                i->second = ni->second;
            }
            //else
            //printd(5, "FunctionEntryRootMap::update(iterator) ignoring '%s' current depth: %d new depth: %d\n",
            //  ni->first, i->second.depth(), ni->second.depth());
        }
    }

    //! as update() for each entry of \a merged, whose nodes are moved to this map; allocates nothing (qore#9292)
    DLLLOCAL void takeMerged(FunctionEntryRootMap& merged) noexcept {
        while (!merged.empty()) {
            femap_t::node_type entry = merged.extract(merged.begin());
            femap_t::iterator i = find(entry.key());
            if (i == end()) {
                insert(std::move(entry));
            } else if (i->second.depth() > entry.mapped().depth()) {
                // if the old depth is > the new depth, then replace
                i->second = entry.mapped();
            }
        }
    }

    FunctionEntry* findObj(const char* name) {
        femap_t::iterator i = find(name);
        return i == end() ? 0 : i->second.obj;
    }
};

class NamespaceDepthList {
    friend class NamespaceDepthListIterator;
protected:
    // map from depth to namespace
    typedef std::multimap<unsigned, qore_ns_private*> nsdmap_t;
    nsdmap_t nsdmap;
    std::unordered_map<qore_ns_private*, nsdmap_t::iterator> nsmap;

public:
    DLLLOCAL NamespaceDepthList() {
    }

    DLLLOCAL void add(qore_ns_private* ns) {
        auto i = nsmap.find(ns);
        if (i != nsmap.end()) {
            if (i->second->first == ns->depth) {
                return;
            }
            nsdmap.erase(i->second);
            i->second = nsdmap.insert(nsdmap_t::value_type(ns->depth, ns));
        } else {
            nsmap.emplace(ns, nsdmap.insert(nsdmap_t::value_type(ns->depth, ns)));
        }
    }

    //! Makes room for the namespaces of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const NamespaceDepthList& merged) {
        q_reserve_nodes(nsmap, merged.nsmap.size());
    }

    //! Moves the namespaces of \a merged, none of which the list has, to the list (qore#9292)
    DLLLOCAL void takeMerged(NamespaceDepthList& merged) noexcept {
#ifdef DEBUG
        const size_t buckets = q_bucket_count(nsmap, 0);
#endif
        while (!merged.nsdmap.empty()) {
            auto node = merged.nsdmap.extract(merged.nsdmap.begin());
            auto entry = merged.nsmap.extract(node.mapped());
            assert(!entry.empty());
            // the iterator of the map that the node was taken from is replaced
            entry.mapped() = nsdmap.insert(std::move(node));
            auto rv = nsmap.insert(std::move(entry));
            assert(rv.inserted);
            (void)rv;
        }
        assert(merged.nsmap.empty());
#ifdef DEBUG
        assert(q_bucket_count(nsmap, 0) == buckets);
#endif
    }

    DLLLOCAL void clear() {
        nsdmap.clear();
        nsmap.clear();
    }
};

class NamespaceDepthListIterator {
    NamespaceDepthList::nsdmap_t::iterator i, e;
    // the iterator is positioned before the first element until next() is called for the first time
    bool start = true;

public:
    DLLLOCAL NamespaceDepthListIterator(NamespaceDepthList& m) : i(m.nsdmap.begin()), e(m.nsdmap.end()) {
    }

    DLLLOCAL bool next() {
        if (start) {
            start = false;
        } else if (i != e) {
            ++i;
        }
        return i != e;
    }

    DLLLOCAL qore_ns_private* get() const {
        assert(!start);
        assert(i != e);
        assert(i->second);
        return i->second;
    }
};

class NamespaceMap {
    friend class NamespaceMapIterator;
    friend class ConstNamespaceMapIterator;
    friend class ConstAllNamespacesIterator;

protected:
    // map from depth to namespace
    typedef std::multimap<unsigned, qore_ns_private*> nsdmap_t;
    // map from name to depth map
    //typedef std::map<const char*, nsdmap_t, ltstr> nsmap_t;
    typedef vector_map_t<const char*, nsdmap_t> nsmap_t;
    // map from namespace to depth for reindexing
    //typedef std::map<qore_ns_private*, unsigned> nsrmap_t;
    typedef vector_map_t<qore_ns_private*, unsigned> nsrmap_t;

    nsmap_t nsmap;   // name to depth to namespace map
    nsrmap_t nsrmap; // namespace to depth map (for fast reindexing)

    // not implemented
    DLLLOCAL NamespaceMap(const NamespaceMap& old);
    // not implemented
    DLLLOCAL NamespaceMap& operator=(const NamespaceMap& m);

public:
    DLLLOCAL NamespaceMap() {
    }

    DLLLOCAL void update(qore_ns_private* ns) {
        // if this namespace is already indexed, then reindex
        nsrmap_t::iterator ri = nsrmap.find(ns);
        if (ri != nsrmap.end()) {
            // if the depth is the same, then do nothing
            if (ns->depth == ri->second)
                return;

            // otherwise get the depth -> namespace map under this name
            nsmap_t::iterator i = nsmap.find(ns->name.c_str());
            assert(i != nsmap.end());

            // now get the namespace entry
            nsdmap_t::iterator di = i->second.find(ri->second);
            assert(di != i->second.end());

            // remove from depth -> namespace map
            i->second.erase(di);

            // remove from reverse map
            nsrmap.erase(ri);

            // add new entry to depth -> namespace map
            i->second.insert(nsdmap_t::value_type(ns->depth, ns));

            return;
        }
        else {
            // insert depth -> ns map entry
            nsmap_t::iterator i = nsmap.find(ns->name.c_str());
            if (i == nsmap.end())
                i = nsmap.insert(nsmap_t::value_type(ns->name.c_str(), nsdmap_t())).first;

            i->second.insert(nsdmap_t::value_type(ns->depth, ns));
        }

        // add new entry to reverse map
        nsrmap.insert(nsrmap_t::value_type(ns, ns->depth));
    }

    DLLLOCAL void commit(NamespaceMap& pend) {
        // commit entries
        for (nsrmap_t::iterator i = pend.nsrmap.begin(), e = pend.nsrmap.end(); i != e; ++i)
            update(i->first);
        pend.clear();
    }

    //! Makes room for the namespaces of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const NamespaceMap& merged) {
        if (merged.nsrmap.empty()) {
            return;
        }
        QORE_CLASS_COPY_FAULT_POINT();
        nsmap.reserveMore(merged.nsmap.size());
        QORE_CLASS_COPY_FAULT_POINT();
        nsrmap.reserveMore(merged.nsrmap.size());
    }

    //! Moves the namespaces of \a merged, none of which the map has, to the map (qore#9292)
    DLLLOCAL void takeMerged(NamespaceMap& merged) noexcept {
        for (auto& mi : merged.nsmap) {
            nsmap_t::iterator i = nsmap.find(mi.first);
            if (i == nsmap.end()) {
                nsmap.append(std::move(mi));
                continue;
            }
            while (!mi.second.empty()) {
                i->second.insert(mi.second.extract(mi.second.begin()));
            }
        }
        for (auto& i : merged.nsrmap) {
            assert(nsrmap.find(i.first) == nsrmap.end());
            nsrmap.append(i);
        }
        merged.clear();
    }

    DLLLOCAL void clear() {
        nsmap.clear();
        nsrmap.clear();
    }

    // find the first namespace with the given name
    DLLLOCAL QoreNamespace* findFirst(const char* name) {
        nsmap_t::iterator mi = nsmap.find(name);
        if (mi != nsmap.end()) {
            nsdmap_t::iterator i = mi->second.begin();
            if (i != mi->second.end()) {
                return i->second->ns;
            }
        }
        return nullptr;
    }
};

class NamespaceMapIterator {
protected:
    NamespaceMap::nsmap_t::iterator mi;
    NamespaceMap::nsdmap_t::iterator i;
    bool valid;

public:
    DLLLOCAL NamespaceMapIterator(NamespaceMap& nsm, const char* name) : mi(nsm.nsmap.find(name)),
            valid(mi != nsm.nsmap.end()) {
        if (valid)
            i = mi->second.end();
    }

    DLLLOCAL bool next() {
        if (!valid)
            return false;

        if (i == mi->second.end())
            i = mi->second.begin();
        else
            ++i;

        return i != mi->second.end();
    }

    DLLLOCAL qore_ns_private* get() {
        return i->second;
    }
};

class ConstNamespaceMapIterator {
protected:
    NamespaceMap::nsmap_t::const_iterator mi;
    NamespaceMap::nsdmap_t::const_iterator i;
    bool valid;

public:
    DLLLOCAL ConstNamespaceMapIterator(const NamespaceMap& nsm, const char* name) : mi(nsm.nsmap.find(name)),
            valid(mi != nsm.nsmap.end()) {
        if (valid)
            i = mi->second.end();
    }

    DLLLOCAL bool next() {
        if (!valid)
            return false;

        if (i == mi->second.end())
            i = mi->second.begin();
        else
            ++i;

        return i != mi->second.end();
    }

    DLLLOCAL const qore_ns_private* get() {
        return i->second;
    }
};

class ConstAllNamespacesIterator {
public:
    DLLLOCAL ConstAllNamespacesIterator(const NamespaceMap& nsmap) : nsrmap(nsmap.nsrmap), i(nsmap.nsrmap.end()) {
    }

    DLLLOCAL bool next() {
        if (i == nsrmap.end()) {
            i = nsrmap.begin();
        }
        else {
            ++i;
        }

        return i != nsrmap.end();
    }

    DLLLOCAL const QoreNamespace* get() const {
        assert(i != nsrmap.end());
        return i->first->ns;
    }

private:
    const NamespaceMap::nsrmap_t& nsrmap;
    NamespaceMap::nsrmap_t::const_iterator i;
};

typedef FunctionEntryRootMap fmap_t;

typedef RootMap<ConstantEntry> cnmap_t;

typedef RootMap<QoreClass> clmap_t;

typedef RootMap<TypedHashDecl> thdmap_t;

typedef RootMap<QoreEnumDecl> edmap_t;

typedef RootMap<Var> varmap_t;

typedef RootMap<TypedefEntry> tdmap_t;

struct deferred_new_check_t {
    const qore_class_private* qc;
    const QoreProgramLocation* loc;

    DLLLOCAL deferred_new_check_t(const qore_class_private* qc, const QoreProgramLocation* loc) : qc(qc), loc(loc) {
    }
};

#ifdef DEBUG
//! Makes the next completion of a marking event of a namespace that a Program owns fail after its upgrade, as an
//! allocation failure would (qore#7540)
DLLLOCAL void qore_dbg_fail_next_runtime_refresh();

//! Returns the number of variants whose references the marking events refreshed (qore#7608)
DLLLOCAL int64 qore_dbg_runtime_variant_refreshes();
#endif

//! The runtime namespace lock of a root namespace (qore_root_ns_private::runtimeNamespaceReadLock())
/** Reference-counted, so that it outlives the root namespace for a thread outside its Program that took the read lock
    of the namespace of a class of that Program (qore_class_private::enterNamespace(), qore#8155): such a thread takes a
    reference under the lock of the class, while the class still has a namespace of the root, then the read lock; the
    root namespace sets \c dead under the write lock before it is destroyed, so a reader that finds \c dead clear holds
    the root namespace alive until it releases the read lock, and its last access is the release of its reference.

    The members that every reader reads (the lock, whose state is in an allocation of its own, and \c writer_tid) and
    the reference count, which only the readers outside the Program write, are on cache lines of their own, so that
    the readers outside the Program do not make the readers in the Program miss on \c writer_tid
*/
class alignas(64) QoreRuntimeNamespaceLock {
public:
    //! the lock
    QoreRWLock rwl;
    //! the TID of the writer, -1 if none
    std::atomic<int> writer_tid{-1};
    //! the depth of the recursive write lock of the writer
    unsigned writer_depth = 0;
    //! set under the write lock when the root namespace is destroyed
    bool dead = false;

    DLLLOCAL QoreRuntimeNamespaceLock() = default;
    QoreRuntimeNamespaceLock(const QoreRuntimeNamespaceLock&) = delete;
    QoreRuntimeNamespaceLock& operator=(const QoreRuntimeNamespaceLock&) = delete;

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void deref() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }

    //! Reinitializes the lock in a child process created with fork()
    /** Only the forking thread exists in the child: read locks and waits of vanished parent threads are dropped, and a
        write lock held by another thread is released.  If the forking thread itself holds the write lock (recursive
        write lock, writer_tid == tid with tid >= 0), the underlying rwlock is re-acquired so writer_tid and
        writer_depth stay consistent with its enclosing unlock(s).  No read-lock scope (RuntimeNamespaceReadLocker,
        QoreNamespaceEntry, RuntimeNamespaceMergeLocker) calls user code or fork(), so the forking thread cannot hold
        a read lock across fork().
    */
    DLLLOCAL void fixupAfterFork(int tid) noexcept;

private:
    //! the references: the root namespace's and one for each reader outside its Program
    alignas(64) std::atomic<int> refs{1};
};

#ifdef DEBUG
//! returns true if the current thread holds the lock of the registry of the data of classes (QoreClass.cpp,
//! qore#7702): no lock that comes before it in the lock order may be taken then; debug builds only
DLLLOCAL bool qore_data_registry_lock_held();
#endif

class qore_root_ns_private : public qore_ns_private {
    friend class qore_ns_private;
    friend class QoreNamespace;
    friend class QoreNamespaceEntry;
    friend class QoreNamespaceMerge;
    friend class qore_class_private;

protected:
    // Root declarations bypass namespace assimilation. KEEP and KEEP_IF_EQUAL leave the inherited
    // entry unchanged, so remember its identity until this parse commits or rolls back (qore#9648).
    // The root owns the entries for the whole parse. Never dereference these keys.
    std::unordered_set<const void*> pending_root_redecls;

    //! The builtin variants of the namespace functions that the Program owns (not added to a namespace that no Program
    //! owns), referenced (qore#7540)
    /** Their references to the mortal declarations that they name are refreshed whenever a declaration of the Program
        becomes mortal (refRuntimeVariantDecls()), so that a variant added before a declaration that it names is marked
        references it too.  Written under the runtime namespace write lock; not copied into a child Program, which
        does not own them
    */
    std::vector<AbstractQoreFunctionVariant*> runtime_variants;
    //! the variants of runtime_variants, for the test of membership
    std::unordered_set<const AbstractQoreFunctionVariant*> runtime_variant_set;
    //! The variants of runtime_variants that name a declaration that is not mortal yet, by the own type of the
    //! declaration (QoreTypeDeclRefs::getUnmarkedDeclTypes(); qore#7608)
    /** A marking event refreshes only these variants of the declarations that it marks, whose types it reports, and
        the variants that it adds, instead of every variant of the Program; the entries of the declarations marked are
        removed.  An entry can remain for a declaration that is never marked or that is freed: a variant that is
        refreshed for nothing references nothing more
    */
    std::unordered_map<const QoreTypeInfo*, std::vector<AbstractQoreFunctionVariant*>> unmarked_decl_variants;
    //! true if a variant of runtime_variants could not be indexed in unmarked_decl_variants (an allocation failed):
    //! every marking event then refreshes every variant
    bool unmarked_index_incomplete = false;
    //! the number of declarations of the Program whose references of qore_type_owner_take_runtime_refs() could not be
    //! taken (QoreTypeOwner::type_owner_refs_pending), which the completion of a marking event takes (qore#7680)
    /** A count, not a list, so that recording a failure allocates nothing: the completion finds them in the namespace
        tree and in the caches of its generic hashdecls (retryPendingRuntimeRefs()); one that is freed before (with a
        namespace whose attach failed) is not found.  Atomic, as an instance of a generic hashdecl is recorded without
        the runtime namespace lock (addPendingRuntimeRefs())
    */
    std::atomic<size_t> pending_runtime_refs{0};
    //! true from the start of a marking event until its upgrade of the derived types and its refresh of
    //! runtime_variants have completed (completeRuntimeMarking()): an event that did not complete (an allocation
    //! failed) is completed by the next event or run-time variant, with a full upgrade and refresh
    bool runtime_refresh_pending = false;

    //! true while the commit of a parse initializes constants and static variables (parseCommitRuntimeInit())
    bool commit_init_running = false;
    //! true if an initializer that the commit runs has parsed and committed other code in this Program
    bool commit_init_again = false;

    //! Protects committed namespace containers during cold runtime module merges; reference-counted, see
    //! QoreRuntimeNamespaceLock
    QoreRuntimeNamespaceLock* const runtime_ns_lock = new QoreRuntimeNamespaceLock;

#ifdef DEBUG
    //! Runtime namespace read locks held by the current thread
    /** A runtime namespace reader must never wait for Program parse ownership: a module loader
        acquires parse ownership first and then the namespace write lock, so the reverse order
        deadlocks.  qore_program_private::lockParsing() asserts this in debug builds.
    */
    DLLLOCAL static thread_local constinit unsigned runtime_namespace_read_depth;
#endif

    //! Acquires the read lock unless this thread already owns the write lock
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeNamespaceReadLock() const {
        if (runtime_ns_lock->writer_tid.load(std::memory_order_acquire) == q_gettid()) {
            return false;
        }
        // the runtime namespace lock comes before the lock of the registry of the data of classes (qore#7702)
        assert(!qore_data_registry_lock_held());
        [[maybe_unused]] int rc = runtime_ns_lock->rwl.rdlock();
        assert(!rc);
#ifdef DEBUG
        ++runtime_namespace_read_depth;
#endif
        return true;
    }

    //! Takes the read lock of \a l, which the caller holds a reference to, unless this thread owns its write lock
    //! (qore#8155); see QoreRuntimeNamespaceLock
    DLLLOCAL static bool runtimeNamespaceReadLock(QoreRuntimeNamespaceLock* l) {
        if (l->writer_tid.load(std::memory_order_acquire) == q_gettid()) {
            return false;
        }
        // as above (qore#7702)
        assert(!qore_data_registry_lock_held());
        [[maybe_unused]] int rc = l->rwl.rdlock();
        assert(!rc);
#ifdef DEBUG
        ++runtime_namespace_read_depth;
#endif
        return true;
    }

    //! Releases the read lock of \a l
    DLLLOCAL static void runtimeNamespaceReadUnlock(QoreRuntimeNamespaceLock* l) {
#ifdef DEBUG
        assert(runtime_namespace_read_depth);
        --runtime_namespace_read_depth;
#endif
        [[maybe_unused]] int rc = l->rwl.unlock();
        assert(!rc);
    }

    DLLLOCAL void runtimeNamespaceReadUnlock(bool locked) const {
        if (locked) {
#ifdef DEBUG
            assert(runtime_namespace_read_depth);
            --runtime_namespace_read_depth;
#endif
            [[maybe_unused]] int rc = runtime_ns_lock->rwl.unlock();
            assert(!rc);
        }
    }

public:
    //! Reinitializes the runtime namespace lock in a child process created with fork()
    DLLLOCAL void fixupAfterFork(int tid) noexcept;

#ifdef DEBUG
    //! Returns true if the current thread holds a runtime namespace read lock (debug builds only)
    DLLLOCAL static bool threadHoldsRuntimeNamespaceReadLock() {
        return runtime_namespace_read_depth != 0;
    }

    //! takes (\a lock true) or releases the runtime namespace write lock in the current thread; for tests
    DLLLOCAL void dbgRuntimeNamespaceWriteLock(bool lock) {
        if (lock) {
            runtimeNamespaceWriteLock();
        } else {
            runtimeNamespaceWriteUnlock();
        }
    }
#endif

protected:

    //! Recursively acquires the write lock for the current thread
    DLLLOCAL void runtimeNamespaceWriteLock() {
        int tid = q_gettid();
        if (runtime_ns_lock->writer_tid.load(std::memory_order_acquire) == tid) {
            ++runtime_ns_lock->writer_depth;
            return;
        }
        // as for the read lock (qore#7702)
        assert(!qore_data_registry_lock_held());
        [[maybe_unused]] int rc = runtime_ns_lock->rwl.wrlock();
        assert(!rc);
        assert(!runtime_ns_lock->writer_depth);
        runtime_ns_lock->writer_depth = 1;
        runtime_ns_lock->writer_tid.store(tid, std::memory_order_release);
    }

    DLLLOCAL void runtimeNamespaceWriteUnlock() {
        assert(runtime_ns_lock->writer_tid.load(std::memory_order_acquire) == q_gettid());
        assert(runtime_ns_lock->writer_depth);
        if (!--runtime_ns_lock->writer_depth) {
            runtime_ns_lock->writer_tid.store(-1, std::memory_order_release);
            [[maybe_unused]] int rc = runtime_ns_lock->rwl.unlock();
            assert(!rc);
        }
    }

public:
    //! Exception-safe runtime namespace read lock, also used by committed class method lookups
    class RuntimeNamespaceReadLocker {
    public:
        DLLLOCAL RuntimeNamespaceReadLocker(const qore_root_ns_private& root)
                : RuntimeNamespaceReadLocker(&root) {
        }

        DLLLOCAL RuntimeNamespaceReadLocker(const qore_root_ns_private* root)
                : root(root), locked(root && root->runtimeNamespaceReadLock()) {
        }

        DLLLOCAL ~RuntimeNamespaceReadLocker() {
            if (root) {
                root->runtimeNamespaceReadUnlock(locked);
            }
        }

    private:
        const qore_root_ns_private* root;
        bool locked;

        RuntimeNamespaceReadLocker(const RuntimeNamespaceReadLocker&) = delete;
        RuntimeNamespaceReadLocker& operator=(const RuntimeNamespaceReadLocker&) = delete;
    };

protected:
    //! Exception-safe runtime namespace write lock, for one write to this root's committed namespace
    /** Recursive for the current thread.  Hold it for the write alone: see RuntimeNamespaceWriteLocker.
    */
    class RuntimeNamespaceWriteGuard {
    public:
        DLLLOCAL RuntimeNamespaceWriteGuard(qore_root_ns_private& root) : root(root) {
            root.runtimeNamespaceWriteLock();
        }

        DLLLOCAL ~RuntimeNamespaceWriteGuard() {
            root.runtimeNamespaceWriteUnlock();
        }

    private:
        qore_root_ns_private& root;

        RuntimeNamespaceWriteGuard(const RuntimeNamespaceWriteGuard&) = delete;
        RuntimeNamespaceWriteGuard& operator=(const RuntimeNamespaceWriteGuard&) = delete;
    };

    //! RuntimeNamespaceWriteGuard for a namespace that may not be attached to a root namespace
    /** A namespace that no Program's root namespace contains has no reader in another thread, so with no root no
        lock is taken.  Used by the public QoreNamespace API, which binary modules call on namespaces of running
        Programs, including a user module's shared Program that other threads copy from when they import it.
    */
    class OptionalRuntimeNamespaceWriteGuard {
    public:
        DLLLOCAL OptionalRuntimeNamespaceWriteGuard(qore_root_ns_private* root) : root(root) {
            if (root) {
                root->runtimeNamespaceWriteLock();
            }
        }

        DLLLOCAL ~OptionalRuntimeNamespaceWriteGuard() {
            if (root) {
                root->runtimeNamespaceWriteUnlock();
            }
        }

    private:
        qore_root_ns_private* root;

        OptionalRuntimeNamespaceWriteGuard(const OptionalRuntimeNamespaceWriteGuard&) = delete;
        OptionalRuntimeNamespaceWriteGuard& operator=(const OptionalRuntimeNamespaceWriteGuard&) = delete;
    };

public:
#ifdef DEBUG
    //! Returns true if the current thread holds this root's runtime namespace write lock (debug builds only)
    DLLLOCAL bool runtimeNamespaceWriteLockHeld() const {
        return runtime_ns_lock->writer_tid.load(std::memory_order_acquire) == q_gettid();
    }
#endif

protected:

    typedef std::vector<deferred_new_check_t> deferred_new_check_vec_t;
    deferred_new_check_vec_t deferred_new_check_vec;

    //! a call whose method is bound once the abstract methods of the classes are resolved (qore#7411)
    struct deferred_method_bind_t {
        //! takes a reference to the call, which it keeps while the bind is pending
        DLLLOCAL deferred_method_bind_t(AbstractQoreNode* node, std::function<int()>&& bind)
                : node(node), bind(std::move(bind)) {
            node->ref();
        }

        DLLLOCAL deferred_method_bind_t(deferred_method_bind_t&& old) noexcept
                : node(old.node), bind(std::move(old.bind)) {
            old.node = nullptr;
        }

        DLLLOCAL ~deferred_method_bind_t() {
            if (node) {
                node->deref(nullptr);
            }
        }

        deferred_method_bind_t(const deferred_method_bind_t&) = delete;
        deferred_method_bind_t& operator=(const deferred_method_bind_t&) = delete;
        deferred_method_bind_t& operator=(deferred_method_bind_t&&) = delete;

        //! the call, referenced while the bind is pending
        AbstractQoreNode* node;
        //! binds the method of the call; returns -1 if a parse exception was raised
        std::function<int()> bind;
    };
    //! the calls whose methods are bound once the abstract methods of the classes are resolved (qore#7411)
    std::vector<deferred_method_bind_t> deferred_method_bind_vec;

    DLLLOCAL int addPendingVariantIntern(qore_ns_private& ns, const char* name, AbstractQoreFunctionVariant* v) {
        // try to add function variant to given namespace
        bool new_func = false;
        FunctionEntry* fe = ns.addPendingVariantIntern(name, v, new_func);
        if (!fe)
            return -1;

        assert(fe->getNamespace() == &ns);

        // a new function is indexed when it is declared, also in a namespace block that is being parsed;
        // parseFunctionMerged() keeps its entry up to date when the block is merged into a namespace, and the block
        // releases it when it is destroyed without being added (qore#9784)
        if (new_func) {
            if (!ns.getRoot()) {
                ns.pend_func_root = this;
            }
            fmap_t::iterator i = fmap.find(fe->getName());
            // only add to pending map if either not in the committed map or the depth is higher in the committed map
            if (i == fmap.end() || i->second.depth() > ns.depth)
                pend_fmap.update(fe->getName(), fe);
        }

        return 0;
    }

    //! The function \a gone of a namespace block is merged into \a keep, the function of the same name of the
    //! namespace that the block is merged into: the pending function map refers to \a keep from now on (qore#9784)
    DLLLOCAL void parseFunctionMerged(const FunctionEntry* gone, FunctionEntry* keep) noexcept {
        fmap_t::iterator i = pend_fmap.find(gone->getName());
        if (i == pend_fmap.end()) {
            return;
        }
        if (i->second.obj == gone) {
            i->second.assign(keep);
        }
        // the key too, also of an entry that gives another function already
        pend_fmap.rekeyReleased(gone);
    }

    //! The namespace tree \a ns, which is in no tree, is destroyed: each function name that the pending function map
    //! gives to a function of \a ns is given the function of the tree of this root namespace at the lowest depth, the
    //! one declared last of those at the same depth, if any (qore#9784)
    /** Only removes the entries if memory cannot be allocated
    */
    DLLLOCAL void parseReleaseFunctions(const qore_ns_private& ns) noexcept;

    DLLLOCAL int addPendingVariantIntern(qore_ns_private& ns, const NamedScope& nscope,
            AbstractQoreFunctionVariant* v) {
        assert(nscope.size() > 1);
        SimpleRefHolder<AbstractQoreFunctionVariant> vh(v);

        QoreNamespace* fns = ns.ns;
        for (unsigned i = 0; i < nscope.size() - 1; ++i) {
            fns = fns->priv->parseFindLocalNamespace(nscope[i]);
            if (!fns) {
                parse_error(*v->getUserVariantBase()->getUserSignature()->getParseLocation(),
                    "cannot find namespace '%s::' in '%s()' as a child of namespace '%s::'", nscope[i], nscope.ostr,
                    ns.name.c_str());
                return -1;
            }
        }

        return addPendingVariantIntern(*fns->priv, nscope.getIdentifier(), vh.release());
    }

    // performed at runtime
    DLLLOCAL int runtimeImportClass(ExceptionSink* xsink, qore_ns_private& ns, const QoreClass* c, QoreProgram* spgm,
            q_setpub_t set_pub, const char* new_name = nullptr, bool inject = false,
            const qore_class_private* injectedClass = nullptr, bool reexport = false) {
        // the entry of the copy in the class map is allocated before the copy is made, as its entry in the class list
        // of the namespace is, so that the copy is published without an allocation (qore#7840)
        clmap_t::reserved_t entry = clmap_t::reserve(new_name ? new_name : c->getName());
        QoreClass* nc = ns.runtimeImportClass(xsink, c, spgm, set_pub, new_name, inject, injectedClass, reexport);
        if (!nc)
            return -1;

        //printd(5, "qore_root_ns_private::runtimeImportClass() this: %p ns: %p '%s' (depth %d) class: %p %s\n", this,
        //  &ns, ns.name.c_str(), ns.depth, nc, nc->getName());

        clmap.updateReserved(std::move(entry), &ns, nc);
        // a copy added to a namespace whose Program's data has been released releases the references that the class
        // list does not hold, which can raise an exception (std::bad_alloc) when the copy is published already
        QORE_CLASS_COPY_FAULT_POINT();
        ns.classList.finishAdd(*nc);
        return 0;
    }

    // performed at runtime
    DLLLOCAL int runtimeImportHashDecl(ExceptionSink* xsink, qore_ns_private& ns, const TypedHashDecl* hd,
            QoreProgram* spgm, q_setpub_t set_pub, const char* new_name = nullptr, bool reexport = false) {
        TypedHashDecl* nhd = ns.runtimeImportHashDecl(xsink, hd, spgm, set_pub, new_name, reexport);
        if (!nhd)
            return -1;

        //printd(5, "qore_root_ns_private::thdmap() this: %p ns: %p '%s' (depth %d) hashdecl: %p %s\n", this, &ns,
        //  ns.name.c_str(), ns.depth, nc, nc->getName());

        thdmap.update(nhd->getName(), &ns, nhd);
        return 0;
    }

    // performed at runtime
    DLLLOCAL int runtimeImportFunction(ExceptionSink* xsink, qore_ns_private& ns, QoreFunction* u,
            const char* new_name = nullptr, bool inject = false) {
        FunctionEntry* fe = ns.runtimeImportFunction(xsink, u, new_name, inject);
        if (!fe)
            return -1;

        assert(fe->getNamespace() == &ns);

        //printd(5, "qore_root_ns_private::runtimeImportFunction() this: %p ns: %p '%s' (depth %d) func: %p %s\n",
        //  this, &ns, ns.name.c_str(), ns.depth, u, fe->getName());

        fmap.update(fe->getName(), fe);
        return 0;
    }

    DLLLOCAL const QoreClass* runtimeFindClassIntern(const char* name, const qore_ns_private*& ns) const {
        return runtimeFindClassIntern(name, ns, qore_get_native_semantic_policy());
    }

    DLLLOCAL const QoreClass* runtimeFindClassIntern(const char* name, const qore_ns_private*& ns, LexicalSemanticPolicy policy) const {
        RuntimeNamespaceReadLocker rnl(*this);
        if (!policy.brokenNamespace()) {
            if (const QoreClass* qc = runtimeFindQoreClassIntern(name, ns)) {
                return qc;
            }
        }

        if (qore_ns_private* nscx = parse_get_ns()) {
            if (QoreClass* qc = nscx->parseFindLocalClass(name)) {
                ns = nscx;
                return qc;
            }
        }

        clmap_t::const_iterator i = clmap.find(name);

        if (i != clmap.end()) {
            ns = i->second.ns;
            //printd(5, "qore_root_ns_private::runtimeFindClassIntern() this: %p %s found in ns: '%s' depth: %d\n",
            //  this, name, ns->name.c_str(), ns->depth);
            return i->second.obj;
        }

        return nullptr;
    }

    DLLLOCAL const QoreClass* runtimeFindClassIntern(const NamedScope& name, const qore_ns_private*& ns) const;

    DLLLOCAL const TypedHashDecl* runtimeFindHashDeclIntern(const char* name, const qore_ns_private*& ns) {
        return runtimeFindHashDeclIntern(name, ns, qore_get_native_semantic_policy());
    }

    DLLLOCAL const TypedHashDecl* runtimeFindHashDeclIntern(const char* name, const qore_ns_private*& ns, LexicalSemanticPolicy policy) {
        RuntimeNamespaceReadLocker rnl(*this);
        if (!policy.brokenNamespace()) {
            if (const TypedHashDecl* hd = runtimeFindQoreHashDeclIntern(name, ns)) {
                return hd;
            }
        }

        if (qore_ns_private* nscx = parse_get_ns()) {
            if (TypedHashDecl* hd = nscx->parseFindLocalHashDecl(name)) {
                ns = nscx;
                return hd;
            }
        }

        thdmap_t::iterator i = thdmap.find(name);

        if (i != thdmap.end()) {
            ns = i->second.ns;
            //printd(5, "qore_root_ns_private::runtimeFindHashDeclIntern() this: %p %s found in ns: '%s' depth: %d\n",
            //  this, name, ns->name.c_str(), ns->depth);
            return i->second.obj;
        }

        return nullptr;
    }

    DLLLOCAL const QoreEnumDecl* runtimeFindEnumIntern(const char* name, const qore_ns_private*& ns) {
        return runtimeFindEnumIntern(name, ns, qore_get_native_semantic_policy());
    }

    DLLLOCAL const QoreEnumDecl* runtimeFindEnumIntern(const char* name, const qore_ns_private*& ns, LexicalSemanticPolicy policy) {
        RuntimeNamespaceReadLocker rnl(*this);
        if (!policy.brokenNamespace()) {
            if (const QoreEnumDecl* ed = runtimeFindQoreEnumIntern(name, ns)) {
                return ed;
            }
        }

        if (qore_ns_private* nscx = parse_get_ns()) {
            if (QoreEnumDecl* ed = nscx->parseFindLocalEnum(name)) {
                ns = nscx;
                return ed;
            }
        }

        edmap_t::iterator i = edmap.find(name);

        if (i != edmap.end()) {
            ns = i->second.ns;
            return i->second.obj;
        }

        return nullptr;
    }

    DLLLOCAL const FunctionEntry* runtimeFindFunctionEntryIntern(const char* name) {
        return runtimeFindFunctionEntryIntern(name, qore_get_native_semantic_policy());
    }

    DLLLOCAL const FunctionEntry* runtimeFindFunctionEntryIntern(const char* name, LexicalSemanticPolicy policy) {
        RuntimeNamespaceReadLocker rnl(*this);
        if (!policy.brokenNamespace()) {
            if (const FunctionEntry* fe = runtimeFindQoreFunctionEntryIntern(name)) {
                return fe;
            }
        }

        fmap_t::const_iterator i = fmap.find(name);
        return i != fmap.end() ? i->second.obj : nullptr;
    }

    DLLLOCAL const FunctionEntry* runtimeFindFunctionEntryIntern(const NamedScope& name);

    DLLLOCAL FunctionEntry* parseFindFunctionEntryIntern(const char* name) {
        if (!useBrokenNamespaceResolutionParse()) {
            if (FunctionEntry* fe = parseFindQoreFunctionEntryIntern(name)) {
                return fe;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                FunctionEntry* fe = nscx->func_list.findNode(name);
                if (fe)
                return fe;
            }
        }

        fmap_t::iterator i = fmap.find(name);
        fmap_t::iterator ip = pend_fmap.find(name);

        if (i != fmap.end()) {
            if (ip != pend_fmap.end()) {
                if (i->second.depth() < ip->second.depth())
                return i->second.obj;

                return ip->second.obj;
            }

            return i->second.obj;
        }

        if (ip != pend_fmap.end())
            return ip->second.obj;

        return 0;
    }

    DLLLOCAL QoreFunction* parseFindFunctionIntern(const char* name) {
        FunctionEntry* fe = parseFindFunctionEntryIntern(name);
        return !fe ? 0 : fe->getFunction();
    }

    DLLLOCAL void parseWarnAmbiguousFunctionCall(const QoreProgramLocation* loc, const char* fname,
            const FunctionEntry* resolved) const;

    //! Raises the language-traps warning for a function that unqualified calls cannot reach (qore#6034)
    /** The unqualified resolution of a function name finds a function of the Qore namespace (or of one of its
        namespaces) before any other, so a function of the same name that the program declares is reached only by a
        call with a namespace path; this warns once, at the declaration of the first variant of the function.

        Nothing is raised if the warning is off, in a user module, if the program uses
        \c %broken-namespace-resolution (the declared function is found first then), or for a function of the Qore
        namespace itself.

        @param loc the location of the declaration
        @param fname the name of the function
        @param declaring_ns the namespace that declares the function
        @param declared the entry of the function that is declared
    */
    DLLLOCAL void parseWarnShadowedByQoreFunction(const QoreProgramLocation* loc, const char* fname,
            const qore_ns_private* declaring_ns, const FunctionEntry* declared);

    //! Returns true if a symbol that is declared in \a declaring_ns can be reported as one that unqualified resolution
    //! cannot reach (qore#6034): the strict language-traps warning is on, and the program does not use
    //! %broken-namespace-resolution, is not a user module, and the namespace is not the Qore namespace or under it
    DLLLOCAL bool parseShadowWarningEnabled(const qore_ns_private* declaring_ns);

    //! Raises the warning for a class, constant, hashdecl or global variable of the program with the name of one of the
    //! Qore namespace (the check of parseShadowWarningEnabled() is made by the caller)
    /** @param kind the kind of the symbol: "class", "constant", "hashdecl" or "global variable"
        @param qore_symbol_ns the namespace of the symbol of the Qore namespace, if known
    */
    DLLLOCAL void parseWarnShadowedByQoreSymbol(const QoreProgramLocation* loc, const char* kind, const char* name,
            const qore_ns_private* declaring_ns, const qore_ns_private* qore_symbol_ns);

    //! Checks, and raises the warning, for a class declared in \a declaring_ns
    DLLLOCAL void parseCheckClassShadowedByQore(const QoreProgramLocation* loc, const QoreClass* oc,
            const qore_ns_private* declaring_ns);

    //! Checks, and raises the warning, for a constant declared in \a declaring_ns
    DLLLOCAL void parseCheckConstantShadowedByQore(const QoreProgramLocation* loc, const char* cname,
            const qore_ns_private* declaring_ns);

    //! Checks, and raises the warning, for a hashdecl declared in \a declaring_ns
    DLLLOCAL void parseCheckHashDeclShadowedByQore(const QoreProgramLocation* loc, const TypedHashDecl* hd,
            const qore_ns_private* declaring_ns);

    //! Checks a typedef declaration for a Qore-namespace alias that unqualified lookup selects first.
    DLLLOCAL void parseCheckTypedefShadowedByQore(const QoreProgramLocation* loc, const char* name,
        const qore_ns_private* declaring_ns);

    //! Checks, and raises the warning, for a global variable declared in \a declaring_ns
    DLLLOCAL void parseCheckGlobalVarShadowedByQore(const QoreProgramLocation* loc, const char* vname,
            const qore_ns_private* declaring_ns);

    DLLLOCAL const FunctionEntry* parseResolveFunctionEntryIntern(const QoreProgramLocation* loc, const char* fname) {
        QORE_TRACE("qore_root_ns_private::parseResolveFunctionEntryIntern()");

        const FunctionEntry* f = parseFindFunctionEntryIntern(fname);
        if (!f) {
            // cannot find function, throw exception (with a near-match suggestion if available);
            // include pending functions, which are not yet merged into the committed fmap
            QoreSuggestionList sl(fname);
            for (auto& i : fmap) {
                sl.add(i.first);
            }
            for (auto& i : pend_fmap) {
                sl.add(i.first);
            }
            std::string hint = sl.getHint();
            if (!hint.empty()) {
                parse_error(*loc, "function '%s()' cannot be found; %s", fname, hint.c_str());
            } else {
                parse_error(*loc, "function '%s()' cannot be found", fname);
            }
        } else if (parse_check_parse_option(PO_REQUIRE_TYPES)) {
            parseWarnAmbiguousFunctionCall(loc, fname, f);
        }

        return f;
    }

    //! Initializes the constants and static variables of the code that is committed, with the parse lock held
    /** An initializer can parse and commit other code in the Program (with PO_ALLOW_REPARSE).  Its constants and static
        variables are initialized when those of the outer commit are, by that commit, which reports their errors: the
        inner one would otherwise run the initializers that are left of the outer one.
    */
    DLLLOCAL void parseCommitRuntimeInit(ExceptionSink* xsink);

    // called during parsing (plock already grabbed)
    DLLLOCAL AbstractCallReferenceNode* parseResolveCallReferenceIntern(UnresolvedProgramCallReferenceNode* fr);

    DLLLOCAL void parseCommit() {
        {
            // other threads can be resolving names in this Program while it is parsed into; runtime
            // initialization below runs user code, so it must stay outside the lock
            RuntimeNamespaceWriteGuard wg(*this);
            // commit pending function lookup entries
            for (fmap_t::iterator i = pend_fmap.begin(), e = pend_fmap.end(); i != e; ++i) {
                fmap.update(i);
            }
            pend_fmap.clear();

            pending_root_redecls.clear();
            qore_ns_private::parseCommit();
        }
        // exceptions can be thrown when performing runtime initialization
        parseCommitRuntimeInit(qore_program_ops(getProgram()).getParseExceptionSink());
    }

    DLLLOCAL ConstantEntry* parseFindOnlyConstantEntryIntern(const char* cname, qore_ns_private*& ns) {
        if (!useBrokenNamespaceResolutionParse()) {
            ConstantEntry* ce = parseFindQoreConstantEntryIntern(cname, ns);
            if (ce) {
                return ce;
            }
        }

        {
            // first try to look in current namespace context
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                ConstantEntry* ce = nscx->constant.findEntry(cname);
                if (ce) {
                    ns = nscx;
                    return ce;
                }
            }
        }

        // look up in global constant map
        cnmap_t::iterator i = cnmap.find(cname);

        if (i != cnmap.end()) {
            ns = i->second.ns;
            return i->second.obj;;
        }

        return 0;
    }

    DLLLOCAL QoreValue parseFindOnlyConstantValueIntern(const QoreProgramLocation* loc, const char* cname,
            const QoreTypeInfo*& typeInfo, bool& found) {
        assert(!found);
        qore_ns_private* ns;
        ConstantEntry* ce = parseFindOnlyConstantEntryIntern(cname, ns);
        if (!ce)
            return QoreValue();

        //printd(5, "qore_root_ns_private::parseFindOnlyConstantValueIntern() const: %s ns: %p %s\n", cname, ns,
        //  ns->name.c_str());

        found = true;
        NamespaceParseContextHelper nspch(ns);
        return ce->get(loc, typeInfo, ns);
    }

    DLLLOCAL QoreValue parseFindConstantValueIntern(const QoreProgramLocation* loc, const char* cname,
            const QoreTypeInfo*& typeInfo, bool& found, bool error) {
        assert(!found);
        // look up class constants first
        QoreClass* pc = parse_get_class();
        if (pc) {
            QoreValue rv = qore_class_private::parseFindConstantValue(pc, cname, typeInfo, found,
                pc ? qore_class_private::get(*pc) : nullptr, loc);
            if (found) {
                return rv;
            }
        }

        // then the namespace of the code, which is the root namespace for a top-level statement, as for a bareword (see
        // parseResolveBarewordIntern())
        qore_ns_private* nscx = parse_get_ns();
        QoreValue rv = (nscx ? nscx : this)->getConstantValue(cname, typeInfo, found, loc);
        if (found) {
            return rv;
        }

        rv = parseFindOnlyConstantValueIntern(loc, cname, typeInfo, found);
        if (found) {
            return rv;
        }

        if (error) {
            parse_error(*loc, "constant '%s' cannot be resolved in any namespace", cname);
        }

        return QoreValue();
    }

    DLLLOCAL ResolvedCallReferenceNode* runtimeGetCallReference(const char* fname, ExceptionSink* xsink) {
        RuntimeNamespaceReadLocker rnl(*this);
        fmap_t::iterator i = fmap.find(fname);
        if (i == fmap.end()) {
            xsink->raiseException("NO-SUCH-FUNCTION", "callback function '%s()' does not exist", fname);
            return 0;
        }

        return i->second.obj->makeCallReference(get_runtime_location());
    }

    DLLLOCAL TypedHashDecl* parseFindScopedHashDeclIntern(const NamedScope& nscope, unsigned& matched);

    DLLLOCAL TypedefEntry* parseFindScopedTypedefIntern(const NamedScope& nscope, unsigned& matched);

    DLLLOCAL TypedHashDecl* parseFindHashDeclIntern(const char* hdname) {
        if (!useBrokenNamespaceResolutionParse()) {
            if (TypedHashDecl* hd = parseFindQoreHashDeclIntern(hdname)) {
                return hd;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                TypedHashDecl* hd = nscx->parseFindLocalHashDecl(hdname);
                if (hd)
                return hd;
            }
        }

        thdmap_t::iterator i = thdmap.find(hdname);

        if (i != thdmap.end()) {
            return i->second.obj;
        }

        //printd(5, "qore_root_ns_private::parseFindHashDeclIntern() this: %p '%s' not found\n", this, cname);
        return nullptr;
    }

    DLLLOCAL const QoreEnumDecl* parseFindEnumIntern(const char* ename) {
        if (!useBrokenNamespaceResolutionParse()) {
            if (const QoreEnumDecl* ed = parseFindQoreEnumIntern(ename)) {
                return ed;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                const QoreEnumDecl* ed = nscx->enumList.find(ename);
                if (ed) {
                    return ed;
                }
            }
        }

        edmap_t::iterator i = edmap.find(ename);

        if (i != edmap.end()) {
            return i->second.obj;
        }

        return nullptr;
    }

    DLLLOCAL TypedefEntry* parseFindTypedefIntern(const NamedScope& nscope) {
        // for scoped names (Ns::Type), use scoped lookup
        if (nscope.size() > 1) {
            unsigned m = 0;
            return parseFindScopedTypedefIntern(nscope, m);
        }

        // simple name lookup
        const char* tdname = nscope.ostr;
        if (!useBrokenNamespaceResolutionParse()) {
            if (TypedefEntry* td = parseFindQoreTypedefIntern(tdname)) {
                return td;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                const TypedefEntry* td = nscx->findLocalTypedef(tdname);
                if (td)
                    return const_cast<TypedefEntry*>(td);
            }
        }

        tdmap_t::iterator i = tdmap.find(tdname);

        if (i != tdmap.end()) {
            return i->second.obj;
        }

        //printd(5, "qore_root_ns_private::parseFindTypedefIntern() this: %p '%s' not found\n", this, tdname);
        return nullptr;
    }

    DLLLOCAL QoreClass* parseFindScopedClassIntern(const QoreProgramLocation* loc, const NamedScope& name,
            bool raise_error);
    DLLLOCAL QoreClass* parseFindScopedClassIntern(const NamedScope& name, unsigned& matched);
    DLLLOCAL QoreClass* parseFindScopedClassWithMethodInternError(const QoreProgramLocation* loc,
            const NamedScope& name, bool error);
    DLLLOCAL QoreClass* parseFindScopedClassWithMethodIntern(const NamedScope& name, unsigned& matched);
    DLLLOCAL QoreClass* parseFindClassWithStaticMethodIntern(const char* cname, const char* mname,
            const qore_class_private* class_ctx, const QoreMethod** method, bool all_classes = true);

    // returns the first class with the name, in the order of unqualified class resolution, for which check()
    // returns true (issue #1527)
    DLLLOCAL QoreClass* parseFindClassWithMember(const char* cname, const std::function<bool(QoreClass*)>& check,
            bool all_classes = true);

    // resolves "Class::name" as a constant or static variable of any class with the name (issue #1527)
    DLLLOCAL QoreValue parseResolveClassConstantInAnyClass(const QoreProgramLocation* loc, const char* cname,
            const char* name, const QoreTypeInfo*& typeInfo, bool& found);

    DLLLOCAL QoreClass* parseFindClassIntern(const char* cname) {
        assert(cname);
        if (!useBrokenNamespaceResolutionParse()) {
            if (QoreClass* qc = parseFindQoreClassIntern(cname)) {
                return qc;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                QoreClass* qc = nscx->parseFindLocalClass(cname);
                if (qc)
                    return qc;
            }
        }

        clmap_t::iterator i = clmap.find(cname);

        if (i != clmap.end()) {
            return i->second.obj;
        }

        // now check all namespaces with class handlers
        NamespaceDepthListIterator nhi(nshlist);
        while (nhi.next()) {
            QoreClass* qc = nhi.get()->findLoadClass(cname);
            if (qc)
                return qc;
        }

        //printd(5, "qore_root_ns_private::parseFindClassIntern() this: %p '%s' not found\n", this, cname);
        return nullptr;
    }

    DLLLOCAL const QoreClass* runtimeFindClass(const char* name) const {
        return runtimeFindClass(name, qore_get_native_semantic_policy());
    }

    DLLLOCAL const QoreClass* runtimeFindClass(const char* name, LexicalSemanticPolicy policy) const {
        RuntimeNamespaceReadLocker rnl(*this);
        if (!policy.brokenNamespace()) {
            if (const QoreClass* qc = runtimeFindQoreClassIntern(name)) {
                return qc;
            }
        }

        if (qore_ns_private* nscx = parse_get_ns()) {
            if (QoreClass* qc = nscx->parseFindLocalClass(name)) {
                return qc;
            }
        }

        clmap_t::const_iterator i = clmap.find(name);
        return i != clmap.end() ? i->second.obj : nullptr;
    }

    DLLLOCAL QoreNamespace* runtimeFindNamespaceForAddFunction(const NamedScope& name, ExceptionSink* xsink) {
        //printd(5, "QoreNamespaceIntern::runtimeFindNamespaceForAddFunction() this: %p name: %s (%s)\n", this,
        //  name.ostr, name[0]);
        bool fnd = false;

        // iterate all namespaces with the initial name and look for the match
        NamespaceMapIterator nmi(nsmap, name[0]);
        while (nmi.next()) {
            const qore_ns_private* rv = nmi.get()->runtimeMatchAddFunction(name, fnd);
            //printd(5, "QoreNamespaceIntern::runtimeFindNamespaceForAddFunction() this: %p name: %s ns: %p '%s' "
            //  "rv: %p fnd: %d\n", this, name.ostr, nmi.get(), nmi.get()->name.c_str(), rv, fnd);
            if (rv)
                return const_cast<QoreNamespace*>(rv->ns);
        }

        if (fnd) {
            xsink->raiseException("FUNCTION-IMPORT-ERROR", "target function '%s' already exists in the given "
                "namespace", name.ostr);
        } else {
            xsink->raiseException("FUNCTION-IMPORT-ERROR", "target namespace in '%s' does not exist", name.ostr);
        }
        return nullptr;
    }

    DLLLOCAL QoreNamespace* runtimeFindNamespaceForAddClass(const NamedScope& name, ExceptionSink* xsink) {
        bool fnd = false;

        // iterate all namespaces with the initial name and look for the match
        NamespaceMapIterator nmi(nsmap, name.get(0));
        while (nmi.next()) {
            const qore_ns_private* rv = nmi.get()->runtimeMatchAddClass(name, fnd);
            if (rv)
                return const_cast<QoreNamespace*>(rv->ns);
        }

        if (fnd) {
            xsink->raiseException("CLASS-IMPORT-ERROR", "target class '%s' already exists in the given namespace",
                name.ostr);
        } else {
            xsink->raiseException("CLASS-IMPORT-ERROR", "target namespace in '%s' does not exist", name.ostr);
        }
        return 0;
    }

    DLLLOCAL void addConstant(qore_ns_private& ns, const char* cname, QoreValue value, const QoreTypeInfo* typeInfo);

    DLLLOCAL QoreValue parseFindReferencedConstantValueIntern(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo*& typeInfo, bool& found, bool error);

    DLLLOCAL QoreValue parseResolveBarewordIntern(const QoreProgramLocation* loc, const char* bword,
            const QoreTypeInfo*& typeInfo, bool& found);

    DLLLOCAL QoreValue parseResolveReferencedScopedReferenceIntern(const QoreProgramLocation* loc,
            const NamedScope& name, const QoreTypeInfo*& typeInfo, bool& found);

    DLLLOCAL void parseAddConstantIntern(const QoreProgramLocation* loc, QoreNamespace& ns, const NamedScope& name,
            QoreValue value, bool pub, const QoreTypeInfo* typeInfo = nullptr,
            QoreParseTypeInfo* parseTypeInfo = nullptr);

    DLLLOCAL void parseAddClassIntern(const QoreProgramLocation* loc, const NamedScope& name, QoreClass* oc);

    DLLLOCAL void parseAddHashDeclIntern(const QoreProgramLocation* loc, const NamedScope& name, TypedHashDecl* hd);

    DLLLOCAL void parseAddEnumIntern(const QoreProgramLocation* loc, const NamedScope& name, QoreEnumDecl* ed);

    DLLLOCAL void parseAddTypedefIntern(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub);

    DLLLOCAL qore_ns_private* parseResolveNamespaceIntern(const QoreProgramLocation* loc, const NamedScope& nscope,
            qore_ns_private* sns);
    DLLLOCAL qore_ns_private* parseResolveNamespace(const QoreProgramLocation* loc, const NamedScope& nscope,
            qore_ns_private* sns);
    DLLLOCAL qore_ns_private* parseResolveNamespace(const QoreProgramLocation* loc, const NamedScope& nscope);

    DLLLOCAL const FunctionEntry* parseResolveFunctionEntryIntern(const NamedScope& nscope);

    DLLLOCAL Var* parseAddResolvedGlobalVarDefIntern(const QoreProgramLocation* loc, const NamedScope& name,
        const QoreTypeInfo* typeInfo, qore_var_t type = VT_GLOBAL);
    DLLLOCAL Var* parseAddGlobalVarDefIntern(const QoreProgramLocation* loc, const NamedScope& name,
        QoreParseTypeInfo* typeInfo, qore_var_t type = VT_GLOBAL);

    DLLLOCAL Var* parseCheckImplicitGlobalVarIntern(const QoreProgramLocation* loc, const NamedScope& name,
        const QoreTypeInfo* typeInfo);

    DLLLOCAL void parseCheckDiscardedGlobalVarDefIntern(const QoreProgramLocation* loc, const NamedScope& name,
        bool has_type, qore_var_t type, bool pub, bool check_decl = true);

    DLLLOCAL Var* parseFindGlobalVarIntern(const NamedScope& vname) {
        assert(vname.size() > 1);

        Var* rv = 0;
        unsigned match = 0;

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx && nscx->name == vname[0]) {
                QoreNamespace* vns = nscx->parseMatchNamespace(vname, match);
                if (vns && (rv = vns->priv->var_list.parseFindVar(vname.getIdentifier())))
                return rv;
            }
        }

        // iterate all namespaces with the initial name and look for the match
        {
            NamespaceMapIterator nmi(nsmap, vname[0]);
            while (nmi.next()) {
                QoreNamespace* vns = nmi.get()->parseMatchNamespace(vname, match);
                if (vns && (rv = vns->priv->var_list.parseFindVar(vname.getIdentifier())))
                return rv;
            }
        }

        return rv;
    }

    DLLLOCAL Var* parseFindGlobalVarIntern(const char* vname) {
        if (!useBrokenNamespaceResolutionParse()) {
            if (Var* v = parseFindQoreGlobalVarIntern(vname)) {
                return v;
            }
        }

        {
            // try to check in current namespace first
            qore_ns_private* nscx = parse_get_ns();
            if (nscx) {
                Var* v = nscx->var_list.parseFindVar(vname);
                if (v)
                return v;
            }

            //printd(5, "qore_root_ns_private::parseFindGlobalVarIntern() this: %p '%s' nscx: %p ('%s') varmap: %d "
            //  "pend_varmap: %d\n", this, vname, nscx, nscx ? nscx->name.c_str() : "n/a",
            //  varmap.find(vname) != varmap.end(), pend_varmap.find(vname) != pend_varmap.end());
        }

        varmap_t::iterator i = varmap.find(vname);

        if (i != varmap.end()) {
            return i->second.obj;
        }

        return nullptr;
    }

    DLLLOCAL Var* runtimeFindGlobalVar(const NamedScope& nscope, const qore_ns_private*& vns) const;

    DLLLOCAL Var* runtimeFindGlobalVar(const char* vname, const qore_ns_private*& vns) const {
        return runtimeFindGlobalVarImpl<true>(vname, vns, {});
    }

    DLLLOCAL Var* runtimeFindGlobalVar(const char* vname, const qore_ns_private*& vns, LexicalSemanticPolicy policy) const {
        return runtimeFindGlobalVarImpl<false>(vname, vns, policy);
    }

    template <bool Native>
    DLLLOCAL Var* runtimeFindGlobalVarImpl(const char* vname, const qore_ns_private*& vns, LexicalSemanticPolicy policy) const {
        RuntimeNamespaceReadLocker rnl(*this);
        if (strstr(vname, "::")) {
            NamedScope nscope(vname);
            return runtimeFindGlobalVar(nscope, vns);
        }

        if (!(Native ? useBrokenNamespaceResolutionRuntime() : policy.brokenNamespace())) {
            if (Var* v = runtimeFindQoreGlobalVarIntern(vname, vns)) {
                return v;
            }
        }

        varmap_t::const_iterator i = varmap.find(vname);
        if (i != varmap.end()) {
            assert(i->second.ns);
            vns = i->second.ns;
            return i->second.obj;
        }
        return nullptr;
    }

    DLLLOCAL const ConstantEntry* runtimeFindNamespaceConstant(const NamedScope& nscope,
            const qore_ns_private*& cns) const;

    DLLLOCAL const ConstantEntry* runtimeFindNamespaceConstant(const char* cname, const qore_ns_private*& cns) const {
        return runtimeFindNamespaceConstantImpl<true>(cname, cns, {});
    }

    DLLLOCAL const ConstantEntry* runtimeFindNamespaceConstant(const char* cname, const qore_ns_private*& cns, LexicalSemanticPolicy policy) const {
        return runtimeFindNamespaceConstantImpl<false>(cname, cns, policy);
    }

    template <bool Native>
    DLLLOCAL const ConstantEntry* runtimeFindNamespaceConstantImpl(const char* cname, const qore_ns_private*& cns, LexicalSemanticPolicy policy) const {
        RuntimeNamespaceReadLocker rnl(*this);
        if (strstr(cname, "::")) {
            NamedScope nscope(cname);
            return runtimeFindNamespaceConstant(nscope, cns);
        }

        if (!(Native ? useBrokenNamespaceResolutionRuntime() : policy.brokenNamespace())) {
            if (const ConstantEntry* ce = runtimeFindQoreConstantEntryIntern(cname, cns)) {
                return ce;
            }
        }

        cnmap_t::const_iterator i = cnmap.find(cname);
        if (i != cnmap.end()) {
            assert(i->second.ns);
            cns = i->second.ns;
            return i->second.obj;
        }
        return nullptr;
    }

    DLLLOCAL Var* runtimeCreateVar(qore_ns_private& vns, const char* vname, const QoreTypeInfo* typeInfo,
            bool builtin) {
        Var* v = vns.var_list.runtimeCreateVar(vname, typeInfo, builtin);
        if (v) {
            varmap.update(v->getName(), &vns, v);
        }
        return v;
    }

    //! see GlobalVariableList::runtimeCreateOwnVar(); the lookup index names the new variable in place of the
    //! reference that it replaces
    DLLLOCAL Var* runtimeCreateOwnVar(qore_ns_private& vns, const char* vname, const QoreTypeInfo* typeInfo,
            bool builtin, Var*& replaced) {
        Var* v = vns.var_list.runtimeCreateOwnVar(vname, typeInfo, builtin, replaced);
        if (v) {
            varmap_t::iterator i = varmap.find(v->getName());
            if (replaced && i != varmap.end() && i->second.obj == replaced) {
                i->second.assign(&vns, v);
            } else {
                varmap.update(v->getName(), &vns, v);
            }
        }
        return v;
    }

    DLLLOCAL bool parseResolveGlobalVarsAndClassHierarchiesIntern();

    // returns 0 for success, non-zero for error
    DLLLOCAL int parseAddMethodToClassIntern(const QoreProgramLocation* loc, const NamedScope& name,
            MethodVariantBase* qcmethod, bool static_flag);

    DLLLOCAL static void rebuildConstantIndexes(cnmap_t& cnmap, ConstantList& cl, qore_ns_private* ns) {
        ConstantListIterator cli(cl);
        while (cli.next()) {
            QORE_CLASS_COPY_FAULT_POINT();
            cnmap.update(cli.getName().c_str(), ns, cli.getEntry());
        }
    }

    DLLLOCAL static void rebuildClassIndexes(clmap_t& clmap, QoreClassList& cl, qore_ns_private* ns) {
        ClassListIterator cli(cl);
        while (cli.next()) {
            QORE_CLASS_COPY_FAULT_POINT();
            clmap.update(cli.getName(), ns, cli.get());
        }
    }

    DLLLOCAL static void rebuildHashDeclIndexes(thdmap_t& thdmap, HashDeclList& hdl, qore_ns_private* ns) {
        HashDeclListIterator hdli(hdl);
        while (hdli.next()) {
            QORE_CLASS_COPY_FAULT_POINT();
            thdmap.update(hdli.getName(), ns, hdli.get());
        }
    }

    DLLLOCAL static void rebuildEnumIndexes(edmap_t& edmap, EnumList& el, qore_ns_private* ns) {
        EnumListIterator eli(el);
        while (eli.next()) {
            QORE_CLASS_COPY_FAULT_POINT();
            edmap.update(eli.getName(), ns, eli.get());
        }
    }

    DLLLOCAL static void rebuildTypedefIndexes(tdmap_t& tdmap, typedef_map_t& tdm, qore_ns_private* ns) {
        for (typedef_map_t::iterator i = tdm.begin(), e = tdm.end(); i != e; ++i) {
            QORE_CLASS_COPY_FAULT_POINT();
            tdmap.update(i->first, ns, i->second);
        }
    }

    DLLLOCAL static void rebuildFunctionIndexes(fmap_t& fmap, fl_map_t& flmap, qore_ns_private* ns) {
        for (fl_map_t::iterator i = flmap.begin(), e = flmap.end(); i != e; ++i) {
            assert(i->second->getNamespace() == ns);
            QORE_CLASS_COPY_FAULT_POINT();
            fmap.update(i->first, i->second);
            //printd(5, "qore_root_ns_private::rebuildFunctionIndexes() this: %p ns: %p func %s\n", this, ns,
            //  i->first);
        }
    }

    DLLLOCAL static void rebuildVariableIndexes(varmap_t& varmap, GlobalVariableList& vl, qore_ns_private* ns) {
        for (map_var_t::iterator i = vl.vmap.begin(), e = vl.vmap.end(); i != e; ++i) {
            QORE_CLASS_COPY_FAULT_POINT();
            varmap.update(i->first, ns, i->second);
        }
    }

    enum RebuildIndexFlag : unsigned {
        RIF_FUNCTIONS = 1U << 0,
        RIF_VARIABLES = 1U << 1,
        RIF_CONSTANTS = 1U << 2,
        RIF_CLASSES = 1U << 3,
        RIF_HASHDECLS = 1U << 4,
        RIF_ENUMS = 1U << 5,
        RIF_TYPEDEFS = 1U << 6,
        RIF_ALL = RIF_FUNCTIONS | RIF_VARIABLES | RIF_CONSTANTS | RIF_CLASSES | RIF_HASHDECLS | RIF_ENUMS
            | RIF_TYPEDEFS,
    };

    DLLLOCAL void rebuildObjectIndexes(qore_ns_private* ns, unsigned flags) {
        if (flags & RIF_FUNCTIONS) {
            rebuildFunctionIndexes(fmap, ns->func_list, ns);
        }

        if (flags & RIF_VARIABLES) {
            rebuildVariableIndexes(varmap, ns->var_list, ns);
        }

        if (flags & RIF_CONSTANTS) {
            rebuildConstantIndexes(cnmap, ns->constant, ns);
        }

        if (flags & RIF_CLASSES) {
            rebuildClassIndexes(clmap, ns->classList, ns);
        }

        if (flags & RIF_HASHDECLS) {
            rebuildHashDeclIndexes(thdmap, ns->hashDeclList, ns);
        }

        if (flags & RIF_ENUMS) {
            rebuildEnumIndexes(edmap, ns->enumList, ns);
        }

        if (flags & RIF_TYPEDEFS) {
            rebuildTypedefIndexes(tdmap, ns->typedefMap, ns);
        }
    }

    DLLLOCAL void rebuildNamespaceIndexes(qore_ns_private* ns) {
        nsmap.update(ns);
        nshlist.add(ns);
    }

    DLLLOCAL void rebuildIndexes(qore_ns_private* ns) {
        rebuildObjectIndexes(ns, RIF_ALL);
        rebuildNamespaceIndexes(ns);
    }

    DLLLOCAL void parseRebuildIndexes(qore_ns_private* ns) {
        //printd(5, "qore_root_ns_private::parseRebuildIndexes() this: %p ns: %p (%s) depth %d\n", this, ns,
        //  ns->name.c_str(), ns->depth);

        // process function indexes
        for (fl_map_t::iterator i = ns->func_list.begin(), e = ns->func_list.end(); i != e; ++i) {
            assert(i->second->getNamespace() == ns);
            pend_fmap.update(i->first, i->second);
        }

        // process variable indexes
        for (map_var_t::iterator i = ns->var_list.vmap.begin(), e = ns->var_list.vmap.end(); i != e; ++i)
            varmap.update(i->first, ns, i->second);

        // process constant indexes
        rebuildConstantIndexes(cnmap, ns->constant, ns);

        // process class indexes
        rebuildClassIndexes(clmap, ns->classList, ns);

        // process hashdecl indexes
        rebuildHashDeclIndexes(thdmap, ns->hashDeclList, ns);

        // process enum indexes
        rebuildEnumIndexes(edmap, ns->enumList, ns);

        // process typedef indexes
        rebuildTypedefIndexes(tdmap, ns->typedefMap, ns);

        // reindex namespace
        nsmap.update(ns);
    }

    DLLLOCAL void parseAddNamespaceIntern(QoreNamespace* nns);

public:
    // adds the class being parsed and its parent classes with the name, depth-first in declaration order (issue #1527)
    DLLLOCAL static void parseGetParentClassesWithName(const char* cname, std::vector<QoreClass*>& parents);

    // returns the first of them that the context has private access to with a method with the name (static first,
    // not copy()), and the method (issue #1527)
    DLLLOCAL static QoreClass* parseFindParentClassWithMethod(const char* cname, const char* mname,
            const qore_class_private* class_ctx, const QoreMethod*& method);

    RootQoreNamespace* rns;
    QoreNamespace* qoreNS;
    //! owning program object
    /** this is nullptr for the static system namespace; only set for root namespaces in Program objects
    */
    QoreProgram* pgm = nullptr;

    fmap_t fmap,         // root function map
        pend_fmap;       // root pending function map (only used during parsing)

    cnmap_t cnmap;       // root constant map

    clmap_t clmap;       // root class map

    thdmap_t thdmap;     // root hashdecl map

    edmap_t edmap;       // root enum map

    tdmap_t tdmap;       // root typedef map

    varmap_t varmap;     // root variable map

    NamespaceMap nsmap;  // root namespace map

    NamespaceDepthList nshlist; // root namespace with handler map

    // pending global variables of declarations in code: unresolved in the 1st stage of parsing (data read in to tree);
    // then only the refused ones, whose code refers to their variables until the parse is rolled back
    gvlist_t pend_gvlist;

    DLLLOCAL qore_root_ns_private(RootQoreNamespace* n_rns) : qore_ns_private(n_rns), rns(n_rns), qoreNS(nullptr) {
        assert(root);
        assert(pub);
        // add initial namespace to committed map
        nsmap.update(this);
    }

    DLLLOCAL qore_root_ns_private(const qore_root_ns_private& old, const QoreParseOptions& po, QoreProgram* pgm, RootQoreNamespace* ns)
            : qore_ns_private(old, po, ns), pgm(pgm) {
        assert(pgm);
        if ((po & PO_SYSTEM_INHERITANCE_OPTIONS) == PO_SYSTEM_INHERITANCE_OPTIONS) {
            // create empty Qore namespace with an empty Option namespace in it, attached as any namespace added to
            // another: with their parents, depths and paths ("Qore::Option", not "Option"); a namespace below Qore
            // in such a Program is then in the tree of this root namespace (getRoot()), so that namespaces added to
            // it later are indexed here and written under the runtime namespace write lock (qore#8785)
            qoreNS = new QoreNamespace("Qore");
            nsl.nsmap.insert(nsmap_t::value_type("Qore", qoreNS));
            qoreNS->priv->parent = this;
            QoreNamespace* option_ns = new QoreNamespace("Option");
            qoreNS->priv->nsl.nsmap.insert(nsmap_t::value_type("Option", option_ns));
            option_ns->priv->parent = qoreNS->priv;
            qoreNS->priv->updateDepthRecursive(depth + 1);
            qoreNS->priv->updatePathRecursive();
        } else {
            qoreNS = nsl.find("Qore");
        }
        assert(qoreNS);

        // always set the module public flag to true in the root namespace
        pub = true;

        // the references to trusted modules' public variables that the copy made are read-only in a restricted
        // Program, as when it imports the modules (qore#5664)
        markCopiedModuleVarImportsFrom(old);

        // the declarations of the parent that the copy left out are kept with it (qore#7607)
        refLeftOutDecls(old);

        // rebuild root indexes - only for committed objects
        rebuildAllIndexes();
    }

    //! Marks the references to trusted modules' public variables in this new root namespace copied from \a src
    DLLLOCAL void markCopiedModuleVarImportsFrom(const qore_root_ns_private& src);

    //! References the mortal declarations of \a src, the root namespace of the parent Program from which this one was
    //! copied, that the copy did not copy (left_out_decl_refs; qore#7607)
    DLLLOCAL void refLeftOutDecls(const qore_root_ns_private& src);

    DLLLOCAL ~qore_root_ns_private() {
#ifdef DEBUG
        if (pgm) {
            // the namespaces of the declarations are cleared next (qore#8591)
            qore_root_ns_test_hook(pgm, 10);
        }
#endif
        // first, while the data of the root namespace is intact: a reader in another thread looks up the Program that
        // owns the namespace of a class through it (qore#8155)
        clearClassNamespaces();
        // a thread outside the Program that reads the namespace of one of its classes holds the read lock of the
        // reference-counted runtime namespace lock, taken after its reference under the lock of the class, before the
        // namespace of the class was cleared above (qore_class_private::enterNamespaceSlow()): the root namespace waits
        // for it with the write lock and marks the lock dead, so that a reader that takes it later does not use the
        // namespace; the lock outlives the root namespace for such readers (QoreRuntimeNamespaceLock)
        if (pgm) {
            // the thread that destroys the root namespace never holds its write lock: every holder of the write lock
            // releases it through the root namespace (RuntimeNamespaceWriteGuard, RuntimeNamespaceWriteLocker,
            // RuntimeNamespaceMergeLocker and the other guards), which therefore must outlive the write lock in any
            // case, and holds it for one write in a call that holds a reference to the Program, so the Program cannot
            // be destroyed by that thread before the release
            assert(runtime_ns_lock->writer_tid.load(std::memory_order_acquire) != q_gettid());
#ifdef DEBUG
            qore_root_ns_reader_test_hook(pgm, runtime_ns_lock->rwl);
            qore_root_ns_test_hook(pgm, 6);
#endif
            [[maybe_unused]] int rc = runtime_ns_lock->rwl.wrlock();
            assert(!rc);
#ifdef DEBUG
            qore_root_ns_test_hook(pgm, 8);
#endif
            runtime_ns_lock->dead = true;
            rc = runtime_ns_lock->rwl.unlock();
            assert(!rc);
        }
        releaseRuntimeVariants();
        runtime_ns_lock->deref();
    }

    //! Clears the namespace of the classes declared in the namespace tree (qore_class_private::namespaceDeleted()),
    //! before the root namespace is destroyed (qore#8155)
    /** The namespaces of the tree are destroyed after the data of the root namespace, whose Program
        (qore_ns_private::getProgram()) the readers of the namespace of a class look up under the lock under which the
        namespace is cleared (qore_class_private::getNamespaceOwner())
    */
    DLLLOCAL void clearClassNamespaces();

    //! Adds a builtin variant of a namespace function that the Program owns to runtime_variants, with a reference
    //! (qore#7540)
    DLLLOCAL void addRuntimeVariant(AbstractQoreFunctionVariant* v);

    //! Makes each variant of runtime_variants reference the mortal declarations that it names
    //! (BuiltinFunctionVariantBase::refMortalDecls()), from the variant with the index \a start; called whenever a
    //! declaration of the Program becomes mortal
    DLLLOCAL void refRuntimeVariantDecls(size_t start = 0);

    //! Releases the references of runtime_variants
    DLLLOCAL void releaseRuntimeVariants();

    //! Starts a marking event (qore#7540); returns true if an earlier one did not complete, in which case the event
    //! completes it (see runtime_refresh_pending); called before a declaration is marked, under the runtime namespace
    //! write lock
    DLLLOCAL bool beginRuntimeMarking() {
        // before a declaration is marked (qore_runtime_mortal_decls_exist(), qore#7680)
        qore_set_runtime_mortal_decls_exist();
        bool incomplete = runtime_refresh_pending;
        runtime_refresh_pending = true;
        return incomplete;
    }

    //! Completes a marking event: upgrades the derived types of the declarations marked (all of them if \a full) and
    //! refreshes the references of the variants of runtime_variants from \a start, and of the variants before it that
    //! name a declaration marked (unmarked_decl_variants; all of them if \a full; qore#7608)
    DLLLOCAL void completeRuntimeMarking(const type_vec_t& marked_types, size_t start, bool full);

    //! Completes a marking event that did not complete, if any (as the next event would)
    DLLLOCAL void completePendingRuntimeMarking() {
        if (runtime_refresh_pending) {
            completeRuntimeMarking(type_vec_t(), 0, true);
        }
    }

    //! Gives declarations of the Program that became mortal the references of qore_type_owner_take_runtime_refs(), or,
    //! if an allocation fails, records them for the next marking event (retryPendingRuntimeRefs(); qore#7680); does
    //! not throw; called under the runtime namespace write lock
    DLLLOCAL void takeRuntimeRefs(const std::vector<QoreTypeOwner*>& owners);

    //! Takes the references that takeRuntimeRefs() could not take; throws std::bad_alloc if an allocation fails, in
    //! which case they stay pending; called under the runtime namespace write lock
    DLLLOCAL void retryPendingRuntimeRefs();

    //! Records declarations of the Program whose references of qore_type_owner_take_runtime_refs() could not be taken,
    //! for retryPendingRuntimeRefs(); does not allocate or throw, and needs no lock (qore#7680)
    DLLLOCAL void addPendingRuntimeRefs(const std::vector<QoreTypeOwner*>& owners) {
        pending_runtime_refs.fetch_add(qore_type_owner_set_refs_pending(owners), std::memory_order_release);
    }

    //! Returns the number of declarations whose references are pending (pending_runtime_refs; qore#7680)
    DLLLOCAL size_t pendingRuntimeRefs() const {
        return pending_runtime_refs.load(std::memory_order_acquire);
    }

    //! Returns true if a marking event did not complete (runtime_refresh_pending)
    DLLLOCAL bool runtimeRefreshPending() const {
        return runtime_refresh_pending;
    }

    //! Returns the number of the variants of runtime_variants
    DLLLOCAL size_t runtimeVariantCount() const {
        return runtime_variants.size();
    }

    //! Copies the namespace tree for the given Program into \a rv
    /** \a rv is set as soon as the copy is complete, before the parent hashdecls of the copy are resolved, so that a
        failure of the resolution leaves the copy to the caller, which releases it as it releases its namespace tree
        (qore_program_private_base::releaseFailedConstructionData()); a failure of the copy itself leaves \a rv
        unchanged and frees what the copy made (qore#8772)
    */
    DLLLOCAL void copy(const QoreParseOptions& po, QoreProgram* pgm, RootQoreNamespace*& rv) {
        RuntimeNamespaceReadLocker rnl(*this);
        std::unique_ptr<RootQoreNamespace> rv_holder(new RootQoreNamespace(nullptr));
        qore_root_ns_private* rpriv = new qore_root_ns_private(*this, po, pgm, rv_holder.get());
        rv_holder->priv = rv_holder->rpriv = rpriv;
        rpriv->rns = rv_holder.get();
        rv = rv_holder.release();
        // Resolve cross-namespace parent hashdecl pointers now that the tree is complete.
        //
        // NOTE: Classes don't need this resolution because cross-namespace parent classes
        // (system classes, module classes) live in persistent namespaces that aren't
        // copied or destroyed. Hashdecls are different - when a hashdecl with a cross-
        // namespace parent is copied, the parent pointer still references the source
        // namespace tree. If both parent and child hashdecls are copied to the new tree,
        // we need to update the child's parent pointer to reference the copy in the new
        // tree, not the original in the source tree (which may be destroyed).
        rpriv->resolveExternalParentHashDeclsRecursive(rpriv);
    }

    DLLLOCAL void rebuildAllIndexes() {
        // clear depth list
        nshlist.clear();

        // rebuild root indexes
        QorePrivateNamespaceIterator qpni(this);
        while (qpni.next())
            rebuildIndexes(qpni.get());
    }

    //! Publishes namespace constants, global variables, typedefs, and the namespace itself during AOT loading
    DLLLOCAL void rebuildAOTTypeAndValueIndexes(qore_ns_private* ns) {
        rebuildObjectIndexes(ns, RIF_VARIABLES | RIF_CONSTANTS | RIF_TYPEDEFS);
        rebuildNamespaceIndexes(ns);
    }

    //! Publishes namespace functions after AOT function deserialization
    DLLLOCAL void rebuildAOTFunctionIndexes(qore_ns_private* ns) {
        rebuildFunctionIndexes(fmap, ns->func_list, ns);
    }

    DLLLOCAL void deferParseCheckAbstractNew(const qore_class_private* qc, const QoreProgramLocation* loc) {
        deferred_new_check_vec.push_back(deferred_new_check_t(qc, loc));
    }

    //! binds the method of the call \a node with \a bind once the abstract methods of the classes are resolved
    /** For a call of a method of a class whose abstract methods, once resolved, can give it a method of the name
        (qore_class_private::parseAbstractMethodPending()); \a bind is called by parseRunDeferredMethodBinds(), in the
        parse context of the call (see QoreDeferredMethodBindContext) (qore#7411)
    */
    DLLLOCAL void parseDeferMethodBind(AbstractQoreNode* node, std::function<int()>&& bind) {
        deferred_method_bind_vec.emplace_back(node, std::move(bind));
    }

    //! binds the methods of the calls deferred by parseDeferMethodBind(), after the abstract methods of the classes
    //! are resolved, and clears them; returns -1 if a parse exception was raised
    /** the calls are released when the binds are done, or when an exception leaves this function
    */
    DLLLOCAL int parseRunDeferredMethodBinds() {
        int err = 0;
        // a bind can defer no other: the abstract methods are resolved
        std::vector<deferred_method_bind_t> binds;
        binds.swap(deferred_method_bind_vec);
        for (deferred_method_bind_t& i : binds) {
            if (i.bind() && !err) {
                err = -1;
            }
        }
        assert(deferred_method_bind_vec.empty());
        return err;
    }

    //! releases the calls deferred by parseDeferMethodBind() without binding them (a parse that is rolled back)
    DLLLOCAL void parseClearDeferredMethodBinds() {
        deferred_method_bind_vec.clear();
    }

    //! Runs the deferred checks for the instantiation of classes with abstract methods and clears them
    /** A check is deferred until every class is resolved; a parse that is not committed (an Expression) runs them
        itself after initializing its code, so that nothing is left for the Program's next commit
    */
    DLLLOCAL void parseCheckDeferredAbstractNew() {
        for (auto& i : deferred_new_check_vec) {
            i.qc->parseDoCheckAbstractNew(i.loc);
        }
        deferred_new_check_vec.clear();
    }

    DLLLOCAL void runtimeImportGlobalVariable(ExceptionSink* xsink, qore_ns_private& tns, Var* v, bool readonly,
            const char* import_as) {
        Var* var = tns.var_list.import(v, xsink, readonly, import_as);
        if (!var) {
            return;
        }
        // a trusted module's public variable that the source Program imported stays read-only in this Program when
        // it is restricted, whatever the source Program allows (qore#5664)
        if (v->isTrustedModuleVarImport()) {
            assert(pgm);
            var->setTrustedModuleVarImport(pgm, *v, tns.path);
        }
        varmap.update(var->getName(), &tns, var);
    }

    DLLLOCAL QoreNamespace* runtimeFindNamespace(const NamedScope& name) {
        RuntimeNamespaceReadLocker rnl(*this);
        // iterate all namespaces with the initial name and look for the match
        NamespaceMapIterator nmi(nsmap, name[0]);
        while (nmi.next()) {
            const qore_ns_private* rv = nmi.get()->runtimeMatchNamespace(name);
            if (rv) {
                return const_cast<QoreNamespace*>(rv->ns);
            }
        }

        return nullptr;
    }

    DLLLOCAL QoreNamespace* runtimeFindNamespace(const QoreString& name) {
        RuntimeNamespaceReadLocker rnl(*this);
        if (name.bindex("::", 0) != -1) {
            NamedScope scope(name.c_str());
            return runtimeFindNamespace(scope);
        }

        return nsmap.findFirst(name.c_str());
    }

    DLLLOCAL const QoreClass* runtimeFindScopedClassWithMethod(const NamedScope& name) const;
    DLLLOCAL const QoreClass* runtimeFindScopedClassWithMethodIntern(const NamedScope& name) const;

    /*
    DLLLOCAL void deleteClearData(ExceptionSink* xsink) {
    }
    */

    DLLLOCAL qore_ns_private* getQore() {
        return qoreNS ? qoreNS->priv : nullptr;
    }

    DLLLOCAL const qore_ns_private* getQore() const {
        return qoreNS ? qoreNS->priv : nullptr;
    }

    DLLLOCAL QoreHashNode* getGlobalVars() const {
        RuntimeNamespaceReadLocker rnl(*this);
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
        qore_ns_private::getGlobalVars(**rv);
        return rv.release();
    }

    //! returns the thread_local variables of the Program with their namespace-qualified names (qore#2685)
    DLLLOCAL void getThreadVars(std::vector<std::pair<std::string, Var*>>& vars) const {
        RuntimeNamespaceReadLocker rnl(*this);
        qore_ns_private::getThreadVars(vars);
    }

    DLLLOCAL void commitModule(QoreModuleContext& qmc) {
        for (unsigned j = 0; j < qmc.mcnl.size(); ++j) {
            ModuleContextNamespaceCommit& mc = qmc.mcnl[j];
            mc.parent->addCommitNamespaceIntern(mc.nns);
        }

        for (unsigned j = 0; j < qmc.mcfl.size(); ++j) {
            ModuleContextFunctionCommit& mc = qmc.mcfl[j];
            // a variant that is refused (one that names a declaration that a namespace committed above marked) is
            // freed and its exception raised in the module's sink; the others are committed, and the indexes rebuilt
            // (qore#7680)
            try {
                mc.parent->addBuiltinVariantIntern(mc.name, mc.v);
            } catch (AbstractException& e) {
                e.convert(&qmc.getXSink());
            }
        }

        // issue #3461: must rebuild all indexes here or symbols will appear missing
        if (qmc.mcnl.size() || qmc.mcfl.size()) {
            rebuildAllIndexes();
        }
    }

    //! Rolls back the pending parse: only what it added is removed
    DLLLOCAL void parseRollback(ExceptionSink* xsink) {
        QoreRollbackRemoval removed(getProgram(), xsink);
        parseRollbackTake(removed);
        // the lists and the indexes name none of the removed declarations now, and can be used and changed again
        removed.releaseValues();
        removed.deleteEntries();
    }

    //! Moves what the pending parse added to \a removed and rebuilds the indexes
    DLLLOCAL void parseRollbackTake(QoreRollbackRemoval& removed) {
        // other threads can be resolving names in this Program while a parse into it is rolled back
        RuntimeNamespaceWriteGuard wg(*this);
        // roll back pending function lookup entries
        pend_fmap.clear();

        // roll back pending global variables
        pend_gvlist.clear();

        // delete any deferred new object checks for classes with abstract members
        deferred_new_check_vec.clear();

        // release the calls whose methods were to be bound after the abstract methods are resolved (qore#7411)
        parseClearDeferredMethodBinds();

        pending_root_redecls.clear();
        qore_ns_private::parseRollback(removed);

        // clear all lookup indices
        fmap.clear();
        cnmap.clear();
        varmap.clear();
        clmap.clear();
        thdmap.clear();
        edmap.clear();
        tdmap.clear();
        nsmap.clear();

        rebuildAllIndexes();
    }

    DLLLOCAL TypedHashDecl* parseFindHashDecl(const QoreProgramLocation* loc, const NamedScope& name);

    //! Tries to find a hashdecl without raising a parse error
    /** @param name the name/scope of the hashdecl
        @return the hash declaration if found, nullptr otherwise
    */
    DLLLOCAL TypedHashDecl* parseTryFindHashDecl(const NamedScope& name) {
        if (name.size() == 1) {
            return parseFindHashDeclIntern(name.ostr);
        }
        unsigned m = 0;
        return parseFindScopedHashDeclIntern(name, m);
    }

    DLLLOCAL const QoreEnumDecl* parseFindScopedEnumIntern(const NamedScope& name, unsigned& matched);
    DLLLOCAL const QoreEnumDecl* parseFindEnum(const QoreProgramLocation* loc, const NamedScope& name);

    //! Tries to find an enum without raising a parse error
    /** @param name the name/scope of the enum
        @return the enum declaration if found, nullptr otherwise
    */
    DLLLOCAL const QoreEnumDecl* parseTryFindEnum(const NamedScope& name) {
        if (name.size() == 1) {
            return parseFindEnumIntern(name.ostr);
        }
        unsigned m = 0;
        return parseFindScopedEnumIntern(name, m);
    }

    DLLLOCAL const TypedHashDecl* runtimeFindHashDeclIntern(const NamedScope& name, const qore_ns_private*& ns);

    DLLLOCAL const QoreEnumDecl* runtimeFindEnumIntern(const NamedScope& name, const qore_ns_private*& ns);

    DLLLOCAL QoreNamespace* runtimeFindCreateNamespacePath(const NamedScope& nspath, bool pub, bool user) {
        assert(nspath.size());
        bool is_new = false;
        QoreNamespace* nns = findCreateNamespacePath(nspath, pub, user, is_new);
        if (is_new) // add namespace index
            nsmap.update(nns->priv);
        return nns;
    }

    DLLLOCAL QoreNamespace* runtimeFindCreateNamespacePath(const qore_ns_private& ns, bool user, bool pub = false) {
        // the root namespace of another Program has no path below the root: its counterpart is this root namespace
        // (a re-exported symbol of the root namespace that a module's Program inherits, qore#9246)
        if (ns.root) {
            return rns;
        }
        // get a list of namespaces from after the root (not including the root) to the current
        nslist_t nsl;
        ns.getNsList(nsl);

        printd(5, "qore_root_ns_private::runtimeFindCreateNamespacePath() this: %p ns: '%s'\n", this,
            ns.name.c_str());

        bool is_new = false;
        QoreNamespace* nns = findCreateNamespacePath(nsl, user, is_new, pub);
        assert(ns.name == nns->getName());
        if (is_new) // add namespace index
            nsmap.update(nns->priv);
        return nns;
    }

    DLLLOCAL void runtimeRebuildConstantIndexes(qore_ns_private* ns) {
        rebuildConstantIndexes(cnmap, ns->constant, ns);
    }

    DLLLOCAL void runtimeRebuildClassIndexes(qore_ns_private* ns) {
        rebuildClassIndexes(clmap, ns->classList, ns);
    }

    DLLLOCAL void runtimeRebuildHashDeclIndexes(qore_ns_private* ns) {
        rebuildHashDeclIndexes(thdmap, ns->hashDeclList, ns);
    }

    DLLLOCAL void runtimeRebuildEnumIndexes(qore_ns_private* ns) {
        rebuildEnumIndexes(edmap, ns->enumList, ns);
    }

    DLLLOCAL void runtimeRebuildFunctionIndexes(qore_ns_private* ns) {
        rebuildFunctionIndexes(fmap, ns->func_list, ns);
    }

    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindCall(const char* name, const QoreListNode* params,
            ExceptionSink* xsink);

    DLLLOCAL QoreListNode* runtimeFindCallVariants(const char* name, ExceptionSink* xsink);

    //! resolves the typedefs and the types of the global variables of the current parse
    /** Called before any code of the parse is parse-initialized, so that code that refers to a global variable reads
        its type resolved in the namespace that declares the variable
    */
    DLLLOCAL int parseInitDeclarationTypes();

    DLLLOCAL int parseInit();

    DLLLOCAL class_vec_t runtimeFindAllClassesRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL hashdecl_vec_t runtimeFindAllHashDeclsRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL func_vec_t runtimeFindAllFunctionsRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL func_ns_vec_t runtimeFindAllFunctionsRegexNs(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL ns_vec_t runtimeFindAllNamespacesRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL gvar_vec_t runtimeFindAllGlobalVarsRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL const_vec_t runtimeFindAllNamespaceConstantsRegex(const QoreString& pattern, int re_opts,
            ExceptionSink* xsink) const;

    DLLLOCAL static QoreHashNode* getGlobalVars(RootQoreNamespace& rns) {
        return rns.rpriv->getGlobalVars();
    }

    //! appends the values of the static variables of the classes of the Program to \a rv, referenced, under the
    //! runtime read lock of the namespace, as getGlobalVars() (qore#6948)
    /** @return 0 for OK, -1 if a value cannot be read (see QoreClassList::getStaticVarValuesForCheck())

        @throw std::bad_alloc if the list cannot grow
    */
    DLLLOCAL static int getStaticVarValuesForCheck(RootQoreNamespace& rns, QoreListNode& rv) {
        RuntimeNamespaceReadLocker rnl(*rns.rpriv);
        return rns.rpriv->qore_ns_private::getStaticVarValuesForCheck(rv);
    }

    DLLLOCAL static void runtimeImportSystemClasses(RootQoreNamespace& rns, const RootQoreNamespace& source,
            ExceptionSink* xsink) {
        rns.priv->runtimeImportSystemClasses(*source.priv, *rns.rpriv, xsink);
    }

    DLLLOCAL static void runtimeImportSystemHashDecls(RootQoreNamespace& rns, const RootQoreNamespace& source,
            ExceptionSink* xsink) {
        rns.priv->runtimeImportSystemHashDecls(*source.priv, *rns.rpriv, xsink);
    }

    DLLLOCAL static void runtimeImportSystemConstants(RootQoreNamespace& rns, const RootQoreNamespace& source,
            ExceptionSink* xsink) {
        rns.priv->runtimeImportSystemConstants(*source.priv, *rns.rpriv, xsink);
    }

    DLLLOCAL static void runtimeImportSystemFunctions(RootQoreNamespace& rns, const RootQoreNamespace& source,
            ExceptionSink* xsink) {
        rns.priv->runtimeImportSystemFunctions(*source.priv, *rns.rpriv, xsink);
    }

    DLLLOCAL static QoreNamespace* runtimeFindCreateNamespacePath(const RootQoreNamespace& rns,
            const qore_ns_private& ns, bool user, bool pub = false) {
        return rns.rpriv->runtimeFindCreateNamespacePath(ns, user, pub);
    }

    DLLLOCAL static QoreNamespace* runtimeFindCreateNamespacePath(const RootQoreNamespace& rns,
            const NamedScope& nspath, bool pub, bool user) {
        return rns.rpriv->runtimeFindCreateNamespacePath(nspath, pub, user);
    }

    //! Copies the namespace tree of \a rns into \a rv; see the non-static copy()
    DLLLOCAL static void copy(const RootQoreNamespace& rns, const QoreParseOptions& po, QoreProgram* pgm,
            RootQoreNamespace*& rv) {
        rns.rpriv->copy(po, pgm, rv);
    }

    DLLLOCAL static int addPendingVariant(qore_ns_private& nsp, const char* name, AbstractQoreFunctionVariant* v) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->addPendingVariantIntern(nsp, name, v);
    }

    DLLLOCAL static int addPendingVariant(qore_ns_private& nsp, const NamedScope& name,
            AbstractQoreFunctionVariant* v) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->addPendingVariantIntern(nsp, name, v);
    }

    DLLLOCAL static int runtimeImportFunction(RootQoreNamespace& rns, ExceptionSink* xsink, QoreNamespace& ns,
            QoreFunction* u, const char* new_name = nullptr, bool inject = false) {
        return rns.rpriv->runtimeImportFunction(xsink, *ns.priv, u, new_name, inject);
    }

    DLLLOCAL static int runtimeImportClass(RootQoreNamespace& rns, ExceptionSink* xsink, QoreNamespace& ns,
            const QoreClass* c, QoreProgram* spgm, q_setpub_t set_pub, const char* new_name = 0, bool inject = false,
            const qore_class_private* injectedClass = nullptr, bool reexport = false) {
        return rns.rpriv->runtimeImportClass(xsink, *ns.priv, c, spgm, set_pub, new_name, inject, injectedClass,
            reexport);
    }

    DLLLOCAL static int runtimeImportHashDecl(RootQoreNamespace& rns, ExceptionSink* xsink, QoreNamespace& ns,
            const TypedHashDecl* c, QoreProgram* spgm, q_setpub_t set_pub, const char* new_name = nullptr,
            bool reexport = false) {
        return rns.rpriv->runtimeImportHashDecl(xsink, *ns.priv, c, spgm, set_pub, new_name, reexport);
    }

    DLLLOCAL static const QoreClass* runtimeFindClass(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindClassIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindClassIntern(name, ns);
    }

    DLLLOCAL static const QoreClass* runtimeFindClass(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns, LexicalSemanticPolicy policy) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindClassIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindClassIntern(name, ns, policy);
    }

    DLLLOCAL static const TypedHashDecl* runtimeFindHashDecl(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindHashDeclIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindHashDeclIntern(name, ns);
    }

    DLLLOCAL static const TypedHashDecl* runtimeFindHashDecl(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns, LexicalSemanticPolicy policy) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindHashDeclIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindHashDeclIntern(name, ns, policy);
    }

    DLLLOCAL static TypedHashDecl* parseTryFindHashDecl(RootQoreNamespace& rns, const char* name) {
        NamedScope nscope(name);
        return rns.rpriv->parseTryFindHashDecl(nscope);
    }

    DLLLOCAL static const QoreEnumDecl* parseTryFindEnum(RootQoreNamespace& rns, const char* name) {
        NamedScope nscope(name);
        return rns.rpriv->parseTryFindEnum(nscope);
    }

    DLLLOCAL static const QoreEnumDecl* runtimeFindEnum(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindEnumIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindEnumIntern(name, ns);
    }

    DLLLOCAL static const QoreEnumDecl* runtimeFindEnum(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns, LexicalSemanticPolicy policy) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindEnumIntern(nscope, ns);
        }
        return rns.rpriv->runtimeFindEnumIntern(name, ns, policy);
    }

    DLLLOCAL static const QoreFunction* runtimeFindFunction(RootQoreNamespace& rns, const char* name,
            const qore_ns_private*& ns) {
        const FunctionEntry* fe = runtimeFindFunctionEntry(rns, name);
        if (fe) {
            ns = fe->getNamespace();
            return fe->getFunction();
        }
        return nullptr;
    }

    DLLLOCAL static const FunctionEntry* runtimeFindFunctionEntry(RootQoreNamespace& rns, const char* name) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindFunctionEntryIntern(nscope);
        }
        return rns.rpriv->runtimeFindFunctionEntryIntern(name);
    }

    DLLLOCAL static const FunctionEntry* runtimeFindFunctionEntry(RootQoreNamespace& rns, const char* name,
            LexicalSemanticPolicy policy) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->runtimeFindFunctionEntryIntern(nscope);
        }
        return rns.rpriv->runtimeFindFunctionEntryIntern(name, policy);
    }

    //! Returns true if runtimeFindFunctionEntry() finds a function: the lookup of the call methods (qore#8293)
    DLLLOCAL static bool runtimeExistsFunction(RootQoreNamespace& rns, const char* name,
            LexicalSemanticPolicy policy) {
        return runtimeFindFunctionEntry(rns, name, policy) != nullptr;
    }

    DLLLOCAL static void addConstant(qore_root_ns_private& rns, qore_ns_private& ns, const char* cname,
            QoreValue value, const QoreTypeInfo* typeInfo) {
        rns.addConstant(ns, cname, value, typeInfo);
    }

    DLLLOCAL static const QoreFunction* parseResolveFunction(const QoreProgramLocation* loc, const char* fname) {
        const FunctionEntry* fe = getRootNS()->rpriv->parseResolveFunctionEntryIntern(loc, fname);
        return fe ? fe->getFunction() : nullptr;
    }

    DLLLOCAL static const FunctionEntry* parseFindFunctionEntry(const char* fname) {
        return getRootNS()->rpriv->parseFindFunctionEntryIntern(fname);
    }

    DLLLOCAL static void parseMaybeWarnAmbiguousFunctionCall(const QoreProgramLocation* loc, const char* fname,
            const FunctionEntry* resolved) {
        getRootNS()->rpriv->parseWarnAmbiguousFunctionCall(loc, fname, resolved);
    }

    DLLLOCAL static const FunctionEntry* parseResolveFunctionEntry(const QoreProgramLocation* loc, const char* fname) {
        return getRootNS()->rpriv->parseResolveFunctionEntryIntern(loc, fname);
    }

    // called during parsing (plock already grabbed)
    DLLLOCAL static AbstractCallReferenceNode* parseResolveCallReference(UnresolvedProgramCallReferenceNode* fr) {
        return getRootNS()->rpriv->parseResolveCallReferenceIntern(fr);
    }

    DLLLOCAL static bool parseResolveGlobalVarsAndClassHierarchies() {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->parseResolveGlobalVarsAndClassHierarchiesIntern();
    }

    DLLLOCAL static void parseCommit(RootQoreNamespace& rns) {
        rns.rpriv->parseCommit();
    }

    DLLLOCAL static QoreClass* parseFindClass(RootQoreNamespace& rns, const QoreProgramLocation* loc,
            const char* name) {
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            return rns.rpriv->parseFindScopedClassIntern(loc, nscope, false);
        }
        return rns.rpriv->parseFindClassIntern(name);
    }

    DLLLOCAL static TypedHashDecl* parseFindHashDecl(RootQoreNamespace& rns, const char* name,
            const QoreNamespace*& ns) {
        TypedHashDecl* th = nullptr;
        if (strstr(name, "::")) {
            NamedScope nscope(name);
            unsigned matched = 0;
            th = rns.rpriv->parseFindScopedHashDeclIntern(nscope, matched);
        } else {
            th = rns.rpriv->parseFindHashDeclIntern(name);
        }
        if (th) {
            ns = th->getNamespace();
        }
        return th;
    }

    DLLLOCAL static QoreValue parseFindConstantValue(const QoreProgramLocation* loc, const char* name,
            const QoreTypeInfo*& typeInfo, bool& found, bool error) {
        found = false;
        return getRootNS()->rpriv->parseFindConstantValueIntern(loc, name, typeInfo, found, error);
    }

    DLLLOCAL static QoreValue parseFindReferencedConstantValue(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo*& typeInfo, bool& found, bool error) {
        found = false;
        return getRootNS()->rpriv->parseFindReferencedConstantValueIntern(loc, name, typeInfo, found, error);
    }

    DLLLOCAL static QoreValue parseResolveBareword(const QoreProgramLocation* loc, const char* bword,
            const QoreTypeInfo*& typeInfo, bool& found) {
        found = false;
        return getRootNS()->rpriv->parseResolveBarewordIntern(loc, bword, typeInfo, found);
    }

    DLLLOCAL static QoreValue parseResolveReferencedScopedReference(const QoreProgramLocation* loc,
            const NamedScope& name, const QoreTypeInfo*& typeInfo, bool& found) {
        found = false;
        return getRootNS()->rpriv->parseResolveReferencedScopedReferenceIntern(loc, name, typeInfo, found);
    }

    DLLLOCAL static QoreClass* parseFindClass(const QoreProgramLocation* loc, const char* name,
            bool raise_error = true) {
        QoreClass* qc = getRootNS()->rpriv->parseFindClassIntern(name);
        if (!qc && raise_error) {
            parse_error(*loc, "reference to undefined class '%s'", name);
        }
        return qc;
    }

    DLLLOCAL static QoreClass* parseFindScopedClass(const QoreProgramLocation* loc, const NamedScope& name,
            bool raise_error = true) {
        return getRootNS()->rpriv->parseFindScopedClassIntern(loc, name, raise_error);
    }

    DLLLOCAL static QoreClass* parseFindScopedClassWithMethod(const QoreProgramLocation* loc, const NamedScope& name,
            bool error) {
        return getRootNS()->rpriv->parseFindScopedClassWithMethodInternError(loc, name, error);
    }

    //! \a all_classes false: only the classes of unqualified class resolution, as for a call deferred in an AOT parse
    DLLLOCAL static QoreClass* parseFindClassWithStaticMethod(const char* cname, const char* mname,
            const qore_class_private* class_ctx, const QoreMethod** method = nullptr, bool all_classes = true) {
        return getRootNS()->rpriv->parseFindClassWithStaticMethodIntern(cname, mname, class_ctx, method,
            all_classes);
    }

    DLLLOCAL static TypedefEntry* parseFindTypedef(const NamedScope& name) {
        return getRootNS()->rpriv->parseFindTypedefIntern(name);
    }

    DLLLOCAL static void parseAddConstant(const QoreProgramLocation* loc, QoreNamespace& ns, const NamedScope& name,
            QoreValue value, bool pub, const QoreTypeInfo* typeInfo = nullptr,
            QoreParseTypeInfo* parseTypeInfo = nullptr) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddConstantIntern(loc, ns, name, value, pub, typeInfo, parseTypeInfo);
    }

    // returns 0 for success, non-zero for error
    DLLLOCAL static int parseAddMethodToClass(const QoreProgramLocation* loc, const NamedScope& name,
            MethodVariantBase* qcmethod, bool static_flag) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->parseAddMethodToClassIntern(loc, name, qcmethod, static_flag);
    }

    DLLLOCAL static void parseAddClass(const QoreProgramLocation* loc, const NamedScope& name, QoreClass* oc) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddClassIntern(loc, name, oc);
    }

    DLLLOCAL static void parseAddHashDecl(const QoreProgramLocation* loc, const NamedScope& name, TypedHashDecl* hd) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddHashDeclIntern(loc, name, hd);
    }

    DLLLOCAL static void parseAddEnum(const QoreProgramLocation* loc, const NamedScope& name, QoreEnumDecl* ed) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddEnumIntern(loc, name, ed);
    }

    DLLLOCAL static void parseAddTypedef(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo* typeInfo, QoreParseTypeInfo* parseTypeInfo, bool pub) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddTypedefIntern(loc, name, typeInfo, parseTypeInfo, pub);
    }

    DLLLOCAL static void parseAddNamespace(QoreNamespace* nns) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        rpriv->parseAddNamespaceIntern(nns);
    }

    DLLLOCAL static const QoreFunction* parseResolveFunction(const NamedScope& nscope) {
        const FunctionEntry* fe = getRootNS()->rpriv->parseResolveFunctionEntryIntern(nscope);
        return fe ? fe->getFunction() : nullptr;
    }

    DLLLOCAL static const FunctionEntry* parseResolveFunctionEntry(const NamedScope& nscope) {
        return getRootNS()->rpriv->parseResolveFunctionEntryIntern(nscope);
    }

    DLLLOCAL const QoreClass* runtimeFindScopedClass(const NamedScope& name) const;

    DLLLOCAL static ResolvedCallReferenceNode* runtimeGetCallReference(RootQoreNamespace& rns, const char* name,
            ExceptionSink* xsink) {
        return rns.rpriv->runtimeGetCallReference(name, xsink);
    }

    DLLLOCAL static Var* parseAddResolvedGlobalVarDef(const QoreProgramLocation* loc, const NamedScope& vname,
            const QoreTypeInfo* typeInfo, qore_var_t type = VT_GLOBAL) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->parseAddResolvedGlobalVarDefIntern(loc, vname, typeInfo, type);
    }

    //! Checks the declaration of a global or thread_local variable in a discarded @debug/@assert statement
    /** Raises the parse errors and warnings of the declaration that parseAddGlobalVarDef() raises, but declares no
        variable, as the statement is discarded (qore#9184)

        @param has_type true if the declaration has a type
        @param pub true if the declaration is public
    */
    DLLLOCAL static void parseCheckDiscardedGlobalVarDef(const QoreProgramLocation* loc, const NamedScope& vname,
            bool has_type, qore_var_t type, bool pub) {
        getRootNS()->rpriv->parseCheckDiscardedGlobalVarDefIntern(loc, vname, has_type, type, pub);
    }

    //! Checks that the variable of a declaration in a discarded @debug/@assert statement can be made public
    /** Raises the parse errors that making the variable public raises (VarRefNode::setPublic()), for an element
        with a scope of its own in a public variable declaration list, whose declaration was checked when it was made
        (qore#9184)
    */
    DLLLOCAL static void parseCheckDiscardedPublicDecl(const QoreProgramLocation* loc, const NamedScope& vname,
            qore_var_t type) {
        getRootNS()->rpriv->parseCheckDiscardedGlobalVarDefIntern(loc, vname, false, type, true, false);
    }

    DLLLOCAL static Var* parseAddGlobalVarDef(const QoreProgramLocation* loc, const NamedScope& vname,
            QoreParseTypeInfo* typeInfo, qore_var_t type = VT_GLOBAL) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->parseAddGlobalVarDefIntern(loc, vname, typeInfo, type);
    }

    DLLLOCAL static Var* parseCheckImplicitGlobalVar(const QoreProgramLocation* loc, const NamedScope& name,
            const QoreTypeInfo* typeInfo) {
        qore_root_ns_private* rpriv = getRootNS()->rpriv;
        RuntimeNamespaceWriteGuard wg(*rpriv);
        return rpriv->parseCheckImplicitGlobalVarIntern(loc, name, typeInfo);
    }

    DLLLOCAL static Var* parseFindGlobalVar(const char* vname) {
        return getRootNS()->rpriv->parseFindGlobalVarIntern(vname);
    }

    DLLLOCAL static Var* parseFindGlobalVar(const NamedScope& nscope) {
        return getRootNS()->rpriv->parseFindGlobalVarIntern(nscope);
    }

    // the following helpers add near-match candidate names to a suggestion list from the
    // root-level name maps; used to enrich identifier-resolution parse errors ("did you mean ...?")
    DLLLOCAL static void addClassSuggestions(QoreSuggestionList& sl) {
        for (auto& i : getRootNS()->rpriv->clmap) {
            sl.add(i.first.c_str());
        }
    }

    DLLLOCAL static void addHashDeclSuggestions(QoreSuggestionList& sl) {
        for (auto& i : getRootNS()->rpriv->thdmap) {
            sl.add(i.first.c_str());
        }
    }

    DLLLOCAL static void addFunctionSuggestions(QoreSuggestionList& sl) {
        for (auto& i : getRootNS()->rpriv->fmap) {
            sl.add(i.first);
        }
        for (auto& i : getRootNS()->rpriv->pend_fmap) {
            sl.add(i.first);
        }
    }

    DLLLOCAL static void addConstantSuggestions(QoreSuggestionList& sl) {
        for (auto& i : getRootNS()->rpriv->cnmap) {
            sl.add(i.first.c_str());
        }
    }

    DLLLOCAL static void scanMergeCommittedNamespace(const RootQoreNamespace& ns, const RootQoreNamespace& mns,
            QoreModuleContext& qmc) {
        // every module merge (source, AOT, and runtime) scans the module first, so this check covers each of them;
        // all the variables are named in one error
        std::string public_thread_locals;
        qore_ns_private::scanExportedThreadLocals(*(mns.priv), std::string(), public_thread_locals);
        if (!public_thread_locals.empty()) {
            qmc.error("the module was compiled by an earlier version of qcc and exports public thread_local " \
                "variable(s) %s; it must be changed and recompiled: " QORE_MODULE_PUBLIC_THREAD_LOCAL_HELP,
                public_thread_locals.c_str());
        }
        ns.priv->scanMergeCommittedNamespace(*(mns.priv), qmc);
    }

    //! Merges the exported declarations of a module's root namespace into the root namespace of an importing Program
    DLLLOCAL static void copyMergeCommittedNamespace(RootQoreNamespace& ns, const RootQoreNamespace& mns) {
        ns.rpriv->copyMergeCommittedModuleNamespace(*mns.rpriv);
    }

#ifdef DEBUG
    //! Adds the declarations of the namespaces, with their reference counts, and the entries of the indexes to
    //! \a state, one string for each (qore#9292); see dbg_namespace_merge_fault()
    DLLLOCAL void debugGetState(std::set<std::string>& state);

    //! Returns the differences between the indexes and the namespaces (qore#9292)
    DLLLOCAL std::vector<std::string> debugCheckIndexes();
#endif

    //! Merges a module's root namespace into this root namespace; see copyMergeCommittedNamespace()
    DLLLOCAL void copyMergeCommittedModuleNamespace(const qore_root_ns_private& mns);

    DLLLOCAL static Var* runtimeFindGlobalVar(const RootQoreNamespace& rns, const char* vname, const qore_ns_private*& vns) {
        return rns.rpriv->runtimeFindGlobalVar(vname, vns);
    }

    DLLLOCAL static Var* runtimeFindGlobalVar(const RootQoreNamespace& rns, const char* vname, const qore_ns_private*& vns,
            LexicalSemanticPolicy policy) {
        return rns.rpriv->runtimeFindGlobalVar(vname, vns, policy);
    }

    DLLLOCAL static Var* runtimeCreateVar(RootQoreNamespace& rns, QoreNamespace& vns, const char* vname, const QoreTypeInfo* typeInfo, bool builtin = false) {
        return rns.rpriv->runtimeCreateVar(*vns.priv, vname, typeInfo, builtin);
    }

    DLLLOCAL static Var* runtimeCreateOwnVar(RootQoreNamespace& rns, QoreNamespace& vns, const char* vname,
            const QoreTypeInfo* typeInfo, bool builtin, Var*& replaced) {
        return rns.rpriv->runtimeCreateOwnVar(*vns.priv, vname, typeInfo, builtin, replaced);
    }

    /*
    DLLLOCAL static void runtimeModuleRebuildIndexes(RootQoreNamespace& rns) {
        // rebuild root indexes
        QorePrivateNamespaceIterator qpni(rns.priv, true);
        while (qpni.next())
            rns.rpriv->rebuildIndexes(qpni.get());
    }
    */

    // Lookups by the path that compiled code has of a declaration.  The compiler writes all namespaces of the path: a
    // declaration of the root namespace has only its name, and a builtin one has the "Qore" namespace in it.  The
    // declaration at exactly that path is therefore taken first; the lookups above, which find a builtin declaration
    // before one of the root namespace with the same name, and a path without all of its namespaces, only if there is
    // none (qore#10145)

    //! Finds a global or thread-local variable by the path that compiled code has of it
    DLLLOCAL static Var* runtimeFindGlobalVarByPath(RootQoreNamespace& rns, const char* path,
            const qore_ns_private*& ns);

    //! Finds the variable or the namespace constant that a scoped name names whose kind was not known to the compiler
    /** The order is: the variable at exactly the path, the constant at exactly the path, and then a variable that is
        found as in runtimeFindGlobalVar()

        @param rns the root namespace
        @param path the path
        @param ce set to the constant if it is found, otherwise to nullptr

        @return the variable, or nullptr if a constant was found or if there is no variable
    */
    DLLLOCAL static Var* runtimeFindGlobalVarOrConstant(RootQoreNamespace& rns, const char* path,
            const ConstantEntry*& ce);

    //! Finds a class by the path that compiled code has of it
    DLLLOCAL static const QoreClass* runtimeFindClassByPath(RootQoreNamespace& rns, const char* path,
            const qore_ns_private*& ns);

    //! Finds a hashdecl by the path that compiled code has of it
    DLLLOCAL static const TypedHashDecl* runtimeFindHashDeclByPath(RootQoreNamespace& rns, const char* path,
            const qore_ns_private*& ns);

    //! Finds an enum by the path that compiled code has of it
    DLLLOCAL static const QoreEnumDecl* runtimeFindEnumByPath(RootQoreNamespace& rns, const char* path,
            const qore_ns_private*& ns);

    DLLLOCAL static const QoreClass* runtimeFindClass(RootQoreNamespace& rns, const char* name) {
        return rns.rpriv->runtimeFindClass(name);
    }

    DLLLOCAL static const QoreClass* runtimeFindClass(RootQoreNamespace& rns, const char* name,
            LexicalSemanticPolicy policy) {
        return rns.rpriv->runtimeFindClass(name, policy);
    }

    DLLLOCAL static const ConstantEntry* runtimeFindNamespaceConstant(const RootQoreNamespace& rns, const char* cname, const qore_ns_private*& cns) {
        return rns.rpriv->runtimeFindNamespaceConstant(cname, cns);
    }

    DLLLOCAL static const ConstantEntry* runtimeFindNamespaceConstant(const RootQoreNamespace& rns, const char* cname, const qore_ns_private*& cns,
            LexicalSemanticPolicy policy) {
        return rns.rpriv->runtimeFindNamespaceConstant(cname, cns, policy);
    }

private:
    DLLLOCAL bool useBrokenNamespaceResolutionParse() const {
        return static_cast<bool>(parse_get_parse_options() & PO_BROKEN_NAMESPACE_RESOLUTION);
    }

    DLLLOCAL bool useBrokenNamespaceResolutionRuntime() const {
        return qore_get_native_semantic_policy().brokenNamespace();
    }

    DLLLOCAL bool isUnderQoreNamespace(const qore_ns_private* ns, const qore_ns_private* qore_ns) const {
        if (!ns || !qore_ns) {
            return false;
        }
        for (const qore_ns_private* cur = ns; cur; cur = cur->parent) {
            if (cur == qore_ns) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL FunctionEntry* parseFindQoreFunctionEntryIntern(const char* name) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        FunctionEntry* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* ns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*ns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            FunctionEntry* fe = ns_priv->func_list.findNode(name);
            if (!fe) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = fe;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL ConstantEntry* parseFindQoreConstantEntryIntern(const char* cname, qore_ns_private*& ns) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        ConstantEntry* best = nullptr;
        qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const ConstantEntry* ce = ns_priv->constant.findEntry(cname);
            if (!ce) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = const_cast<ConstantEntry*>(ce);
                best_ns = const_cast<qore_ns_private*>(ns_priv);
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            ns = best_ns;
        }
        return best;
    }

    DLLLOCAL TypedHashDecl* parseFindQoreHashDeclIntern(const char* hdname) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        TypedHashDecl* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            TypedHashDecl* hd = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalHashDecl(hdname);
            if (!hd) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = hd;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL const QoreEnumDecl* parseFindQoreEnumIntern(const char* ename) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const QoreEnumDecl* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const QoreEnumDecl* ed = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalEnum(ename);
            if (!ed) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = ed;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL TypedefEntry* parseFindQoreTypedefIntern(const char* tdname,
            const qore_ns_private** found_ns = nullptr) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        TypedefEntry* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const TypedefEntry* td = ns_priv->findLocalTypedef(tdname);
            if (!td) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = const_cast<TypedefEntry*>(td);
                best_depth = ns_priv->depth;
                if (found_ns) {
                    *found_ns = ns_priv;
                }
            }
        }
        return best;
    }

    DLLLOCAL QoreClass* parseFindQoreClassIntern(const char* cname) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        QoreClass* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            QoreClass* qc = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalClass(cname);
            if (!qc) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = qc;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL Var* parseFindQoreGlobalVarIntern(const char* vname) {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        Var* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            Var* v = const_cast<qore_ns_private*>(ns_priv)->var_list.parseFindVar(vname);
            if (!v) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = v;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL const FunctionEntry* runtimeFindQoreFunctionEntryIntern(const char* name) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const FunctionEntry* best = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* ns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*ns);
            // Skip empty function tables before entering the hash lookup. Keeping this guard at the scan
            // avoids hashing the same name for every empty namespace when findNode() is inlined.
            if (!isUnderQoreNamespace(ns_priv, qore_ns) || ns_priv->func_list.empty()) {
                continue;
            }
            const FunctionEntry* fe = ns_priv->func_list.findNode(name);
            if (!fe) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = fe;
                best_depth = ns_priv->depth;
            }
        }
        return best;
    }

    DLLLOCAL Var* runtimeFindQoreGlobalVarIntern(const char* vname, const qore_ns_private*& vns) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        Var* best = nullptr;
        const qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            Var* v = ns_priv->var_list.runtimeFindVar(vname);
            if (!v) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = v;
                best_ns = ns_priv;
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            vns = best_ns;
        }
        return best;
    }

    DLLLOCAL const ConstantEntry* runtimeFindQoreConstantEntryIntern(const char* cname, const qore_ns_private*& cns) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const ConstantEntry* best = nullptr;
        const qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const ConstantEntry* ce = ns_priv->constant.findEntry(cname);
            if (!ce) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = ce;
                best_ns = ns_priv;
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            cns = best_ns;
        }
        return best;
    }

    DLLLOCAL const QoreClass* runtimeFindQoreClassIntern(const char* name, const qore_ns_private*& ns) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const QoreClass* best = nullptr;
        const qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const QoreClass* qc = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalClass(name);
            if (!qc) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = qc;
                best_ns = ns_priv;
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            ns = best_ns;
        }
        return best;
    }

    DLLLOCAL const QoreClass* runtimeFindQoreClassIntern(const char* name) const {
        const qore_ns_private* ns = nullptr;
        return runtimeFindQoreClassIntern(name, ns);
    }

    DLLLOCAL const TypedHashDecl* runtimeFindQoreHashDeclIntern(const char* name, const qore_ns_private*& ns) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const TypedHashDecl* best = nullptr;
        const qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const TypedHashDecl* hd = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalHashDecl(name);
            if (!hd) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = hd;
                best_ns = ns_priv;
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            ns = best_ns;
        }
        return best;
    }

    DLLLOCAL const QoreEnumDecl* runtimeFindQoreEnumIntern(const char* name, const qore_ns_private*& ns) const {
        const qore_ns_private* qore_ns = getQore();
        if (!qore_ns) {
            return nullptr;
        }

        const QoreEnumDecl* best = nullptr;
        const qore_ns_private* best_ns = nullptr;
        unsigned best_depth = 0;
        ConstAllNamespacesIterator nsi(nsmap);
        while (nsi.next()) {
            const QoreNamespace* qns = nsi.get();
            const qore_ns_private* ns_priv = qore_ns_private::get(*qns);
            if (!isUnderQoreNamespace(ns_priv, qore_ns)) {
                continue;
            }
            const QoreEnumDecl* ed = const_cast<qore_ns_private*>(ns_priv)->parseFindLocalEnum(name);
            if (!ed) {
                continue;
            }
            if (!best || ns_priv->depth < best_depth) {
                best = ed;
                best_ns = ns_priv;
                best_depth = ns_priv->depth;
            }
        }
        if (best) {
            ns = best_ns;
        }
        return best;
    }

public:
    DLLLOCAL static QoreNamespace* runtimeFindNamespaceForAddFunction(RootQoreNamespace& rns, const NamedScope& name, ExceptionSink* xsink) {
        return rns.rpriv->runtimeFindNamespaceForAddFunction(name, xsink);
    }

    DLLLOCAL static QoreNamespace* runtimeFindNamespaceForAddClass(RootQoreNamespace& rns, const NamedScope& name, ExceptionSink* xsink) {
        return rns.rpriv->runtimeFindNamespaceForAddClass(name, xsink);
    }

    DLLLOCAL static qore_root_ns_private* get(RootQoreNamespace& rns) {
        return rns.rpriv;
    }

    DLLLOCAL static const qore_root_ns_private* get(const RootQoreNamespace& rns) {
        return rns.rpriv;
    }

    //! Acquires the namespace write lock for an atomic runtime parse/module mutation
    DLLLOCAL static void runtimeNamespaceWriteLock(RootQoreNamespace& rns) {
        rns.rpriv->runtimeNamespaceWriteLock();
    }

#ifdef DEBUG
    //! Returns true if a thread holds the read or write lock of the runtime namespace of \a rns; tests only
    //! (qore#8591)
    /** The write lock is tried without waiting and released at once if it was free
    */
    DLLLOCAL static bool dbgRuntimeNamespaceLockHeld(const RootQoreNamespace& rns) {
        QoreRWLock& rwl = rns.rpriv->runtime_ns_lock->rwl;
        if (rwl.trywrlock()) {
            return true;
        }
        [[maybe_unused]] int rc = rwl.unlock();
        assert(!rc);
        return false;
    }
#endif

    //! Releases the namespace write lock after a runtime parse/module mutation
    DLLLOCAL static void runtimeNamespaceWriteUnlock(RootQoreNamespace& rns) {
        rns.rpriv->runtimeNamespaceWriteUnlock();
    }

    //! Acquires the namespace read lock unless the current thread owns the write lock
    /** @return true if the lock was acquired and must be released with runtimeNamespaceReadUnlock()
    */
    DLLLOCAL static bool runtimeNamespaceReadLock(const RootQoreNamespace& rns) {
        return rns.rpriv->runtimeNamespaceReadLock();
    }

    //! Releases a read lock acquired with runtimeNamespaceReadLock()
    DLLLOCAL static void runtimeNamespaceReadUnlock(const RootQoreNamespace& rns, bool locked) {
        rns.rpriv->runtimeNamespaceReadUnlock(locked);
    }

    DLLLOCAL static qore_ns_private* getQore(RootQoreNamespace& rns) {
        return rns.rpriv->qoreNS->priv;
    }

    DLLLOCAL static const qore_ns_private* getQore(const RootQoreNamespace& rns) {
        return rns.rpriv->qoreNS->priv;
    }

    DLLLOCAL static void clearConstants(RootQoreNamespace& ns, ConstantReleaseList& l) {
        ns.priv->clearConstants(l);
        ns.rpriv->cnmap.clear();
    }

    //! Releases the constants of the namespace tree at once, without allocating; see qore_ns_private::releaseConstants()
    DLLLOCAL static void releaseConstants(RootQoreNamespace& ns, ExceptionSink* xsink) {
        ns.priv->releaseConstants(xsink);
        ns.rpriv->cnmap.clear();
    }

    //! Appends references to the values of all constants of the namespace tree to \a l, leaving them (qore#8590)
    DLLLOCAL static void collectConstantValues(const RootQoreNamespace& ns, std::vector<QoreValue>& l) {
        // the references of all class lists are counted before the values of any are read
        class_const_holds_t holds;
        ns.priv->countClassConstantHolds(holds);
        std::vector<const qore_class_private*> held = holds.addParents();
        ns.priv->collectConstantValues(l, holds);
        // the parent classes that only other classes hold for the Program
        for (const qore_class_private* qc : held) {
            qc->collectConstantValues(l, holds);
        }
    }

    DLLLOCAL static void clearData(RootQoreNamespace& ns, ExceptionSink* xsink) {
        // no Program created while the values are released shares them; see qore_class_private::var_refs
        ns.priv->setVarsReleased();
        ns.priv->clearData(xsink);
    }
};

//! Excludes runtime namespace readers while the current thread writes a committed namespace
/** Every runtime write to a Program's committed namespace holds this lock, so that a reader - a
    runtime lookup in the same Program, or a thread copying from it into another Program under
    RuntimeNamespaceMergeLocker - never sees a container that is being modified.  Parse ownership,
    which writers also hold, excludes other writers but not readers.

    Scope it to the write alone.  Holding it across code that waits for another thread that must
    resolve a name in the same Program deadlocks the two threads.
*/
class RuntimeNamespaceWriteLocker {
public:
    DLLLOCAL RuntimeNamespaceWriteLocker(RootQoreNamespace& rns) : rns(rns) {
        qore_root_ns_private::runtimeNamespaceWriteLock(rns);
    }

    DLLLOCAL ~RuntimeNamespaceWriteLocker() {
        qore_root_ns_private::runtimeNamespaceWriteUnlock(rns);
    }

private:
    RootQoreNamespace& rns;

    RuntimeNamespaceWriteLocker(const RuntimeNamespaceWriteLocker&) = delete;
    RuntimeNamespaceWriteLocker& operator=(const RuntimeNamespaceWriteLocker&) = delete;
};

//! Fences both namespaces of a committed-namespace merge: the target against readers, the source against writers
/** Concurrent writers to the \a target are already excluded by the target Program's parse lock,
    which every merge runs under; the write lock taken here adds the only thing the parse lock does
    not provide, which is exclusion against runtime readers in other threads, so that no thread can
    resolve a name against a half-merged namespace.

    The \a source needs the opposite fence.  A merge - a module import, or an import of the system
    API - reads the source's namespace containers directly, and a module's shared Program is itself
    the target of runtime merges: code in an AOT
    module runs in the module's Program, so a \c load_module() call there merges another module
    into the very namespace that every import of the module copies from.  Nothing held by the
    importing thread excludes that writer -- its parse lock is the importing Program's, not the
    module's -- and a merge that iterated a constant list while the writer appended to it read a
    reallocated vector and crashed in ConstantList::mergeUserPublic().  The read lock on the source
    root excludes the writer for the length of the merge; a thread that already owns the source's
    write lock does not take it again.

    The two locks are taken in address order, so two merges running in opposite directions between
    the same two roots cannot each hold one lock while waiting for the other.

    Scope it to the merge transaction alone - scan, copy and index rebuild - and never hold it
    across the deferred AOT initialization that follows.  That initialization waits for the
    per-module shadow builder, whose owner resolves class references against this same namespace
    and would therefore need a read lock: holding the write lock while waiting for the shadow
    builder deadlocks the two threads against each other.  Reader preference does not help there,
    because the writer is active rather than merely queued.
*/
class RuntimeNamespaceMergeLocker {
public:
    DLLLOCAL RuntimeNamespaceMergeLocker(RootQoreNamespace& target, const RootQoreNamespace& source)
            : target(target), source(source) {
        assert(qore_root_ns_private::get(target) != qore_root_ns_private::get(source));
        if (std::less<const qore_root_ns_private*>()(qore_root_ns_private::get(source),
                qore_root_ns_private::get(target))) {
            source_locked = qore_root_ns_private::runtimeNamespaceReadLock(source);
            qore_root_ns_private::runtimeNamespaceWriteLock(target);
        } else {
            qore_root_ns_private::runtimeNamespaceWriteLock(target);
            source_locked = qore_root_ns_private::runtimeNamespaceReadLock(source);
        }
    }

    DLLLOCAL ~RuntimeNamespaceMergeLocker() {
        qore_root_ns_private::runtimeNamespaceReadUnlock(source, source_locked);
        qore_root_ns_private::runtimeNamespaceWriteUnlock(target);
    }

private:
    RootQoreNamespace& target;
    const RootQoreNamespace& source;
    bool source_locked = false;

    RuntimeNamespaceMergeLocker(const RuntimeNamespaceMergeLocker&) = delete;
    RuntimeNamespaceMergeLocker& operator=(const RuntimeNamespaceMergeLocker&) = delete;
};

//! Keeps the namespace of a class from being destroyed while it is used (qore_class_private::enterNamespace(),
//! qore#8155)
/** Holds the read lock of the runtime namespace of the namespace's root namespace, as RuntimeNamespaceReadLocker does;
    when the namespace is read by a thread outside the Program that owns it, also a reference to that lock
    (QoreRuntimeNamespaceLock), taken under the lock of the class before the read lock, so that the lock outlives the
    root namespace for it (the root namespace waits for its read lock before it is destroyed).  An unused entry costs
    one pointer test in its destructor.
*/
class QoreNamespaceEntry {
public:
    DLLLOCAL QoreNamespaceEntry() = default;

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreNamespaceEntry() {
        if (state) {
            release();
        }
    }

    QoreNamespaceEntry(const QoreNamespaceEntry&) = delete;
    QoreNamespaceEntry& operator=(const QoreNamespaceEntry&) = delete;

    //! Takes the read lock of the runtime namespace of the root namespace of \a n, unless the entry has it already
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void lockRootOf(const qore_ns_private* n) {
        if (!state && n) {
            const qore_root_ns_private* r = n->getRoot();
            if (r && r->runtimeNamespaceReadLock()) {
                // the read lock alone, without the bits: the common case, released with one test
                state = reinterpret_cast<uintptr_t>(r->runtime_ns_lock);
            }
        }
    }

    //! Returns the namespace \a decl_ns of a hashdecl or an enum, written under \a m, which the caller can dereference
    //! while the entry is in scope, or nullptr if there is none or if the Program that owns it has been deleted
    //! (qore#8591)
    /** As qore_class_private::enterNamespace() for a class: nothing is taken if no Program owns the namespace (the
        static system namespace, a namespace that is not attached to a root namespace) or if it is the current Program
        of the thread, which does not destroy its namespaces while the thread is in it; otherwise the runtime namespace
        lock of the root namespace is referenced under \a m, which the root namespace takes to clear the namespace
        before it is destroyed (qore_root_ns_private::clearClassNamespaces()), and its read lock is taken then.  A
        thread unknown to Qore gets nullptr for a namespace that a Program owns: it can neither take the read lock nor
        keep the Program from being deleted; it can read the ID of the Program that owns the namespace under \a m
        instead (typed_hash_decl_private::getNamespaceProgramId(), qore#8866).

        @param m the lock of the declaration's namespace, which namespaceDeleted() takes
        @param decl_ns the namespace of the declaration
    */
    DLLLOCAL qore_ns_private* enterDeclNamespace(std::mutex& m, const std::atomic<qore_ns_private*>& decl_ns,
            const char* name);

private:
    //! the runtime namespace lock that the entry holds, in one word, so that an unused entry costs one store and one
    //! test; 0 for nothing: without REFERENCED, the entry holds its read lock (a reader in the Program); with
    //! REFERENCED, it holds a reference to it, and its read lock if LOCKED is set (a reader outside the Program)
    uintptr_t state = 0;

    enum : uintptr_t {
        REFERENCED = 1,
        LOCKED = 2,
    };

    //! the lock that the entry holds (QoreRuntimeNamespaceLock is aligned to 64 bytes, so the low bits are free)
    DLLLOCAL QoreRuntimeNamespaceLock* lock() const {
        return reinterpret_cast<QoreRuntimeNamespaceLock*>(state & ~static_cast<uintptr_t>(REFERENCED | LOCKED));
    }

    //! releases what the entry holds: the read lock, then the reference, the last access to the lock
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void release() {
        if (!(state & REFERENCED)) {
            qore_root_ns_private::runtimeNamespaceReadUnlock(reinterpret_cast<QoreRuntimeNamespaceLock*>(state));
        } else {
            releaseReferenced();
        }
        state = 0;
    }

    //! releases the read lock, if LOCKED, and the reference of a reader outside the Program
    DLLLOCAL void releaseReferenced() {
        QoreRuntimeNamespaceLock* l = lock();
        if (state & LOCKED) {
            qore_root_ns_private::runtimeNamespaceReadUnlock(l);
        }
        l->deref();
    }

    friend class qore_class_private;
};

#endif
