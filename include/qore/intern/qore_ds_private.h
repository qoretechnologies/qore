/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_ds_private.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    The Datasource class provides the low-level interface to Qore DBI drivers.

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

#ifndef _QORE_DS_PRIVATE_H

#define _QORE_DS_PRIVATE_H

#include "qore/intern/QoreDsConnectionName.h"
#include "qore/intern/qore_dbi_private.h"
#include "qore/intern/QoreSQLStatement.h"
#include "qore/intern/DatasourceStatementHelper.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/DbiForkRegistry.h"
#include "qore/intern/QoreForkHandlers.h"

#include <qore/ModuleManager.h>

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QoreSandboxManager;

#ifndef _Q_WINDOWS
//! applies the rules of a sandbox for connecting to (or binding) a UNIX socket path (see QoreSocket.cpp)
/** @return 0 if allowed, -1 if denied (an exception is raised)
*/
DLLLOCAL int qore_socket_check_unix_sandbox_rules(QoreSandboxManager& sm, const char* path, bool bind,
        ExceptionSink* xsink,
        const char* canon = nullptr);
#endif

//! the sandboxes that restrict a connection, each once, with a reference to each (qore#5747)
class QoreDsRestrictingManagers {
public:
    DLLLOCAL QoreDsRestrictingManagers() = default;

    DLLLOCAL ~QoreDsRestrictingManagers();

    //! adds a manager; takes the reference given, which is released at once if the manager is already in the list
    DLLLOCAL void add(QoreSandboxManager* sm);

    DLLLOCAL bool empty() const {
        return managers.empty();
    }

    DLLLOCAL const std::vector<QoreSandboxManager*>& get() const {
        return managers;
    }

    QoreDsRestrictingManagers(const QoreDsRestrictingManagers&) = delete;
    QoreDsRestrictingManagers& operator=(const QoreDsRestrictingManagers&) = delete;

private:
    std::vector<QoreSandboxManager*> managers;
};
class HashMember;

typedef std::set<QoreSQLStatement*> stmt_set_t;
typedef std::vector<std::pair<std::string, const QoreTypeInfo*>> qore_dbi_typed_result_members_t;

//! The code that set an option of a datasource: whoever configures a datasource decides what its options may do
/** A driver applies the options of a datasource when a connection is opened (Datasource::getConnectOptions()), which
    can happen much later than the options were set, on another thread and for other code: a DatasourcePool opens a
    connection on the thread that first needs it, and trusted code can open a datasource that sandboxed code built.
    The restrictions and the filesystem policy of the code that set an option are therefore recorded with the option
    when it is set (Datasource::setOption(), the options of a Datasource constructor or of a connection string), and
    a DatasourcePool records those of the code that created it for every connection that it creates.  Copies of a
    datasource keep the records of the options that they copy.  A driver reads them with
    Datasource::getOptionRestrictions() and Datasource::getOptionPolicyManagerRef() (qore#5741).

    The same record is kept for the code that chose the connection of a datasource (qore#6142): its creators and the
    setter of each connection value (the user name, password, database name, host name and port); a driver reads them
    with Datasource::getConnectChoosers() and Datasource::addOptionChooser().  For that, it also records whether the
    code could use uncontrolled APIs (allowsUncontrolledApis()), and the functional domains that the code that it acted
    for was restricted from (getCallerDomainRestrictions(), qore#7910).

    A record also gives the raw datasource policy of the code (allowsRawDatasources(), qore#8320): whether it may choose
    the connection target itself.  A record made while a datasource is created for another code's choice (a creator
    snapshot, a creator proof) takes that code's functional domains and raw-policy manager from the record of the
    code that chose (its \c chooser source), and keeps the running code's restrictions and policy manager, which the
    network and filesystem checks of the destinations use.  A record of the code that copies a datasource is a
    copier record (isCopier()): it counts for the destinations, but not for the raw check, as a copy repeats the target
    of its original.

    The object is immutable after construction, so it is shared by the copies of a datasource and by the connections
    of a pool, also across threads.
*/
class qore_ds_option_setter {
public:
    //! records the code running on the current thread
    /** The restrictions are those that QoreModuleCommandRestrictions::getCallerRestrictions() gives the calling code,
        and the policy manager is the one that a filesystem policy check of the calling code uses
        (QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)).  On a thread without Qore thread data (C++ code
        that creates or configures a datasource there), no Qore code is calling: the record is unrestricted, with no
        policy manager
    */
    DLLLOCAL qore_ds_option_setter() : qore_ds_option_setter(nullptr, false) {
    }

    //! records the code running on the current thread for the choice of \a source, as a copier if \a copier is true
    /** With \a source, the record has the functional domains and the raw-policy manager of \a source (qore#8320); its
        restrictions and policy manager are the running code's
    */
    DLLLOCAL qore_ds_option_setter(const qore_ds_option_setter* source, bool copier);
    DLLLOCAL ~qore_ds_option_setter();

    //! returns the restrictions of the code that set the option
    DLLLOCAL const QoreModuleCommandRestrictions& getRestrictions() const {
        return restrictions;
    }

    //! returns the functional domains that the code that the setter acted for was restricted from (qore#7910)
    /** qore_get_caller_restricted_domains() when the record was made: unlike getRestrictions(), which gives library
        module code no parse options, the restrictions of the code that library code acts for, so that a datasource
        that a library module creates from a value that a restricted caller gives is judged by the caller's domains
    */
    DLLLOCAL const QoreParseOptions& getCallerDomainRestrictions() const {
        return caller_domains;
    }

    //! returns a new reference to the filesystem policy manager of the code that set the option, or nullptr
    DLLLOCAL QoreSandboxManager* getPolicyManagerRef() const;

    //! returns true if the code may use uncontrolled APIs now (qore#6142)
    /** With a policy manager, its current QoreSandboxManager::getUncontrolledApiPolicy(), so that a host that changes
        the policy later is honored in both directions; without one (no sandbox policy governed the code, or it ran
        under a trusted barrier), the value captured when the record was made: true, unless a context that the code
        reached refused them, as for sandboxed code that no manager governs and that is restricted from a domain that
        they do not enforce (qore#8947, qore#9621)
    */
    DLLLOCAL bool allowsUncontrolledApis() const;

    //! returns qore_sandbox_allows_uncontrolled_apis() with the \c Policy purpose as it was when the record was made
    DLLLOCAL bool getCapturedAllowsUncontrolledApis() const {
        return allows_uncontrolled;
    }

    //! returns true if the code may choose the connection target of a datasource now (qore#8320)
    /** False if the code that the record acted for was restricted from the \c DATABASE domain; otherwise, with a
        raw-policy manager, read now, so that a host that changes the policy later is honored in both directions: its
        setting (QoreSandboxManager::getRawDatasourcePolicySetting()), or its effective policy
        (QoreSandboxManager::getRawDatasourcePolicy()) if the code was restricted from no class of
        @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS (its parse options and those of the code that it acted for, in
        the domains of the record: qore#7832); without one, the value captured when the record was made: true
        if no sandbox policy governed the code, otherwise the decision of the walk then (the raw-policy lookup could
        not allocate)
    */
    DLLLOCAL bool allowsRawDatasources() const;

    //! returns true if the record is the code that copied a datasource, which does not choose its target (qore#8320)
    DLLLOCAL bool isCopier() const {
        return copier;
    }

    //! returns true if this record and \a o always give the same results (qore#6142)
    /** The same policy manager (the policy is read from it when a connection is made), the same captured bit and the
        same restrictions: one of them can stand for both, so that the creators of copies of copies stay bounded by
        the distinct code involved
    */
    DLLLOCAL bool isEquivalent(const qore_ds_option_setter& o) const {
        return this == &o || (policy == o.policy && allows_uncontrolled == o.allows_uncontrolled
            && raw_policy == o.raw_policy && allows_raw == o.allows_raw && copier == o.copier
            && restrictions.isSandboxed() == o.restrictions.isSandboxed()
            && restrictions.getParseOptions() == o.restrictions.getParseOptions()
            && caller_domains == o.caller_domains);
    }

    //! returns a record of the code running on the current thread
    /** With \a source, for the choice of the code of \a source (see qore_ds_option_setter(const qore_ds_option_setter*,
        bool))
    */
    DLLLOCAL static std::shared_ptr<const qore_ds_option_setter> getCaller(
            const qore_ds_option_setter* source = nullptr) {
        return std::make_shared<const qore_ds_option_setter>(source, false);
    }

    //! returns a copier record of the code running on the current thread (qore#8320)
    DLLLOCAL static std::shared_ptr<const qore_ds_option_setter> getCopier() {
        return std::make_shared<const qore_ds_option_setter>(nullptr, true);
    }

    qore_ds_option_setter(const qore_ds_option_setter&) = delete;
    qore_ds_option_setter& operator=(const qore_ds_option_setter&) = delete;

private:
    //! the restrictions of the code that set the option
    const QoreModuleCommandRestrictions restrictions;
    //! the functional domains that the code that the setter acted for was restricted from (qore#7910)
    const QoreParseOptions caller_domains;
    //! qore_sandbox_allows_uncontrolled_apis() with the \c Policy purpose of the code when the record was made
    /** Declared before \c policy: \c policy is a raw reference that only the destructor releases, which does not run
        if a later member initializer throws, so no initializer that can fail follows it
    */
    const bool allows_uncontrolled;
    //! qore_sandbox_allows_raw_datasources() with the \c Policy purpose when the record was made, or that of the
    //! chooser source (qore#8320)
    const bool allows_raw;
    //! true for the record of the code that copied a datasource (qore#8320)
    const bool copier;
    //! the policy manager (referenced) of the code that set the option, or nullptr if no sandbox policy governed it
    QoreSandboxManager* const policy;
    //! the manager (referenced) whose raw datasource policy applies (qore#8320): \c policy without the confinements
    //! of the calls on the thread (qore#7832, qore_find_thread_sandbox_raw_policy_manager_ref()), or that of the
    //! chooser source; nullptr if no sandbox policy governed the code or the lookup could not allocate
    QoreSandboxManager* const raw_policy;
};

//! a record of the code that chose a part of the connection of a datasource; see qore_ds_option_setter
typedef std::shared_ptr<const qore_ds_option_setter> qore_ds_setter_t;

//! the creators of a datasource (qore#6142)
/** Copy-on-write: a vector is never changed once it is shared, so that a reader copies the pointer only; a change
    builds a new vector and replaces the pointer.  It has at least one entry and no two equivalent entries
    (qore_ds_option_setter::isEquivalent())
*/
typedef std::shared_ptr<const std::vector<qore_ds_setter_t>> qore_ds_creators_t;

//! returns the creators with the single entry \a creator
DLLLOCAL qore_ds_creators_t qore_ds_make_creators(const qore_ds_setter_t& creator);

//! returns the union of \a a and the creators \a b, \a a first, without a record equivalent to one before it
//! (qore_ds_option_setter::isEquivalent())
DLLLOCAL qore_ds_creators_t qore_ds_merge_creators(const qore_ds_setter_t& a, const qore_ds_creators_t& b);

//! returns the union of the creators \a a and \a b, \a a first, without a record equivalent to one before it; \a a
//! itself if each entry of \a b is equivalent to one of \a a
DLLLOCAL qore_ds_creators_t qore_ds_merge_creators(const qore_ds_creators_t& a, const qore_ds_creators_t& b);

//! the connection parameters of a datasource, which choose the destination and the credentials of a connection
/** The encoding is not one: it does not change the destination or the credentials
*/
enum qore_ds_conn_param {
    QDCP_USER,
    QDCP_PASS,
    QDCP_DB,
    QDCP_HOST,
    QDCP_PORT,
    QDCP_COUNT
};

//! the record of a DatasourcePool for a connection that it creates (qore#6142)
struct qore_ds_pool_record {
    //! the creators of the pool, which are the creators of each of its connections
    qore_ds_creators_t creators;
    //! the code that created the pool: the setter of every value and option of its connections
    qore_ds_setter_t setter;
};

//! the setters of the options of a datasource: option name -> setter
/** the comparator is transparent, so that an option is found by its C string without a copy
*/
typedef std::map<std::string, std::shared_ptr<const qore_ds_option_setter>, std::less<>>
    qore_ds_option_setter_map_t;

//! a consistent copy of the options of a datasource and of the code that set them, for a copy of the datasource
/** Each value is the one that its recorded setter set (see qore_ds_private::getOptionSnapshot()); the object owns the
    reference to the option hash until it is released to the copy
*/
class qore_ds_option_snapshot {
public:
    //! takes ownership of the reference to \a opt
    DLLLOCAL qore_ds_option_snapshot(QoreHashNode* opt, qore_ds_option_setter_map_t&& setters) noexcept
            : opt(opt), setters(std::move(setters)) {
        assert(opt);
    }

    DLLLOCAL qore_ds_option_snapshot(qore_ds_option_snapshot&& old) noexcept
            : opt(old.opt), setters(std::move(old.setters)) {
        old.opt = nullptr;
    }

    DLLLOCAL ~qore_ds_option_snapshot();

    //! releases the reference to the options to the caller
    DLLLOCAL QoreHashNode* releaseOptions() noexcept {
        QoreHashNode* rv = opt;
        opt = nullptr;
        return rv;
    }

    //! returns the setters of the options, for the caller to take
    DLLLOCAL qore_ds_option_setter_map_t& getSetters() noexcept {
        return setters;
    }

    qore_ds_option_snapshot(const qore_ds_option_snapshot&) = delete;
    qore_ds_option_snapshot& operator=(const qore_ds_option_snapshot&) = delete;
    qore_ds_option_snapshot& operator=(qore_ds_option_snapshot&&) = delete;

private:
    //! the options (referenced), or nullptr once released
    QoreHashNode* opt;
    //! the code that set each option in \c opt, if it is known, and the code that removed or disabled another option
    qore_ds_option_setter_map_t setters;
};

//! a lock of qore_ds_private::m; debug builds count the sections of the thread that hold one (qore#6142)
/** \c m is not a leaf lock: the statement close and free paths (qore_ds_private::transactionDone(),
    qore_ds_private::closeOrphans()) call the driver with it held.  The sections that guard the pending connection
    values (qore_ds_pending_params) are leaves, and their entry points take \c m with the \c Leaf tag, which asserts in
    a debug build that the thread holds no \c m already: \c QoreThreadLock is not recursive, so such a call would
    deadlock (see the DBI driver rules in 70_qore_modules.doxygen)
*/
class QoreDsLock : public AutoLocker {
public:
    //! the tag of a leaf section of an entry point that must not be called with an \c m held
    enum LeafTag { Leaf };

    //! takes the lock
    DLLLOCAL explicit QoreDsLock(QoreThreadLock& l) : AutoLocker(l) {
        dbgEnter();
    }

    //! takes the lock for a leaf section; asserts in a debug build that the thread holds no qore_ds_private::m
    DLLLOCAL QoreDsLock(QoreThreadLock& l, LeafTag) : AutoLocker(checkLeaf(l)) {
        dbgEnter();
    }

    DLLLOCAL ~QoreDsLock() {
        dbgLeave();
    }

    //! returns true if this object holds \a l
    DLLLOCAL bool holds(const QoreThreadLock& l) const {
        return lck == &l;
    }

#ifdef DEBUG
    //! returns the number of sections on qore_ds_private::m that the current thread is in (debug builds only)
    DLLLOCAL static int dbgDepth();
#endif

    QoreDsLock(const QoreDsLock&) = delete;
    QoreDsLock& operator=(const QoreDsLock&) = delete;

private:
#ifdef DEBUG
    DLLLOCAL static QoreThreadLock& checkLeaf(QoreThreadLock& l);
    DLLLOCAL static void dbgEnter();
    DLLLOCAL static void dbgLeave();
#else
    DLLLOCAL static QoreThreadLock& checkLeaf(QoreThreadLock& l) {
        return l;
    }
    DLLLOCAL static void dbgEnter() {
    }
    DLLLOCAL static void dbgLeave() {
    }
#endif
};

//! the pending connection values of a datasource: the values that the next connection is opened with (qore#6142)
/** They are set by any thread that configures the datasource and read by any thread that copies it or reports its
    configuration, so they are guarded by qore_ds_private::m, which their owner passes to the constructor.  The values
    are private and reachable only through a View or a ConstView, which is constructed from a QoreDsLock that holds
    that lock, so a read or write without the lock does not compile, and a debug build asserts that the lock is the
    right one.

    Every critical section on them is a leaf: it only copies, moves or swaps values (see qore_ds_private).  In a debug
    build, the constructor of a view calls the hook set by setDbgViewHook() with the lock held, so that a test can
    observe every section that reads or writes the values.

    The values in use, which the connection was opened with, are not kept here: they belong to the thread that holds
    the connection (see qore_ds_private::setConnectionValues())
*/
class qore_ds_pending_params {
public:
    //! the pending connection values
    struct Values {
        std::string username,
            password,
            dbname,
            //! the database-specific name of the encoding of the connection
            db_encoding,
            hostname;
        //! the port number (0 = the default port)
        int port = 0;
        //! the code that set each connection parameter (see qore_ds_conn_param), if it is known (qore#6142)
        /** A value and its setter are changed together, so that a reader pairs each value with the code that set it
        */
        qore_ds_setter_t setter[QDCP_COUNT];
    };

    //! creates the object with no values and the creators \a creators, which it takes, guarded by \a m
    DLLLOCAL qore_ds_pending_params(QoreThreadLock& m, qore_ds_creators_t&& creators) noexcept : m(m),
            creators(std::move(creators)) {
    }

    //! creates the object with the values \a v and the creators \a creators, which it takes, guarded by \a m
    DLLLOCAL qore_ds_pending_params(QoreThreadLock& m, Values&& v, qore_ds_creators_t&& creators) noexcept : m(m),
            v(std::move(v)), creators(std::move(creators)) {
    }

    //! read and write access to the values, while \a l holds the lock of the values
    class View {
    public:
        DLLLOCAL View(qore_ds_pending_params& p, const QoreDsLock& l) : v(p.v), c(p.creators) {
            p.dbgCheck(l);
        }

        DLLLOCAL Values& get() const {
            return v;
        }

        //! the creators of the datasource
        DLLLOCAL qore_ds_creators_t& creators() const {
            return c;
        }

        View(const View&) = delete;
        View& operator=(const View&) = delete;

    private:
        Values& v;
        qore_ds_creators_t& c;
    };

    //! read access to the values, while \a l holds the lock of the values
    class ConstView {
    public:
        DLLLOCAL ConstView(const qore_ds_pending_params& p, const QoreDsLock& l) : v(p.v), c(p.creators) {
            p.dbgCheck(l);
        }

        DLLLOCAL const Values& get() const {
            return v;
        }

        //! the creators of the datasource
        DLLLOCAL const qore_ds_creators_t& creators() const {
            return c;
        }

        ConstView(const ConstView&) = delete;
        ConstView& operator=(const ConstView&) = delete;

    private:
        const Values& v;
        const qore_ds_creators_t& c;
    };

#ifdef DEBUG
    //! the hook that the constructor of a view calls with the lock held (unit tests)
    typedef void (*dbg_view_hook_t)(QoreThreadLock& m, void* arg);

    //! sets the hook for the calling thread (DEBUG builds only); nullptr removes it
    DLLLOCAL static void setDbgViewHook(dbg_view_hook_t hook, void* arg);
#endif

    qore_ds_pending_params(const qore_ds_pending_params&) = delete;
    qore_ds_pending_params& operator=(const qore_ds_pending_params&) = delete;

private:
    //! the lock that guards the values
    QoreThreadLock& m;
    //! the values; only reachable through a view
    Values v;
    //! the creators of the datasource (qore#6142); only reachable through a view
    qore_ds_creators_t creators;

#ifdef DEBUG
    //! asserts that \a l holds \c m and calls the hook of the thread, if any
    DLLLOCAL void dbgCheck(const QoreDsLock& l) const;
#else
    DLLLOCAL void dbgCheck(const QoreDsLock& l) const {
    }
#endif
};

//! what a copy of a datasource takes from the original: its options with their setters, and its pending values
/** Read from the original in one critical section on its qore_ds_private::m (see qore_ds_private::getCopySnapshot())
*/
struct qore_ds_copy_snapshot {
    //! the options and the code that set them
    qore_ds_option_snapshot opts;
    //! the pending connection values and their setters
    qore_ds_pending_params::Values pending;
    //! the creators of the copy: the code that copies the datasource and the creators of the original (qore#6142)
    qore_ds_creators_t creators;
};

//! an event of a connection that this thread is reporting to a mutation observer, for the scope of the object
/** The code of the observer runs in the thread that holds the transaction lock or the pool connection, in the middle of
    the call that raised the event (the outer call).  Only the outer call releases what it holds: an action that the
    observer makes on the same object ends without a release, whatever happened to the connection meanwhile, and what
    it leaves to do is recorded in qore_ds_private::observer_end for the end of the outer call.

    The records of a thread are kept in a list on its stack.
*/
class QoreDsObserverCall {
public:
    DLLLOCAL explicit QoreDsObserverCall(const qore_ds_private* ds);

    DLLLOCAL ~QoreDsObserverCall();

    //! returns true if the connection was lost or closed before the event or since
    DLLLOCAL bool isLost() const;

    //! returns true if the connection was lost or closed by the code of the observer
    DLLLOCAL bool isLostInCall() const;

    //! returns true if this thread is in an observer's call for \a ds: an outer call holds the connection
    DLLLOCAL static bool isNested(const qore_ds_private* ds);

    //! returns true if this thread is in an observer's call for \a ds, whose connection has not been lost
    DLLLOCAL static bool isLive(const qore_ds_private* ds);

    QoreDsObserverCall(const QoreDsObserverCall&) = delete;
    QoreDsObserverCall& operator=(const QoreDsObserverCall&) = delete;

private:
    const qore_ds_private* ds;
    QoreDsObserverCall* prev;
    //! qore_ds_private::conn_seq when the event was raised
    unsigned conn_seq;
    //! true if the connection had been lost when the event was raised
    bool lost;
};

struct qore_ds_private : public QoreDbiForkObject {
    // mutex
    mutable QoreThreadLock m;

    Datasource* ds;

    //! the name of the connection that the datasource was created for, set once (qore#7016)
    QoreDsConnectionName connection_name;

    //! the datasource, or the pool of the connection, for the failed commits of the threads (qore#9799)
    /** set before the connection is used, and not changed afterwards; a copy has an identity of its own
    */
    qore_ds_identity_t identity = std::make_shared<const char>('\0');

    // written only by the thread that holds the connection (the transaction lock of a Datasource, or the connection
    // of a DatasourcePool), and read by other threads as a snapshot (Datasource::isInTransaction(), the destruction
    // of a pool), so it is atomic; relaxed ordering is enough, as the holder always reads its own last write
    std::atomic<bool> in_transaction{false};
    bool active_transaction = false;
    //! A statement held the connection past execution but the server committed it. Its caller can still end
    //! the statement through Datasource::commit() or rollback(). Only the holder of the connection reads this.
    bool autocommit_statement = false;
    // written under the connection's owner/reaper transitions and read by DatasourcePool::getUsageInfo() (qore#9913)
    std::atomic<bool> isopen{false};
    // written with the Datasource's locks held (see ManagedDatasource::setAutoCommit()), but read by any thread: by
    // Datasource::getAutoCommit() and before an action takes the transaction lock, so it is atomic; relaxed ordering
    // is enough, as the value is an independent snapshot
    std::atomic<bool> autocommit{false};
    bool connection_aborted = false;
    bool keep_lock = false;
    //! true while a driver commit call is in progress; used to derive commit ambiguity structurally
    bool commit_in_progress = false;
    //! true while a transaction is rolled back: a connection that is lost then takes nothing that is still wanted
    bool rollback_in_progress = false;
    //! changed whenever the connection is lost or closed; changed and read by the thread that holds the connection
    unsigned conn_seq = 0;

    //! set by the code of a mutation observer: the call that it observes releases the connection when it ends
    /** The connection was lost, or the thread resources were cleaned up or the object was deleted in the observer; a
        transaction that is open then is rolled back; see endObservedAction()
    */
    bool observer_end = false;

    //! true while the execution of a statement is reported whose work is not recorded in active_transaction yet
    bool unrecorded_work = false;

    //! incremented by each commit that succeeds; see dispatchMutationEvent()
    unsigned commits = 0;

    //! set with observer_end if the call that is observed cannot go on with the connection
    /** The connection was lost, also if the code of the observer opened it again: the call is not in its transaction
    */
    bool observer_interrupted = false;

    //! set when the driver reports a lost or aborted connection; flushed at the next core boundary
    bool mutation_conn_lost = false;
    //! true while the driver owns an active native bulk-load protocol session
    bool bulk_load_active = false;
    //! the value of conn_seq when the native bulk load began
    /** A load whose connection was replaced since then is over; see endStaleBulkLoad()
    */
    unsigned bulk_load_conn_seq = 0;
    //! the fork generation of the process that opened the connection (see qore_fork_get_generation()); see
    //! isInherited()
    unsigned open_generation = 0;
    //! why the next action that uses the connection raises \c DATASOURCE-FORK-ERROR, or nullptr
    /** In a child process created with fork(): a transaction of the parent that was given up by an action that did
        not use the connection (see QoreDbiForkCheck::Defer); see raiseForkLostTransaction()
    */
    std::atomic<const char*> fork_lost_tx{nullptr};

    mutable DBIDriver* dsl;
    const QoreEncoding* qorecharset = QCS_DEFAULT;
    void* private_data = nullptr;               // driver private data per connection

    //! the pending connection values, guarded by \c m (qore#6142)
    /** Declared before \c opt: the copy constructor moves them out of its snapshot, which cannot fail, before the raw
        reference to the options is taken
    */
    qore_ds_pending_params pending;

    // the connection values in use, copied from the pending values when the connection is opened
    // (setConnectionValues()); written and read without a lock by the thread that holds the connection, which is the
    // only writer; another thread reads them only with the lock that the writer holds (the ds_lock of a
    // ManagedDatasource)
    std::string username,
        password,
        db_encoding,   // database-specific name for the encoding for the connection
        dbname,
        hostname;
    int port = 0; // port number (0 = default port)
    //! the code that set each connection value in use (see qore_ds_conn_param), if it is known (qore#6142)
    /** Copied from the pending setters with the values (setConnectionValues()), and written and read like the values
        in use: by the thread that holds the connection
    */
    qore_ds_setter_t param_setter[QDCP_COUNT];
    //! the creators of the datasource as they were when the values in use were copied (qore#5747)
    /** Copied from the pending values with the values in use and their setters, in the same section
        (setConnectionValues()), so that the code that chose a connection is read from the snapshot that the
        connection is opened with; written and read like the values in use: by the thread that holds the connection
    */
    qore_ds_creators_t conn_creators;

    //! the record of the code that a datasource being created is chosen by, or nullptr (qore#8320)
    /** Set only while the datasource is created and not shared (Datasource::clearChooserSource()): the records that
        the creation makes take their domains and raw policy from it (makeSetter())
    */
    std::shared_ptr<const qore_ds_option_setter> chooser_source;

    //! the destinations of the open connection as they were checked against the sandbox, or nullptr (qore#5747)
    /** Set by checkConnectTargets() before the driver connects, for a connection chosen by code that a sandbox
        restricting network or filesystem access governed, and kept while the connection is open, so that the driver
        also reconnects to the checked destinations only; written and read by the thread that holds the connection
    */
    QoreListNode* checked_targets = nullptr;

    // options per connection
    QoreHashNode* opt;
    //! the code that set each option in \c opt, if it is known (qore#5741); see qore_ds_option_setter
    /** In a copy, also the code that removed or disabled an option that is not in \c opt then.

        Protected by \c m; an option's value in \c opt and its setter here are changed together with \c m held
        (commitOption()), so that a copy of the datasource made by another thread pairs each value with the code that
        set it (getOptionSnapshot())
    */
    qore_ds_option_setter_map_t opt_setters;
    //! the option that setOption() is giving to the driver of an open connection, while the driver is called
    /** Protected by \c m; meaningful only while \c pending_opt_setter is set.  An option is set by one thread at a
        time (the thread that configures the datasource, or holds its locks)
    */
    std::string pending_opt_name;
    //! the code that is setting \c pending_opt_name: the driver judges the value by it (getOptionSetter())
    /** Protected by \c m.  It is not the setter of a value that the datasource keeps until the driver accepts the
        value, so a copy of the datasource made meanwhile does not see it (getOptionSnapshot())
    */
    std::shared_ptr<const qore_ds_option_setter> pending_opt_setter;
    //! the option whose entry in \c opt prepareOption() created and that has no value yet, while it is being set
    /** Protected by \c m; meaningful only while \c placeholder_opt is set.  The entry is not an option value: a
        connection opened meanwhile does not apply it (qore_ds_is_option_placeholder())
    */
    std::string placeholder_opt_name;
    //! true while \c placeholder_opt_name names an entry that prepareOption() created
    bool placeholder_opt = false;
    //! the number of connections being opened with the stored options (QoreDsApplyStoredOptionsHelper)
    /** Protected by \c m.  While it is not 0, getOptionSetter() reports the stored setters: the values given to the
        connection are the stored ones, not the value that is being set
    */
    int applying_stored_options = 0;
    // DBI event queue
    //! leaf lock protecting event_queue and event_arg for ManagedDatasource::getValuesForCheck() (qore#6948, #8061);
    //! never held across DB I/O or callbacks
    mutable QoreThreadLock values_m;
    Queue* event_queue = nullptr;
    // DBI Event queue argument
    QoreValue event_arg{};

    // mutation observer context, shared with the owning pool if any; nullptr = unmonitored
    /** Atomic because an observer can be registered on a DatasourcePool or a ManagedDatasource
        while other threads are executing statements on connections that already exist: the
        registration runs under the pool or datasource lock, but statement execution does not hold
        that lock, so readers are not serialized against the store.  See
        design/datasource-mutation-observer.md.

        The pointer is only ever replaced while it is null (lazy creation, and inheritance by a
        connection that has not yet been handed out), so a reader that observes a non-null value
        always observes a live, fully-constructed, already-referenced context.
    */
    std::atomic<SqlMutationContext*> mutation_ctx{nullptr};
    // transaction identity assigned when the first observer event of a transaction is delivered
    std::string tx_id;
    // event sequence within the current transaction
    int64 tx_seq = 0;
    // declared size in bytes of the bounded stream in progress; -1 = no stream in progress
    int64 stream_declared_bytes = -1;
    //! set when a bounded stream admission point rejected the stream in progress
    /** it distinguishes a stream that the consumer stopped from one that the driver failed, so that
        the terminal stream event can report the exact outcome; see
        design/datasource-mutation-observer.md
    */
    bool stream_rejected = false;
    //! set when the driver has reported the end of a stream that it has completed, until the next statement
    /** An exception that is raised after that, such as one of a mutation observer, does not tell that the statement has
        failed: its work can be stored.
    */
    bool stream_completed = false;

    // interface for the parent class
    DatasourceStatementHelper* dsh;
    //! the type of typed_result_hashdecl_cache
    typedef std::map<std::string, const TypedHashDecl*> typed_result_hashdecl_cache_t;
    //! the typed result hashdecls minted for the connection's result shapes, by shape signature; protected by m
    /** Created with the first hashdecl and destroyed when the cache is cleared (see getTypedResultHashDecl() and
        clearTypedResultHashDeclCache()).  A child process created with fork() gives up the inherited map without any
        operation on it, also for a closed datasource: a thread of the parent can have been changing it when the
        process was copied (between the insertion of a node and the assignment of its hashdecl, or while releasing the
        hashdecls with the connection closed already); see QoreDbiForkContainer
    */
    QoreDbiForkContainer<typed_result_hashdecl_cache_t> typed_result_hashdecl_cache;

    //! returns the autocommit flag; see autocommit
    DLLLOCAL bool getAutoCommit() const {
        return autocommit.load(std::memory_order_relaxed);
    }

    //! sets the autocommit flag; see autocommit
    DLLLOCAL void setAutoCommit(bool b) {
        autocommit.store(b, std::memory_order_relaxed);
    }

    //! returns true if a transaction is in progress on the connection; see in_transaction
    DLLLOCAL bool inTransaction() const {
        return in_transaction.load(std::memory_order_relaxed);
    }

    //! sets the transaction status; called only by the thread that holds the connection
    DLLLOCAL void setInTransaction(bool b) {
        autocommit_statement = false;
        in_transaction.store(b, std::memory_order_relaxed);
    }

    //! creates a datasource with the creators \a creators, which it takes (qore#6142)
    /** \c pending is initialized before \c opt, and it cannot fail; \a creators is allocated by the caller
    */
    DLLLOCAL qore_ds_private(Datasource* n_ds, DBIDriver* ndsl, DatasourceStatementHelper* dsh,
            qore_ds_creators_t&& creators) : ds(n_ds), dsl(ndsl), pending(m, std::move(creators)),
            opt(new QoreHashNode(autoTypeInfo)), dsh(dsh) {
        forkRegister();
    }

    //! copies a datasource with the options, setters and pending values in \a snap, which it takes
    /** The pending values are moved out of \a snap, which cannot fail; the options are released from \a snap by a
        member initializer that cannot fail, and every later one cannot fail either, so that \a snap (a temporary of
        the delegating constructor) frees them if a member before them cannot be created
    */
    DLLLOCAL qore_ds_private(const qore_ds_private& old, Datasource* n_ds, DatasourceStatementHelper* dsh,
            qore_ds_copy_snapshot&& snap) :
            ds(n_ds), connection_name(old.connection_name), autocommit(old.getAutoCommit()), dsl(old.dsl),
            pending(m, std::move(snap.pending), std::move(snap.creators)),
            opt(snap.opts.releaseOptions()),
            opt_setters(std::move(snap.opts.getSetters())),
            event_queue(old.event_queue ? old.event_queue->queueRefSelf() : nullptr),
            event_arg(old.event_arg.refSelf()),
            // a copy (Datasource::copy()) shares the mutation context of the original, which Datasource::copy()
            // creates first: it keeps the original's owner, so the same code controls the observer of both; a new
            // datasource that the caller owns (Datasource::newDatasource()) takes a context of its own that inherits
            // it with inheritMutationContext() (qore#9040)
            mutation_ctx(old.getMutationCtx() ? old.getMutationCtx()->refSelf() : nullptr),
            dsh(dsh) {
    }

    //! copies a datasource; the copy keeps the setters of the options that it copies (qore#5741)
    /** The code that configured the original decides what its options may do, not the code that copies it.  The
        options and their setters are copied first, into an object that owns them until the copy takes them, and the
        copy is registered once it is constructed, so that nothing leaks if a member cannot be created.

        The copy also keeps the setters of the connection values that it copies, and its creators are the calling
        code (the copier) and the creators of the original (qore#6142): a copy is never less restricted than the
        original or the copier.  The copier is recorded before any lock is taken
    */
    DLLLOCAL qore_ds_private(const qore_ds_private& old, Datasource* n_ds, DatasourceStatementHelper* dsh) :
            qore_ds_private(old, n_ds, dsh, old.getCopySnapshot(qore_ds_option_setter::getCopier())) {
        // the object is constructed here, so the destructor (which unregisters it) runs if anything fails
        forkRegister();
    }

    DLLLOCAL ~qore_ds_private() {
        forkUnregister();
        assert(!pending_opt_setter);
        assert(!private_data);
        // an inherited container is not read (see QoreDbiForkContainer)
        assert(stmt_set.emptyOrInherited());
        // the driver data of destroyed statements is closed with the connection
        assert(orphan_stmts.emptyOrInherited());
        clearTypedResultHashDeclCache();
        ExceptionSink xsink;
        clearCheckedTargets();
        if (opt) {
            opt->deref(&xsink);
        }
        event_arg.discard(&xsink);
        if (event_queue) {
            event_queue->deref(&xsink);
        }
        if (SqlMutationContext* ctx = getMutationCtx()) {
            ctx->deref(&xsink);
        }
    }

    //! initializes the lock again in a child process created with fork(); see QoreDbiForkObject
    /** The containers that a thread of the parent can have been changing (the typed result hashdecl cache and the
        statement containers) are marked as inherited without being touched, also for a closed datasource; see
        QoreDbiForkContainer
    */
    DLLLOCAL void forkChild() noexcept override {
        m.reinitAfterFork();
        typed_result_hashdecl_cache.markInherited();
        stmt_set.markInherited();
        orphan_stmts.markInherited();
    }

    //! returns true if the connection is open and was opened by an ancestor of this process
    /** This is a child process created with fork(): the connection's session belongs to the process that opened
        it, which shares its network connection (see abandon())
    */
    DLLLOCAL bool isInherited() const {
        return isopen && open_generation != qore_fork_get_generation();
    }

    //! gives up a connection that an ancestor of this process opened; see isInherited()
    /** The connection's session belongs to the process that opened it, which shares its network connection: the
        driver is not called (no rollback, no statement close, no logoff), so that the parent's session is not
        changed, and the driver data of the connection and of its statements is given up (it is freed when the
        process ends; see qore_dbi_keep_abandoned()).  The statement set and the placeholders of destroyed statements
        are replaced without being traversed, as a thread of the parent can have been changing them when the process
        was copied; the statements drop their inherited driver data themselves (see
        QoreSQLStatement::dropInheritedData()).

        The datasource is closed afterwards, with no transaction in progress.
    */
    DLLLOCAL void abandon();

    //! gives up an inherited connection; a transaction in progress is raised by the next action that uses the
    //! connection (see raiseForkLostTransaction())
    DLLLOCAL void abandonInherited() {
        assert(isInherited());
        if (inTransaction()) {
            setForkLostTransaction(QoreDbiForkReasonTransaction);
        }
        abandon();
    }

    //! records a transaction of the parent that was given up, for the next action that uses the connection
    /** The first reason is kept.
    */
    DLLLOCAL void setForkLostTransaction(const char* reason) {
        const char* none = nullptr;
        fork_lost_tx.compare_exchange_strong(none, reason, std::memory_order_relaxed);
    }

    //! forgets a transaction of the parent that was given up; the connection is closed or destroyed
    DLLLOCAL void clearForkLostTransaction() {
        fork_lost_tx.store(nullptr, std::memory_order_relaxed);
    }

    //! raises \c DATASOURCE-FORK-ERROR once for a transaction of the parent that was given up
    /** @return 0 if no transaction was given up, -1 if an exception was raised
    */
    DLLLOCAL int raiseForkLostTransaction(ExceptionSink* xsink) {
        if (!fork_lost_tx.load(std::memory_order_relaxed)) {
            return 0;
        }
        const char* reason = fork_lost_tx.exchange(nullptr, std::memory_order_relaxed);
        if (!reason) {
            return 0;
        }
        qore_dbi_raise_fork_error(xsink, *ds, reason);
        return -1;
    }

    //! gives up an inherited connection before it is used; see isInherited()
    /** For an action that uses the connection; a ManagedDatasource and a DatasourcePool give up their inherited
        connections before their actions themselves (except for actions that use no connection, which leave it to the
        Datasource method).  An inherited connection is given up, and a new one is opened for the action, unless the
        connection was in a transaction, which belongs to the process that opened it: then \c DATASOURCE-FORK-ERROR
        is raised, as it is for a transaction that an earlier action gave up (see raiseForkLostTransaction()); the
        datasource is closed then, so a later action opens a new connection

        @return 0 if the action can use the connection, -1 if an exception was raised
    */
    DLLLOCAL int forkCheck(ExceptionSink* xsink);

    //! returns the mutation observer context or nullptr; this is the fast-path accessor
    DLLLOCAL SqlMutationContext* getMutationCtx() const {
        return mutation_ctx.load(std::memory_order_acquire);
    }

    //! returns a copy of the pending connection values
    /** The values are copied in one leaf critical section on \c m: the one allocating step under it, bounded by the
        five strings; must not be called with a qore_ds_private::m held (see QoreDsLock)
    */
    DLLLOCAL qore_ds_pending_params::Values getPendingValues() const {
        qore_ds_pending_params::Values rv;
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        rv = v.get();
        return rv;
    }

    //! returns a copy of one pending string value; see getPendingValues()
    DLLLOCAL std::string getPendingString(std::string qore_ds_pending_params::Values::* field) const {
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        return v.get().*field;
    }

    //! returns copies of the pending host name and port, read together in one leaf critical section on \c m
    /** So that a description of the datasource never pairs a host with the port of another (qore#6988); see
        getPendingValues()
    */
    DLLLOCAL void getPendingHostPort(std::string& host, int& port) const {
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        host = v.get().hostname;
        port = v.get().port;
    }

    //! returns the pending port; see getPendingValues()
    DLLLOCAL int getPendingPort() const {
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        return v.get().port;
    }

    //! sets one pending string value that has no setter (the encoding)
    /** The value is created before the lock is taken and swapped in with it held, and the previous value is freed
        after the lock is released, so nothing allocates or frees under \c m
    */
    DLLLOCAL void setPendingString(std::string qore_ds_pending_params::Values::* field, const char* val) {
        // declared before the lock, so that the previous value is freed after it is released
        std::string tmp(val);
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::View v(pending, al);
        (v.get().*field).swap(tmp);
    }

    //! sets a pending connection parameter and the code that set it, together (qore#6142)
    /** The value is created before the lock is taken and swapped in with it held.  \a setter is swapped with the
        previous setter of the parameter, which the caller releases after the lock, as it can hold the last reference
        to a policy manager; the previous value is freed after the lock as well

        @param p the parameter, not QDCP_PORT
        @param val the value
        @param setter the code that set it; receives the previous setter
    */
    DLLLOCAL void setPendingParam(qore_ds_conn_param p, const char* val, qore_ds_setter_t& setter) {
        assert(p != QDCP_PORT && p < QDCP_COUNT);
        // declared before the lock, so that the previous value is freed after it is released
        std::string tmp(val);
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::View v(pending, al);
        (v.get().*getParamField(p)).swap(tmp);
        v.get().setter[p].swap(setter);
    }

    //! sets the pending port and the code that set it, together; see setPendingParam()
    DLLLOCAL void setPendingPort(int port, qore_ds_setter_t& setter) {
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::View v(pending, al);
        v.get().port = port;
        v.get().setter[QDCP_PORT].swap(setter);
    }

    //! returns the member of the pending values that holds the string parameter \a p
    DLLLOCAL static std::string qore_ds_pending_params::Values::* getParamField(qore_ds_conn_param p) {
        switch (p) {
            case QDCP_USER: return &qore_ds_pending_params::Values::username;
            case QDCP_PASS: return &qore_ds_pending_params::Values::password;
            case QDCP_DB: return &qore_ds_pending_params::Values::dbname;
            case QDCP_HOST: return &qore_ds_pending_params::Values::hostname;
            default:
                break;
        }
        assert(false);
        return &qore_ds_pending_params::Values::dbname;
    }

    //! returns a record of the calling code, for the chooser source while the datasource is created (qore#8320)
    DLLLOCAL std::shared_ptr<const qore_ds_option_setter> makeSetter() const {
        return qore_ds_option_setter::getCaller(chooser_source.get());
    }

    //! returns the creators of the datasource
    /** One leaf section that copies a pointer: no allocation, no deref
    */
    DLLLOCAL qore_ds_creators_t getCreators() const {
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        return v.creators();
    }

    //! fills \a c with the creators and the setters of the connection values in use (qore#6142)
    /** Called by the thread that holds the connection, which owns the values in use and their setters; see
        Datasource::getConnectChoosers()

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int getConnectChoosers(QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const;

    //! fills \a c with the creators and the setters of the connection values in use, as the connection uses them
    /** The creators copied with the values in use (\c conn_creators) are used, so that no other section on the
        pending values is taken and the code that chose the connection is read from the snapshot that the connection
        is opened with (qore#5747); before the values in use were first copied, the current creators are used

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int getInUseConnectChoosers(QoreDatasourceConnectChoosers& c, ExceptionSink* xsink) const;

    //! fills \a c with the given creators and the setters of the connection values in use
    DLLLOCAL int getConnectChoosersIntern(const qore_ds_creators_t& cr, QoreDatasourceConnectChoosers& c,
            ExceptionSink* xsink) const;

    //! the part of the connection that a record chose (qore#8320)
    struct ConnectChooserRole {
        //! the creators, the connection values (QDCP_*) or the options
        enum Kind {
            Creator,
            Value,
            Option,
        } kind;
        //! the connection value, for \c Value
        qore_ds_conn_param param;
        //! the option name, for \c Option
        const char* option;
    };

    //! calls \a f with each record of the code that chose the connection and its role, in the order of
    //! getConnectChoosersIntern(), possibly more than once for the same record; can throw std::bad_alloc
    template <typename F>
    DLLLOCAL void visitConnectChoosers(const qore_ds_creators_t& cr, F f) const;

    //! raises \c DATASOURCE-ACCESS-DENIED if code that may not choose a connection target chose the target in use
    //! (qore#8320)
    /** The creators, the setters of the connection values in use and the setters of the destination options, but not
        the copiers (qore_ds_option_setter::isCopier()), which repeat their original's target; each is judged by
        qore_ds_option_setter::allowsRawDatasources(), read now

        @return 0 if the connection may be opened, -1 if an exception was raised
    */
    DLLLOCAL int checkRawDatasourceChoosers(ExceptionSink* xsink) const;

    //! copies the pending connection values of \a other and their setters to this datasource
    /** The values of \a other and its creators are copied with its lock held and then swapped into this datasource
        with this lock held, so the two locks are never held together; the previous values are freed after the lock is
        released.  The creators of this datasource become the union of its own and those of \a other, so that it is
        never less restricted than it was (qore#6142)
    */
    DLLLOCAL void setPendingConnectionValues(const qore_ds_private* other);

    //! copies the pending connection values to the values in use; called by the thread that holds the connection
    /** The pending values and their setters are copied to the values in use in one leaf section on \c m: the strings
        are assigned in place, which reuses their storage (the one bounded allocation that a section on \c m can make),
        and a setter is replaced only if it changed, with the previous one released after the lock, so no record is
        released under it.  Only the thread that holds the connection writes the values in use.  For a
        ManagedDatasource, its \c ds_lock is held by the caller, so that another thread that reads the values in use
        with \c ds_lock held does not race with the change (a debug build asserts it); this function does not take
        \c ds_lock itself, as its callers hold it already
    */
    DLLLOCAL void setConnectionValues() {
        assert(!dsh || dsh->helperHoldsConnectionValuesLock());
        // the previous setters of the values in use and the previous creators, released after the lock
        qore_ds_setter_t old_setters[QDCP_COUNT];
        qore_ds_creators_t old_creators;
        QoreDsLock al(m, QoreDsLock::Leaf);
        qore_ds_pending_params::ConstView v(pending, al);
        const qore_ds_pending_params::Values& p = v.get();
        // a string assignment can fail (bad_alloc) after others succeeded: the open fails then, and the next open
        // copies every value and setter again, so a value in use is never used with the setter of another value
        dbname = p.dbname;
        username = p.username;
        password = p.password;
        hostname = p.hostname;
        db_encoding = p.db_encoding;
        port = p.port;
        for (unsigned i = 0; i < QDCP_COUNT; ++i) {
            if (param_setter[i] != p.setter[i]) {
                old_setters[i] = std::move(param_setter[i]);
                param_setter[i] = p.setter[i];
            }
        }
        // the creators with the values that they chose, for the sandbox check of the connection (qore#5747): a
        // pointer copy, as getCreators() makes
        if (conn_creators != v.creators()) {
            old_creators = std::move(conn_creators);
            conn_creators = v.creators();
        }
    }

    DLLLOCAL void statementExecuted(int rc);

    DLLLOCAL bool serverAutoCommit() const {
        return getAutoCommit() && !inTransaction()
            && (qore_dbi_private::get(*dsl)->getCaps() & DBI_CAP_SERVER_AUTOCOMMIT);
    }

    DLLLOCAL void clearTypedResultHashDeclCache();

    DLLLOCAL const TypedHashDecl* getTypedResultHashDecl(const char* driver_name, const std::string& signature,
            const qore_dbi_typed_result_members_t& members, ExceptionSink* xsink);

    //! sets an option for the datasource and records the code that set it
    /** The option is validated, set on the connection if the datasource is open, and kept to be set on every new
        connection with \a setter as the code that set it.  A value that is refused is not kept, and the previous
        setter of the option stays recorded.

        @param name the option
        @param val the value
        @param setter the code that set the option: the calling code for Datasource::setOption(), the code that
        created a DatasourcePool for the connections of the pool
        @param xsink for the errors of the option

        @return 0 for OK, -1 for an error (exception raised)
    */
    DLLLOCAL int setOption(const char* name, const QoreValue val,
            const std::shared_ptr<const qore_ds_option_setter>& setter, ExceptionSink* xsink);

    //! returns true if \a name is the entry of a new option that is being set and has no value yet
    DLLLOCAL bool isOptionPlaceholder(const char* name) const {
        assert(name);
        QoreDsLock al(m);
        return placeholder_opt && placeholder_opt_name == name;
    }

    //! returns the setter of an option, or an empty pointer if it is not known
    /** While setOption() gives a value to the driver of an open connection, the driver judges it by the code that is
        setting it, so that code is returned for that option, except while a connection is opened with the stored
        options (\c applying_stored_options), which are judged by their stored setters
    */
    DLLLOCAL std::shared_ptr<const qore_ds_option_setter> getOptionSetter(const char* name) const {
        assert(name);
        QoreDsLock al(m);
        // the pending setter is the setter of the value that the driver is being given, not of the stored values that
        // a connection being opened meanwhile is given
        if (pending_opt_setter && !applying_stored_options && pending_opt_name == name) {
            return pending_opt_setter;
        }
        qore_ds_option_setter_map_t::const_iterator i = opt_setters.find(name);
        return i == opt_setters.end() ? std::shared_ptr<const qore_ds_option_setter>() : i->second;
    }

    //! returns a copy of the options and of their setters in which each value is the one that its setter set
    /** For a copy of the datasource, which can be made by another thread while an option is being set: the values
        that the datasource keeps and their setters are read together with \c m held, as commitOption() changes them,
        and they replace the values that the driver of an open connection reports for those options; an option that
        the driver is being given (setOption()) and that has no kept value is not copied.  Options that the driver
        reports and that were never set (its defaults) are copied without a setter.  The setter of an option whose
        value was removed or disabled is copied without the option.
    */
    DLLLOCAL qore_ds_option_snapshot getOptionSnapshot() const;

    //! records the setters in \a setters for the options that have none here
    /** For a connection made from the configuration of a pool, which is given only the options that have a value: the
        code that removed or disabled another option is recorded with this function
    */
    DLLLOCAL void addOptionSetters(const qore_ds_option_setter_map_t& setters);

    //! returns what a copy of the datasource takes from it: getOptionSnapshot() and the pending connection values
    /** The pending values are copied in the same critical section on \c m as the options that the datasource keeps
        (qore#6142); must not be called with a qore_ds_private::m held (see QoreDsLock)
    */
    DLLLOCAL qore_ds_copy_snapshot getCopySnapshot(const qore_ds_setter_t& copier) const;

    //! returns getOptionSnapshot(); if \a pending is not nullptr, the pending connection values are copied into it in
    //! the same critical section as the options, and the creators into \a creators
    DLLLOCAL qore_ds_option_snapshot getOptionSnapshotIntern(qore_ds_pending_params::Values* pending,
            qore_ds_creators_t* creators) const;

    //! what keeping an option needs, allocated before the driver is given the value (see setOption())
    /** Everything that can fail is allocated here, so that keeping a value that the driver accepted cannot fail: the
        connection has the value from the moment that the driver accepts it, and it must then be kept with its setter
    */
    struct DLLLOCAL OptionCommitPrep {
        //! the record of the setter if the option has none yet
        qore_ds_option_setter_map_t::node_type node;
        //! the member of the option in \c opt, created for it if the option had no value; nullptr until prepared
        HashMember* member = nullptr;
        //! true if \c member was created for this change
        bool created_member = false;
    };

    //! allocates what keeping the option needs; can fail (bad_alloc) before anything is changed
    /** The member of a new option is created with no value, which the copies of the datasource treat as an option
        that is not set (getOptionSnapshot()); cancelOption() removes it again if the value is not kept
    */
    DLLLOCAL void prepareOption(const char* name, const std::shared_ptr<const qore_ds_option_setter>& setter,
            OptionCommitPrep& prep);

    //! undoes prepareOption() for a value that is not kept; allocates nothing
    DLLLOCAL void cancelOption(const char* name, OptionCommitPrep& prep) noexcept;

    //! keeps an option that the driver accepted, with the code that set it, as one change made with \c m held
    /** @param name the option
        @param val the value; the reference is taken
        @param setter the code that set it
        @param prep what prepareOption() allocated for the change
        @param xsink for the errors of releasing the previous value

        A setter that setOption() made pending for the driver (\c pending_opt_setter) is cleared in the same critical
        section.  Allocates nothing, so it cannot fail
    */
    DLLLOCAL void commitOption(const char* name, QoreValue val,
            const std::shared_ptr<const qore_ds_option_setter>& setter, OptionCommitPrep& prep, ExceptionSink* xsink);

#ifdef DEBUG
    //! a hook that setOption() calls after the driver accepted a value and before the value is kept (unit tests)
    typedef void (*dbg_option_commit_hook_t)(qore_ds_private& ds, const char* name, void* arg);

    //! sets the hook for the calling thread (DEBUG builds only); nullptr removes it
    DLLLOCAL static void setDbgOptionCommitHook(dbg_option_commit_hook_t hook, void* arg);
#endif

    DLLLOCAL QoreHashNode* getOptionHash() const {
        return private_data ? qore_dbi_private::get(*dsl)->getOptionHash(ds) : opt->hashRefSelf();
    }

    DLLLOCAL QoreHashNode* getCurrentOptionHash(bool ensure_hash = false) const;

    DLLLOCAL QoreHashNode* getConfigHash() const;

    DLLLOCAL QoreStringNode* getConfigString() const;

    DLLLOCAL void setEventQueue(Queue* q, QoreValue arg, ExceptionSink* xsink) {
        Queue* old_q;
        QoreValue old_arg;
        {
            AutoLocker al(values_m);
            old_q = event_queue;
            old_arg = event_arg;
            event_queue = q;
            event_arg = arg;
        }
        if (old_q) {
            old_q->deref(xsink);
        }
        old_arg.discard(xsink);
    }

    DLLLOCAL QoreHashNode* getEventQueueHash(Queue*& q, int event_code) const {
        q = event_queue;
        if (!q)
            return nullptr;
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        if (!username.empty())
            h->setKeyValue("user", new QoreStringNode(username), 0);
        if (!dbname.empty())
            h->setKeyValue("db", new QoreStringNode(dbname), 0);
        h->setKeyValue("eventtype", event_code, 0);
        if (event_arg)
            h->setKeyValue("arg", event_arg.refSelf(), 0);
        return h.release();
    }

    //! returns true if an observer is registered and wants events for the given mask bit
    /** this is the fast path for all mutation observer hooks; when no context has been created it
        is a single predictable null pointer test
    */
    DLLLOCAL bool observes(int64 mask_bit) const {
        SqlMutationContext* ctx = getMutationCtx();
        return ctx && ctx->observes(mask_bit);
    }

    //! creates the mutation context if it does not yet exist
    /** Also called by the registration walk of the datasource (ManagedDatasource::getValuesForCheck()), which holds
        none of its locks: a registered datasource has a context, in which its registration recorded it, from then on,
        so that a context shared later (Datasource::copy()) or inherited later (Datasource::newDatasource()) is its own
        and a change through another object is checked against it (qore#6948).  It is therefore published with a
        compare-and-swap; it is only replaced (setMutationContext()) in a datasource that no Qore object holds (a new
        one, or a connection of a pool)

        @throw std::bad_alloc if the context cannot be allocated
    */
    DLLLOCAL SqlMutationContext* getOrCreateMutationContext() {
        SqlMutationContext* ctx = getMutationCtx();
        if (!ctx) {
            SqlMutationContext* nctx = new SqlMutationContext;
            if (mutation_ctx.compare_exchange_strong(ctx, nctx, std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                ctx = nctx;
            } else {
                // another thread published one first; a new context has nothing to release
                ExceptionSink xs;
                nctx->deref(&xs);
                assert(!xs);
            }
        }
        return ctx;
    }

    //! gives a new datasource a mutation context of its own that inherits the one that it shares with the datasource
    //! that it was copied from (qore#9040)
    /** For a new datasource that the calling code owns (Datasource::newDatasource()), which is copied from a
        datasource that has a mutation context: the observer of the original observes its operations as well, and its
        owner cannot change or remove it; its own observer is its owner's (see
        SqlMutationContext::SqlMutationContext(SqlMutationContext*)).  Not shared yet, so it needs no lock

        @return 0 for OK, -1 if the context could not be allocated (an exception is raised then)
    */
    DLLLOCAL int inheritMutationContext(ExceptionSink* xsink) {
        SqlMutationContext* shared = getMutationCtx();
        assert(shared);
        SqlMutationContext* ctx;
        try {
            ctx = new SqlMutationContext(shared);
        } catch (const std::bad_alloc&) {
            qore_raise_allocation_failure(xsink, "the mutation context of a Datasource");
            return -1;
        }
        setMutationContext(ctx, xsink);
        return 0;
    }

    //! replaces the mutation context; takes ownership of the reference passed
    DLLLOCAL void setMutationContext(SqlMutationContext* ctx, ExceptionSink* xsink) {
        SqlMutationContext* old = getMutationCtx();
        if (old == ctx) {
            if (ctx) {
                ctx->deref(xsink);
            }
            return;
        }
        mutation_ctx.store(ctx, std::memory_order_release);
        if (old) {
            old->deref(xsink);
        }
    }

    //! sets unrecorded_work while the execution of a statement is reported
    class UnrecordedWork {
    public:
        DLLLOCAL UnrecordedWork(qore_ds_private& ds, bool work) : ds(ds), old(ds.unrecorded_work) {
            ds.unrecorded_work = old || work;
        }

        DLLLOCAL ~UnrecordedWork() {
            ds.unrecorded_work = old;
        }

        UnrecordedWork(const UnrecordedWork&) = delete;
        UnrecordedWork& operator=(const UnrecordedWork&) = delete;

    private:
        qore_ds_private& ds;
        bool old;
    };

    //! returns true if the event reports work that is not recorded in active_transaction yet
    /** A statement is recorded after its result has been reported; in autocommit mode it is only lost if the library
        commits it afterwards.  A query can change data as well, but it starts no transaction.  The events of a stream
        are raised in the middle of a call of the driver.
    */
    DLLLOCAL bool isUnrecordedWork(const SqlMutationEvent& ev) const {
        switch (ev.event) {
            case SQL_MUTATION_EVENT_STREAM_BEGIN:
            case SQL_MUTATION_EVENT_STREAM_PROGRESS:
            case SQL_MUTATION_EVENT_STREAM_END:
                return true;
            case SQL_MUTATION_EVENT_POST_EXEC:
                // A failed operation may still have rows to discard. An observer must not commit them.
                if (ev.outcome == SQL_MUTATION_OUTCOME_ERROR && libraryAutoCommit()) {
                    return true;
                }
                return ev.outcome == SQL_MUTATION_OUTCOME_OK
                    && (ev.stmt_class != SQL_STMT_CLASS_READ || inTransaction())
                    && (!getAutoCommit() || qore_dbi_private::get(*dsl)->commitsInLibrary());
            default:
                return false;
        }
    }

    //! delivers an observer event; fills in the datasource-derived fields first
    /** @return 0 to continue, -1 if an admission event was rejected

        @note the transaction identity is assigned lazily here, so that a transaction that produced
        no observable event never consumes an identity and never reports a terminal outcome
    */
    DLLLOCAL int dispatchMutationEvent(SqlMutationEvent& ev, ExceptionSink* xsink) {
        SqlMutationContext* ctx = getMutationCtx();
        assert(ctx);
        if (!ctx->observes(ev.getMaskBit())) {
            return 0;
        }
        if (tx_id.empty()) {
            ctx->getNewTransactionId(tx_id);
            tx_seq = 0;
        }
        ev.tx_id = tx_id.c_str();
        ev.tx_seq = ++tx_seq;
        ev.in_transaction = inTransaction();
        ev.autocommit = getAutoCommit();
        const bool usable = isopen && !connection_aborted;
        // the state of a failed commit (qore#9799) belongs to the application: it stays as it is unless the observer
        // commits work itself
        const bool failed_commit = qore_thread_has_failed_commit(identity);
        const unsigned old_commits = commits;
        // the same for a lost transaction, whatever the observer does; work that was open when the event was raised is
        // that of the application, so it is lost if the observer loses the connection
        const bool lost_tx = qore_thread_has_lost_transaction(identity);
        bool lost_open_work = false;
        const bool open_work = canLoseTransaction() && (ev.in_transaction || isUnrecordedWork(ev));
        int rc;
        {
            QoreDsObserverCall call(this);
            UnrecordedWork uw(*this, isUnrecordedWork(ev));
            rc = ctx->dispatch(ev, *ds, xsink);
            // recovery code can have opened a closed connection again, and it can have ended a transaction or started
            // one after the driver had connected again itself
            if (!usable || call.isLostInCall() || (call.isLost() && ev.in_transaction != inTransaction())) {
                observer_end = true;
                observer_interrupted = true;
                lost_open_work = open_work && call.isLostInCall();
                // a call whose connection was lost in the observer does not go on; when the end of a transaction was
                // reported, there is nothing left to do
                if (call.isLostInCall() && ev.event != SQL_MUTATION_EVENT_OUTCOME) {
                    if (!*xsink) {
                        xsink->raiseException(SQL_MUTATION_OBSERVER_ERR, "the connection was lost in a mutation "
                            "observer of the object, whose code did not raise the exception");
                    }
                    rc = -1;
                }
            }
        }
        if (old_commits == commits) {
            if (failed_commit) {
                qore_thread_set_failed_commit(identity);
            } else {
                qore_thread_clear_failed_commit(identity);
            }
        }
        if (lost_tx || lost_open_work) {
            qore_thread_set_lost_transaction(identity);
        } else {
            qore_thread_clear_lost_transaction(identity);
        }
        if (rc && ev.isAdmission()) {
            dispatchMutationNotExecuted(ev, xsink);
        }
        return rc;
    }

    //! refuses a call by an observer that the outer call cannot go on after
    /** The call that raised the event goes on with the connection and its transaction when the observer returns.  When
        the connection has been lost, there is no transaction, and the recovery code of an application can run here
        (qore#8226).

        @param call the name of the refused method
        @param xsink for the exception
        @param always if true, the call is also refused when the connection has been lost

        @return 0 if the call can be made, -1 if an exception was raised
    */
    DLLLOCAL int checkNotInObserver(const char* call, ExceptionSink* xsink, bool always = false) const {
        if (!(always ? QoreDsObserverCall::isNested(this) : QoreDsObserverCall::isLive(this))) {
            return 0;
        }
        xsink->raiseException(SQL_MUTATION_OBSERVER_ERR, "a mutation observer cannot call %s() for the object that it "
            "observes, as the call that it observes continues with the transaction", call);
        return -1;
    }

    //! ends a transaction that the code of an observer left open and that no caller knows
    /** Called before the connection is given to its next user, when no observer runs

        @return true if there was a transaction, which has been rolled back; an exception was raised then
    */
    DLLLOCAL bool endObserverTransaction(ExceptionSink* xsink) {
        assert(!QoreDsObserverCall::isNested(this));
        if (!isopen || connection_aborted || !inTransaction()) {
            return false;
        }
        if (getAutoCommit()) {
            // An observer's statement must give up the borrowed connection even in autocommit mode.
            // Commit here for drivers that need it. A server that commits each statement has already done so.
            autoCommit(xsink);
            {
                TransactionEnd tx(*this);
            }
            transactionDone(true, true, xsink);
            return false;
        }
        xsink->raiseException(SQL_MUTATION_OBSERVER_ERR, "a transaction is open that no code can continue after what a "
            "mutation observer of the object did; it has been rolled back");
        // no event is raised for it, as for every operation of an observer
        {
            TransactionEnd tx(*this);
            discardTransaction(xsink);
        }
        // no statement returns results of the transaction
        transactionDone(true, true, xsink);
        return true;
    }

    //! emits the terminal event for an operation that an admission point rejected
    /** The event closes the operation's lifetime for a consumer that tracks reservations by
        \c "op_id": without it a rejected operation would leave an unpaired admission event, and a
        rejection outside a transaction would produce no terminal event at all.

        It cannot be emitted from SqlMutationContext::dispatch() itself, because the re-entrancy
        depth that suppresses observer-issued operations is still held there; it is emitted here,
        after that depth has been released.

        The event is a notification: the operation has already been refused, so the return value is
        ignored.  The rejection exception is passed for reporting only and is not consumed.

        @param ev the rejected admission event
    */
    DLLLOCAL void dispatchMutationNotExecuted(const SqlMutationEvent& ev, ExceptionSink* xsink) {
        assert(ev.isAdmission());
        // a rejected stream in progress is closed by its producer's terminal event, which reports
        // the rejection through the "stream_rejected" flag; emitting here would duplicate it
        if (ev.event == SQL_MUTATION_EVENT_STREAM_PROGRESS) {
            stream_rejected = true;
            return;
        }
        if (ev.event == SQL_MUTATION_EVENT_STREAM_BEGIN) {
            // the producer never started the stream, so it emits no terminal event of its own
            stream_declared_bytes = -1;
            SqlMutationEvent term(SQL_MUTATION_EVENT_STREAM_END, SQL_STMT_CLASS_STREAM);
            term.declared_bytes = ev.declared_bytes;
            term.consumed_bytes = 0;
            term.outcome = SQL_MUTATION_OUTCOME_NOT_EXECUTED;
            // the operation was refused before execution, so no commit can have been attempted
            term.replay_safe = 1;
            term.driver_xsink = xsink;
            dispatchMutationEvent(term, xsink);
            return;
        }
        assert(ev.event == SQL_MUTATION_EVENT_PRE_EXEC);
        SqlMutationEvent term(SQL_MUTATION_EVENT_POST_EXEC, ev.stmt_class);
        term.outcome = SQL_MUTATION_OUTCOME_NOT_EXECUTED;
        term.replay_safe = 1;
        term.driver_xsink = xsink;
        dispatchMutationEvent(term, xsink);
    }

    //! returns true if the call that is running cannot go on with the connection; see observer_interrupted
    /** False in the calls that the observer makes itself: its recovery code uses the connection
    */
    DLLLOCAL bool isInterrupted() const {
        return observer_interrupted && !QoreDsObserverCall::isNested(this);
    }

    //! ends a transaction that an observer started when the end of a transaction was reported to it
    /** @return true if there was one, which has been rolled back; an exception was raised then
    */
    DLLLOCAL bool endTransactionOfObserver(ExceptionSink* xsink) {
        // the end of a transaction in recovery code is not reported, so no observer ran here
        return !QoreDsObserverCall::isNested(this) && endObserverTransaction(xsink);
    }

    //! called when an action on the connection ends, before the transaction lock or the pool connection is released
    /** The transaction of an observer that no caller knows is rolled back: one that recovery code started after the
        connection had been lost, or that a statement of the observer started in a call that keeps no transaction.

        @param temporary the action acquired the connection only for itself

        @return true if the connection must be released, false if the action decides
    */
    DLLLOCAL bool endObservedAction(bool temporary, ExceptionSink* xsink) {
        if (QoreDsObserverCall::isNested(this)) {
            return false;
        }
        // a connection lost in a call that reports no event, such as a fetch: the loss belongs to this call and not to
        // the next one on the connection
        flushMutationConnectionLost(xsink);
        const bool end = observer_end;
        observer_end = false;
        observer_interrupted = false;
        if (end || (temporary && getMutationCtx() && !keep_lock)) {
            endObserverTransaction(xsink);
        }
        if (end && isopen) {
            // no statement keeps driver data on a connection that is given up
            transactionDone(true, true, xsink);
        }
        // a loss when the work of the observer was ended is not one of the next call
        mutation_conn_lost = false;
        return end;
    }

#ifdef DEBUG
    //! triggers an armed debug connection abort when the current operation matches it
    /** Debug builds only.  The abort goes through the ordinary Datasource::connectionAborted()
        path, so the connection is really closed and the server really discards the transaction;
        nothing about the resulting outcome is synthesized.  The exception is required: the
        connection_aborted paths assert that one is active.

        @param when the boundary being passed; see @ref sql_mutation_debug_fault_codes

        @return true if the connection was aborted, in which case an exception has been raised
    */
    DLLLOCAL bool dbgCheckArmedFault(int when, ExceptionSink* xsink) {
        SqlMutationContext* ctx = getMutationCtx();
        if (!ctx || !ctx->dbgFaultArmed()) {
            return false;
        }
        ReferenceHolder<QoreHashNode> decl(ctx->getDeclaration(), xsink);
        if (!decl) {
            return false;
        }
        QoreStringNodeValueHelper op_id(decl->getKeyValue("op_id"));
        if (!ctx->dbgTakeArmedFault(op_id->c_str(), when)) {
            return false;
        }
        xsink->raiseException(SQL_MUTATION_DEBUG_ABORT_ERR, "debug connection abort armed for op_id %s "
            "triggered at boundary %d", op_id->c_str(), when);
        connectionAborted(xsink);
        return true;
    }
#endif

    //! emits a transaction start event
    /** @return 0 for OK, -1 if the connection and the transaction were lost in the observer (an exception was raised)
    */
    DLLLOCAL int dispatchMutationTxBegin(ExceptionSink* xsink) {
        if (!observes(SQL_MUTATION_MASK_TX)) {
            return 0;
        }
        const unsigned seq = conn_seq;
        SqlMutationEvent ev(SQL_MUTATION_EVENT_TX_BEGIN, SQL_STMT_CLASS_BEGIN);
        dispatchMutationEvent(ev, xsink);
        return seq == conn_seq ? 0 : -1;
    }

    //! emits a terminal transaction outcome event and ends the transaction identity
    DLLLOCAL void dispatchMutationOutcome(int stmt_class, int outcome, int replay_safe,
            ExceptionSink* driver_xsink, ExceptionSink* xsink) {
        if (QoreDsObserverCall::isNested(this)) {
            // no event is reported for the calls of an observer, and the identity and the loss that are recorded belong
            // to the call that it observes
            return;
        }
        // the event is reported for a lost connection also after the flag is cleared
        QoreDsObserverCall call(this);
        mutation_conn_lost = false;
        if (observes(SQL_MUTATION_MASK_TX)) {
            SqlMutationEvent ev(SQL_MUTATION_EVENT_OUTCOME, stmt_class);
            ev.outcome = outcome;
            ev.replay_safe = replay_safe;
            ev.driver_xsink = driver_xsink;
            dispatchMutationEvent(ev, xsink);
        }
        // the next operation starts a new transaction identity
        tx_id.clear();
        tx_seq = 0;
    }

    //! returns true if work that was lost with the connection, with no commit in flight, can be replayed
    /** In autocommit mode, a server that commits each statement itself can have stored the work before the connection
        was lost.
    */
    DLLLOCAL bool lostWorkReplaySafe() const {
        return !getAutoCommit() || qore_dbi_private::get(*dsl)->commitsInLibrary();
    }

    //! reports a connection loss recorded by the driver at the next core boundary
    /** The event is not emitted from Datasource::connectionAborted()/connectionLost() because
        those are called by the driver from inside a driver call; emitting there would run observer
        code with driver state in flux and would report the transaction outcome before the result of
        the statement that triggered it.
    */
    DLLLOCAL void flushMutationConnectionLost(ExceptionSink* xsink) {
        if (!mutation_conn_lost) {
            return;
        }
        dispatchMutationOutcome(SQL_STMT_CLASS_ROLLBACK, SQL_MUTATION_OUTCOME_LOST_CONNECTION, lostWorkReplaySafe(),
            xsink, xsink);
    }

    DLLLOCAL void addStatement(QoreSQLStatement* stmt) {
        QoreDsLock al(m);
        stmt_set_t& set = stmt_set.get();
        assert(set.find(stmt) == set.end());
        set.insert(stmt);
    }

    DLLLOCAL void removeStatement(QoreSQLStatement* stmt) {
        QoreDsLock al(m);
        if (stmt_set_t* set = stmt_set.peek()) {
            stmt_set_t::iterator i = set->find(stmt);
            if (i != set->end()) {
                set->erase(i);
            }
        }
    }

    //! takes the driver data of a statement that is destroyed in a thread that does not hold this connection
    /** The statement is removed from the connection, and its driver data, which belongs to the connection, is kept in
        a placeholder statement; the thread that holds the connection closes it when its transaction ends (see
        transactionDone()), when it releases the connection or the transaction lock (see closeOrphans()), or when the
        connection is closed, so that the driver is only ever called for the connection by that thread.
    */
    DLLLOCAL void adoptStatementData(QoreSQLStatement* stmt);

#ifdef DEBUG
    //! for tests: the set of active statements; see QoreDbiForkContainer
    DLLLOCAL QoreDbiForkContainer<stmt_set_t>& dbgStatementSet() {
        return stmt_set;
    }

    //! for tests: the placeholders of the driver data of destroyed statements; see QoreDbiForkContainer
    DLLLOCAL QoreDbiForkContainer<std::vector<SQLStatement*>>& dbgOrphanStatements() {
        return orphan_stmts;
    }
#endif

    //! closes the driver data of destroyed statements that the connection holds; called by the thread holding it
    DLLLOCAL void closeOrphans(ExceptionSink* xsink) {
        QoreDsLock al(m);
        orphansDone(true, xsink);
    }

    DLLLOCAL void connectionAborted(ExceptionSink* xsink) {
        assert(isopen);
        recordLostTransaction();
        // close all statements and clear private data, leave datasource allocated
        transactionDone(false, true, xsink);
        // mark connection aborted
        connection_aborted = true;
        ++conn_seq;
        setMutationConnectionLost();
        // close the datasource; the connection is lost, and the driver reports that, so an error closing it is a
        // warning event
        ExceptionSink close_xsink;
        close(&close_xsink);
        qore_dbi_private::reportCloseWarnings(ds, close_xsink);
    }

    DLLLOCAL void connectionLost(ExceptionSink* xsink) {
#ifdef DEBUG
        // issue #4117: get backtrace if connectionLost() called while the connection is closed
        if (!isopen) {
            qore_machine_backtrace();
        }
#endif
        assert(isopen);
        // close statements but do not clear datasource or statements in the datasource
        transactionDone(false, false, xsink);
        // without work in the transaction nothing is lost: the driver connects again and executes the statement
        if (!hasWork()) {
            return;
        }
        recordLostTransaction();
        ++conn_seq;
        setMutationConnectionLost();
    }

    //! returns true if a transaction can be lost with the connection now
    /** In autocommit mode there is none.  The loss in a commit leaves its outcome unknown, which the commit reports
        (qore#9575), and the loss in a rollback ends the transaction as the caller wanted.
    */
    DLLLOCAL bool canLoseTransaction() const {
        return !commit_in_progress && !rollback_in_progress && !getAutoCommit();
    }

    //! records that the transaction of the current thread is lost with the connection
    /** From then on the calls of the thread are refused until it ends the transaction, as they would go on with another
        connection, without the work that was done before.

        A transaction started with Datasource::beginTransaction() is recorded also if nothing was executed in it yet.
        An implicit one starts with its first statement: it is not recorded if that statement finds the loss, as only
        the statement failed.  The loss in a call of an observer is judged when the observer returns; see
        dispatchMutationEvent().
    */
    DLLLOCAL void recordLostTransaction() {
        if (canLoseTransaction() && inTransaction() && !QoreDsObserverCall::isNested(this)) {
            qore_thread_set_lost_transaction(identity);
        }
    }

    //! returns true if the calls of the current thread are refused because its transaction was lost
    /** The calls of an observer are not: its recovery code runs before the application gets the error (qore#8226), and
        what it leaves open is rolled back.
    */
    DLLLOCAL bool hasLostTransaction() const {
        return qore_thread_has_lost_transaction(identity) && !QoreDsObserverCall::isNested(this);
    }

    //! raises the exception for a call of a thread whose transaction was lost
    /** the argument has the key that DBI drivers set as well for a transaction that was lost with its connection

        @return -1 in every case
    */
    DLLLOCAL static int raiseLostTransaction(const char* what, ExceptionSink* xsink) {
        QoreHashNode* arg = new QoreHashNode(autoTypeInfo);
        arg->setKeyValue("transaction_lost", true, xsink);
        xsink->raiseExceptionArg("DATASOURCE-TRANSACTION-LOST", arg, "%s: the connection was lost in the transaction "
            "of this thread, and what was done in the transaction is lost with it; call rollback() to end it, and then "
            "repeat the whole transaction", what);
        return -1;
    }

    //! refuses a call of a thread whose transaction was lost, before a connection is made for it
    /** @return 0 if the call can go on, -1 if an exception was raised
    */
    DLLLOCAL int checkLostTransaction(const char* what, ExceptionSink* xsink) const {
        return hasLostTransaction() ? raiseLostTransaction(what, xsink) : 0;
    }

    //! ends a lost transaction for a commit or rollback of a thread that holds no connection
    /** @param is_commit true for a commit, which is refused: its work is gone

        @return 0 for a rollback, -1 for a commit (an exception was raised)
    */
    DLLLOCAL int endLostTransaction(bool is_commit, ExceptionSink* xsink) const {
        qore_thread_clear_lost_transaction(identity);
        return is_commit ? raiseLostTransaction("commit", xsink) : 0;
    }

    //! records that the loss of the connection is to be reported to the mutation observer
    /** A loss in a call that the observer makes itself is not: no event is reported for its calls, and a commit that was
        reported to it would be followed by a loss of the same operation
    */
    DLLLOCAL void setMutationConnectionLost() {
        if (getMutationCtx() && !QoreDsObserverCall::isNested(this)) {
            mutation_conn_lost = true;
        }
    }

    //! returns true if statements have been executed that are lost with the connection
    DLLLOCAL bool hasWork() const {
        return active_transaction || unrecorded_work;
    }

    DLLLOCAL void connectionRecovered(ExceptionSink* xsink) {
        assert(isopen);
        // close all statements, clear private data, leave datasource allocation
        transactionDone(false, true, xsink);
    }

    // @param clear if true then clears the statements' datasource ptrs and the stmt_set, if false, does not
    DLLLOCAL void transactionDone(bool clear, bool close, ExceptionSink* xsink) {
        QoreDsLock al(m);
        if (stmt_set_t* set = stmt_set.peek()) {
            for (stmt_set_t::iterator i = set->begin(), e = set->end(); i != e; ++i) {
                //printd(5, "qore_ds_private::transactionDone() this: %p stmt: %p clear: %d close: %d\n", this, *i, clear, close);
                (*i)->transactionDone(clear, close, xsink);
            }
            if (clear) {
                set->clear();
            }
        }
        orphansDone(close, xsink);
    }

    //! raises the exception for a commit that failed or lost the connection without an exception from the driver
    /** the argument has the key that DBI drivers set as well when the server may have committed (qore#9575)

        @return -1 in every case
    */
    DLLLOCAL static int raiseCommitOutcomeUnknown(ExceptionSink* xsink) {
        QoreHashNode* arg = new QoreHashNode(autoTypeInfo);
        arg->setKeyValue("commit_outcome_unknown", true, xsink);
        xsink->raiseExceptionArg("DATASOURCE-COMMIT-OUTCOME-UNKNOWN", arg,
            "commit failed or the connection was aborted during commit; the transaction outcome is unknown");
        return -1;
    }

    //! clears the flags of a transaction once, when the driver has ended it
    /** The driver sees the flags until its commit or rollback returns (qore#9575).  They are cleared before the outcome is
        reported to an observer, whose code can use the datasource and start another transaction, and at the latest when
        the object is destroyed, also if an exception is thrown
    */
    class TransactionEnd {
    public:
        DLLLOCAL TransactionEnd(qore_ds_private& ds) : ds(ds) {
        }

        DLLLOCAL ~TransactionEnd() {
            end();
        }

        DLLLOCAL void end() {
            if (ended) {
                return;
            }
            ended = true;
            ds.setInTransaction(false);
            ds.active_transaction = false;
            ds.commit_in_progress = false;
        }

        TransactionEnd(const TransactionEnd&) = delete;
        TransactionEnd& operator=(const TransactionEnd&) = delete;

    private:
        qore_ds_private& ds;
        bool ended = false;
    };

    //! sets rollback_in_progress
    class RollbackInProgress {
    public:
        DLLLOCAL RollbackInProgress(qore_ds_private& ds) : ds(ds), old(ds.rollback_in_progress) {
            ds.rollback_in_progress = true;
        }

        DLLLOCAL ~RollbackInProgress() {
            ds.rollback_in_progress = old;
        }

        RollbackInProgress(const RollbackInProgress&) = delete;
        RollbackInProgress& operator=(const RollbackInProgress&) = delete;

    private:
        qore_ds_private& ds;
        bool old;
    };

    //! rolls the transaction back on the server, and closes the connection if the driver cannot do that (qore#9799)
    /** The connection has no transaction open afterwards, so somebody else can use it.

        A request to stop the thread is held back meanwhile, as a driver can refuse any call for it.  A request that
        arrives while the driver waits for the server can still end the wait, as the driver's own cancellation callback
        is called, so a rollback that failed is tried once more.  The time is bounded by the timeouts of the driver.
        No code of the application runs here, except an observer of the mutations when the driver ends a bulk load.

        @param xsink for the exceptions of the first call that failed
        @param close_xsink for the errors of the statements that are closed with the connection; can be the same

        @return 0 if the driver rolled the transaction back, -1 if the first call failed
    */
    DLLLOCAL int rollbackServer(ExceptionSink* xsink, ExceptionSink* close_xsink) {
        QoreCancelDeferralHelper cdh;
        RollbackInProgress rip(*this);
        // the caller's sink can already hold an exception, for example that of a thread that ends in a transaction
        ExceptionSink rollback_xsink;
        if (!qore_dbi_private::get(*dsl)->rollback(ds, &rollback_xsink) && !rollback_xsink) {
            return 0;
        }
        xsink->assimilate(rollback_xsink);
        if (isopen && !connection_aborted) {
            ExceptionSink again_xsink;
            const bool failed = qore_dbi_private::get(*dsl)->rollback(ds, &again_xsink) || again_xsink;
            // the first call has reported the error
            again_xsink.clear();
            if (failed && isopen && !connection_aborted) {
                connectionAborted(close_xsink);
            }
        }
        return -1;
    }

    //! ends the transaction that the connection can still have after a commit, begin, autocommit or bulk load failed
    /** A driver can refuse a call before it sends anything, for example when the thread was cancelled, or fail for a
        reason that leaves the transaction open.  The core then counts the transaction as ended, so the next user of the
        connection would continue it (qore#9799).  A driver that has no transaction open has nothing to do.

        @param xsink for the errors of the statements that are closed with the connection; an error of the rollback is
        not raised, as the caller has raised the error that made it necessary
    */
    DLLLOCAL void discardTransaction(ExceptionSink* xsink) {
        if (!isopen || connection_aborted) {
            // the transaction ended with the connection
            return;
        }
        ExceptionSink rollback_xsink;
        rollbackServer(&rollback_xsink, xsink);
        rollback_xsink.clear();
        // the caller reports the outcome of the transaction, if there was one
        mutation_conn_lost = false;
    }

    //! raises an exception if the thread repeats a commit that failed, with no work in between (qore#9799)
    /** The work of the failed commit is gone, so a commit that stores nothing would report a success that the
        application takes for the success of that work

        @return 0 if the commit can go on, -1 if an exception was raised
    */
    DLLLOCAL int checkRepeatedCommit(ExceptionSink* xsink) const {
        if (inTransaction() || !qore_thread_has_failed_commit(identity)) {
            return 0;
        }
        xsink->raiseException("DATASOURCE-COMMIT-ERROR", "there is no transaction to commit: the last commit in this "
            "thread failed and ended its transaction, so it cannot be repeated alone; repeat the whole transaction, "
            "or call rollback() to go on without it (if the error of the failed commit says that its outcome is "
            "unknown, check first what was stored)");
        return -1;
    }

    //! Direct calls share a transaction already held by a prepared statement (qore#10023).
    DLLLOCAL bool libraryAutoCommit() const {
        return getAutoCommit() && qore_dbi_private::get(*dsl)->commitsInLibrary()
            && !(qore_dbi_private::get(*dsl)->getCaps() & DBI_CAP_SERVER_AUTOCOMMIT);
    }

    DLLLOCAL bool joinsPendingTransaction() const {
        return inTransaction() && libraryAutoCommit();
    }

    //! commits a statement in autocommit mode if the driver does not do that itself
    /** The statement does not stay uncommitted on the connection for its next user if that fails (qore#9799).

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int autoCommit(ExceptionSink* xsink, bool failed = false) {
        if (unrecorded_work && QoreDsObserverCall::isLive(this)) {
            // the call that the observer observes has work on the connection, such as the rows of a bulk load, which it
            // commits or discards when it ends, together with that of the observer; if the connection was lost in the
            // observer, that work is gone, and the call commits nothing
            return 0;
        }
        if (failed && libraryAutoCommit()) {
            // An array execution may have applied a prefix. Preserve the statement exception even if rollback fails.
            discardTransaction(xsink);
            return -1;
        }
        // the caller's sink can already hold the exception of the statement; a driver can report an error with an
        // exception alone
        ExceptionSink commit_xsink;
        // an observer of the statement can have lost the connection; a server that commits by itself has done so then
        const bool commits = qore_dbi_private::get(*dsl)->commitsInLibrary();
        int rc = !isopen && commits ? -1 : qore_dbi_private::get(*dsl)->autoCommit(ds, &commit_xsink);
        if ((rc || (connection_aborted && commits)) && !commit_xsink) {
            raiseCommitOutcomeUnknown(&commit_xsink);
        }
        if (!commit_xsink) {
            return 0;
        }
        xsink->assimilate(commit_xsink);
        discardTransaction(xsink);
        return -1;
    }

    //! rolls back a bulk load in autocommit mode that failed or was aborted
    /** The rows do not stay uncommitted on the connection for its next user (qore#9799).  Nothing is done for a driver
        that can start a transaction: its server ends what it does in autocommit mode by itself, and a transaction that
        is open there was started by the application with SQL.
    */
    DLLLOCAL void discardBulkLoad(ExceptionSink* xsink) {
        if (qore_dbi_private::get(*dsl)->commitsInLibrary()) {
            discardTransaction(xsink);
        }
    }

    DLLLOCAL int commitIntern(ExceptionSink* xsink) {
        //printd(5, "qore_ds_private::commitIntern() this: %p in_transaction: %d active_transaction: %d\n", this, in_transaction, active_transaction);
        assert(isopen);
        // keep in_transaction / active_transaction visible to the driver until commit() returns so drivers that check
        // ds->activeTransaction() / ds->isInTransaction() on a lost connection never mistake a commit for an
        // outside-transaction statement and retry it on a new session (qore#9575)
        TransactionEnd tx(*this);
        // the flag is what makes commit ambiguity structural: any failure or connection loss while
        // it is set means the core cannot know whether the server applied the commit
        commit_in_progress = true;
        // an error that the caller had before, such as that of a statement that could not be closed, is not one of
        // the commit
        const bool had_error = *xsink;
        // A server-committed statement has already reported its outcome at execution.
        if (!getMutationCtx() || autocommit_statement || serverAutoCommit()) {
            int rc = qore_dbi_private::get(*dsl)->commit(ds, xsink);
            if (rc || connection_aborted || (*xsink && !had_error)) {
                qore_thread_set_failed_commit(identity);
            } else {
                ++commits;
            }
            if ((rc || connection_aborted) && !*xsink) {
                rc = raiseCommitOutcomeUnknown(xsink);
            }
            if (rc || *xsink) {
                discardTransaction(xsink);
            }
            return rc;
        }
#ifdef DEBUG
        // an abort armed for the commit boundary is triggered with the flag set, so that it is
        // classified as ambiguous exactly as a real connection loss during a commit would be
        int rc = dbgCheckArmedFault(SQL_MUTATION_FAULT_ON_COMMIT, xsink)
            ? -1
            : qore_dbi_private::get(*dsl)->commit(ds, xsink);
        // This second debug-only boundary runs only after the driver has
        // demonstrably committed.  Closing the connection while
        // commit_in_progress is still set gives recovery tests a
        // deterministic durable COMMIT_AMBIGUOUS branch.
        if (!rc && !*xsink
                && dbgCheckArmedFault(SQL_MUTATION_FAULT_AFTER_COMMIT, xsink)) {
            rc = -1;
        }
#else
        int rc = qore_dbi_private::get(*dsl)->commit(ds, xsink);
#endif
        const bool failed = rc || connection_aborted || (*xsink && !had_error);
        if (failed) {
            // before the outcome is reported, as the code of an observer can repeat the work
            qore_thread_set_failed_commit(identity);
        } else {
            ++commits;
        }
        if ((rc || connection_aborted) && !*xsink) {
            rc = raiseCommitOutcomeUnknown(xsink);
        }
        if (rc || *xsink) {
            // before the outcome is reported, as the code of an observer can use the connection
            discardTransaction(xsink);
        }
        tx.end();
        // a commit that did not demonstrably succeed is always ambiguous and is never reported as a
        // rollback: the server may have applied it
        const bool known = !rc && !*xsink && !connection_aborted;
        dispatchMutationOutcome(SQL_STMT_CLASS_COMMIT,
            known ? SQL_MUTATION_OUTCOME_COMMIT : SQL_MUTATION_OUTCOME_COMMIT_AMBIGUOUS, 0, xsink, xsink);
        if (endTransactionOfObserver(xsink) && failed) {
            // also if the observer committed something before: work that it repeated for the application is gone
            qore_thread_set_failed_commit(identity);
        }
        return rc;
    }

    DLLLOCAL int rollbackIntern(ExceptionSink* xsink) {
        qore_thread_clear_failed_commit(identity);
        qore_thread_clear_lost_transaction(identity);
        //printd(5, "qore_ds_private::rollbackIntern() this: %p in_transaction: %d active_transaction: %d\n", this, in_transaction, active_transaction);
        assert(isopen);
        // keep in_transaction / active_transaction visible to the driver until rollback() returns (qore#9575)
        TransactionEnd tx(*this);
        // a request to stop the thread does not refuse the rollback; if the driver cannot roll the transaction back, the
        // server ends it with the connection (qore#9799)
        const int rc = rollbackServer(xsink, xsink);
        const bool known = !rc && !connection_aborted;
        // A server-committed statement has already reported its outcome at execution.
        if (!getMutationCtx() || autocommit_statement || serverAutoCommit()) {
            return rc;
        }
        tx.end();
        // no commit was attempted either way, so the operation can always be replayed
        dispatchMutationOutcome(SQL_STMT_CLASS_ROLLBACK,
            known ? SQL_MUTATION_OUTCOME_ROLLBACK : SQL_MUTATION_OUTCOME_ROLLBACK_ERROR, 1, xsink, xsink);
        endTransactionOfObserver(xsink);
        return rc;
    }

    DLLLOCAL int commit(ExceptionSink* xsink) {
        int rc = commitIntern(xsink);
        transactionDone(true, true, xsink);
        return rc;
    }

    DLLLOCAL int rollback(ExceptionSink* xsink) {
        int rc = rollbackIntern(xsink);
        transactionDone(true, true, xsink);
        return rc;
    }

    //! closes the connection and the statements prepared on it, if it is open
    /** the datasource is closed after the call in every case

        @return 0 if the connection was closed without an error or was not open, -1 if an error closing it or one of
        its statements was added to \a xsink
    */
    //! releases the checked destinations of the connection
    DLLLOCAL void clearCheckedTargets() {
        if (checked_targets) {
            // a list of strings, ints and hashes of them: no object can be released here
            checked_targets->deref(nullptr);
            checked_targets = nullptr;
        }
    }

    //! returns the sandboxes that restrict the connection: the policy managers of the code that chose it
    /** The policy managers of the creators of the datasource and of the setters of the connection values in use (see
        getConnectChoosers()) that restrict network or filesystem access, each once

        @return 0 for success, -1 if an exception was raised (the record cannot be read)
    */
    DLLLOCAL int getRestrictingManagers(QoreDsRestrictingManagers& managers, ExceptionSink* xsink) const;

    //! checks the destinations of a connection against the sandboxes of the code that chose it (qore#5747)
    /** Called before the driver opens the connection: for a connection that no sandbox restricting network or
        filesystem access chose, nothing is done; otherwise the driver must report its destinations
        (QDBI_METHOD_GET_CONNECT_TARGETS), which are checked against every such sandbox and kept for the driver
        (Datasource::getCheckedConnectTargets()), unless it declares DBI_CAP_LOCAL_ONLY, or the connection is refused

        @return 0 if the connection may be opened, -1 if an exception was raised
    */
    DLLLOCAL int checkConnectTargets(ExceptionSink* xsink);

    //! checks a reconnect of the open connection that the driver makes itself (qore_dbi_check_reconnect(), qore#8669)
    /** Applies the decisions of open() to the connection as it is now, with the policies in force now: the raw
        datasource policy of the code that chose the target (checkRawDatasourceChoosers()), then the network and
        filesystem policy of each sandbox that restricts the connection now, against the destinations checked when the
        connection was opened (checked_targets), without resolving a host name again; a connection that was opened
        without checked destinations while a sandbox restricts it now is refused, as the driver would reach destinations
        that were never checked

        @return 0 if the driver may reconnect, -1 if an exception was raised
    */
    DLLLOCAL int checkReconnect(ExceptionSink* xsink) const;

    //! ends an active bulk load of a connection that is about to be closed
    /** A native protocol session cannot survive a close/reopen cycle.  Give the driver a final abort callback so it can
        close its wire-level state and stream boundary, which is reported to a mutation observer.
    */
    DLLLOCAL void abortBulkLoad() {
        const bool active = bulk_load_active && isopen && !connection_aborted;
        bulk_load_active = false;
        if (active) {
            ExceptionSink bulk_xsink;
            qore_dbi_private::get(*dsl)->bulkLoadEnd(ds, false, &bulk_xsink);
            if (getAutoCommit() && isopen && !connection_aborted) {
                discardBulkLoad(&bulk_xsink);
            }
            bulk_xsink.clear();
        }
    }

    //! ends a bulk load whose connection was lost and made again by the driver
    /** The thread that began it cannot end it when it does not hold the connection any more, as after the loss in a
        mutation observer: the next load does it.
    */
    DLLLOCAL void endStaleBulkLoad() {
        if (bulk_load_active && bulk_load_conn_seq != conn_seq) {
            abortBulkLoad();
        }
    }

    DLLLOCAL int close(ExceptionSink* xsink) {
        assert(xsink);
        // a transaction of the parent of a child process created with fork() ends with the connection without an
        // error
        clearForkLostTransaction();
        if (isInherited()) {
            // the connection belongs to the process that opened it: nothing is sent on it
            abandon();
            return 0;
        }
        if (isopen) {
            //printd(5, "qore_ds_private::close() this: %p in_transaction: %d active_transaction: %d\n", this, in_transaction, active_transaction);
            abortBulkLoad();
            // what is raised here is checked in a sink of its own, as the caller's can already hold an exception
            ExceptionSink close_xsink;
            // the statements prepared on the connection are closed while it is still open, as their driver data
            // belongs to it; they stay registered, with their datasource, so that an action in progress - one in
            // which the driver aborted the connection, for example - still releases the connection when it ends
            transactionDone(false, true, &close_xsink);
            qore_dbi_private::get(*dsl)->close(ds, &close_xsink);
            isopen = false;
            ++conn_seq;
            clearCheckedTargets();
            setInTransaction(false);
            active_transaction = false;
            commit_in_progress = false;
            // a pending connection-loss event must keep the transaction identity it belongs to;
            // it is cleared when the outcome is delivered at the next core boundary
            if (!mutation_conn_lost) {
                tx_id.clear();
                tx_seq = 0;
            }
            clearTypedResultHashDeclCache();
            if (!close_xsink) {
                return 0;
            }
            xsink->assimilate(close_xsink);
            return -1;
        }
        return 0;
    }

    DLLLOCAL void setStatementKeepLock(QoreSQLStatement* stmt) {
        assert(!keep_lock);
        keep_lock = true;
        if (!inTransaction())
            setInTransaction(true);
        if (!active_transaction)
            active_transaction = true;

        addStatement(stmt);
    }

    DLLLOCAL bool keepLock() {
        bool rv = keep_lock;
        if (keep_lock)
            keep_lock = false;
        return rv;
    }

    DLLLOCAL static qore_ds_private* get(Datasource& ds) {
        return ds.priv;
    }

    DLLLOCAL static const qore_ds_private* get(const Datasource& ds) {
        return ds.priv;
    }

    //! creates a connection of a DatasourcePool with the creators of the pool (qore#6142)
    /** The connection's creators are the creators of the pool, not the code that runs when the pool grows.

        @param driver the DBIDriver object to use for the connection
        @param dsh the interface of the real C++ parent object
        @param rec the creators of the pool

        @return the new object; the caller owns it
    */
    DLLLOCAL static Datasource* createPoolConnection(DBIDriver* driver, DatasourceStatementHelper* dsh,
            const qore_ds_pool_record& rec);

    //! makes a new datasource one created for the choice of the code of \a source (qore#8320)
    /** Called right after the datasource is constructed, before it is shared: the creator is recorded again with
        \a source as its chooser source, as are the setters of the connection values and options until
        clearChooserSource() is called; see qore_ds_option_setter(const qore_ds_option_setter*, bool)
    */
    DLLLOCAL static void setChooserSource(Datasource& ds, const std::shared_ptr<const qore_ds_option_setter>& source);

    //! ends the creation for the choice of another code (qore#8320)
    DLLLOCAL static void clearChooserSource(Datasource& ds) {
        ds.priv->chooser_source.reset();
    }

private:
    //! the active SQLStatements of this datasource; protected by m
    /** A child process created with fork() gives up the inherited set without any operation on it; see
        QoreDbiForkContainer
    */
    QoreDbiForkContainer<stmt_set_t> stmt_set;
    //! placeholders with the driver data of statements destroyed in another thread than the one holding the connection
    /** Protected by m, and closed by the thread holding the connection when its transaction ends; a child process
        created with fork() gives up the inherited list without any operation on it (see QoreDbiForkContainer)
    */
    QoreDbiForkContainer<std::vector<SQLStatement*>> orphan_stmts;

    //! closes the placeholders (or frees their handles if \a close is false); called with m held
    DLLLOCAL void orphansDone(bool close, ExceptionSink* xsink);
};

#ifdef DEBUG
//! the faults that dbg_ds_reconnect_check_fault() makes the reconnect check of the calling thread show (qore#8669)
enum qore_ds_dbg_reconnect_check_fault_e : int {
    //! no fault: the check decides as the policies do
    QDS_DBG_RECONNECT_CHECK_NONE = 0,
    //! the check refuses without raising an exception
    QDS_DBG_RECONNECT_CHECK_SILENT_REFUSAL = 1,
    //! the check raises an exception and reports that the reconnect is allowed
    QDS_DBG_RECONNECT_CHECK_ALLOW_WITH_EXCEPTION = 2,
};

//! sets the fault of the reconnect check of the calling thread; see qore_ds_dbg_reconnect_check_fault_e
DLLLOCAL void qore_ds_dbg_set_reconnect_check_fault(int fault);
#endif

#endif
