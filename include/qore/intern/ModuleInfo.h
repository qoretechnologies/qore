/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ModuleInfo.h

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

#ifndef _QORE_MODULEINFO_H

#define _QORE_MODULEINFO_H

#ifdef _QORE_LIB_INTERN
#include "qore/intern/config.h"
#endif

#ifdef NEED_DLFCN_WRAPPER
extern "C" {
#endif
#include <dlfcn.h>
#ifdef NEED_DLFCN_WRAPPER
}
#endif

#include "qore/intern/QoreModuleIsolation.h"

#include <cstdio>
#include <exception>
#include <atomic>
#include <string>
#include <map>
#include <set>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "qore/intern/SyncParseOptions.h"
#include "qore/intern/QoreDiagnosticOutput.h"

// parse options set while parsing the module's header (init & del)
#define MOD_HEADER_PO (PO_LOCKDOWN & ~(PO_NO_MODULES | PO_NO_REFLECTION))

// initial user module parse options
#define USER_MOD_PO (PO_NO_TOP_LEVEL_STATEMENTS | PO_REQUIRE_PROTOTYPES | PO_REQUIRE_OUR | PO_IN_MODULE)

//! A user module's parse option mask: restrictions stripped from and added to those it inherits
/** A user module (source or AOT) inherits the restrictions of the Program that loads it (see
    QoreModuleManager::loadSeparatedModule()).  A mask strips restrictions from what the module inherits, so that a
    trusted module may use functionality that its loader may not (for example a module that uses threads loaded by
    code with PO_NO_THREAD_CONTROL), and adds restrictions to it.  Only restricting options can be
    masked (see check()); an option that is both stripped and added is added.  See design/module-parse-option-masks.md.
*/
struct QoreModuleParseOptionMask {
    //! the restrictions the module does not inherit
    QoreParseOptions strip;
    //! the restrictions added to the module's parse options
    QoreParseOptions add;

    //! the options that a mask may contain: restrictions only, not explicitly-allowed (positive), language
    //! (free) or style options, nor the options that every user module has
    DLLLOCAL static QoreParseOptions maskable();

    //! Raises an exception and returns -1 if a mask contains an option that cannot be masked, or an option both
    //! to strip and to add
    DLLLOCAL static int check(const QoreParseOptions& strip, const QoreParseOptions& add, ExceptionSink* xsink);

    //! returns true if the mask is empty
    DLLLOCAL bool empty() const {
        return !strip && !add;
    }

    //! returns the given inherited options with the mask applied: stripped restrictions removed, added ones added
    DLLLOCAL QoreParseOptions apply(const QoreParseOptions& inherited) const {
        return (inherited & ~strip) | add;
    }

    //! adds another mask to this one; an option added by either is not stripped
    DLLLOCAL QoreModuleParseOptionMask& operator|=(const QoreModuleParseOptionMask& other) {
        strip |= other.strip;
        add |= other.add;
        strip &= ~add;
        return *this;
    }
};

// module load options
#define QMLO_NONE            0
#define QMLO_INJECT          (1 << 0)
#define QMLO_REINJECT        (1 << 1)
#define QMLO_PRIVATE         (1 << 2)
#define QMLO_RELOAD          (1 << 3)
#define QMLO_FROM_PARSE      (1 << 4)

//! list of version numbers in order of importance (i.e. 1.2.3 = 1, 2, 3)
struct version_list_t : public std::vector<int> {
protected:
    QoreString ver;

public:
    DLLLOCAL version_list_t() {
    }

    DLLLOCAL version_list_t(const char* v) {
        set(v);
    }

    DLLLOCAL char set(const char* v);

    DLLLOCAL version_list_t& operator=(const char* v) {
        set(v);
        return *this;
    }

    DLLLOCAL const char* operator*() const {
        return ver.c_str();
    }
};

//! attach status of a child module declared with the %try-child-module parse directive
/** @see design/qore-module-structure.md "Child Modules"
*/
enum ChildModuleStatus : unsigned char {
    CMS_PENDING = 0,    //!< the attach has not been attempted yet
    CMS_ATTACHED,       //!< the child was loaded, or its load was already in progress in this thread
    CMS_ABSENT,         //!< no module with this name could be found in the module path
    CMS_SKIPPED,        //!< not attempted; the child is blacklisted, or module loading is not allowed in the parent
                        //!< module's Program
    CMS_FAILED,         //!< the child is present but could not be loaded; the parent is loaded without it
};

//! a child module declared with the %try-child-module parse directive
struct ChildModuleInfo {
    //! the declaration as given; a feature name with an optional version constraint
    std::string spec;
    //! the child's feature name
    std::string name;
    //! the current attach status
    ChildModuleStatus status = CMS_PENDING;
    //! the error code of the child's own load exception; set only with CMS_FAILED
    /** the failure is reported when it happens and is not raised to the parent's caller, so this and \a desc
        are how a broken child is diagnosed afterwards through the module hash
    */
    std::string err;
    //! the description of the child's own load exception with CMS_FAILED, the reason with CMS_SKIPPED
    std::string desc;
    //! true if \a desc can be given to code restricted from external information (qore#7507)
    /** The description of a failure is that of the child's load exception, built for the code that requested the load
        (see QoreRestrictedMessageScopeHelper): it names files of the host unless that code was restricted from external
        information, and it is then not given to code with this restriction, which reads the module hash later
    */
    bool desc_restricted_safe = true;

    DLLLOCAL ChildModuleInfo(const char* spec, const char* name) : spec(spec), name(name) {
    }
};

typedef std::vector<ChildModuleInfo> child_mod_vec_t;

//! returns the string corresponding to the given child module status
DLLLOCAL const char* qore_child_module_status_string(ChildModuleStatus status);

//! records a child module declaration made with the %try-child-module parse directive
/** called from the scanner; raises a parse exception if the directive is used outside a user module, if the
    module declares itself as a child, or if the same child is declared twice

    @param loc the location of the directive
    @param spec the module specification; a feature name with an optional version constraint
*/
DLLLOCAL void qore_declare_child_module(const QoreProgramLocation* loc, const char* spec);

//! Check a versioned AOT requirement against an already loaded provider without importing it.
DLLLOCAL void qore_check_aot_module_version(const char* spec, ExceptionSink& xsink);

//! returns the feature name in the given module specification (i.e. without any version constraint)
DLLLOCAL void qore_get_module_spec_name(const char* spec, QoreString& name);

//! the kinds of module loads that QoreModuleManager::checkShadowingLoad() checks
enum qore_shadow_load_e {
    //! a load from a file
    QSL_LOAD,
    //! a load into a Program container of the caller's that is not private
    QSL_CONTAINER,
    //! a load into a private Program container of the caller's
    QSL_PRIVATE_CONTAINER,
};

class QoreAbstractModule {
    friend class QoreModuleManager;
    friend class ChildAttachHelper;

public:
    version_list_t version_list;
    // list of dependent modules to reexport
    name_vec_t rmod;
    //! the modules that the module's own directives required directly, in the order of the directives
    /** \c %%requires, \c %%requires(reexport) and successful \c %%try-module requests of a user module, the
        dependencies that a binary module declares; reported as \c required-modules by get_module_hash() (#7796)
    */
    name_vec_t reqmod;

    //! the modules that the module cannot be loaded without: those of \c %%requires directives, not of \c %%try-module
    /** For a user module that is loaded from its source, the modules of its directives; for one that is compiled, those
        of its main file that are not reexported, as its image does not record how the others were requested; for a
        binary module, the dependencies that it declares.  See QoreAOT::compile()
    */
    std::set<std::string> mandatory_reqmod;

    // for binary modules
    DLLLOCAL QoreAbstractModule(const char* cwd, const char* fn, const char* n, const char* d,
            const char* v, const char* a, const char* u, const QoreString& l, unsigned load_opt) :
            filename(fn), name(n), desc(d), author(a), url(u), license(l), path(fn) ,
            priv(load_opt & QMLO_PRIVATE), injected(load_opt & QMLO_INJECT), reinjected(load_opt & QMLO_REINJECT),
            init_failed(false), version_list(v) {
        q_normalize_path(filename, cwd);
    }

    // for user modules
    DLLLOCAL QoreAbstractModule(const char* cwd, const char* fn, const char* n, unsigned load_opt,
            const char* path = nullptr) :
            filename(fn), name(n), path(path ? path : fn), priv(load_opt & QMLO_PRIVATE),
            injected(load_opt & QMLO_INJECT),
            reinjected(load_opt & QMLO_REINJECT), init_failed(false) {
        q_normalize_path(filename, cwd);
    }

    DLLLOCAL virtual ~QoreAbstractModule();

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL const char* getFileName() const {
        return filename.c_str();
    }

    DLLLOCAL const QoreString& getFileNameStr() const {
        return filename;
    }

    //! Returns the requests of the failed %try-module directives that an AOT module (qmod) was compiled with, those
    //! of the modules it requires included (QoreAOTModuleFileInfo); empty for a module loaded from its source
    /** The module of a qmod that requires the module is compiled with them too (qore#6157)
    */
    DLLLOCAL const std::vector<std::string>& getUnavailableOptionalModules() const {
        return unavailable_optional_modules;
    }

    //! Sets the requests of the failed %try-module directives that an AOT module was compiled with (qore#6157)
    DLLLOCAL void setUnavailableOptionalModules(const std::vector<std::string>& specs) {
        unavailable_optional_modules = specs;
    }

    DLLLOCAL const char* getDesc() const {
        return desc.c_str();
    }

    DLLLOCAL const char* getVersion() const {
        return* version_list;
    }

    DLLLOCAL const char* getURL() const {
        return url.c_str();
    }

    DLLLOCAL const char* getOrigName() const {
        return orig_name.empty() ? nullptr : orig_name.c_str();
    }

    DLLLOCAL void resetName() {
        assert(!orig_name.empty());
        name = orig_name;
        orig_name.clear();
    }

    DLLLOCAL bool isInjected() const {
        return injected;
    }

    DLLLOCAL bool isReInjected() const {
        return reinjected;
    }

    DLLLOCAL bool isInitFailed() const {
        return init_failed;
    }

    DLLLOCAL void setInitFailed(ExceptionSink& xsink);

    //! returns true if restrictions can be the reason for the module's failed initialization
    /** Such a failure says nothing about the module as other code would get it: no variant of another module is loaded
        because of it.  True if the initialization ran with restrictions, or if code that is not trusted chose the
        module (see isTenantChosen()): the initialization then ran in the sandbox of that code, if any, whose limits
        can have ended it, also if the sandbox does not restrict the code otherwise

        Only to be called when isInitFailed() returned true, for a registered module
    */
    DLLLOCAL bool isInitFailureRestricted() const {
        return init_failure_restricted || tenant_chosen;
    }

    DLLLOCAL void reportInitFailure(ExceptionSink& xsink, const char* name) const;

    //! returns true if the module is library code: it was loaded from a directory of library code
    /** decided once, when the module was loaded (see QoreModuleManager::isTrustedModulePath()), and recorded when
        it was registered (see QoreModuleManager::addModule())
    */
    DLLLOCAL bool isTrusted() const {
        return trusted;
    }

    //! returns the sequence number of the module's registration (see QoreModuleManager::getModuleRegistrationSeq())
    DLLLOCAL uint64_t getRegistrationSeq() const {
        return reg_seq;
    }

    //! returns the TID of the thread that registered the module (see QoreModuleManager::addModule())
    DLLLOCAL int getRegistrationTid() const {
        return reg_tid;
    }

    //! returns true if code that is not trusted loaded the module from outside the directories of library code
    /** Such a module is given only to code that is not trusted and has the same sandbox (see tenantOwner()); see
        QoreModuleManager::checkShadowingLoad()
    */
    DLLLOCAL bool isTenantChosen() const {
        return tenant_chosen;
    }

    //! returns the sandbox of the code that loaded a module for which isTenantChosen() is true, if any
    DLLLOCAL const QoreSandboxManager* tenantOwner() const {
        return tenant_owner;
    }

    //! returns the ID of the Program of the code that loaded a module for which isTenantChosen() is true
    /** used when that code has no sandbox; QORE_NO_PROGRAM_ID if it has one or had no Program
    */
    DLLLOCAL qore_program_id_t tenantOwnerProgramId() const {
        return tenant_owner_pgm_id;
    }

    DLLLOCAL void addModuleReExport(const char* m) {
        rmod.push_back(m);
    }

    //! records a module that this module's own directives required directly; a module recorded already is ignored
    /** the module manager mutex must be held when calling this method
    */
    DLLLOCAL void addModuleRequirement(const char* m) {
        for (const std::string& r : reqmod) {
            if (r == m) {
                return;
            }
        }
        reqmod.push_back(m);
    }

    //! sets the child modules declared by this module with the %try-child-module parse directive
    /** @param specs the child module specifications in declaration order

        duplicate declarations are ignored; the module manager mutex must be held when calling this method
    */
    DLLLOCAL void setChildModules(const std::vector<std::string>& specs);

    //! returns true if this module declares child modules with the %try-child-module parse directive
    /** the module manager mutex must be held when calling this method
    */
    DLLLOCAL bool hasChildModules() const {
        return !children.empty();
    }

    DLLLOCAL void reexport(ExceptionSink& xsink, QoreProgram* pgm) const;

    DLLLOCAL void addToProgram(QoreProgram* pgm, ExceptionSink& xsink) const {
        addToProgramImpl(pgm, xsink);
        // the namespace initialization of an AOT user module loads the modules that it reexports itself, before it
        // merges the module's namespace, and only when it gets that far; they are not loaded again here, also not
        // after an initialization that stopped and handled its error itself (#7796)
        if (!xsink && !rmod.empty() && !reexportsInNamespaceInit()) {
            reexport(xsink, pgm);
        }
    }

    //! returns true if the module's namespace initialization loads the modules that it reexports (rmod) itself
    DLLLOCAL virtual bool reexportsInNamespaceInit() const {
        return false;
    }

    DLLLOCAL bool equalTo(const QoreAbstractModule* m) const {
        assert(name == m->name);
        return filename == m->filename;
    }

    DLLLOCAL bool isPath(const char* p) const {
        return filename == p;
    }

    DLLLOCAL void rename(const QoreString& n) {
        assert(orig_name.empty());
        name = n;
    }

    DLLLOCAL void setOrigName(const char* n) {
        assert(orig_name.empty());
        orig_name = n;
    }

    DLLLOCAL bool isPrivate() const {
        return priv;
    }

    DLLLOCAL void setPrivate(bool p = true) {
        assert(priv != p);
        priv = p;
    }

    DLLLOCAL void setLink(QoreAbstractModule* n) {
        //printd(5, "AbstractQoreModule::setLink() n: %p '%s'\n", n, n->getName());
        assert(!next);
        assert(!n->prev);
        next = n;
        n->prev = this;
    }

    DLLLOCAL QoreAbstractModule* getNext() const {
        return next;
    }

    //! Returns the module that replaced this one (when it was reinjected), which deletes it, or nullptr
    DLLLOCAL QoreAbstractModule* getPrev() const {
        return prev;
    }

    DLLLOCAL virtual bool isBuiltin() const = 0;
    DLLLOCAL virtual bool isUser() const = 0;
    //! returns the restriction classes that the module declared that its runtime enforces (qore#7832); 0 for a user
    //! module and for a binary module that declared none
    DLLLOCAL virtual int64 getEnforcedDomains() const {
        return 0;
    }
    DLLLOCAL virtual QoreHashNode* getHash(bool with_filename = true) const = 0;
    DLLLOCAL virtual void issueModuleCmd(const QoreProgramLocation* loc, const QoreString& cmd, ExceptionSink* xsink)
        = 0;

    //! returns the module's parse option mask
    DLLLOCAL QoreModuleParseOptionMask getParseOptionMask() const {
        std::lock_guard<std::mutex> lck(po_mask_lock);
        return po_mask;
    }

    //! adds a mask to the module's parse option mask
    DLLLOCAL void addParseOptionMask(const QoreModuleParseOptionMask& mask) {
        std::lock_guard<std::mutex> lck(po_mask_lock);
        po_mask |= mask;
    }

    //! initializes the lock of the parse option mask again in the child of fork(), where its holder may not exist
    DLLLOCAL void reinitParseOptionMaskLockAfterFork() {
        new (&po_mask_lock) std::mutex();
    }

    //! returns the Program of a user module (source or AOT), or nullptr for a binary module
    DLLLOCAL virtual QoreProgram* getModuleProgram() const {
        return nullptr;
    }

protected:
    //! the requests of the failed %try-module directives that an AOT module was compiled with (qore#6157)
    std::vector<std::string> unavailable_optional_modules;

    QoreString filename,
        name,
        desc,
        author,
        url,
        license,
        path,
        orig_name;

    // link to associated modules (originals with reinjection, etc)
    QoreAbstractModule* prev = nullptr,
        * next = nullptr;

    // child modules declared with %try-child-module in declaration order; all access to this vector and to
    // children_done is serialized by the module manager mutex
    child_mod_vec_t children;

    // true when every child declaration has reached a terminal status (attached, absent, or failed); false
    // while any child is still pending or was skipped, in which case the attach is retried on the next load
    bool children_done = false;

    // true while a thread is attaching this module's children; other threads wait for it to complete so
    // that a module load only returns once its children have been registered
    bool children_attaching = false;
    // the thread attaching this module's children while children_attaching is true, for the wait-for graph
    // (qore#8919)
    int children_attaching_tid = 0;

    // true if the module is library code; see isTrusted()
    bool trusted = false;
    // the sequence number of the module's registration (QoreModuleManager::addModule()): a module registered
    // before the header of a module closed was not loaded by the code after the header (qore#6351)
    uint64_t reg_seq = 0;
    // the TID of the thread that registered the module; see QoreModuleManager::isNameTaken()
    int reg_tid = 0;
    // true once the module's load has been recorded on it (see QoreModuleManager::addModule())
    bool load_recorded = false;
    // true if code that is not trusted chose the module; see isTenantChosen()
    bool tenant_chosen = false;
    // the sandbox of that code, if any (a reference); see tenantOwner()
    QoreSandboxManager* tenant_owner = nullptr;
    // the ID of the Program of that code if it has no sandbox; see tenantOwnerProgramId()
    qore_program_id_t tenant_owner_pgm_id = ~(qore_program_id_t)0;

    bool priv : 1,
        injected : 1,
        reinjected : 1;

    // An AOT module sets this during initialization. Application to a Program checks it without the
    // module manager mutex, as does a compiled module checking a failed dependency (qore#9248).
    std::atomic<bool> init_failed;
    // Published with init_failed and immutable thereafter. Never retain the exception or its Program.
    std::string init_failure_detail;
    bool init_failure_host_origin = false;
    // published with init_failed: the initialization ran with restrictions; see isInitFailureRestricted()
    bool init_failure_restricted = false;

    // guards po_mask, which a privileged Program can change while other threads import the module
    mutable std::mutex po_mask_lock;
    // the module's parse option mask; see QoreModuleParseOptionMask
    QoreModuleParseOptionMask po_mask;

    DLLLOCAL QoreHashNode* getHashIntern(bool with_filename = true) const;

    DLLLOCAL virtual void addToProgramImpl(QoreProgram* tpgm, ExceptionSink& xsink) const = 0;

    DLLLOCAL void set(const char* d, const char* v, const char* a, const char* u, const QoreString& l) {
        desc = d;
        author = a;
        url = u;
        license = l;
        version_list = v;
    }

private:
    // not implemented
    QoreAbstractModule(const QoreAbstractModule&) = delete;
    QoreAbstractModule& operator=(const QoreAbstractModule&) = delete;
};

// list/dequeue of strings
typedef std::deque<std::string> strdeque_t;

//! non-thread-safe unique list of strings of directory names
/** a deque should require fewer memory allocations compared to a linked list.
    the set is used for uniqueness
 */
class UniqueDirectoryList {
protected:
    typedef std::set<std::string> strset_t;

    strdeque_t dlist;
    strset_t dset;

public:
    DLLLOCAL void addDirList(const char* str);

    DLLLOCAL bool push_back(const std::string &str) {
        if (dset.find(str) != dset.end()) {
            return false;
        }
        dlist.push_back(str);
        dset.insert(str);
        return true;
    }

    DLLLOCAL bool empty() const {
        return dlist.empty();
    }

    DLLLOCAL strdeque_t::const_iterator begin() const {
        return dlist.begin();
    }

    DLLLOCAL strdeque_t::const_iterator end() const {
        return dlist.end();
    }

    DLLLOCAL void appendPath(QoreString& str) const {
        if (dlist.empty()) {
            str.concat("<empty>");
            return;
        }
        // each directory is shown valid in the default encoding (qore#9064)
        for (strdeque_t::const_iterator i = dlist.begin(), e = dlist.end(); i != e; ++i) {
            str.concat(qore_msg_text((*i).c_str()).c_str());
            str.concat(':');
        }
        str.terminate(str.size() - 1);
    }
};

class QoreModuleContextHelper : public QoreModuleContext {
public:
    DLLLOCAL QoreModuleContextHelper(const char* name, QoreProgram* pgm, ExceptionSink& xsink);
    DLLLOCAL ~QoreModuleContextHelper();
};

//! Returns true if the innermost module load in progress in this thread is library code (see
//! QoreModuleManager::isTrustedModulePath())
DLLLOCAL bool qore_module_load_is_trusted();

//! returns true if a module that is not library code is being loaded on this thread: one that code which is not
//! trusted chose outside of the module path (its own files are read with the file-system policy of that code)
DLLLOCAL bool qore_module_load_is_untrusted();

//! returns the canonical directory of library code of a library module that is being loaded into a container of
//! code that is not trusted on this thread, or nullptr (qore#7518)
DLLLOCAL const char* qore_module_load_library_root();


class QoreModuleDefContextHelper : public QoreModuleDefContext {
protected:
    QoreModuleDefContext* old;

public:
    DLLLOCAL QoreModuleDefContextHelper() : old(set_module_def_context(this)) {
    }

    DLLLOCAL ~QoreModuleDefContextHelper() {
        set_module_def_context(old);
    }
};

class QoreUserModuleDefContextHelper;
class QoreUserModule;

typedef std::set<std::string> strset_t;
typedef std::map<std::string, strset_t> md_map_t;

//! the dependency registration of a user module name at one point in time
/** A module being loaded under a name that is already registered (reload_module() keeps the previous module
    registered until the new one has loaded) must not drop the registration of the previous module when the load
    fails (#5706)
*/
struct QoreUserModuleRegistration {
    //! the name of the module; held here so that the rollback does not allocate memory for it
    std::string name;
    //! True if the name had registered requirements (rmd_map)
    bool had_deps = false;
    //! the registered requirements
    strset_t deps;
    //! True if the name had registered dependents (md_map)
    bool had_dependents = false;
    //! the binary modules registered as required by the name (binary_user_dep_map)
    strset_t binary_deps;
};

class ModMap {
private:
    DLLLOCAL ModMap(const ModMap &);
    DLLLOCAL ModMap& operator=(const ModMap&);

protected:
    md_map_t map;

public:
    DLLLOCAL ModMap() {
    }

    DLLLOCAL ~ModMap() {
    }

    DLLLOCAL bool addDep(const char* l, const char* r) {
        md_map_t::iterator i = map.lower_bound(l);
        if (i == map.end() || i->first != l) {
            i = map.insert(i, md_map_t::value_type(l, strset_t()));
        } else if (i->second.find(r) != i->second.end()) {
            return true;
        }
        i->second.insert(r);
        return false;
    }

    DLLLOCAL md_map_t::iterator begin() {
        return map.begin();
    }

    DLLLOCAL md_map_t::iterator end() {
        return map.end();
    }

    DLLLOCAL md_map_t::iterator find(const char* n) {
        return map.find(n);
    }

    //! returns true if \a r is a direct dependent of \a l
    DLLLOCAL bool hasDep(const std::string& l, const std::string& r) const {
        md_map_t::const_iterator i = map.find(l);
        return i != map.end() && i->second.find(r) != i->second.end();
    }

    //! removes \a r as a direct dependent of \a l, if it is one, and \a l when it has no dependents left
    DLLLOCAL void removeDep(const std::string& l, const std::string& r) {
        md_map_t::iterator i = map.find(l);
        if (i != map.end() && i->second.erase(r) && i->second.empty()) {
            map.erase(i);
        }
    }

    //! returns the dependents of \a l, or nullptr if there are none
    DLLLOCAL const strset_t* getDeps(const std::string& l) const {
        md_map_t::const_iterator i = map.find(l);
        return i == map.end() ? nullptr : &i->second;
    }

    DLLLOCAL md_map_t::iterator find(const std::string& n) {
        return map.find(n);
    }

    DLLLOCAL void erase(md_map_t::iterator i) {
        map.erase(i);
    }

    DLLLOCAL void clear() {
        map.clear();
    }

    DLLLOCAL bool empty() const {
        return map.empty();
    }

#ifdef DEBUG
    DLLLOCAL void show(const char* name) {
        printf("ModMap '%s':\n", name);
        for (md_map_t::iterator i = map.begin(), e = map.end(); i != e; ++i) {
            QoreString str("[");
            for (strset_t::iterator si = i->second.begin(), se = i->second.end(); si != se; ++si)
                str.sprintf("'%s',", (*si).c_str());
            str.concat("]");

            printd(0, " + %s '%s' -> %s\n", name, i->first.c_str(), str.c_str());
        }
    }
#endif
};

//! marks the namespace that a binary module registered with QoreModuleInfo::ns; see QoreNamespace::purge()
DLLLOCAL void qore_ns_set_module_owned(QoreNamespace& ns);

struct DLHelper {
    void* ptr;

    DLLLOCAL DLHelper(void* p) : ptr(p) {
    }

    DLLLOCAL ~DLHelper() {
        if (ptr) {
            qore_module_isolation_forget(ptr);
            dlclose(ptr);
        }
    }

    DLLLOCAL void* release() {
        void* rv = ptr;
        ptr = nullptr;
        return rv;
    }
};

class ModuleLoadMapHelper;
struct QoreAOTModuleFileInfo;

//! The attributes of the module manager's mutex: an error-checking mutex in a debug build, the default otherwise
DLLLOCAL const pthread_mutexattr_t* qore_module_manager_mutex_attr();

//! Where the module search found a module: a directory of the module search path and the name it appended
/** Whether the module is library code is decided by where it was found (see QoreModuleManager::isTrustedModulePath()),
    whatever the form of the directory's path (qore#7319)
*/
struct QoreModuleFoundIn {
    //! the directory of the module search path, as given (prepended, configured or appended; relative or not)
    const char* dir;
    //! the name that the search appended to it: \c "<name>.qm", \c "<name>[-api-X.Y].qmod",
    //! \c "<name>/<name>[-api-X.Y].qmod" or \c "<name>" (a separated module's directory)
    std::string rel;
    //! true if \a dir is a directory of the process-wide module path (which only trusted code sets): a module that is
    //! library code keeps the path that it was found by only then; otherwise it keeps the canonical path judged, so
    //! that no later change of a link in a path that a Program chose can lead its reads elsewhere (qore#7319)
    bool process_path = false;
    //! true if \a dir is a directory that code that is not trusted added to the module path of the Program whose
    //! search found the module (see qore_program_private::tenant_module_paths): never a directory of library code,
    //! wherever it points (qore#7908); false for such a directory that is also a directory of the process-wide module
    //! path by the same spelling (\a process_path), when it is the directory of library code in which the name is
    //! found first: the module found is then the library module of the name, which every other user gets
    bool tenant_path = false;
};

//! Releases the exceptions that a module load drops after the locks of the load
/** Values are released after the locks, as their release can run code.

    The caller of a load, which locks the module manager mutex, declares an object of this class before it takes the
    mutex and the other locks of the load; the load gives the exceptions of what it can do without (an optional module,
    a child module, a binary module that is replaced by another file) to drop(), and they are released when the object
    is destroyed.  The mutex stays held in between.

    The objects of a thread are nested: the code of a module that is being loaded can load modules itself, and each
    load releases what it dropped when it returns to its caller; the locks of an outer load can be held then.  The
    child modules of a module loaded in a nested load are loaded, and their errors dropped, by the outermost load.
*/
class QoreModuleLoadDroppedExceptions {
public:
    DLLLOCAL QoreModuleLoadDroppedExceptions() noexcept;

    //! Releases the exceptions in the order in which they were dropped; the mutex must not be held
    DLLLOCAL ~QoreModuleLoadDroppedExceptions();

    //! Empties the sink; its exceptions are released by the innermost object of this class in the current thread
    /** Exceptions with plain values only (text and numbers), as the loader itself raises them, are released at once.

        @param xsink the sink to empty; unchanged if this function throws
        @param report if true, the exceptions are also reported before they are released, as a sink that is destroyed
        does it

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL static void drop(ExceptionSink& xsink, bool report = false);

private:
    struct Dropped {
        ExceptionSink xsink;
        bool report;

        DLLLOCAL Dropped(bool report) : report(report) {
        }
    };

    // one sink for each call of drop(): the exceptions of each are released on their own, with their own limits
    std::list<Dropped> dropped;
    // the working sink of the release, made with the first entry, so that the destructor does not allocate it
    std::optional<ExceptionSink> work;
    QoreModuleLoadDroppedExceptions* prev;

    QoreModuleLoadDroppedExceptions(const QoreModuleLoadDroppedExceptions&) = delete;
    QoreModuleLoadDroppedExceptions& operator=(const QoreModuleLoadDroppedExceptions&) = delete;
};

//! Drops the exceptions left in a local sink of a module load, for example when a C++ exception is thrown
/** They are reported and released as those of a sink that is destroyed, after the locks of the load (see
    QoreModuleLoadDroppedExceptions).  Declare it after the sink, so that it is destroyed first.
*/
class QoreModuleLoadSinkGuard {
public:
    DLLLOCAL QoreModuleLoadSinkGuard(ExceptionSink& xsink) : xsink(xsink) {
    }

    DLLLOCAL ~QoreModuleLoadSinkGuard();

private:
    ExceptionSink& xsink;

    QoreModuleLoadSinkGuard(const QoreModuleLoadSinkGuard&) = delete;
    QoreModuleLoadSinkGuard& operator=(const QoreModuleLoadSinkGuard&) = delete;
};

class QoreModuleManager {
    friend class QoreAbstractModule;
    friend class ModuleLoadMapHelper;
    friend class ChildAttachHelper;
    template <typename T> friend class UnlockedModuleProgramRelease;

public:
    DLLLOCAL QoreModuleManager() {
    }

    DLLLOCAL ~QoreModuleManager() {
    }

    //! Initializes the module manager
    /** @param se show module errors
        @param lib_path the physical path of this libqore if the caller has resolved it (see qore_init()), else
        nullptr; used to find the build tree of the library (qore#7030)
    */
    DLLLOCAL void init(bool se, const char* lib_path = nullptr);
    DLLLOCAL void delUser();
    DLLLOCAL void cleanup();

    DLLLOCAL void issueParseCmd(const QoreProgramLocation* loc, const char* mname, const QoreString& cmd);

    //! issues a module command at run time
    /** @param origin how the command was issued: MC_RUNTIME, or MC_REPLAY for a command that a compiled program
        records and replays when it is loaded
        @param declared_po for a replayed command, the parse options that the compiled program is declared with:
        the code that loads the program cannot loosen what the source it was compiled from had (see
        QoreModuleCommandContext)
    */
    DLLLOCAL int issueRuntimeCmd(const char* mname, QoreProgram* pgm, const QoreString& cmd, ExceptionSink* xsink,
        QoreModuleCommandContext::Origin origin = QoreModuleCommandContext::MC_RUNTIME,
        const QoreParseOptions* declared_po = nullptr);

    //! Appends the command to the description of the exception that a module command raised (qore#6741)
    DLLLOCAL static void appendModuleCmdErrorDesc(ExceptionSink& xsink, const QoreString& cmd);

    //! Registers a module under its current name
    /** The first time a module is registered, what was decided when it was loaded (see
        QoreModuleLoadFrameHelper) is recorded on it; a module registered under a new name keeps it
    */
    DLLLOCAL void addModule(QoreAbstractModule* m);

    //! returns the sequence number of the last module registration (see QoreAbstractModule::reg_seq; qore#6351)
    DLLLOCAL uint64_t getModuleRegistrationSeq() const {
        return module_reg_seq.load(std::memory_order_acquire);
    }

    DLLLOCAL QoreAbstractModule* findModule(const char* name) {
        AutoLocker al(mutex);
        return findModuleUnlocked(name);
    }

    //! Returns true if code that is not trusted chose the registered module (see QoreAbstractModule::isTenantChosen())
    DLLLOCAL bool isTenantChosenModule(const char* name) {
        if (!name) {
            return false;
        }
        AutoLocker al(mutex);
        const QoreAbstractModule* mi = findModuleUnlocked(name);
        return mi && mi->isTenantChosen();
    }

    //! Returns true if a load for \a pgm is refused a registered module, as code that is not trusted chose it
    /** \a pgm is the target of the load, if any; see mayUseTenantModule()
    */
    DLLLOCAL static bool isModuleRefused(const QoreAbstractModule& mi, const QoreProgram* pgm) {
        return mi.isTenantChosen() && !mayUseTenantModule(mi, pgm);
    }

    //! Marks a registered module whose initialization failed (an AOT module, registered before it is initialized)
    /** The module stays registered, but a later load reports the failure, and code that requires it fails
        (qore#6217)
    */
    DLLLOCAL void setModuleInitFailed(const char* name, ExceptionSink& xsink) {
        AutoLocker al(mutex);
        QoreAbstractModule* mi = findModuleUnlocked(name);
        if (mi) {
            mi->setInitFailed(xsink);
        }
    }

    //! Raises the error of a load of a registered module whose initialization failed on a prior attempt
    /** @return true if the exception was raised, false if there is no such module or its initialization did not fail
    */
    DLLLOCAL bool reportModuleInitFailed(const char* name, ExceptionSink& xsink) {
        AutoLocker al(mutex);
        QoreAbstractModule* mi = findModuleUnlocked(name);
        if (!mi || !mi->isInitFailed()) {
            return false;
        }
        mi->reportInitFailure(xsink, name);
        return true;
    }

    //! Sets the parse option mask applied to every user module loaded from now on; see QoreModuleParseOptionMask
    /** @return 0 for OK, -1 if an exception was raised for an invalid mask
    */
    DLLLOCAL int setParseOptionMask(const QoreModuleParseOptionMask& mask, ExceptionSink* xsink);

    //! Returns the parse option mask applied to every user module loaded from now on
    DLLLOCAL QoreModuleParseOptionMask getParseOptionMask() const;

    //! Returns the mask that applies to a user module loaded now in this thread: the global mask and the mask of
    //! the masked load in progress in this thread, if any (see runTimeLoadModuleMasked())
    DLLLOCAL QoreModuleParseOptionMask getLoadParseOptionMask() const;

    //! Loads a module with a parse option mask, which the module gets also when it has been loaded already
    /** The mask applies to the module and to the modules it loads while it is loaded; see
        QoreModuleParseOptionMask

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int runTimeLoadModuleMasked(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
            QoreProgram* pgm, const QoreModuleParseOptionMask& mask, int warning_mask = QP_WARN_MODULES);

    //! Adds a parse option mask to a loaded module and applies it to the module's Program
    /** The stripped restrictions are removed from the parse options of the module's Program and the added ones are
        added to it; restrictions stripped earlier are not restored

        @return 0 for OK, -1 if an exception was raised: an invalid mask or a module that is not loaded
    */
    DLLLOCAL int addModuleParseOptionMask(const char* name, const QoreModuleParseOptionMask& mask,
            ExceptionSink* xsink);

    //! Load a reexported module into a program using the current module-load locking context.
    DLLLOCAL void loadModuleForReexport(ExceptionSink& xsink, const char* name, QoreProgram* pgm);

    //! find a module by name without locking; the caller must hold the mutex
    DLLLOCAL QoreAbstractModule* findModuleUnlocked(const char* name) {
        module_map_t::iterator i = map.find(name);
        return i == map.end() ? nullptr : i->second;
    }

    //! Loads a module for a parse directive (\c %%requires or \c %%try-module) of \a pgm
    /** The warnings of the module loader for the module and the modules loaded with it are warnings of the parse
        action of \a pgm (see qore_report_module_load_warning() in ModuleManager.cpp).

        @param xsink exception sink
        @param wsink warning sink; normally the same as \a xsink
        @param name the module name with an optional version specification
        @param pgm the Program being parsed
        @param reexport if the module is reexported
        @param loc the location of the directive, if known, for the warnings of the module loader; when it is given,
        a parse of this or another module that ran short of the stack of this thread (QORE_PARSE_STACK_ERR) is a parse
        error of \a pgm, and not an error of the load in \a xsink, so that a parse directive that handles the errors of
        its load (\c %%try-module) does not handle it as a module that is not available
        @param requires_directive true if the request is a \c %%requires directive at \a loc, which the Program
        records when the module is loaded (see qore_program_private::addParseRequiresDirective())

        @return 0 if the module was loaded, -1 if not
    */
    DLLLOCAL int parseLoadModule(ExceptionSink& xsink, ExceptionSink& wsink, const char* name, QoreProgram* pgm,
            bool reexport = false, const QoreProgramLocation* loc = nullptr, bool requires_directive = false);
    DLLLOCAL int runTimeLoadModule(ExceptionSink& xsink, ExceptionSink& wsink, const char* name, QoreProgram* pgm,
            QoreProgram* mpgm = nullptr, unsigned load_opt = QMLO_NONE, int warning_mask = QP_WARN_MODULES,
            bool reexport = false, qore_binary_module_desc_t mod_desc_func = nullptr);

    //! checks a module name or path given as a string before it is passed to runTimeLoadModule()
    /** A name with a NUL character would be cut at the NUL character and load another module or file; raises
        \c LOAD-MODULE-ERROR in this case

        @return 0 if the name can be loaded, -1 if it contains a NUL character and an exception was raised
    */
    DLLLOCAL static int checkModuleName(const QoreString& name, ExceptionSink* xsink) {
        return q_check_no_nul(name.c_str(), name.size(), "module name or path", "module names and paths",
            "LOAD-MODULE-ERROR", xsink);
    }

    //! Ensure a dependency provider is loaded globally without importing its namespace into a Program
    /** @param path_pgm supplies module search paths, parse options, and sandbox context for a cold provider load
        @return 0 on success, -1 on error
    */
    DLLLOCAL int loadProviderModule(ExceptionSink& xsink, const char* name, QoreProgram* path_pgm);

    //! Adds the existing files that could provide the module with the given name in the module search path
    /** The binary (<tt>.qmod</tt>), source (<tt>.qm</tt>), and split module forms are included; used for build
        dependencies of AOT artifacts that were compiled without the module, since a change to one of these files
        can make the module available.

        @param name the module name
        @param pgm supplies per-Program module search paths, if any
        @param files receives the paths of the files found
    */
    DLLLOCAL void getModuleCandidateFiles(const char* name, QoreProgram* pgm, std::vector<std::string>& files);

    //! Appends the paths in the module path where a module with the given name could be found, but is not
    /** As getModuleCandidateFiles(), but the paths that are not regular files are given, so that a build can
        notice when the module is installed (qore#6145)
    */
    DLLLOCAL void getMissingModuleCandidateFiles(const char* name, QoreProgram* pgm,
            std::vector<std::string>& files);

    //! findAvailableOptionalModule() with the locks of a module load, for qore_aot_check_optional_modules()
    DLLLOCAL bool checkAvailableOptionalModule(ExceptionSink& xsink, const std::vector<std::string>& specs,
            std::string& available);

private:
    //! Appends the candidate paths of a module: the existing files, or the paths that are not files
    DLLLOCAL void getModuleCandidatePaths(const char* name, QoreProgram* pgm, std::vector<std::string>& files,
            bool missing);

public:

    //! Registers a statically linked AOT module into a Program, without dlopen() or a search of the module path
    /** Called by the register function that qcc emits for each linked module (qore_<name>_register(), through
        qore_aot_register_into_program_v2()), always with the module's metadata record: every statically linked
        module is registered with the restrictions that its code gives its dependencies (qore#6406)

        A statically registered module is never library code, whatever \a path is given: a path in a directory of
        the process-wide module path does not make it trusted, as its code is linked into the program, not loaded
        from that directory.  It is checked as a load of the same module by path from outside the module path, for
        the code that calls the registration:
        - that is the %Qore code running in the calling thread, also when it registers the module into another
          Program (for example through a native function that it calls); a native host that calls this function
          with no %Qore code running is trusted, unless \a tpgm has a sandbox manager (see
          QoreProgram::setSandboxManager()), whose code is then the caller; parse options that restrict a functional
          domain in \a tpgm do not make such a call untrusted, as for a load by path;
        - when that code is not trusted (code that a sandbox governs, or whose parse options restrict a functional
          domain), the module cannot have the name of a module in the process-wide module path
          (\c LOAD-MODULE-ERROR), and with a name of its own it is recorded as chosen by that code: it is used only
          by code with the same sandbox (or, with no sandbox, by the code of the same Program), and a later
          registration or load of that name by other code is refused;
        - when a module of that name is already loaded, it is attached to \a tpgm instead, as for a load of a feature
          that is already loaded: a library module that is already loaded is attached also for code that is not
          trusted, and a module that such code chose is refused to other code;
        - registered while a library module that such code loaded is initialized, the module is governed by the
          sandbox of that code, as a module loaded then by path.

        @param aot_info the metadata record that qcc linked with the module: the module's name is checked, an optional
        module that it was compiled without and that is available now is reported (\c BINARY-MODULE-STALE, as the
        module has no source to fall back to), its dependencies are found with its own module path directives
        (QoreModulePathScope), as for a \c .qmod, and loaded with the restrictions that its code gives them
    */
    DLLLOCAL int registerAOTStaticModuleIntern(ExceptionSink& xsink, QoreProgram* tpgm,
            qore_binary_module_desc_t desc_fn, const char* path, const QoreAOTModuleFileInfo& aot_info);

    //! Returns the information about the modules that are not private, by name
    /** @param pgm the Program of the code that the information is for: if it is sandboxed, only the modules that are
        features of this Program are included (qore#9004); nullptr for every module
    */
    DLLLOCAL QoreHashNode* getModuleHash(QoreProgram* pgm = nullptr);

    //! As getModuleHash(), as a list
    DLLLOCAL QoreListNode* getModuleList(QoreProgram* pgm = nullptr);

    //! Returns true if the code that \a pgm is the call Program of is told about the module (qore#9004)
    /** Sandboxed code is told only about the modules that its Program has, as in getModuleHash()
        @param pgm the call Program of the code
        @param name the name of the module
    */
    DLLLOCAL static bool isListed(const QoreProgram* pgm, const char* name);

    //! Returns true if a module file or directory is in a directory of library code
    /** The directories of library code are the directories of the process-wide module path when the library was
        initialized (\c QORE_MODULE_DIR and the standard module directories, or those set with addModuleDir() before
        that), as recorded then (see init()).  A directory added to the process-wide module path afterwards, with
        an unquoted \c %append-module-path directive or with addModuleDirList(), is searched but is not one of them,
        and neither is a path that a caller names or that a Program adds with \c %prepend-module-path or
        \c %append-module-path.  A module found in one of them is library code: its initialization runs with no
        sandbox provenance (see QoreModuleInitSandboxBarrierHelper).

        The file is in such a directory if the name given is an absolute path with no \c "." or \c ".." component
        under the directory as configured (a module directory can hold links to the files of a build), or if the
        file it names is under the directory's canonical path.

        @param path the module's file or directory
        @param load_path if not null and the module is library code, set to the path to load it from: the path as
        given if it is under the directory as configured, otherwise the canonical path that was checked, so that the
        file that was found to be library code is the file that is loaded, also if a link on the way is changed

        Reads only data that is set once by init(), so it needs no lock.
    */
    DLLLOCAL bool isTrustedModulePath(const char* path, std::string* load_path = nullptr,
            const QoreModuleFoundIn* found_in = nullptr) const;

    //! Decides whether the module that a load starts for \a feature from \a path is library code for the loading code
    /** A module that the module search found is judged by isTrustedModulePath().  A path that code gives leads to
        library code
        - for all code, if it leads to the module that the search for the name loads (isSearchedModulePath()): the
          module is the same as when it is named;
        - otherwise, if it is in a directory of library code and the code that gives it is not sandboxed.  For
          sandboxed code (qore_caller_is_restricted(), where a state that cannot be told counts as sandboxed), and for
          a parse directive of a restricted target Program, any other file there is that code's own choice, as a file
          elsewhere is

        @param path the module's file or directory
        @param feature the module's feature name
        @param load_path set to the path to load a library file from (see isTrustedModulePath())
        @param found_in where the module search found the module, if it searched for it by its name
        @param library_file set to true if the file is in a directory of library code, whoever loads it, except for a
        file that such a parse directive chose
        @param searched set to true if a path that code gave leads to the module that the search loads
        @param variant_missing for an optional-module variant, the modules that it was compiled without

        @return true if the module is library code
    */
    DLLLOCAL bool isLibraryModuleLoad(const char* path, const char* feature, std::string& load_path,
            const QoreModuleFoundIn* found_in, bool& library_file, bool& searched,
            const std::set<std::string>* variant_missing = nullptr) const;

    //! Returns true if \a path leads to the module that the module search loads for \a feature from library code
    /** The module that findTrustedModule() finds as the search does, or, if that is an AOT module, the source in the
        same directory of library code, which the search loads when the AOT module cannot be used; with
        \a variant_missing, the variant of that AOT module.  Links and \c ".." are resolved on both sides
    */
    DLLLOCAL bool isSearchedModulePath(const char* path, const char* feature,
            const std::set<std::string>* variant_missing = nullptr) const;

    //! Returns true if a directory of the module search is a directory of library code itself, in any spelling
    /** By its canonical path, as isTrustedModulePath() judges it: a directory with a \c ".." in its path or one that
        is reached through a link is the same directory (qore#10198); false for a directory below one of library code

        Reads only data that is set once by init(), so it needs no lock.
    */
    DLLLOCAL bool isTrustedModuleDir(const char* dir) const;

    //! Records the Program that the code of the module being loaded acts for in the module's new Program
    /** For a module that code with no sandbox that is not trusted chose: a module that the module's code requires or
        loads is then a module of that Program, as one that the Program's own code loads (see
        qore_module_owner_program_id() and mayUseTenantModule()).  Called for a Program that the load created, not for
        a Program container, before the module's code is parsed and before its requirements are loaded

        @param module_pgm the module's new Program
        @param feature the module's feature name
    */
    DLLLOCAL void setModuleOwnerProgram(QoreProgram& module_pgm, const char* feature) const;

    //! Gives the Program of an AOT module being initialized the sandbox that the Program of its source module gets
    /** As for a source module (see loadSeparatedModule()), a module that is not library code (see
        isTrustedModulePath()) is governed by the sandbox of the Program loading it, or of the sandboxed code that
        chose it; it must be called before any of the module's code runs and before its recorded module commands are
        replayed in its Program (issue #5913)

        Whether the module is library code is the decision recorded when its load started (QoreModuleLoadFrameHelper,
        pushed by every load by the module manager, including registerAOTStaticModuleIntern()), so that it agrees
        with the trusted flag that addModule() records on the module; \a path is used only for a module whose
        initialization runs outside such a load (an init function called directly)

        @param module_pgm the AOT module's new Program
        @param loader_pgm the Program loading the module, if any
        @param feature the module's feature name
        @param path the path of the module's file, if known
    */
    DLLLOCAL void inheritAOTModuleSandbox(QoreProgram& module_pgm, QoreProgram* loader_pgm, const char* feature,
            const char* path) const;

    //! Returns the path of a module with the name given in a directory of library code, or an empty string
    /** Looks in each directory of library code (see isTrustedModulePath()) for every form that the module search
        loads a module from: binary modules for the active API versions and AOT modules, flat and in a split module
        directory, source modules and separated module directories

        @param name the module's name
        @param dir if not null, receives the directory of library code in which the module was found, as recorded
        (see TrustedModuleDir)
        @param as_search true to find the module that the module search loads (an AOT module as
        qore_find_build_qmod() finds it), so that the directory is the one that the search finds the name in first;
        false (the default) to find also the files that the search skips, so that a check of a library module's name
        fails closed
    */
    DLLLOCAL std::string findTrustedModule(const char* name, std::string* dir = nullptr, bool as_search = false)
            const;

    //! Checks a load of a module that is not in the process-wide module path for code that is not trusted
    /** Sandboxed code, and code whose parse options restrict a functional domain, may not load a module by path, or
        through module paths that its Program added, under the name of a module in the process-wide module path:
        feature names are process-wide, so such a module would replace the library module for every later user.
        Trusted code that parses code in a Program of such code, or loads a module into it, is the loader (see
        qore_caller_is_untrusted_module_loader()), but a module that the search for a name finds in a directory that
        code that is not trusted added to the module path (\a found_in, QoreModuleFoundIn::tenant_path) is that code's
        choice: it cannot have the name of a library module either, and with a name of its own it is recorded as
        chosen by the target Program (qore#7908).

        @param path the module's file
        @param feature the module's feature name
        @param trusted the result of isTrustedModulePath() for \a path
        @param tenant_chosen set to true if the load is for such code and is allowed: the module is then recorded as
        chosen by that code when it is registered (see QoreAbstractModule::isTenantChosen())
        @param owner set to the sandbox of that code, if any, a reference that the caller owns
        @param owner_pgm_id set to the ID of the Program of that code if it has no sandbox
        @param kind the kind of load: a load into a Program container of that code that is not private cannot have
        the name of a library module either; a private one has a name of its own
        @param found_in where the module search found the module, if it searched for it by its name
        @param library_file true if the module's file is in a directory of library code (see isLibraryModuleLoad()): if
        the module is not library code (\a trusted is false), a load that is not into a container is that of a file that
        sandboxed code chose there

        @return 0 if the load is allowed, -1 if \c LOAD-MODULE-ERROR was raised
    */
    DLLLOCAL int checkShadowingLoad(ExceptionSink& xsink, const char* path, const char* feature, bool trusted,
            bool& tenant_chosen, QoreSandboxManager*& owner, qore_program_id_t& owner_pgm_id,
            qore_shadow_load_e kind = QSL_LOAD, const QoreModuleFoundIn* found_in = nullptr,
            bool library_file = false) const;

    //! Returns true if the code running on the current thread may use a module that code that is not trusted chose
    /** Only code that is not trusted, with the same sandbox as the code that loaded the module, or, if that code has
        no sandbox, in the same Program; never library code while it is initialized (see qore_module_init_library()),
        nor while the child modules of a library module are attached, nor for a load into the Program of a library
        module (\a pgm, the target of the load, if any), whose modules every caller uses
    */
    DLLLOCAL static bool mayUseTenantModule(const QoreAbstractModule& mi, const QoreProgram* pgm);

    //! Adds a directory to the process-wide module path; ignored for code that is not trusted
    /** see qore_caller_is_untrusted(); a directory added after init() is not a directory of library code (see
        isTrustedModulePath())
    */
    DLLLOCAL void addModuleDir(const char* dir);

    //! Adds a list of directories to the process-wide module path; ignored for code that is not trusted
    /** see addModuleDir()
    */
    DLLLOCAL void addModuleDirList(const char* strlist);

    //! Returns true if the code parsed by the Program given can extend the process-wide module path
    /** Not for code that is not trusted (see qore_caller_is_untrusted()), nor for a Program that a sandbox governs
        or whose parse options restrict a functional domain
    */
    DLLLOCAL static bool mayChangeModulePath(const QoreProgram* pgm);

    DLLLOCAL void addStandardModulePaths();

    DLLLOCAL void registerUserModuleFromSource(const char* name, const char* src, QoreProgram* pgm,
            ExceptionSink& xsink);

    //! Records that the module in the current module context depends on the given user module
    /** User modules are deleted in dependency order at shutdown (see delUser()), so a module is deleted only after
        every user module that loaded it.

        The mutex must be held.

        @param mi the module loaded
    */
    DLLLOCAL void trySetUserModuleDependency(const QoreAbstractModule* mi);

    //! Calls trySetUserModuleDependency() with the mutex locked; the mutex must not be held
    /** For QoreAbstractModule::addToProgramImpl(), which runs without the mutex: a module is applied to a Program with
        the mutex released, as its namespace initialization can run code that loads modules (see
        qore_check_load_module_intern())
    */
    DLLLOCAL void trySetUserModuleDependencyLocked(const QoreAbstractModule* mi) {
        AutoLocker al(mutex);
        trySetUserModuleDependency(mi);
    }

    //! Returns true if the module named \a name in the current module context is a user module
    /** Binary modules (including AOT modules) are not deleted by delUser(), so a dependency on one of them would
        never be released.  A user module is not in the module map while its source is parsed, which is when it
        loads the modules it requires; it is then the module of the user module definition context of the thread.

        The mutex must be held.

        @param name the name of the module in the current module context
        @param binary_context true if the context of a binary module (QMRL_BINARY) counts: for the binary modules
        that it requires, which are recorded for a binary module as for a user module
    */
    DLLLOCAL bool isUserModuleContext(const char* name, bool binary_context = false);

    //! Records that the user module in the current module context requires the given binary module
    /** A binary module (an AOT user module or a native binary module) is deleted in cleanup(); a user module that
        requires it can hold objects of its classes, so a user module whose deletion is deferred to cleanup() is
        deleted before the binary modules it requires (see delUser() and cleanup())

        The mutex must be held.

        @param name the name of the binary module imported
    */
    DLLLOCAL void trySetUserBinaryModuleDependency(const char* name);

    //! Calls trySetUserBinaryModuleDependency() with the mutex locked; the mutex must not be held
    /** For QoreBuiltinModule::addToProgramImpl(), which runs without the mutex (see
        trySetUserModuleDependencyLocked())
    */
    DLLLOCAL void trySetUserBinaryModuleDependencyLocked(const char* name) {
        AutoLocker al(mutex);
        trySetUserBinaryModuleDependency(name);
    }

    //! Records that the module whose own Program is \a pgm requires the binary module \a name, which was applied to it
    /** A module that loads another module at run time (ex: Util's get_file_from_sftp() loads the ssh2 module, which
        the module's Program imports the declarations of) is not in the load context of its module any more, so the
        dependency is not recorded by trySetUserBinaryModuleDependency(); the module is deleted before the module that
        it loaded, as the module Program names the declarations of the loaded module (qore#5790).  Does nothing if
        \a pgm is not the Program of a module.
        @param pgm the Program that the module was applied to
        @param name the name of the module that was applied to it
    */
    DLLLOCAL void trySetModuleProgramBinaryDependencyLocked(const QoreProgram* pgm, const char* name) {
        AutoLocker al(mutex);
        for (module_map_t::const_iterator i = map.begin(), e = map.end(); i != e; ++i) {
            if (i->second->getModuleProgram() == pgm) {
                if (strcmp(i->first, name) && !binary_user_dep_map.addDep(name, i->first)) {
                    runtime_dep_map.addDep(name, i->first);
                }
                return;
            }
        }
    }

    //! Records that the module whose own Program is \a pgm requires the user module \a name, which was applied to it
    /** The user module counterpart of trySetModuleProgramBinaryDependencyLocked(): a module that loads a user module
        at run time (ex: ProviderIndexUtil's load_module() calls) imports its declarations into the module's Program,
        whose teardown reads the types that they name, also those of the modules that the loaded module requires; the
        loaded module is deleted after it, and so are the native modules that it requires (issue #6501).  A user module
        requiring it is recorded as for a %requires, unless the user module already requires it (directly or
        indirectly), which would make a cycle; an AOT module requiring it is recorded in \c aot_user_dep_map.  Does
        nothing if \a pgm is not the Program of a module.
        @param pgm the Program that the module was applied to
        @param name the name of the user module that was applied to it
    */
    DLLLOCAL void trySetModuleProgramUserDependencyLocked(const QoreProgram* pgm, const char* name);

    DLLLOCAL void trySetUserModule(const char* name) {
        md_map_t::iterator i = md_map.find(name);
        if (i == md_map.end()) {
            umset.insert(name);
            //printd(5, "QoreModuleManager::trySetUserModule('%s') UMSET SET: rmd_map: empty\n", name);
        }
#ifdef DEBUG
        /*
        else {
            QoreString str("[");
            for (strset_t::iterator si = i->second.begin(), se = i->second.end(); si != se; ++si)
                str.sprintf("'%s',", (*si).c_str());
            str.concat("]");
            //printd(5, "QoreModuleManager::trySetUserModule('%s') UMSET NOT SET: md_map: %s\n", name, str.c_str());
        }
        */
#endif
    }

    //! Records that the user module \a dep requires the user module \a name
    /** The requirement is recorded as a static one (see runtime_dep_map): a caller recording a requirement at run
        time only marks it in runtime_dep_map after calling this
    */
    DLLLOCAL void setUserModuleDependency(const char* name, const char* dep) {
        //printd(5, "QoreModuleManager::setUserModuleDependency('%s' -> '%s')\n", name, dep);
        // a requirement recorded statically is not one at run time only (qore#6251)
        runtime_dep_map.removeDep(name, dep);
        if (md_map.addDep(name, dep))
            return;
        rmd_map.addDep(dep, name);

        strset_t::iterator ui = umset.find(name);
        if (ui != umset.end()) {
            umset.erase(ui);
            //printd(5, "QoreModuleManager::setUserModuleDependency('%s' -> '%s') REMOVED '%s' FROM UMMSET\n", name,
            //    dep, name);
        }
    }

    //! Records the dependency registration of \a name, to restore it with rollbackUserModuleDependency()
    DLLLOCAL void getUserModuleRegistration(const char* name, QoreUserModuleRegistration& reg) {
        // the mutex must be held by this thread; trylock() only shows that it is locked, by any thread
        assert(mutex.trylock());
        reg.name = name;
        reg.deps.clear();
        md_map_t::iterator i = rmd_map.find(name);
        reg.had_deps = i != rmd_map.end();
        if (reg.had_deps) {
            reg.deps = i->second;
        }
        reg.had_dependents = md_map.find(name) != md_map.end();
        reg.binary_deps.clear();
        for (const auto& bi : binary_user_dep_map) {
            if (bi.second.find(name) != bi.second.end()) {
                reg.binary_deps.insert(bi.first);
            }
        }
    }

    //! Reserves the name of a module that is compiled in the module load map; the mutex must not be held
    /** As the module loader reserves the name of a module that it loads (ModuleLoadMapHelper), but without counting
        a nested module load, as the module is not loaded (#7808)

        @param name the module's feature name
        @param xsink receives an error if another thread is loading a module of the same name

        @return true if the name was reserved and must be released with releaseCompiledModuleName(); false if this
        thread is loading a module of that name already (its load keeps the name reserved) or if an error was raised
    */
    DLLLOCAL bool reserveCompiledModuleName(const char* name, ExceptionSink& xsink);

    //! Releases the reservation of reserveCompiledModuleName(); the mutex must not be held
    /** A load of the name in another thread that waits for it then loads the module, which was not registered
    */
    DLLLOCAL void releaseCompiledModuleName(const char* name);

    //! Records the dependency registration of \a name with the mutex locked; the mutex must not be held
    DLLLOCAL void getUserModuleRegistrationLocked(const char* name, QoreUserModuleRegistration& reg) {
        AutoLocker al(mutex);
        getUserModuleRegistration(name, reg);
    }

    //! Removes the dependency records that a load of the module made since \a saved was recorded
    /** The registration that \a saved records belongs to a module that is still loaded under the name (a module being
        reloaded, or a module of the same name that is loaded while another is compiled) and is kept; when it records
        none, this removes every registration of the name, as removeUserModuleDependency() does.

        The mutex must be held.  This never throws, as it is called when a module definition context closes: a
        record that cannot be released for lack of memory is kept, in both maps, so they stay consistent (#5953)
    */
    DLLLOCAL void rollbackUserModuleDependency(const QoreUserModuleRegistration& saved) noexcept {
        // the mutex must be held by this thread; trylock() only shows that it is locked, by any thread
        assert(mutex.trylock());
        try {
            rollbackUserModuleDependencyIntern(saved);
        } catch (...) {
            // only std::bad_alloc can be raised; the records not yet released are kept, consistently
        }
    }

    //! Calls rollbackUserModuleDependency() with the mutex locked; the mutex must not be held
    DLLLOCAL void rollbackUserModuleDependencyLocked(const QoreUserModuleRegistration& saved) noexcept {
        AutoLocker al(mutex);
        rollbackUserModuleDependency(saved);
    }

    //! Passes the native module requirements of the user module \a name, which is being deleted, to the user modules
    //! that it was applied to at run time without a record (runtime_importer_map) (qore#7310)
    /** Each such module left requires the native modules that \a name requires, and it is recorded as an importer of
        the user modules that \a name requires, whose native modules it then requires in their place when they are
        deleted: the declarations that it imported can name the classes of any of them.  Called by
        deleteUserModule(), with the mutex held or in the teardown at the end of the process (delUser(), cleanup()),
        which runs in one thread; cleanup() also records each run-time import as a requirement of its own.
    */
    DLLLOCAL void passNativeRequirementsToImporters(const char* name);

    DLLLOCAL void removeUserModuleDependency(const char* name, const char* orig_name = 0) {
        //printd(5, "QoreModuleManager::removeUserModuleDependency() name: '%s' orig: '%s'\n", name,
        //    orig_name ? orig_name : "n/a");
        md_map_t::iterator i = rmd_map.find(name);
        if (i == rmd_map.end() && orig_name)
            i = rmd_map.find(orig_name);
        if (i != rmd_map.end()) {
            // remove dependents
            for (strset_t::iterator si = i->second.begin(), se = i->second.end(); si != se; ++si) {
                md_map_t::iterator di = md_map.find(*si);
                // a module in a dependency cycle (modules that load each other at run time, see
                // trySetModuleProgramBinaryDependencyLocked()) can be deleted before a module that requires it, as
                // QoreModuleManager::cleanup() breaks the cycle at one of them: its record of the modules that
                // require it was removed with it, and there is nothing left to release (qore#6129)
                if (di == md_map.end()) {
                    continue;
                }

                strset_t::iterator dsi = di->second.find(i->first);
                assert(dsi != di->second.end());
                di->second.erase(dsi);
                if (di->second.empty()) {
                    //printd(5, "QoreModuleManager::removeUserModuleDependency('%s') '%s' now empty, ADDING TO "
                    //    "UMMSET: '%s'\n", name, i->first.c_str(), (*si).c_str());
                    //md_map.erase(di);
                    assert(umset.find(*si) == umset.end());
                    umset.insert(*si);
                }
            }
            // remove from dep map
            rmd_map.erase(i);
        }

        i = md_map.find(name);
        if (i != md_map.end())
            md_map.erase(i);
        if (orig_name) {
            i = md_map.find(orig_name);
            if (i != md_map.end())
                md_map.erase(i);
        }
        removeRuntimeDependencies(name);
        if (orig_name) {
            removeRuntimeDependencies(orig_name);
        }
    }

    //! Removes the run-time requirements recorded of and by \a name (runtime_dep_map)
    DLLLOCAL void removeRuntimeDependencies(const std::string& name) {
        for (md_map_t::iterator i = runtime_dep_map.begin(); i != runtime_dep_map.end();) {
            i->second.erase(name);
            if (i->first == name || i->second.empty()) {
                runtime_dep_map.erase(i++);
            } else {
                ++i;
            }
        }
    }

    //! Copies the dependency records under the mutex: requirements (rmd_map), dependents (md_map) and the users of
    //! binary modules (binary_user_dep_map); for tests
    DLLLOCAL void getDependencyRecords(md_map_t& reqs, md_map_t& dependents, md_map_t& binary_users) {
        AutoLocker al(mutex);
        reqs.insert(rmd_map.begin(), rmd_map.end());
        dependents.insert(md_map.begin(), md_map.end());
        binary_users.insert(binary_user_dep_map.begin(), binary_user_dep_map.end());
    }

    DLLLOCAL int addModuleToBlacklist(const char* name, const char* msg);

    //! Adds the names of the modules that the loaded module \a name requires directly to \a deps
    /** For a user module loaded from its source, the user and binary modules it loaded while it was parsed; for an
        AOT module, the dependencies its descriptor names; for a native binary module, those it declares
        (qore_module_dependencies).  Nothing is added for a module that is not loaded.  qcc lists the files of the
        modules a module requires, directly or not, in the depfile of an AOT module (see qore_aot_deps.h).
    */
    DLLLOCAL void getModuleDependencies(const char* name, strset_t& deps);

    //! Orders the given modules so that each comes before the modules that it requires (qore#7432, qore#7445)
    /** The order of the teardown of the data of the module Programs (delUser()): a module requires the modules that it
        requires directly or through other modules, user modules (loaded from source or AOT modules) and binary
        modules alike, also those recorded at run time (getTeardownModuleDependencies()).  A cycle is broken at one of
        its own modules, never at a module that it requires, preferring one that no module left requires statically
        (qore#7451); other ties are resolved in the given order.  Takes the mutex.

        @param names the names of the modules, reordered
    */
    DLLLOCAL void orderModulesDependentsFirst(std::vector<std::string>& names);

    //! Returns true if the module dependency map already has a path from \a from to \a to
    /** A path from \a from to \a to means that \a to must be deleted before \a from; adding the reverse edge
        would make a cycle, which module teardown (delUser()) cannot resolve.  The mutex must be held when
        calling this method.
    */
    DLLLOCAL bool hasUserModuleDependencyPath(const std::string& from, const std::string& to);

#ifdef DEBUG
    //! Test hook (dbg_module_load_waiters()): waits until at least \a count threads wait for the load of \a name
    //! that another thread runs; returns false on timeout (qore#7232)
    DLLLOCAL bool dbgWaitLoadWaiters(const char* name, unsigned count, int timeout_ms);

    //! Test hook (dbg_module_load_hold()): reserves \a name in the module load map as a load in progress of this
    //! thread, which stays reserved until dbgReleaseLoad() also after the thread has ended; returns false if the name
    //! is in the map already (#7808)
    DLLLOCAL bool dbgHoldLoad(const char* name);

    //! Test hook (dbg_module_load_release()): releases the reservation of dbgHoldLoad(), from any thread, as a load
    //! that registered no module; returns false if \a name is not reserved as a load in progress (#7808)
    DLLLOCAL bool dbgReleaseLoad(const char* name);
#endif

    //! Attaches the child modules declared by \a mi with the %try-child-module parse directive
    /** Must be called with the mutex held and only after \a mi has been registered in the module map; the
        mutex is released and reacquired while each child is loaded.  See
        design/qore-module-structure.md "Child Modules" for the contract implemented here.

        A child declaration is optional, so no child status fails the parent; a child that is present but
        cannot be loaded is reported and skipped.  A child that cannot be parsed within the stack of this thread
        (QORE_PARSE_STACK_ERR) is not one that cannot be loaded: it stays pending, and the attach fails with the
        error.

        @param mi the parent module
        @param xsink exception sink; used only for interruptions of the attach itself and the parse stack error of a
        child
        @param wsink warning sink for children that could not be attached
        @param warning_mask the warning mask in effect for the load

        @return 0 for OK (including for absent, skipped, and failed children), -1 if the attach was
        interrupted or a child could not be parsed within the stack of this thread
    */
    DLLLOCAL int attachChildModules(QoreAbstractModule& mi, ExceptionSink& xsink, ExceptionSink& wsink,
            int warning_mask);

    //! Queues \a mi for child module attachment at the outermost module load boundary in this thread
    /** Must be called with the mutex held; if no module load encloses the current one, the queue is drained
        immediately.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int queueChildModules(QoreAbstractModule& mi, ExceptionSink& xsink, ExceptionSink& wsink,
            int warning_mask);

    //! makes the module manager usable in a child process created with fork(), where only the forking thread exists
    /** The lock is held across dlopen(), so it is not acquired before fork() but initialized again here; a module
        that a thread of the parent was initializing fails to load in the child (see QoreForkHandlers.h)

        @param tid the TID of the thread that called fork(), or -1 for a thread unknown to Qore
    */
    DLLLOCAL void forkChild(int tid);

private:
    // not implemented
    DLLLOCAL QoreModuleManager(const QoreModuleManager&) = delete;
    // not implemented
    DLLLOCAL QoreModuleManager& operator=(const QoreModuleManager&) = delete;

    //! Implements rollbackUserModuleDependency(); can raise std::bad_alloc only where noted
    DLLLOCAL void rollbackUserModuleDependencyIntern(const QoreUserModuleRegistration& saved) {
        const std::string& name = saved.name;
        // the steps that do not allocate memory come first
        if (!saved.had_dependents) {
            md_map_t::iterator mi = md_map.find(name);
            if (mi != md_map.end()) {
                md_map.erase(mi);
            }
        }
        // the binary modules that the load registered as required by the name
        for (md_map_t::iterator bi = binary_user_dep_map.begin(); bi != binary_user_dep_map.end();) {
            if (saved.binary_deps.find(bi->first) == saved.binary_deps.end()) {
                bi->second.erase(name);
                if (bi->second.empty()) {
                    binary_user_dep_map.erase(bi++);
                    continue;
                }
            }
            ++bi;
        }
        // the user modules that the load registered as required by the name, each released from both maps at once
        md_map_t::iterator i = rmd_map.find(name);
        if (i == rmd_map.end()) {
            return;
        }
        strset_t& reqs = i->second;
        for (strset_t::iterator ri = reqs.begin(); ri != reqs.end();) {
            if (saved.had_deps && saved.deps.find(*ri) != saved.deps.end()) {
                ++ri;
                continue;
            }
            md_map_t::iterator di = md_map.find(*ri);
            if (di != md_map.end()) {
                strset_t::iterator dsi = di->second.find(name);
                if (dsi != di->second.end()) {
                    if (di->second.size() == 1) {
                        // the required module has no dependent left; this can raise std::bad_alloc, before the
                        // record is changed
                        umset.insert(*ri);
                    }
                    di->second.erase(dsi);
                }
            }
            ri = reqs.erase(ri);
        }
        if (reqs.empty() && !saved.had_deps) {
            rmd_map.erase(i);
        }
    }

    // per-feature load/init state; absence from module_load_map encodes NOT_LOADED
    enum ModuleLoadState : unsigned char {
        MLS_INITIALIZING,   // owner_tid is running init; other threads wait or detect a cycle
        MLS_LOADED,         // init completed without error (terminal)
        MLS_FAILED          // init aborted with an exception (terminal); err/desc carry it
    };
    struct ModuleLoadEntry {
        int owner_tid;                          // the single writer running this feature's init
        ModuleLoadState state = MLS_INITIALIZING;
        std::string err;                        // valid iff state == MLS_FAILED
        std::string desc;                       // valid iff state == MLS_FAILED
        // true if code that is sandboxed or acts for sandboxed code raised the failure: the waiters raise it marked
        // (qore#7232); valid iff state == MLS_FAILED
        bool err_sandboxed = false;
        qore_program_id_t err_pgm_id = 0;       // the ID of the sandboxed Program of the failure, or 0
        bool err_host_origin = false;           // trusted code raised the failure (qore#9181)
        // the ID of the sandboxed Program whose code made the load, or 0; its error is told to other threads of that
        // Program (qore#9004)
        qore_program_id_t loader_pgm_id = 0;
        unsigned waiters = 0;                   // cross-thread waiters currently parked on this entry

        DLLLOCAL ModuleLoadEntry(int tid) : owner_tid(tid) {}
    };
    typedef std::map<std::string, ModuleLoadEntry> module_load_map_t;
    QoreCondition module_load_cond;
    // map feature names to per-feature load state when module initialization is in progress
    module_load_map_t module_load_map;
    // number of threads waiting on module_load_cond
    int module_load_waiting = 0;
    // Registers a wait-for edge (caller_tid -> owner_tid) in the wait-for graph that the waits for lazy shared values
    // share (qore#8919, see QoreWaitGraph.h) and walks the graph; if it leads back to the caller, raises
    // CIRCULAR-MODULE-DEPENDENCY for a cycle of module loads only, or SHARED-INIT-CYCLE for one that also passes
    // through a build of a lazy shared value, and returns true (caller must NOT wait).  Otherwise commits the edge and returns false.  The key identifies what is waited for (the load's
    // entry, or the module whose children are attached), whose end ends the wait (endModuleLoadWaits(),
    // ~ChildAttachHelper()).  Must be called with mutex held.
    DLLLOCAL bool checkModuleLoadCycle(const char* feature, int owner_tid, const void* key, ExceptionSink& xsink);
    // Removes any wait-for edge owned by the given TID.
    DLLLOCAL void clearModuleLoadWaitEdge(int tid);
    // Ends the waits of the threads waiting for the load of the entry, which has left MLS_INITIALIZING: they wait for
    // no thread until they run again.  Must be called with mutex held, before the waiters are woken.
    DLLLOCAL void endModuleLoadWaits(const ModuleLoadEntry& e);

protected:
    //! mutex for atomicity
    /** Not recursive: a thread that takes it twice deadlocks, and one that releases it without holding it (as
        UnlockedModuleProgramRelease and the loaders that release it while a module initializes do) corrupts it.  In a
        debug build it is an error-checking mutex, so either mistake fails an assertion in QoreThreadLock instead;
        see qore_module_manager_mutex_attr()
    */
    QoreThreadLock mutex{qore_module_manager_mutex_attr()};
#ifdef DEBUG
    //! signaled when a thread starts to wait for the load of a module in another thread (see dbgWaitLoadWaiters())
    QoreCondition dbg_load_waiter_cond;
#endif

    // user module dependency map: module -> dependents
    ModMap md_map;
    // user module dependent map: dependent -> module
    ModMap rmd_map;
    // binary module dependency map: binary module (AOT or native) -> the user modules that require it
    ModMap binary_user_dep_map;
    // user module -> the AOT modules whose Programs it was applied to at run time, which require it (issue #6501)
    ModMap aot_user_dep_map;
    //! module -> the modules that require it only because it was applied to their Programs at run time (qore#6251)
    /** Recorded by trySetModuleProgramBinaryDependencyLocked() and trySetModuleProgramUserDependencyLocked() when the
        requirement is new, and removed when the module is recorded as required while the requiring module is parsed
        (setUserModuleDependency(), trySetUserBinaryModuleDependency()); cleanup() breaks a dependency cycle at a
        module that the modules left require only this way.  The entries of a user module are removed when it is
        deleted (removeUserModuleDependency()); an entry left for a module that is not loaded any more (after a failed
        load, for example) is harmless: cleanup() reads only the entries of requirements that it finds in the other
        records, and a static requirement recorded later removes the entry
    */
    ModMap runtime_dep_map;
    //! user module -> the user modules whose Programs it was applied to at run time without being recorded as required
    //! by them, as it requires them (a cycle; see trySetModuleProgramUserDependencyLocked()) (qore#7310)
    /** Their Programs hold the declarations that they imported from it, which can name the classes of the native modules
        that it requires: when it is deleted, they require those native modules in its place
        (passNativeRequirementsToImporters()), so that such a native module is not deleted before them
    */
    ModMap runtime_importer_map;

    // module blacklist — name and reason are stored as std::string so the map owns
    // its own copies; callers pass through ephemeral buffers (TempEncodingHelper
    // c_str()) that are freed once the helper destructs, so holding raw const char*
    // here would dangle once the add function returns.
    typedef std::map<std::string, std::string, std::less<>> bl_map_t;
    bl_map_t mod_blacklist;

    // module hash
    typedef std::map<const char*, QoreAbstractModule*, ltstr> module_map_t;
    module_map_t map;

    //! the sequence number of the last module registration (qore#6351)
    std::atomic<uint64_t> module_reg_seq{0};

    //! Returns the user modules that delUser() cannot delete yet, with the user modules that they require
    /** These are the user modules that AOT user modules require, which are left to cleanup(), and the given user
        modules imported into Programs that still hold data: Programs that binary modules own and delete only when they
        are deleted, which can hold objects of the classes of the modules imported into them (see delUser())

        @param held the modules imported into the Programs that still hold data
    */
    DLLLOCAL strset_t getUserModulesLeftForCleanup(const strset_t& held);

    //! Collects direct dependencies and runtime-only edges for both phases of module teardown
    DLLLOCAL void getTeardownModuleDependencies(struct QoreTeardownDependencies& graph);

    //! Gets the modules that the given binary module requires; returns true if it is a native binary module
    /** A native binary module is a binary module that is not an AOT user module; its dependencies are those declared
        with qore_module_dependencies, while those of an AOT user module are recorded by the AOT runtime
    */
    DLLLOCAL bool getBinaryModuleDependencies(module_map_t::const_iterator i, std::vector<std::string>& deps);

    //! Deletes a native binary module that no module left requires; returns true if one was deleted
    /** See the teardown order in delUser()
    */
    DLLLOCAL bool deleteUnrequiredNativeModule();

    //! Returns true if the given user module requires itself through other user modules
    DLLLOCAL bool isInUserModuleDependencyCycle(const std::string& name);

    //! Deletes the user module at the given position of the module map, with the originals of its reinjections
    DLLLOCAL void deleteUserModule(module_map_t::iterator i);

    // set of user modules with no dependencies
    strset_t umset;

    //! modules currently being deleted, already deleted, or reloaded once during process teardown (delUser()/cleanup());
    //! protected by mutex. Refuses reloading a module while its deletion is still in progress and bounds reloads of
    //! already-deleted module names to at most once per teardown (qore#5578).
    strset_t teardown_deleting;
    strset_t teardown_deleted;
    strset_t teardown_reloaded;

    // list of module directories
    UniqueDirectoryList moduleDirList;

    //! Returns true if the module at \a path is in a directory of library code, whoever gives the path
    /** see isTrustedModulePath(), which also looks at the code that gives the path
    */
    DLLLOCAL bool isTrustedModuleLocation(const char* path, std::string* load_path,
            const QoreModuleFoundIn* found_in) const;

    //! a directory of library code; see isTrustedModulePath()
    struct TrustedModuleDir {
        //! the directory as configured, if it is an absolute path with no "." or ".." component; otherwise empty
        std::string named;
        //! the directory's canonical path, if it existed when it was recorded; otherwise empty
        std::string real;
    };
    //! the directories of library code: the process-wide module path when the library was initialized
    /** set once by init(), before the library is used, and never changed, so it is read without the mutex
    */
    std::vector<TrustedModuleDir> trusted_module_dirs;

    //! Records the directories of the process-wide module path as the directories of library code
    DLLLOCAL void setTrustedModuleDirs();

    DLLLOCAL QoreAbstractModule* loadModuleIntern(const char* name, QoreProgram* pgm, ExceptionSink& xsink) {
        QoreModuleLoadDroppedExceptions dropped;
        AutoLocker sl(mutex); // make sure checking and loading are atomic

        return loadModuleIntern(xsink, xsink, name, pgm);
    }

    //! Loads a module; the mutex must be held when calling this method
    /** @param path_pgm the Program to use for parse option and module search path inheritance when no target
        Program is given in \a pgm; used when attaching child modules, which are loaded without a target
        Program but must resolve against the parent module's search path
        @param not_found if not nullptr, set to true if the module could not be found in the module path; used
        to distinguish an absent child module from a broken one
    */
    DLLLOCAL QoreAbstractModule* loadModuleIntern(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
            QoreProgram* pgm, bool reexport = false, mod_op_e op = MOD_OP_NONE, version_list_t* version = nullptr,
            const char* src = nullptr, QoreProgram* mpgm = nullptr, unsigned load_opt = QMLO_NONE,
            int warning_mask = QP_WARN_MODULES, qore_binary_module_desc_t mod_desc_func = nullptr,
            QoreProgram* path_pgm = nullptr, bool* not_found = nullptr);

    DLLLOCAL QoreAbstractModule* loadModuleInternBody(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
            QoreProgram* pgm, bool reexport, mod_op_e op, version_list_t* version,
            const char* src, QoreProgram* mpgm, unsigned load_opt,
            int warning_mask, qore_binary_module_desc_t mod_desc_func,
            QoreProgram* path_pgm, bool* not_found, bool& name_taken);

    //! Waits until no other thread loads the module; the mutex must be held and is released while waiting
    /** The caller looks the module up afterwards: nothing that it read before the call is valid.

        @param name the name of the module
        @param ctx_pgm the Program whose code gets the error, if any
        @param xsink the error of the load in the other thread, a circular dependency or a cancellation of the wait

        @return 0 if no load of the module is in progress, 1 if this thread is loading it already, -1 if an exception
        was raised
    */
    DLLLOCAL int waitForModuleLoad(const char* name, QoreProgram* ctx_pgm, ExceptionSink& xsink);

    //! Returns true if another thread has reserved the module's name, or loaded the module, since this load began
    /** For a load that found the module neither registered nor in progress, and that has released the mutex since,
        before it reserves the name; the mutex must be held and must stay held until the name is reserved.  The load
        starts again then.  A module that this thread registered in between (a circular request) does not count.

        Never called for a load that replaces a registered module (QMLO_REINJECT), which would find the name taken by
        that module each time and start again for ever: such a load brings its Program, and compiled modules, whose
        optional modules are looked for, are refused for it before
    */
    DLLLOCAL bool isNameTaken(const char* name);

    //! Loads a binary module from the given path
    /** An AOT module compiled when a module requested with %try-module was unavailable is stale if the module
        can be loaded now: if \a source_available is true, an \c AOT-MODULE-STALE exception is raised, so the
        caller loads the source module instead; otherwise a warning is reported and the binary module is loaded.

        @param source_available true if the caller loads the source module when this function raises an exception
        @param wsink the warning sink, if warnings can be raised in it; not the caller's exception sink, as a
        warning raised there would be an error
        @param warning_mask the warnings enabled in \a wsink
        @param found_path the path where the module was found when the loader loads another file for it: the module
        of the build of this library for a link into another build of its source tree (qore#7030); whether the
        module is library code is decided by this path (see isTrustedModulePath())
        @param name_taken set to true if another thread took the module's name while the optional modules were looked
        for (see isNameTaken()): nothing was loaded and no exception was raised, and the caller starts the load again
    */
    DLLLOCAL QoreAbstractModule* loadBinaryModuleFromPath(ExceptionSink& xsink, const char* path,
            const char* feature, bool reexport, QoreProgram* mpgm, QoreProgram* path_pgm, unsigned load_opt,
            qore_binary_module_desc_t mod_desc, bool source_available, ExceptionSink* wsink, int warning_mask,
            const char* found_path, const QoreModuleFoundIn* found_in, bool& name_taken);

    //! Loads a binary module from a file; see loadBinaryModuleFromPath()
    /** @param variant_missing the modules that cannot be loaded when the file is an optional-module variant of the
        module (qore#7005): the variant must have been compiled without exactly these modules
        @param failed_dep set to the module that the module requires and that could not be loaded, if that is why it
        is not loaded
    */
    DLLLOCAL QoreAbstractModule* loadBinaryModuleFromPathIntern(ExceptionSink& xsink, const char* path,
            const char* feature, bool reexport, QoreProgram* mpgm, QoreProgram* path_pgm, unsigned load_opt,
            qore_binary_module_desc_t mod_desc, bool source_available, ExceptionSink* wsink, int warning_mask,
            const char* found_path, const QoreModuleFoundIn* found_in, const std::set<std::string>* variant_missing,
            std::string* failed_dep, bool& name_taken);

    //! Returns the path of the optional-module variant of a binary module compiled without the given modules
    /** \c <module>.without-<name>[-<name>...].qmod beside the module, with the names sorted (qore#7005)
    */
    DLLLOCAL static std::string optionalModuleVariantPath(const char* path, const std::set<std::string>& missing);

    //! Returns the first module request that can be loaded now, from the %try-module requests that failed
    /** Each module is loaded if possible, as a %try-module directive in the source module would; the module
        manager lock must be held.

        @param xsink receives an error that depends on the stack of the thread (qore_has_thread_stack_error()),
        raised while a module was loaded: the module may be available, so the check cannot be made in this thread,
        and the caller fails the load (issue #6047); any other error means that the module is not available
        @param specs module requests as written in %try-module directives (a name and an optional version
        constraint)
        @param path_pgm supplies module search paths for the load
        @param available receives the first request that can be loaded
        @return true if a module can be loaded now; false if none can, or if an error was raised in \a xsink
    */
    DLLLOCAL bool findAvailableOptionalModule(ExceptionSink& xsink, const std::vector<std::string>& specs,
            QoreProgram* path_pgm, std::string& available);

    /** @param dep_restrictions the restrictions that the code of an AOT module gives its dependencies, if known
        (see loadAOTBinaryModuleDependencies())
    */
    DLLLOCAL QoreAbstractModule* loadBinaryModuleFromDesc(ExceptionSink& xsink, DLHelper* dlh,
            QoreModuleInfo& mod_info, const char* path, const char* feature = nullptr, bool reexport = false,
            QoreProgram* mpgm = nullptr, QoreProgram* path_pgm = nullptr, unsigned load_opt = QMLO_NONE,
            ModuleLoadMapHelper* load_guard = nullptr,
            const std::vector<QoreModuleDependencyRestriction>* dep_restrictions = nullptr);

    //! Checks that the modules an AOT module of a build tree was compiled with are the ones it was compiled against
    /** A module of a build tree has the depfile that qcc wrote next to it; for any other module nothing is checked.
        The modules checked are the dependencies of its descriptor and the modules its metadata says it was compiled
        with (those it requires, directly or not, and those they re-export); a module that is loaded is checked as it
        is loaded, and one that is not as findModuleFileUnlocked() finds it.  A module is the one compiled against if
        the file it comes from is listed in the depfile, is a copy of a listed file (the same name, size and content),
        or is an AOT module of a build tree whose own sources are listed (an AOT module without a depfile is not
        checked).  The mutex must be held.

        @param aot_info the metadata of the AOT module
        @param stale_desc set to why the AOT module is out of date

        @return true if the AOT module is out of date; false if it is not, if it is not checked, or if the check was
        cancelled (an exception is then raised in \a xsink, which the caller must check)
    */
    DLLLOCAL bool checkAOTModuleDependencyFiles(ExceptionSink& xsink, const char* path, const char* feature,
            const QoreAOTModuleFileInfo& aot_info, QoreProgram* pgm, std::string& stale_desc);

    //! Returns the file that loadModuleIntern() would load module \a name from, or an empty string
    /** The search order of loadModuleIntern() in the module path of \a pgm, without loading anything: in each
        directory the binary forms, those in a directory of the module's name, the source and a module directory.
        The directories of the AOT modules whose dependencies this thread resolves for \a pgm are searched as well
        (see QoreModulePathScope).  The mutex must be held.
    */
    DLLLOCAL std::string findModuleFileUnlocked(const char* name, QoreProgram* pgm);

    //! Load direct AOT descriptor dependencies while the parent module owns a load-map reservation.
    /** @param restrictions the options that the module's directives gave its dependencies, in directive order, if
        known (from its module metadata, QoreAOTModuleFileInfo::dependency_restrictions): those modules are loaded
        first, in that order, each with its options (qore#6406)
        @param relief_dom the domains that the dependencies do not inherit as restrictions from \a path_pgm: those
        that a module loaded as library code declares in its header (qore#6351)
        @param post_header_dependencies the dependencies that the module requires only after its header, which
        inherit the restrictions without \a relief_dom; the others inherit them with it, also one that \a restrictions
        lists with QMDR_BEFORE_HEADER
        @param restricted_dom the domains that the module restricts itself, which a relief in effect from a module
        loading it does not cover for its dependencies

        @param module_path the path of the AOT module's file: a dependency that the module requires by a relative path
        is found from the module's directory, as its source finds it (qore#6874); nullptr for a statically linked
        module, which has no file, whose dependencies are found as before

        If an entry of \a restrictions has QMDR_INEXACT, no dependency is relieved: \a relief_dom is ignored, and
        no relief in effect from a module loading this one applies to its dependencies (qore#6386)
    */
    DLLLOCAL int loadAOTBinaryModuleDependencies(ExceptionSink& xsink, const char* module_path,
            const std::vector<std::string>& dependencies, QoreProgram* path_pgm,
            const std::vector<QoreModuleDependencyRestriction>* restrictions = nullptr, int64 relief_dom = 0,
            const std::vector<std::string>* post_header_dependencies = nullptr, int64 restricted_dom = 0,
            std::string* failed_dep = nullptr);

    DLLLOCAL QoreAbstractModule* loadUserModuleFromPath(ExceptionSink& xsink, ExceptionSink& wsink, const char* path,
            const char* feature = nullptr, QoreProgram* tpgm = nullptr, bool reexport = false,
            QoreProgram* mpgm = nullptr, QoreProgram* path_pgm = nullptr, unsigned load_opt = QMLO_NONE,
            int warning_mask = QP_WARN_MODULES, const QoreModuleFoundIn* found_in = nullptr);

    DLLLOCAL QoreAbstractModule* loadUserModuleFromSource(ExceptionSink& xsink, ExceptionSink& wsink,
            const char* path, const char* feature, QoreProgram* tpgm, const char* src, bool reexport,
            QoreProgram* mpgm = nullptr, int warning_mask = QP_WARN_MODULES);

    //! loads separated module. see #2966
    DLLLOCAL QoreAbstractModule* loadSeparatedModule(ExceptionSink& xsink, ExceptionSink& wsink, const char* path,
            const char* feature, QoreProgram* tpgm, bool reexport = false, QoreProgram* mpgm = nullptr,
            QoreProgram* path_pgm = nullptr, unsigned load_opt = QMLO_NONE, int warning_mask = QP_WARN_MODULES,
            const QoreModuleFoundIn* found_in = nullptr);

    DLLLOCAL QoreAbstractModule* setupUserModule(ExceptionSink& xsink, std::unique_ptr<QoreUserModule>& mi,
            QoreUserModuleDefContextHelper& qmd, unsigned load_opt = QMLO_NONE, int warning_mask = QP_WARN_MODULES);

    DLLLOCAL void reinjectModule(QoreAbstractModule* mi);

    //! Registers a new version of a module whose load failed after its initialization had started
    /** The version can also be a good one: a limit of the caller that is raised after the registration fails the load of
        an initialized module (qore#10144).

        Other modules can refer to declarations of the new version, so it is not deleted: it is registered as a private
        module under a unique name and linked to the version that stays in use, which deletes it (see delOrig()); the
        \c del closure of each version runs once at the end of the process.  The mutex must be held.

        @param failed the new version; it must not be registered
        @param mi the version that stays in use, registered under the module's name
    */
    DLLLOCAL void addFailedReplacement(QoreAbstractModule* failed, QoreAbstractModule* mi);

    //! Returns true for the unique name of a private module or of a version of a module that is not in use
    /** see getUniqueName(); such a name cannot be used to load the module
    */
    DLLLOCAL static bool isUniqueName(const char* name) {
        return name[0] == '!' && name[1] == '!';
    }

    DLLLOCAL void delOrig(QoreAbstractModule* mi);
    DLLLOCAL void getUniqueName(QoreString& nname, const char* name, const char* prefix);

    //! Gives a private module that is not registered yet the unique name that it is registered under
    /** Every private module is renamed before it is registered, also one whose initialization failed, so that it does
        not take the name of the module, which other code can load; the original name is kept (getOrigName())
    */
    DLLLOCAL void renamePrivateModule(QoreAbstractModule& mi);

    DLLLOCAL int checkBlacklist(ExceptionSink& xsink, const char* name);

    // guards po_mask
    mutable std::mutex po_mask_lock;
    // the parse option mask applied to every user module loaded from now on
    QoreModuleParseOptionMask po_mask;
};

DLLLOCAL extern QoreModuleManager& QMM;

class QoreBuiltinModule : public QoreAbstractModule {
public:
    //! Construct from QoreModuleInfo (API 2.0)
    DLLLOCAL QoreBuiltinModule(const char* cwd, const char* path, QoreModuleInfo& mod_info, const void* dlptr,
            ReferenceHolder<QoreHashNode>& module_info, unsigned load_opt = QMLO_NONE)
            : QoreAbstractModule(cwd, path, mod_info.name.c_str(), mod_info.desc.c_str(),
                mod_info.version.c_str(), mod_info.author.c_str(), mod_info.url.c_str(),
                mod_info.license_str, load_opt),
              api_major(mod_info.api_major), api_minor(mod_info.api_minor),
              module_init(mod_info.init), module_ns_init(mod_info.ns_init),
              module_delete(mod_info.del), module_parse_cmd(mod_info.parse_cmd),
              cmd_caller_aware(mod_info.cmd_caller_aware),
              info(module_info.release(), &info_xsink), dlptr(dlptr), feature(mod_info.name),
              dependencies(mod_info.dependencies), aot(mod_info.is_aot), module_ns(mod_info.ns) {
        if (module_ns) {
            qore_ns_set_module_owned(*module_ns);
        }
    }

    //! returns the Program of an AOT user module, or nullptr for a binary module
    DLLLOCAL QoreProgram* getModuleProgram() const override;

    //! returns true for an AOT user module, whose namespace initialization loads its reexported modules
    DLLLOCAL bool reexportsInNamespaceInit() const override;

    DLLLOCAL virtual ~QoreBuiltinModule() {
        printd(5, "QoreBuiltinModule::~QoreBuiltinModule() '%s' (feature '%s'): %s calling module_delete: %p\n",
            name.c_str(), feature.c_str(), filename.c_str(), module_delete);
        // Set the module context name so module_delete() can identify which module is being unloaded; this must be
        // the feature name the module was initialized with and not its current name, which is changed when the
        // module is replaced by a reinjection (see QoreModuleManager::reinjectModule()), while the module's own
        // code (e.g. qore_aot_module_delete()) identifies its state by the feature name
        const char* old_ctx_name = set_module_context_name(feature.c_str());
        if (module_delete) {
            module_delete();
        }
        // the module's namespace with static storage duration is released now, during qore_cleanup() and before the
        // types are freed, and not by its C++ static destructor; exceptions raised by destructors are reported here
        if (module_ns) {
            ExceptionSink xsink;
            try {
                module_ns->purge(&xsink);
            } catch (const std::exception& e) {
                // a destructor cannot throw (for example std::bad_alloc while purging); whatever was not released is
                // released by the C++ static destructor of the namespace
                qore_stderr_printf("module '%s': the module's namespace could not be released: %s\n", name.c_str(),
                    e.what());
            } catch (...) {
                qore_stderr_printf("module '%s': the module's namespace could not be released\n", name.c_str());
            }
        }
        set_module_context_name(old_ctx_name);
        // we do not close binary modules because we may have thread local data that needs to be
        // destroyed when exit() is called
    }

    DLLLOCAL unsigned getAPIMajor() const {
        return api_major;
    }

    DLLLOCAL unsigned getAPIMinor() const {
        return api_minor;
    }

    DLLLOCAL virtual bool isBuiltin() const override {
        return true;
    }

    DLLLOCAL virtual bool isUser() const override {
        return false;
    }

    DLLLOCAL QoreHashNode* getHash(bool with_filename = true) const override;

    DLLLOCAL int64 getEnforcedDomains() const override {
        return enforced_dom;
    }

    //! records the restriction classes that the module declared in its init function (qore#7832)
    DLLLOCAL void setEnforcedDomains(int64 dom) {
        enforced_dom = dom;
    }

    DLLLOCAL const void* getPtr() const {
        return dlptr;
    }

    //! Returns the modules that this module requires (qore_module_dependencies), which are loaded before it
    DLLLOCAL const std::vector<std::string>& getDependencies() const {
        return dependencies;
    }

    //! Returns true if this module is a user module compiled to a binary module with qcc (an AOT module)
    /** A binary module that is not an AOT module is a native binary module: its code can own Programs, which it
        deletes when it is deleted (see QoreModuleManager::cleanup())
    */
    DLLLOCAL bool isAot() const {
        return aot;
    }

    DLLLOCAL virtual void issueModuleCmd(const QoreProgramLocation* loc, const QoreString& cmd, ExceptionSink* xsink)
        override;

protected:
    unsigned api_major, api_minor;
    qore_module_init_t module_init;
    qore_module_ns_init_t module_ns_init;
    qore_module_delete_t module_delete;
    qore_module_parse_cmd_t module_parse_cmd;
    //! true if the parse command handler honors the restrictions of the code that issues a command (see
    //! QoreModuleInfo::cmd_caller_aware)
    bool cmd_caller_aware;
    //! the restriction classes that the module declared in its init function (qore_module_declare_enforced_domains(),
    //! qore#7832); set once before the module is registered
    int64 enforced_dom = 0;
    //! The sink outlives its metadata holder, including constructor failure cleanup.
    ExceptionSink info_xsink;
    ReferenceHolder<QoreHashNode> info;
    const void* dlptr;
    //! the feature name the module was initialized with; unlike QoreAbstractModule::name, it is never renamed
    const QoreString feature;
    //! the modules that this module requires
    const std::vector<std::string> dependencies;
    //! true for an AOT module
    const bool aot;
    //! the module's namespace with static storage duration (QoreModuleInfo::ns), purged when the module is deleted
    QoreNamespace* const module_ns;

    DLLLOCAL virtual void addToProgramImpl(QoreProgram* pgm, ExceptionSink& xsink) const override;

public:
    //! Returns the module's namespace with static storage duration (QoreModuleInfo::ns), or nullptr if it has none
    /** The namespace from which the module's classes are copied into each Program: a class found in it has the
        class ID of the module's class in every Program, and no Program's own declarations change what is found in it
    */
    DLLLOCAL const QoreNamespace* getModuleNamespace() const {
        return module_ns;
    }
};

class QoreUserModule : public QoreAbstractModule {
public:
    DLLLOCAL QoreUserModule(QoreProgram* p, const char* cwd, const char* fn, const char* n, unsigned load_opt,
            int warning_mask = QP_WARN_MODULES, const char* path = nullptr)
            : QoreAbstractModule(cwd, fn, n, load_opt, path), pgm(p) {
        //printd(5, "QoreUserModule::QoreUserModule() this: %p name: %s\n", this, name.c_str());
    }

    DLLLOCAL virtual ~QoreUserModule();

    DLLLOCAL QoreProgram* getProgram() const {
        return pgm;
    }

    DLLLOCAL QoreProgram* getModuleProgram() const override {
        return pgm;
    }

    DLLLOCAL void set(const char* d, const char* v, const char* a, const char* u, const QoreString& l,
            AbstractQoreNode* dl) {
        QoreAbstractModule::set(d, v, a, u, l);
        del = dl;
    }

    DLLLOCAL void setInitClosure(QoreValue v) {
        init_c.discard(nullptr);
        init_c = v;
    }

    DLLLOCAL QoreValue refInitClosure() const {
        return init_c.refSelf();
    }

    //! returns a reference to the del closure (a closure or a call reference), if the module has one
    /** For the AOT compilation of the local modules that a script embeds; the module still owns its reference
    */
    DLLLOCAL QoreValue refDelClosure() const {
        return del ? QoreValue(del->refSelf()) : QoreValue();
    }

    DLLLOCAL virtual bool isBuiltin() const override {
        return false;
    }

    DLLLOCAL virtual bool isUser() const override {
        return true;
    }

    DLLLOCAL virtual QoreHashNode* getHash(bool with_filename = true) const override {
        return getHashIntern(with_filename);
    }

    DLLLOCAL virtual void issueModuleCmd(const QoreProgramLocation* loc, const QoreString& cmd,
            ExceptionSink* xsink) override {
        if (xsink) {
            xsink->raiseException(*loc, "PARSE-COMMAND-ERROR", QoreValue(), "module '%s' loaded from '%s' is a user "
                "module; only builtin modules can support parse commands", qore_msg_text(name.c_str()).c_str(),
                qore_msg_path(filename.c_str()).c_str());
        }
    }

    //! Run the module deletion callback if it has not yet been called
    /** Safe to call multiple times; only runs the callback once.
        Called by QoreModuleManager::delUser() Phase 0 to ensure del callbacks
        execute while all module programs (and their TypeInfos) are still alive.
    */
    DLLLOCAL void runDelCallback(ExceptionSink& xsink);

protected:
    //! Module logic / namespace container
    QoreProgram* pgm;

    QoreValue init_c{}; // retained for AOT compilation of embedded local modules
    AbstractQoreNode* del = nullptr; // deletion closure / call reference

    DLLLOCAL virtual void addToProgramImpl(QoreProgram* pgm, ExceptionSink& xsink) const override;
};

class QoreModuleNameContextHelper {
public:
    DLLLOCAL QoreModuleNameContextHelper(const char* name) : old_name(set_module_context_name(name)) {
    }

    DLLLOCAL ~QoreModuleNameContextHelper() {
        set_module_context_name(old_name);
    }

protected:
    const char* old_name;
};

//! How a user module definition context records and rolls back the dependency records of its module (#5953)
enum QoreModuleRecordLock : unsigned char {
    //! the module manager's mutex is held when the context is opened and when it is closed
    QMRL_HELD,
    //! the mutex is not held: the context locks it to record the registration and to roll it back; used by the AOT
    //! compile functions, whose module is parsed but never registered.  The name is reserved in the module load map
    //! while the module is parsed, as the module loader reserves the name of a module that it loads: a request for
    //! the module in its own source, or in the source of a module that it requires (a require cycle), is then
    //! satisfied by the module being compiled instead of loading its source a second time, and a load of the name
    //! in another thread waits for the compilation to end, as for a load in progress; a compilation of a name that
    //! another thread is loading fails: the context raises \c LOAD-MODULE-ERROR, and the compile functions parse
    //! nothing (#7808)
    QMRL_LOCK,
    //! the context of a binary module: the source of an AOT module initialized with the legacy entry point
    //! qore_aot_module_init(), which runs without the mutex, locked as with QMRL_LOCK.  No user module dependency is
    //! recorded under the name of a binary module (see QoreModuleManager::isUserModuleContext()), only the binary
    //! modules that it requires; those are released if the initialization fails.  Its success is recorded with
    //! setRegistered() before the module is registered: a failure of the registration then leaves records under a
    //! name that is not registered, which delUser() and cleanup() ignore
    QMRL_BINARY,
};

class QoreUserModuleDefContextHelper : public QoreModuleDefContextHelper {
public:
    //! Opens the module definition context of the user module \a name
    /** @param rlock how the dependency records are reached; see QoreModuleRecordLock
    */
    DLLLOCAL QoreUserModuleDefContextHelper(const char* name, const char* path, QoreProgram* p, ExceptionSink& xs,
            QoreModuleRecordLock rlock);

    //! Closes the module definition context
    /** Unless the module was registered (see setRegistered()), the dependency registrations that its load made are
        rolled back.  This does not depend on an exception being pending when the context closes: a caller can handle
        the exception of a failed load first, and a module parsed only to be compiled is never registered (#5953).
    */
    DLLLOCAL ~QoreUserModuleDefContextHelper() {
        set_module_context_name(old_name);
        set_module_context_path(old_path);

        if (name_reserved) {
            QMM.releaseCompiledModuleName(mod_name);
        }

        if (!registered && !dup) {
            if (rlock == QMRL_HELD) {
                QMM.rollbackUserModuleDependency(saved_reg);
            } else {
                QMM.rollbackUserModuleDependencyLocked(saved_reg);
            }
        }
    }

    //! Returns true if this is the context of a binary module (QMRL_BINARY), whose user module dependencies are not
    //! recorded
    DLLLOCAL bool isBinaryModuleContext() const {
        return rlock == QMRL_BINARY;
    }

    //! Marks the module as registered: the dependency registrations that its load made are kept
    DLLLOCAL void setRegistered() {
        registered = true;
    }

    DLLLOCAL void setDuplicate() {
        assert(!dup);
        dup = true;
    }

    //! Returns the name of the user module being defined
    DLLLOCAL const char* getModuleName() const {
        return mod_name;
    }

    //! Declares the name of the module at \a loc, the location of the module declaration, and opens its header
    /** A module is declared once: a second declaration in the parse of the module (in the same file, another file of
        a separated module or an included file) raises a parse error at its own location (qore#7794); the module
        keeps the name of the first declaration, and the header is not opened again.
    */
    DLLLOCAL void setNameInit(const QoreProgramLocation* loc, const char* name);

    //! applies the declared domains to the module's Program and lifts them from the header's own restrictions
    DLLLOCAL virtual int64 applyDomains(int64 dom) override;

    DLLLOCAL virtual const QoreProgram* getDefinitionProgram() const override;

    DLLLOCAL void close();

protected:
    //! the name of the user module being defined
    const char* mod_name;
    const char* old_name;
    const char* old_path;

    qore_program_private* pgm;
    //! the restrictions that the header adds for its own code, which the code before it does not have
    QoreParseOptions header_po;
    //! the scoped options of the header's code, which end with the header (see close())
    ParseOptionsOverlayFrame header_frame{ParseOptionsOverlayFrame::MODULE_HEADER};
    //! the location of the module declaration once the module is declared (see setNameInit())
    const QoreProgramLocation* name_loc = nullptr;

    ExceptionSink& xsink;
    bool dup;
    //! how the dependency records are reached
    QoreModuleRecordLock rlock;
    //! true if the module was registered and keeps the dependency registrations of its load
    bool registered = false;
    //! true if the context reserved the module's name in the module load map (QMRL_LOCK), which it releases when it
    //! closes
    bool name_reserved = false;
    //! the registration of the module name when its load began: a module being reloaded is still registered
    QoreUserModuleRegistration saved_reg;
};

//! marks a module as having its child modules attached in the current thread
/** the module manager mutex must be held for the lifetime of this object except while a child module is
    being loaded; on destruction any thread waiting for the attach to complete is woken
*/
class ChildAttachHelper {
public:
    DLLLOCAL ChildAttachHelper(QoreAbstractModule& mi, const std::string& name);
    DLLLOCAL ~ChildAttachHelper();

private:
    QoreAbstractModule& mi;
    const std::string name;

    // not implemented
    ChildAttachHelper(const ChildAttachHelper&) = delete;
    ChildAttachHelper& operator=(const ChildAttachHelper&) = delete;
};

//! Destroys what a holder of an unregistered user module or of its Program owns without the module manager mutex
/** Destroying a module's Program runs the program cleanup callbacks registered by binary modules (see
    qore_register_program_cleanup_callback()), which can take locks of their own that are also held while calling the
    module manager: the jni module holds its module namespace cache lock while it calls ModuleManager::getModuleHash(),
    and its cleanup callback takes that lock.  Destroying a module that failed to load with the mutex held made a
    lock-order inversion that deadlocked both threads and, behind them, every thread that loaded a module.

    The current thread must hold the mutex when this object is destroyed, as it does in the module loaders, which
    loadModuleIntern() calls with the mutex held (it waits on module_load_cond with it).  The loaders already release
    the mutex while a module is parsed and initialized (see ModuleLoadMapHelper), so their callers do not rely on it
    being held for the whole load.  Declare it after the holder, so that it is destroyed first.
*/
template <typename T>
class UnlockedModuleProgramRelease {
public:
    DLLLOCAL UnlockedModuleProgramRelease(T& holder) : holder(holder) {
    }

    DLLLOCAL ~UnlockedModuleProgramRelease() {
        if (holder) {
            // the mutex must be held here; in a debug build releasing it without holding it fails an assertion (see
            // QoreModuleManager::mutex)
            AutoUnlocker au(QMM.mutex);
            holder = nullptr;
        }
    }

private:
    T& holder;

    UnlockedModuleProgramRelease(const UnlockedModuleProgramRelease&) = delete;
    UnlockedModuleProgramRelease& operator=(const UnlockedModuleProgramRelease&) = delete;
};

class ModuleLoadMapHelper {
public:
    // reserves \a feature in module_load_map as MLS_INITIALIZING(this thread); on destruction the
    // reservation transitions to MLS_FAILED (capturing the pending exception) if \a xsink holds an
    // exception, otherwise MLS_LOADED.  Every failure path in the module loader sets \a xsink before
    // the reservation is released, so the terminal state is inferred rather than signalled explicitly.
    DLLLOCAL ModuleLoadMapHelper(const char* feature, ExceptionSink& xsink, bool unlock_now = true);
    DLLLOCAL ~ModuleLoadMapHelper();

    DLLLOCAL void unlock();
    DLLLOCAL void lock();

private:
    QoreModuleManager::module_load_map_t::iterator i;
    ExceptionSink& xsink;
    bool unlocked;
};

#endif
