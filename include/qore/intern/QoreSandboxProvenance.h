/* -*- mode: c++; indent-tabs-mode: nil -*- */
/* Copyright (C) 2026 Qore Technologies, s.r.o.; see COPYING.MIT for license terms. */

#ifndef _QORE_SANDBOX_PROVENANCE_H
#define _QORE_SANDBOX_PROVENANCE_H

#include <qore/QoreSandboxManager.h>
#include <qore/QoreParseOptions.h>
#include <qore/qore_thread.h>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <memory>
#include <utility>
#include <vector>

class AbstractQoreNode;
class ResolvedCallReferenceNode;
class QoreObject;
class QoreProgram;
class QoreClass;
class ProgramThreadCountContextHelper;
struct ThreadLocalProgramData;
class ThreadData;
class ExceptionSink;
class QoreSandboxContext;
class QoreTypeAccount;
struct QoreProgramCreationRecord;

//! Returns the number of accesses refused to the code of the calling thread; see
//! SandboxManager::getThreadAccessRefusals() (qore#10461)
DLLLOCAL int64 qore_get_thread_access_refusals(QoreAccessKind kind);

//! Immutable intersections; the constituent managers remain live, referenced policies.
class QoreSandboxComposition {
public:
    //! Returns a referenced intersection, flattening and deduplicating its borrowed arguments.
    DLLLOCAL static QoreSandboxManager* combine(const std::vector<QoreSandboxManager*>& managers);
    //! Returns a referenced intersection for counting threads of code that \a governing governs, or \a governing itself
    /** It remembers which members are those of \a governing: only their limits are named to the code; see ownsAccount()

        @param governing the sandbox that governs the code, not nullptr
        @param enclosing the other sandboxes that the threads count against
    */
    DLLLOCAL static QoreSandboxManager* combineAccount(QoreSandboxManager* governing,
        const std::vector<QoreSandboxManager*>& enclosing);
    //! Returns true unless \a account is of combineAccount() and \a member is not one of its governing sandbox
    DLLLOCAL static bool ownsAccount(const QoreSandboxManager* account, const QoreSandboxManager* member);
    DLLLOCAL static bool same(const QoreSandboxManager* a, const QoreSandboxManager* b);
    //! Returns the unique monotonic ID of \a manager (0 for nullptr), never reused after destruction (qore#8988)
    DLLLOCAL static uint64_t getManagerId(const QoreSandboxManager* manager);
    //! Returns the members of a composition, or nullptr if the manager is null or not a composition
    DLLLOCAL static const std::vector<QoreSandboxManager*>* members(const QoreSandboxManager* manager);
    //! Returns the members of a composition, or nullptr if the manager is not a composition
    DLLLOCAL static const std::vector<QoreSandboxManager*>* members(const QoreSandboxManager& manager);
    //! Returns the account of a manager that is not a composition: that of its isolation domain, or its own if it has
    //! none; can throw std::bad_alloc
    DLLLOCAL static std::shared_ptr<QoreTypeAccount> getTypeAccount(const QoreSandboxManager* sm);

    //! Counts a refused access for a manager that is not a composition; see qore_count_access_refusal()
    DLLLOCAL static void countAccessRefusal(QoreSandboxManager& sm, QoreAccessKind kind);

    //! Registers a cancel callback with the manager, or with each member of a composition (it is then called once)
    DLLLOCAL static void addCancelCallback(QoreSandboxManager& sm, void* context,
        QoreSandboxManager::cancel_callback_t callback);
    //! Removes the cancel callbacks of \a context from the manager, or from each member of a composition
    DLLLOCAL static void removeCancelCallback(QoreSandboxManager& sm, void* context);

    //! Returns true if the file-system policy of the manager declares the path as the governed code's own
    /** The path is the code's own if it is equal to or below the sandbox root or one of the allowed paths (whole
        components) and not equal to or below one of the denied paths; a composition declares it only if each of its
        members does.  The decision is lexical: \a path must be absolute and folded (no \c "." or \c ".." components,
        no repeated separators; see qore_fold_path_lexically()), and it is compared with the canonical paths of the
        rules without any access to the file system, so that it does not depend on the state of the file system
        (qore#9181).  A default policy that allows paths not listed declares none of them
    */
    DLLLOCAL static bool ownsPathLexically(const QoreSandboxManager& manager, const std::string& path);

    //! Gives a new manager the isolation domain of the sandbox that governs the code that creates it, if any
    //! (qore#6536)
    /** @return 0 for OK, -1 if the creating code's sandbox combines the sandboxes of different isolation domains
        (or one with a domain and one without), which cannot create a sandbox (\c SANDBOX-ISOLATION-ERROR is raised)
    */
    DLLLOCAL static int inheritIsolationDomain(QoreSandboxManager* sm, ExceptionSink* xsink);

    //! Gives the isolation domain of a manager, folding a composite (qore#6536, qore#7009)
    /** A composite has the domain that its members with a domain have (a member without one adds nothing); if they
        have different domains, or one of them is mixed (a copy of such a composite), it is mixed.

        @param sm the manager
        @param domain the domain; empty if none, MixedIsolationDomain if mixed

        @return 1 if the manager has a domain, 0 if it has none, -1 if it is mixed
    */
    DLLLOCAL static int foldIsolationDomain(const QoreSandboxManager* sm, std::string& domain);

    //! Returns true if the calling code's governing sandbox is mixed (see foldIsolationDomain()) (qore#7009)
    /** Fails closed: true if the sandbox cannot be resolved for lack of memory while isolation domains are in use
    */
    DLLLOCAL static bool callerIsMixed();

    //! what dbgHeldRuleRead() found (qore#8727)
    struct HeldRuleReadInfo {
        //! the denied paths of the held file-system rule set, before and after the call
        size_t held_paths_before = 0;
        size_t held_paths_after = 0;
        //! the denied address ranges of the held network rule set, before and after the call
        size_t held_ranges_before = 0;
        size_t held_ranges_after = 0;
        //! the denied paths and ranges that a new read sees after the call
        size_t new_paths = 0;
        size_t new_ranges = 0;
        //! true if the held sets kept their contents during the call
        bool held_intact = false;
        //! the rule sets retired during the call
        uint64_t retired = 0;
        //! the retired rule sets not freed at the end of the call
        uint64_t pending = 0;
        //! the number of retired rule sets that starts a reclamation pass
        uint64_t batch = 0;
    };

    //! for the tests: holds a read of the file-system and the network rules of @p sm while @p change runs (qore#8727)
    /** @return 0 for OK, -1 if the rules could only be read under the lock of their changes (nothing is called)
    */
    DLLLOCAL static int dbgHeldRuleRead(QoreSandboxManager& sm, const std::function<void()>& change,
        HeldRuleReadInfo& info);

    //! the accesses of published rule sets by the checks (qore#8727; counted in debug builds only, else 0)
    struct RuleReadStats {
        //! the accesses
        int64_t checked = 0;
        //! the accesses made outside a read section of the rules: each one is an error
        int64_t unprotected = 0;
    };

    //! for the tests: returns the accesses of published rule sets by the checks since the process started (qore#8727)
    DLLLOCAL static RuleReadStats dbgRuleReadStats();

#ifdef DEBUG
    //! for the tests: calls \a call with the lock held that a thread takes to set the isolation domain of \a sm
    DLLLOCAL static void dbgCallWithDomainLock(QoreSandboxManager& sm, const std::function<void()>& call);
#endif

    //! The mixed isolation domain value: never a domain that can be set (see qore_isolation_domain_is_mixed())
    DLLLOCAL static const std::string& MixedIsolationDomain;

    //! Returns the isolation domain of a manager that governs code, or nullptr if it has none (qore#6536)
    /** The domain of a manager cannot change once it governs code, so it is read without a lock; a composite has no
        domain of its own (see its members)
    */
    DLLLOCAL static const std::string* governingIsolationDomain(const QoreSandboxManager* sm);

    //! Returns true if a manager, or a member of a composite, has an isolation domain (qore#6948)
    /** For a manager that governed code; the domain is read under its lock, and nothing is allocated
    */
    DLLLOCAL static bool hasIsolationDomain(const QoreSandboxManager* sm);

    //! Marks the manager as governing code: its isolation domain is fixed from then on (qore#6536)
    DLLLOCAL static void setGoverns(QoreSandboxManager* sm);

    //! Checks the file system access to a canonical path without resolving it again (qore#7518)
    /** For a path that was resolved and then pinned (opened without following a link along it): the rules apply to
        the path as given, which is not resolved again, so that the decision applies to the object pinned; a composite
        manager checks it with each of its members

        @param sm the manager
        @param canon the canonical path, absolute and without a link
        @param path the path as the caller gave it, for errors
        @param mode the QSEC_* access
        @param procfs whether the object is on procfs, as q_procfs_at(), q_procfs_fd() or q_procfs_path() returned it:
        the object pinned or opened answers where there is one, as the file system at a path can change
        @param xsink for the exception of a denial

        @return true if the access is allowed
    */
    DLLLOCAL static bool checkCanonicalFilesystemAccess(QoreSandboxManager& sm, const char* canon, const char* path,
            int mode, int procfs, ExceptionSink* xsink);

    //! Checks the access of a file system policy to a path by its name; a composition asks each of its members
    /** The error of a path that cannot be resolved (\c SANDBOX-PATH-ERROR) tells what is there, so the policy is asked
        for the place where it is met first, and a denial of any member comes before the error

        @param fs the policy
        @param path the path as given
        @param mode the QSEC_* access
        @param xsink for the exception of a denial
        @param path_xsink set to a sink with the first path error met in a place that the policy of the member allows

        @return false if the access is denied, with an exception in \a xsink; if it is true, the access is only allowed
        if \a path_xsink is not set
    */
    DLLLOCAL static bool checkAccess(QoreFilesystemSecurityManager& fs, const char* path, int mode,
            ExceptionSink* xsink, std::unique_ptr<ExceptionSink>& path_xsink);

    //! Checks the access to a path by its name with each of the given sandbox managers
    /** As with a composition, a denial of any of them comes before the error of a path that cannot be resolved

        @param managers the sandbox managers
        @param path the path as given
        @param mode the QSEC_* access
        @param xsink for the exception of a denial, or for the error of the path
        @param denied_by if not nullptr, set to the sandbox manager whose check raised the exception, which can also be
        another one than a denial, for a caller that raises a refusal again with a text of its own (see
        QoreAccessDeciderHelper)

        @return true if the access is allowed
    */
    DLLLOCAL static bool checkFilesystemAccess(const std::vector<QoreSandboxManager*>& managers, const char* path,
            int mode, ExceptionSink* xsink, QoreSandboxManager** denied_by = nullptr);

private:
    //! Checks the access of a file system policy to a canonical path (see checkCanonicalFilesystemAccess())
    DLLLOCAL static bool checkCanonicalAccess(QoreFilesystemSecurityManager& fs, const char* canon, const char* path,
            int mode, int procfs, ExceptionSink* xsink);
};

//! Captures provenance, returning nullptr when no sandbox governs execution and no origin is recorded.
/** @param code_pgm the Program whose code an object created now runs (its class's), or nullptr for an object of a
    builtin class: the functional-domain restrictions of the creating code are recorded too if the code runs where the
    creating code is not on the stack (see qore_creation_origin_for()) (qore#6520, qore#6844), with the restrictions
    that a Program that the creating code would create takes, which the Programs that the object's methods create
    take instead (qore_record_program_creation_restrictions(), qore#7039)
    @param spans true if a base class of the object's class has the code of another Program
    @param capability if not nullptr, set to true if the object is a capability (see qore_creation_by_lending_code())
    @param undetached if not nullptr and the creation is detached from trusting sandboxes (see
    qore_sandbox_call_detached()), set to the referenced context that the creation would have recorded without it
    (for the owner of an object, see qore_object_private::setCreatorOwnership(); qore#7745), else left unchanged
    @param builtin_class true for an object of a builtin class (also one of a binary module): its methods run where
    the code that creates it is not on the stack, so the restrictions of that code are recorded, and a builtin method
    that checks its caller when it runs applies them (qore#7039); they are restrictions of the creating code's own, so
    a detached call does not leave out the context that records them (qore#7745)
    @param lent_state if not nullptr, set to true if the object's state is lent state (qore#7983): its class's code is
    a module's (or spans Programs), and the code that creates it is not restricted from a domain that a host grant
    lends, so that it can hold what that code may use (see qore_object_private::lent_state)
    @param unmanaged_sandboxed if not nullptr, set to true if no sandbox manager of the calling code is recorded
    (nothing is recorded and nullptr is returned, or only the restrictions of the creating code are) while the code
    of a sandboxed %Program (by its flag, see qore_program_is_sandboxed()) is on the thread's stack as the lookups of
    its sandbox walk it, though no sandbox manager governs it (C++ code removed the %Program's manager with
    QoreProgram::setSandboxManager(), for example), else left unchanged; looked up only once a sandbox was ever seen
    in the process (qore#9328); for an object that a builtin method creates for its caller, without the receiver's
    frames and call %Program context, as the managers are looked up (qore#9581)

    In a detached call (qore_sandbox_call_detached()), the trusting managers that governed its caller are left out of
    the context that is returned (nullptr if nothing else is recorded); the context of restricted code, and of code
    with restrictions of its own, is captured as outside of it (qore#7745)
*/
DLLLOCAL QoreSandboxContext* qore_capture_sandbox_provenance(const QoreProgram* code_pgm = nullptr,
    bool spans = false, bool* capability = nullptr, QoreSandboxContext** undetached = nullptr,
    bool builtin_class = false, bool* lent_state = nullptr, bool* unmanaged_sandboxed = nullptr);

//! Returns true if an object of a module's class that the calling code creates now would record a provenance
/** As qore_capture_sandbox_provenance() decides for module code: a governing sandbox (also a trusted one, unless a
    detached call leaves it out), any restriction of the creating code, of every functional domain, including those of
    a restricted Program that calls code without restrictions of its own (the host's code, for example), or the
    restrictions for the creation of Programs that the thread carries (qore#8804)

    Such an object (and what it holds) could not be registered for every caller of the process by trusted code
    (SandboxManager::isProcessWideRegistrationAllowedFor()), so trusted infrastructure that publishes what it builds
    has trusted code build it instead.  Fails closed: a provenance that would record an unresolved restriction counts,
    and so do the restrictions of the calling code for a value of other code (a %Program's own class or a closure),
    whose provenance records less.

    @throw std::bad_alloc if the context of a detached call cannot be allocated

    @note keep in step with qore_capture_sandbox_provenance()
*/
DLLLOCAL bool qore_creation_records_provenance();

//! Calls code whose creations do not record the trusting sandboxes that govern its caller (qore#7745)
/** See SandboxManager::callDetached(): refused (\c SANDBOX-CAPABILITY-ERROR) to restricted code and when a sandbox
    that governs the caller has an isolation domain (or is mixed), and fails closed if the sandboxes cannot be resolved.
    The code runs governed as its caller is (interrupts, limits, accounting); only the provenance that objects and call
    references created while it runs record leaves out the managers that governed the caller when it was entered.

    @param code the code to call
    @param args the arguments, or nullptr
    @param xsink for exceptions

    @return the value that \a code returns
*/
DLLLOCAL QoreValue qore_sandbox_call_detached(const ResolvedCallReferenceNode* code, const QoreListNode* args,
    ExceptionSink* xsink);

//! Runs code while the creations of the current thread leave out the given managers (qore#7745)
/** For library code that runs a call detached from sandboxes that it decided are trusting (the build of a
    process-shared lazy value, see QoreLazySharedBase): nothing is checked here
*/
class QoreSandboxDetachHelper {
public:
    //! Leaves out the managers that \a ctx records (referenced while the helper exists); \a ctx may be nullptr
    DLLLOCAL QoreSandboxDetachHelper(const QoreSandboxContext* ctx);
    DLLLOCAL ~QoreSandboxDetachHelper();

    //! Returns true if \a sm, or every member of it if it is a composition, is left out by this or an outer helper
    DLLLOCAL bool omits(const QoreSandboxManager* sm) const;

    DLLLOCAL QoreSandboxDetachHelper(const QoreSandboxDetachHelper&) = delete;
    DLLLOCAL QoreSandboxDetachHelper& operator=(const QoreSandboxDetachHelper&) = delete;

private:
    //! the context that holds the managers, referenced, or nullptr
    const QoreSandboxContext* ctx = nullptr;
    //! the managers left out (the members of compositions)
    std::vector<const QoreSandboxManager*> managers;
    //! the outer helper on the thread, or nullptr
    const QoreSandboxDetachHelper* previous = nullptr;
    //! true if the helper is on the thread's stack
    bool pushed = false;

    DLLLOCAL bool omitsOne(const QoreSandboxManager* sm) const;
};

//! Returns true if a value carries no sandbox provenance and no code of a sandboxed Program (qore#7745)
/** The rule of the process-wide registrations of trusted (governed) code (see
    qore_check_process_wide_registration_of()) and of the values that the build of a process-shared lazy value
    publishes: an object or a call reference (also in lists and hashes, in the members of objects at every access
    level and in the objects of method references; each visited once; fails closed for a value nested too deeply or
    too large, or whose members cannot be read now) passes if it
    records no sandbox provenance (the restrictions of the code that created it, without a sandbox, refuse nothing:
    qore#8245), and its code (an object's class, a
    closure's, function's or method's code) is not the code of a sandboxed Program (D1: such code is governed by that
    Program's sandbox whoever calls it)

    @param v the value
    @param desc if not nullptr and the value does not pass, set to a description of the value that does not
    @param deep true for the deep check
    @param governed true if code that a sandbox governs makes the value process-wide (a lazy shared value that it
    created, qore#8245): a callback is then also refused if it is bound to an object or of a kind that the check does
    not know (the rule of a registration of such code)
    @param bound_callback if not nullptr, set to true if the value was refused for a bound or unknown-kind callback
    @param sandboxed_capability if not nullptr, set to true if the value was refused for a capability that enters a
    sandboxed Program (qore#9037)

    @return true if the value passes; may throw std::bad_alloc
*/
DLLLOCAL bool qore_sandbox_value_is_detached(const QoreValue v, std::string* desc = nullptr, bool deep = true,
        bool governed = false, bool* bound_callback = nullptr, bool* sandboxed_capability = nullptr);

//! The check of qore_sandbox_value_is_detached() with the remedy of a value that exceeds a limit of the check (qore#8245)
/** For a value whose refusal is not raised as a registration's: the value of a lazy shared value

    @param v the value
    @param desc set to a description of the value that does not pass, if it does not
    @param deep also what objects, closures and the private data of builtin classes hold
    @param limit_remedy the remedy that the description of a value that exceeds a limit of the check (it is nested too
    deeply, or holds too many graph nodes or values; qore#6947) names after the limits; not nullptr
    @param provenance_failure if not nullptr, set to true when the check failed because of sandbox or restriction
    provenance (and false otherwise, including when it passed or failed for a limit, reference, or unreadable/busy
    state)
    @param governed true if code that a sandbox governs makes the value process-wide (a lazy shared value that it
    created): a callback is then also refused if it is bound to an object or of a kind that the check does not know
    @param bound_callback if not nullptr, set to true if the value was refused for such a callback
    @param sandboxed_capability if not nullptr, set to true if the value was refused for a capability holder that
    enters a sandboxed Program (qore#9037)
    @param stopped if not nullptr, set to true if the check was stopped at a checkpoint (a cancellation or an
    interrupt of the thread, or a limit of the sandbox of the calling code), rather than refusing the value itself
    (qore#6947)

    @return true if the value passes; may throw std::bad_alloc
*/
DLLLOCAL bool qore_sandbox_value_is_detached(const QoreValue v, std::string& desc, bool deep, const char* limit_remedy,
    bool* provenance_failure = nullptr, bool governed = false, bool* bound_callback = nullptr,
    bool* sandboxed_capability = nullptr, bool* stopped = nullptr);

//! Returns how many walks of values the state of the calling thread's code has stopped in the thread (qore#7002)
/** Such a walk (of the check of a registration, a publication or the value of a lazy build, or of the marking of
    registered objects) ends at a checkpoint for a cancellation or an interrupt of the thread, or a limit of the sandbox
    of its code.  The error that it causes can have the code of a refusal of the value; a caller that keeps an error for
    others compares the counts before and after the call.
*/
DLLLOCAL unsigned qore_value_check_stops();

//! The publication of qore_freeze_published_objects() with the IDs of the classes selected (qore#6945)
/** @param trusted_build true for the process-shared commit of a lazy value (LazySharedValue::setPublicationClasses()),
    whose build is trusted: the calling code's admission does not apply (the get() of any caller commits it), and the
    value is published as by code that no sandbox governs
    @param governed_creator with \a trusted_build: true if code that a sandbox governs created the lazy value; then
    only the objects that its sandbox created detached are frozen (qore#8574), not an object of the host or of
    another sandbox that the value holds
    @param creator with \a governed_creator: the sandboxes that governed the creation of the lazy value (the context
    that its build is detached from), or of its builder, which decide which detached creations are its sandbox's;
    nullptr: a selected detached object refuses the commit (fails closed; see QoreSandboxCreatorMatcher)
    @param what what the caller does, for the error messages ("cannot <what>: ...")
    @param strict true for a strict publication (qore#8992): an object that the value reaches and that the publication
    does not freeze (of an unselected class, or, governed, of a selected class that the publisher did not create
    detached) must be frozen (marked as shared) or a constant of the process, else the publication is refused before
    any shared mark
    @param wait_locks true: a publication of code that no sandbox governs waits for the locks of the objects and of the
    captured variables that the value reaches, as a registration does (for a value in use by other threads, such as a
    logger); the calling thread must hold none of them.  No lock of private data is waited for, and a publication of
    code that a sandbox governs waits for none (qore#9880)
*/
DLLLOCAL int qore_freeze_published_objects_intern(const QoreValue value, const qore_classid_t* cids, size_t count,
        bool trusted_build, bool governed_creator, const QoreSandboxContext* creator, bool strict,
        ExceptionSink* xsink, const char* what = "publish a value", bool wait_locks = false);

//! The check of a published value (SandboxManager::checkPublishedObjects(); qore#8992)
/** Walks \a value as a publication of the calling code walks it before its first mark, with the same refusals, and
    refuses it if an object that the walk reaches is neither frozen (marked as shared) nor a constant of the process.
    Waits for no lock.  An object below the root that passed such a check before (of the same kind: of code that a
    sandbox governs, or of code that none governs) is a leaf of the walk while nothing that such a check could miss
    changed since (see qore_publication_generation); one that is frozen but has no valid mark is walked, its members
    at every access level.  Once the whole check has passed, every object that it visited is
    recorded as checked (qore_object_private::setPublicationChecked()); a refused check records nothing.  Trusted code
    that shares an object vouches for the members that its class declares, which the check of code that no sandbox
    governs then does not read below the root (shareChecked(), WG_VOUCHED) (qore#8992).

    @return 0 if every object of the value is frozen, -1 if an exception was raised in \a xsink
    (\c SANDBOX-REGISTRATION-ERROR or \c SANDBOX-REGISTRATION-BUSY)
*/
DLLLOCAL int qore_check_published_objects_intern(const QoreValue value, ExceptionSink* xsink);

//! The check of a publication that marks nothing (SandboxManager::checkPublication(); qore#6945, qore#6947)
/** Makes the admission of the calling code and the walk of \a value that a publication of it
    (qore_freeze_published_objects_intern() without a trusted build) makes before its first mark, with the same
    refusals, and nothing after them: no object is marked as registered, pending or shared, and the references that the
    walk takes are released before it returns.  Waits for no lock.

    @return 0 if a publication of the value would pass that walk, -1 if an exception was raised in \a xsink
    (\c SANDBOX-REGISTRATION-ERROR or \c SANDBOX-REGISTRATION-BUSY as for the publication)
*/
DLLLOCAL int qore_check_publication_intern(const QoreValue value, ExceptionSink* xsink);

//! The check of the restricted origin of a value that code without restrictions registers to run later as its own
//! code (SandboxManager::checkUnrestrictedOrigin(); qore#8245)
/** Walks \a value with QoreDetachedValueCheck::setRestrictedOrigin(): refuses nothing for its origin (the
    restrictions of code without a sandbox need no protection, and sandboxed code is checked as itself when it runs),
    and fails closed on what cannot be checked.  Nothing is marked, and no lock is waited for.

    @return 0 if the value passes, -1 if \c SANDBOX-REGISTRATION-ERROR or another exception was raised in \a xsink
*/
DLLLOCAL int qore_check_unrestricted_origin_intern(const QoreValue value, ExceptionSink* xsink);

//! Resolves the class paths of a publication in the calling code's Program to their class IDs (qore#6945)
/** @return 0 if all were resolved, -1 with \c UNKNOWN-CLASS (or another exception) raised if not
*/
DLLLOCAL int qore_resolve_publication_classes(const QoreListNode* paths, std::vector<qore_classid_t>& cids,
        ExceptionSink* xsink);

//! Returns true if qore_check_process_wide_registration_of() would allow the registration, without an exception
//! (SandboxManager::isProcessWideRegistrationAllowedFor(); qore#7745); fails closed
DLLLOCAL bool qore_process_wide_registration_of_allowed(const QoreValue* values, size_t count);

//! Returns the decision of qore_check_process_wide_registration_of() for \a values, without an exception: 0 if it
//! would allow the registration, 8 if the check of the values was stopped, 10 if a value was refused at a bound of the
//! check (\a desc set for both), another code if it refuses the registration otherwise; fails closed (qore#6947)
DLLLOCAL int qore_process_wide_registration_of_decision(const QoreValue* values, size_t count, std::string& desc);
//! Returns true if the sandboxes that govern the current code governed the creation of an object (qore#6842)
/** For sandboxed code: true if every sandbox manager that governs the current code (the members of a composition) is
    one of those that governed the creation of the object, as recorded in its provenance \a creation (the
    provenance that an object created now would record is compared, see qore_capture_sandbox_provenance()).  False if
    no manager governs the current code (code that is sandboxed only by its Program's flag), if \a creation is
    nullptr, or if \a owned is false (an object that no sandbox owns: one that trusted code created, also while it
    served sandboxed code), and if the sandboxes cannot be resolved: it fails closed.  The caller decides that the
    code is sandboxed.
*/
DLLLOCAL bool qore_sandbox_current_code_created(const QoreSandboxContext* creation, bool owned);
//! Returns the sandbox of the code that calls a method of \a receiver, as an object that it created now would record it
//! (qore#9040)
/** As qore_capture_sandbox_provenance() captures the context of the current code, but without the provenance frames
    that the calls of \a receiver applied for it and the innermost frames of the calls of builtin methods: the
    receiver's provenance names the code that created it, never the code that calls it.  If the frames of the receiver
    cannot be told from the others, the context has no manager, so that it matches no sandboxed code (fails closed).
    Never nullptr.

    @throw std::bad_alloc
*/
DLLLOCAL QoreSandboxContext* qore_capture_receiver_caller_sandbox(const QoreObject& receiver);
//! The code that created the call reference that a builtin method is called through (qore#9565)
struct QoreCreationReference {
    //! the object of that code, or nullptr if it has none
    const QoreObject* self;
    //! true if the sandboxes of the Program of that code are not known: it was deleted, or it is sandboxed and no
    //! manager is left; no code owns the object that is created then
    bool lost;
    //! true if that Program is, or was, sandboxed: with \c lost, a sandbox governs the object that is created
    bool sandboxed;
};
//! While it exists, the objects that the current thread creates are created for the code that calls a method of
//! \a receiver (qore#9040)
/** For a builtin method that creates an object for its caller from its receiver (Datasource::newDatasource(), for
    example): the new object is governed and owned as one that the calling code creates with \c new.  If a Qore method
    of \a receiver makes the call, that method is the calling code (qore#9565).

    - The provenance is captured without the frames that the call of the method applied for \a receiver, and only these.
      The owner is decided for the calling code and its object, not for \a receiver, so that the creator of the receiver
      gains no right over what other code creates from it.
    - The current Program (getProgram()) is that of the calling code.  If the call entered the Program of a user class
      (a builtin variant that the class inherits beside an overload of its own), the thread is switched back to the
      Program that made the call.
    - The call Program context is the current Program as well: the call of the method had replaced it with the Program
      of the receiver.
    - A call reference creates for the code that created it, as a closure does, whoever calls it: the Program of that
      code is current, with that of the caller behind it, and its object decides the owner.  A reference holds both as a
      closure does (QoreCallRefCreatorOptions::creator_pgm, \c creator_self).  Unlike a closure, a reference to a method
      of a class with an overload can be called once its creator's Program was deleted, as it runs in the Program of the
      class: no code owns the object then, and a sandbox governs it if one ever governed the deleted Program.

    A Program that is made current here is not entered (ProgramThreadCountContextHelper::setCreationRecord()): no Qore
    code may run in the scope, and the thread's local data in the Program can be missing.  The Program is kept from
    being torn down while the scope exists, so that every lookup made here finds its sandboxes, or none does.

    Nothing is changed with no \a receiver.  Only around the creation of the object that the method returns.
*/
class QoreReceiverCallerCreationScope {
public:
    DLLLOCAL explicit QoreReceiverCallerCreationScope(const QoreObject* receiver);
    DLLLOCAL ~QoreReceiverCallerCreationScope();
    QoreReceiverCallerCreationScope(const QoreReceiverCallerCreationScope&) = delete;
    QoreReceiverCallerCreationScope& operator=(const QoreReceiverCallerCreationScope&) = delete;

private:
    //! the receiver and the reference of the enclosing scope, or nullptr
    const QoreObject* old;
    const QoreCreationReference* old_reference;
    //! the call Program context that is restored
    QoreProgram* old_call_pgm;
    //! see QoreCreationReference; set only for a call through a reference
    QoreCreationReference reference;
    //! the context of the Program that the call entered, which is current again after the scope, or nullptr if the
    //! thread was not switched back to the Program that made the call
    ProgramThreadCountContextHelper* entered_ctx = nullptr;
    //! the Program that the call entered and the thread's data there; set, and read, only if \a entered_ctx is
    QoreProgram* entered_pgm;
    ThreadLocalProgramData* entered_tlpd;
    //! the Program of the reference's creator while its teardown is held, or nullptr
    QoreProgram* held_pgm = nullptr;
    //! the context record of the reference's creator, constructed in \a record_storage, or nullptr
    ProgramThreadCountContextHelper* record = nullptr;
    //! (its class is complete only in qore_thread_intern.h, which this header does not include; the size is checked
    //! where it is constructed)
    alignas(uint64_t) unsigned char record_storage[128];

    //! switches the thread to the code that the object is created for
    DLLLOCAL void switchToCreator(ThreadData* td);
    //! makes the Program of the creator of the call reference current, with the thread's current one behind it
    /** @return false if the Program was deleted: nothing is changed
    */
    DLLLOCAL bool enterCreator(ThreadData* td, QoreProgram* pgm);
};
//! Creates an object that a builtin method of \a receiver returns to its caller (qore#9565)
/** The object is created in a QoreReceiverCallerCreationScope that covers only its construction: its provenance and
    its owner are those of the code that calls the method, not those of the code that created \a receiver.  An object
    that the receiver keeps for itself is created with <tt>new QoreObject</tt> instead (qore#6842); see
    design/sandbox-provenance.md and examples/test/runner/caller-creation-sites.txt.

    @param receiver the object whose builtin method creates the object (\c self in a qpp method)
    @param cls the class of the object
    @param pgm the Program of the object: the current one (getProgram()), in place of which the object gets the Program
    of the code that it is created for if that is another one (see QoreReceiverCallerCreationScope), or nullptr
    @param args the further arguments of the QoreObject constructor

    @throw std::bad_alloc
*/
template <typename T = QoreObject, typename... Args>
DLLLOCAL T* qore_new_caller_object(const QoreObject* receiver, const QoreClass* cls, QoreProgram* pgm,
        Args&&... args) {
    assert(!pgm || pgm == getProgram());
    QoreReceiverCallerCreationScope creation_scope(receiver);
    return new T(cls, pgm ? getProgram() : nullptr, std::forward<Args>(args)...);
}
//! Returns the receiver of the current QoreReceiverCallerCreationScope, or nullptr (qore#9040)
DLLLOCAL const QoreObject* qore_creation_receiver();
//! Returns true in a QoreReceiverCallerCreationScope where the owner of the object cannot be decided
/** Its receiver's frames cannot be told from the others, as a record of an elided frame is missing (qore#9040), and the
    object that is created there records the provenance of every frame; or the method is called through a call reference
    of sandboxed code whose sandboxes are not known (QoreCreationReference::lost; qore#9565).  The object takes
    qore_sandbox_unrecorded_owner() as its owner, which matches no sandboxed caller, if it records any provenance.
*/
DLLLOCAL bool qore_creation_receiver_lost();
//! Returns the creator of the call reference that the builtin method of the current QoreReceiverCallerCreationScope is
//! called through, or nullptr if it is not called through one (qore#9565)
DLLLOCAL const QoreCreationReference* qore_creation_reference();
//! qore_sandbox_current_code_created() for an object that is owned (\a owned true), for the code that calls a method
//! of \a receiver (qore#9040)
/** The managers of the current code are looked up as qore_capture_receiver_caller_sandbox() does: without the frames
    of \a receiver (with no \a receiver, without the innermost frames of the calls of builtin methods only), and with
    every frame if they cannot be told apart (fails closed)
*/
DLLLOCAL bool qore_receiver_caller_created(const QoreSandboxContext* creation, const QoreObject* receiver);
//! qore_sandbox_current_code_created() for an object that is owned (\a owned true), for the code that calls the builtin
//! method that creates an object in the current QoreReceiverCallerCreationScope (qore#9565)
/** The managers of the calling code are looked up as for the provenance of the new object: without the frames that the
    call of the method applied for its receiver, and with every frame if they cannot be told apart (fails closed).  Only
    called in a scope.
*/
DLLLOCAL bool qore_creation_caller_created(const QoreSandboxContext* creation);
//! How the creation of an object relates to the sandboxes of a publisher (qore#8574; see
//! QoreSandboxCreatorMatcher::match())
enum class QoreSandboxCreatorRelation : unsigned char {
    //! the publisher's sandbox created the object: the publication freezes it
    Same,
    //! the sandbox of another tenant, or no sandbox, created the object: the publication registers it, but does not
    //! freeze it
    Other,
    //! the creation cannot be compared with the publisher, or the creator shares only some of the publisher's
    //! sandboxes (also where the publisher runs in a sandbox nested in the creator's): the publication is refused
    //! (fails closed)
    Refuse,
};

//! Decides for many objects whether the code that the sandboxes recorded in a context govern created them, for the
//! publisher of a governed publication (qore#8574)
/** For a context captured earlier: the publisher of a governed publication (its detached creations, see
    qore_object_private::detached_creator), or the creator of a process-shared lazy value, whose value is published in
    the get() of any caller.  The managers of the context at the enforcement level of tenant isolation are resolved
    once; the caller keeps the context referenced while the matcher is used, which keeps them alive.  Fails closed:
    no context, a context that no manager governs, or a failed allocation refuses every creation; a context that
    only code-safety sandboxes govern created every object (such code owns every object, as for the owner rules).
    Not thread-safe: used by one thread at a time.
*/
class QoreSandboxCreatorMatcher {
public:
    //! Resolves the managers of \a code (nullptr: refuses every creation); never throws
    DLLLOCAL explicit QoreSandboxCreatorMatcher(const QoreSandboxContext* code);

    //! Returns how an object whose recorded creation context is \a creation relates to the publisher; never throws
    /** The managers at the enforcement level of tenant isolation of the publisher (P) and of the creation (C) are
        compared:
        - QoreSandboxCreatorRelation::Same: the publisher's managers are all among the creation's (the publisher's
          sandbox, or one that it encloses, created the object, as the owner rules decide); a publisher that only
          code-safety sandboxes govern created every object
        - QoreSandboxCreatorRelation::Other: the two share no manager (another tenant's object, or one that no
          tenant-isolation sandbox created)
        - QoreSandboxCreatorRelation::Refuse: they share some managers only, also where the creation's are all among
          the publisher's (the publisher runs in a sandbox nested in the creator's: the managers cannot tell a
          sandbox that the creating tenant's code nests, which must not keep the object from being frozen, from
          another tenant's code that composes its sandbox with the creator's, which must not freeze it), \a creation
          is nullptr (an object with no recorded creator), the publisher cannot be resolved, or a failed allocation
    */
    DLLLOCAL QoreSandboxCreatorRelation match(const QoreSandboxContext* creation) const;

private:
    //! refuses everything, every creation is the publisher's, or the managers are compared
    enum Mode : unsigned char {
        MATCH_NONE,
        MATCH_ALL,
        MATCH_MANAGERS,
    } mode = MATCH_NONE;
    //! the managers of the context at the enforcement level of tenant isolation (MATCH_MANAGERS)
    std::vector<const QoreSandboxManager*> managers;
    //! the managers of the creation context being compared, reused for every object
    mutable std::vector<const QoreSandboxManager*> scratch;
};
//! Returns true if the owner rules apply to the code that \a sm governs: its enforcement level is tenant isolation
/** The owner rules are the rules that keep the objects that a sandbox's code created apart from the code of other
    sandboxes: the sandboxed write and read rules of non-public members and the owner checks of
    SandboxManager::checkObjectOwnedByCaller().  qore_sandbox_current_code_created() decides with the governing managers
    that the rules apply to only, and code that no such manager governs owns every object.  The one place that decides
    which sandboxes the rules apply to (QoreSandboxManager::setEnforcementLevel())
*/
DLLLOCAL bool qore_sandbox_owner_rules_apply(const QoreSandboxManager& sm);
//! Returns true if the calling code may change an object as its owner: trusted code, or sandboxed code whose
//! sandbox created the object (qore#6842)
/** The caller is sandboxed as decided by qore_caller_is_sandboxed(); see qore_sandbox_current_code_created()
*/
DLLLOCAL bool qore_caller_created_object(const QoreObject& obj);
//! Returns true if the calling code may change an object as its owner, as qore_caller_created_object() decides, for the
//! owner checks (SandboxManager::checkObjectOwnedByCaller(), SandboxManager::isObjectOwnedByCaller(),
//! qore_caller_owns_object(), qore_check_caller_owns_object(); qore#8570)
/** The provenance frames that the calls of methods of \a obj applied for it as their receiver do not count, wherever
    they are on the stack, unless code of another object runs under one (a call of a method of an object whose
    provenance is that frame's context, such as a copy of \a obj, applies no frame of its own); nor do the innermost
    frames that the calls of builtin methods applied for their receivers while the builtin's own code makes the check
    (its call's stack location is the innermost one; not in Qore code that it calls back).  The object's provenance
    governs what the object's code does, not whether the code that called the method may change the object, so
    trusted code may change an object that trusted code created while it served sandboxed code (one that is governed
    by a sandbox but owned by none), as it may change any object.  Every other frame counts, as do the Programs of the
    stack and the sandboxes of the thread: sandboxed code that called the method, code that it gave other code (a
    closure) and code that acts for it (a method of another object of its provenance) are decided as before.  Fails
    closed as qore_caller_created_object(), and counts every frame while a record of a call that applied no frame
    could not be made (ThreadData::receiver_elision_lost)
*/
DLLLOCAL bool qore_owner_check_caller_created_object(const QoreObject& obj);
//! Returns the context of the current code that an object whose provenance is \a creation is transferred to, or
//! nullptr (qore#6842)
/** Only for code that a sandbox at the enforcement level of tenant isolation governs, every such sandbox of which
    \a creation names (the object was created while that code was served); the context is referenced for the caller
    and keeps the functional-domain restrictions of \a creation.  Fails closed (nullptr) if the sandboxes cannot be
    compared
*/
DLLLOCAL QoreSandboxContext* qore_sandbox_transfer_owner_context(const QoreSandboxContext* creation);
//! Why qore_sandbox_program_owner_context() made no owner context (qore#9135)
enum class QoreSandboxProgramOwnerError {
    //! no error: an owner context was made
    None,
    //! no sandbox at the enforcement level of tenant isolation governs the Program's code
    NoTenantSandbox,
    //! a sandbox at the enforcement level of tenant isolation that does not govern the Program governed the creation
    //! of the object
    OtherSandbox,
    //! the sandboxes at the enforcement level of tenant isolation that govern the Program's code are not those of one
    //! tenant: they have different isolation domains, or several of them have none
    MixedTenants,
    //! the sandboxes could not be resolved or compared for lack of memory
    NoMemory,
};
//! Returns the owner context of an object that trusted code hands to the code of a Program, or nullptr (qore#9135)
/** The context names the sandbox that governs the code of \a pgm (its own manager combined with the sandbox of the
    code that created it, see qore_program_private::getSandboxManagerRef()), so that the owner rules give the object to
    code whose sandboxes at the enforcement level of tenant isolation are all among those (the code of \a pgm and of
    every Program that the same sandbox governs).  Only if such a sandbox governs \a pgm, and only for an object whose
    creation (\a creation, its provenance; nullptr for an object that trusted code created while it served no
    sandboxed code) no other sandbox at that level governed: an object created for another tenant is never handed to
    this one; nor is an object handed to a %Program that the sandboxes of several tenants govern (sandboxes at that
    level with different isolation domains, or several without one), as the owner rules would give it to each of
    them.  The context is referenced for the caller and keeps the functional-domain restrictions of \a creation.
    Fails closed (nullptr, \a err set) if the sandboxes cannot be resolved
*/
DLLLOCAL QoreSandboxContext* qore_sandbox_program_owner_context(QoreProgram& pgm, const QoreSandboxContext* creation,
    QoreSandboxProgramOwnerError& err);
//! Returns the isolation domain of the sandbox that governs the Program of the calling code (qore#9135)
/** The Program of qore_get_caller_program(); the domain of qore_caller_isolation_domain() for code that restricted
    code created or declared and that runs in another Program, or if the Program is not known; empty if none,
    QoreSandboxComposition::MixedIsolationDomain if mixed or if the sandboxes cannot be resolved (fails closed).  See
    SandboxManager::getCallerProgramIsolationDomain()
*/
DLLLOCAL std::string qore_caller_program_isolation_domain();
//! Hands an object that trusted code created to the code of a Program, whose sandbox then owns it (qore#9135)
/** See SandboxManager::transferObjectToProgram(); raises \c SANDBOX-ACCESS-ERROR if the transfer is refused

    @return 0 if the code of \a pgm owns \a obj now, -1 if an exception was raised
*/
DLLLOCAL int qore_transfer_object_to_program(QoreObject& obj, QoreProgram& pgm, ExceptionSink* xsink);
//! Returns the provenance of an object that trusted class code creates in a method of an object that a sandbox owns
//! (qore#6842)
/** The object is owned as the object whose method creates it, whose owner context is \a owner: the result names the
    sandboxes of \a owner and also those of \a creation, the provenance captured for the creating code, that \a owner
    does not name (such as a sandbox at the enforcement level of code safety), so that the restrictions of the creating
    code keep governing the object; the sandboxes at the enforcement level of tenant isolation of \a creation are
    those of \a owner already (the rule applies only then), so the owner of the object is the same.  Keeps the
    functional-domain restrictions of \a creation (qore#6520).  Returns \a owner referenced if it names every sandbox
    of \a creation and has the same restrictions, otherwise a new referenced context; nullptr if an allocation fails
*/
DLLLOCAL QoreSandboxContext* qore_sandbox_owned_creation_context(const QoreSandboxContext* owner,
    const QoreSandboxContext* creation);
//! Returns the owner of an object that a sandbox owns but whose owner context could not be made (qore#7921)
/** When qore_sandbox_owned_creation_context() fails, the object is given this owner, which names no sandbox manager:
    no sandboxed caller at the enforcement level of tenant isolation created it (qore_sandbox_current_code_created()),
    so the owner rules refuse it to every such caller, and the reads of the whole object are refused to trusted code
    that serves sandboxed code, as for an object that another sandbox owns; only code that no sandbox governs (or only
    sandboxes at the enforcement level of code safety) reads it as a whole.  An object created by trusted class code in
    a method of such an object takes this owner as well, and such an object cannot be transferred.

    A static context that is never freed, made without allocating: it is referenced and dereferenced as any owner
    context (its reference count never drops to zero), so the code that releases owners needs no special case
*/
DLLLOCAL QoreSandboxContext* qore_sandbox_unrecorded_owner();
#ifdef DEBUG
//! Makes the next \a count calls of qore_sandbox_owned_creation_context() fail as if no memory could be allocated
//! (debug builds, for tests; qore#7921)
DLLLOCAL void qore_dbg_fail_next_owned_creation_contexts(int count);
#endif
//! Returns the functional-domain restrictions that an object or call reference created now records (qore#6844)
/** Its code runs for the code that creates it: the restrictions of that code are recorded if the code that it runs
    is the code of a module (a library module or one loaded by its path, also when module code creates it), whose
    Program does not decide for the code that calls it, of a base class of a module (\a spans), or builtin code
    (\a code_pgm is nullptr, for a call reference); empty for the code of a Program that is not a module's (the
    creating Program's own, or the host's that it imported), which runs with that Program on the stack, or if the
    creating code has no restrictions

    @param code_pgm the Program whose code the object or call reference runs, or nullptr for builtin code
    @param spans true if a base class of the object's class has the code of another Program
*/
DLLLOCAL QoreParseOptions qore_creation_origin_for(const QoreProgram* code_pgm, bool spans = false);
//! Records the functional-domain restrictions of the code that creates a call reference (qore_creation_origin_for())
/** Called by the constructor of each run-time call reference class once the reference is complete (qore#6520,
    qore#6844); does nothing if they are empty

    Also records what the host attestation's walk counts for a reference or closure to the code of a Program that is
    not a module's (qore#8257): the tag (QoreSandboxContext::attest_untrusted) if untrusted code creates it, the
    creating Program or the chain origin's mask if they lack bits of an attestation that the code's Program is in

    @return true if the reference or closure is created on a thread whose chain origin is not clean: the caller keeps
    it in the reference's flag, which qore_get_call_reference_provenance() turns into the tag once a host attestation
    exists, so that it costs nothing until then
*/
DLLLOCAL bool qore_capture_call_reference_origin(const ResolvedCallReferenceNode* ref, const QoreProgram* code_pgm);
//! Records that the own Program of a closure is not the one that compiled its code, if it is not (qore#7202)
/** The variant of the closure is then called through the call path, which holds the Program that compiled it before
    anything of the variant is read and runs the closure in it (UserVariantBase::FAST_CALL_BLOCK_RUNS_FOREIGN,
    UserClosureFunction::evalForeignClosure())

    @param closure the closure, which is created
    @param exec_pgm the closure's own Program: the Program of its object, or the Program current where it is created

    @return true if the closure's own Program is not the one that compiled its code
*/
DLLLOCAL bool qore_closure_note_execution_program(const ResolvedCallReferenceNode* closure,
    const QoreProgram* exec_pgm);
//! Returns true if a sandbox governs the Program of the class of the object, now (qore#7305, qore#7576)
/** The Program whose code declares the class (its source Program, also for a class imported into another Program)
    or one of its base classes, or the Program that the object holds a dependency reference to: that of its class's
    namespace, into which the class may have been imported (see qore_class_private::execConstructor()), not that of
    the code that created it.  A Program counts if it is sandboxed (qore_program_is_sandboxed(): its own sandbox,
    that of the code that created it or committed code in it, now or at any time before); a source Program that has
    released the class counts as it was then (fails closed)
*/
DLLLOCAL bool qore_object_program_is_sandboxed(const QoreObject* obj);
//! Returns true if a sandbox that does not trust its code governs the Program of the class of the object, now
//! (qore#6843)
/** The sandboxes are those of qore_object_program_is_sandboxed(); a sandbox does not trust its code if it refuses
    uncontrolled APIs (QoreSandboxManager::trustsUncontrolledApis(); for a composition, if any member refuses them), as
    for SandboxManager::isRestricted().  Fails closed: true if the sandboxes cannot be resolved, and for a Program
    marked sandboxed (qore_program_is_sandboxed()) whose sandboxes are gone or that has none
*/
DLLLOCAL bool qore_object_program_is_restricted(const QoreObject* obj);
//! Returns true if a sandbox that does not trust its code governs the given Program; fails closed (qore#7303)
/** As qore_object_program_is_restricted(), for a Program; false for nullptr (builtin code)
*/
DLLLOCAL bool qore_program_is_restricted(const QoreProgram* pgm);

//! The time that the exit blocks of trusted code have after an interrupt of a sandbox
/** QORE_SANDBOX_CLEANUP_TIME_US for each request of a sandbox, for all calls in it; it starts with the first check for
    cancellation that an exit block makes, or if an operation with a cancel callback runs in one: with the request, or
    with the operation if that comes later.  At its end every wait is woken, so that its thread checks again, and the
    callbacks of the operations that exit blocks began are called.  Kept outside of the sandbox, whose class is public
    and has no room for it.  This class is the only place that gives a cleanup time after an interrupt: if timeLeft()
    returns false and holdCallback() does nothing, an interrupt ends it at once
*/
class QoreSandboxInterruptCleanup {
public:
    //! Returns true if no interrupt of the sandbox ends an exit block of trusted code now
    /** Starts the time if an interrupt is requested; for a composition, that of each member
    */
    DLLLOCAL static bool timeLeft(QoreSandboxManager& sm);

    //! Holds the cancel callback of an operation that an exit block of trusted code begins on this thread
    /** Called before the callback is registered; nothing if no such block runs; may throw std::bad_alloc
    */
    DLLLOCAL static void holdCallback(void* context);

    //! Starts the time of the sandbox, whose interrupt is requested, if the callback with the context is held
    /** For a callback registered after the request, whose operation makes no check itself
    */
    DLLLOCAL static void startHeld(QoreSandboxManager& sm, void* context);

    //! Ends what holdCallback() started
    DLLLOCAL static void releaseCallback(void* context);

    //! Ends the time of the sandbox: a new request, or none any more
    DLLLOCAL static void reset(QoreSandboxManager& sm);
};
//! The restricted state of a sandboxed Program whose sandboxes are gone (it was deleted) and all trusted its code when
//! they were released (qore#9373)
/** Not 0, so every caller that tests for a restricted Program fails closed for it; the restricted classification of
    the code that captures a context or marks what it creates (qore_caller_has_restricted_code()) does not count it
*/
#define QORE_PROGRAM_RESTRICTED_RELEASED_TRUSTED 2
//! As qore_program_is_restricted(), but returns -1 if the sandboxes cannot be resolved for lack of memory, so that
//! each caller fails closed in its own direction (qore#7737)
/** @return 0 if not restricted, 1 if restricted, QORE_PROGRAM_RESTRICTED_RELEASED_TRUSTED for a sandboxed Program whose
    released sandboxes all trusted its code (restricted, as its sandboxes are gone; qore#9373), -1 if not known
*/
DLLLOCAL int qore_program_restricted_state(const QoreProgram* pgm);
//! Returns 1 if a sandbox with tenant isolation governs the given Program itself, 0 if none does (it is not sandboxed,
//! or every sandbox that governs it has the level QSEL_CODE_SAFETY), -1 if its sandboxes cannot be resolved for lack
//! of memory (qore#7146)
/** A Program marked sandboxed whose sandboxes are gone or that has none is isolated (fails closed)
*/
DLLLOCAL int qore_program_tenant_isolated_state(const QoreProgram* pgm);
//! Returns true and the ID of the Program of the class of the object in \a id if a sandbox governs that Program
/** As qore_object_program_is_sandboxed(), for the code that identifies the tenant whose code declares the class of an
    object (SandboxManager::getSandboxedProgramId(); qore#7110): the Program that declares the class, or else the first
    of its base classes that a sandboxed Program declares, or else the Program of the class's namespace
*/
DLLLOCAL bool qore_object_sandboxed_program_id(const QoreObject* obj, qore_program_id_t& id);
//! Returns the Program whose code a closure runs: the Program that defines it (qore#6520)
DLLLOCAL const QoreProgram* qore_closure_code_program(const ResolvedCallReferenceNode* closure);
//! Returns the restrictions of a callable value or object as a mask of parse options (see the public
//! qore_callable_origin_restrictions()), for code of the library that gates the callables it accepts (qore#7056)
DLLLOCAL QoreParseOptions qore_callable_origin_restrictions_po(const QoreValue v);
//! Calls host code with the host's parse options under the sandbox of another Program (SandboxManager::callGoverned())
/** @param factory the host code to call: it must have no restrictions (qore_callable_origin_restrictions_po())
    @param governed the Program whose sandbox governs the call and whose application the work belongs to (referenced
    by the caller for the call)
    @param args the arguments for \a factory
    @param xsink for exceptions: SANDBOX-CALL-GOVERNED-ERROR if the call is refused, or those of \a factory
*/
DLLLOCAL QoreValue qore_sandbox_call_governed(const ResolvedCallReferenceNode* factory, QoreProgram* governed,
    const QoreListNode* args, ExceptionSink* xsink);

//! Returns true if the code that runs now is the host code of a SandboxManager::callGoverned() call whose sandbox owns
//! the objects that the code creates (qore#8054)
/** The code of the host that made the call, module code or builtin code (not the code of another Program that the
    factory calls), in a callGoverned() call, or in a callGovernedComposed() call made by code that no sandbox governs;
    not in a composition with a sandbox that governs the calling code (host code that serves sandboxed code, whose
    objects no sandbox owns), also one whose policy a system-policy capability masks
*/
DLLLOCAL bool qore_governed_call_owns_creation();

//! Implements SandboxManager::callGovernedComposed() (qore#7962)
/** As qore_sandbox_call_governed(), except that the sandbox of the call is the composition of the sandbox that
    governs the calling code (for each purpose: the managers that a policy check and the governance of the calling
    code use, with the same barrier rules) and the sandbox of \a governed: never weaker than either.  The calling code
    may be governed by a restricting sandbox; its functional domains must not be restricted.  Refused, before
    \a factory is called, if the composition has members of different isolation domains

    @param factory the host code to call
    @param governed the Program whose sandbox is composed with the calling code's (referenced by the caller for the
    call)
    @param args the arguments for \a factory
    @param xsink for exceptions: SANDBOX-CALL-GOVERNED-ERROR if the call is refused, or those of \a factory
*/
DLLLOCAL QoreValue qore_sandbox_call_governed_composed(const ResolvedCallReferenceNode* factory,
    QoreProgram* governed, const QoreListNode* args, ExceptionSink* xsink);

//! Returns the restrictions of the code that authored a callable value or object as parse options (qore#7056)
/** As qore_callable_origin_restrictions_po(), without the restrictions that module or builtin code recorded when it
    created the value for the code that called it: the restrictions of a closure, function or method of a Program that
    is not a module's, of a call reference or object that the code of such a Program created (also of a builtin class
    or of a class that the host imported), and of the code of a child Program that it created; a closure is judged by
    the Program that defines it and an object by the code of its class (an object of a module or builtin class runs
    only that code, whichever code creates it); a closure, call reference or object that module code creates for a
    restricted caller is the module's capability, which the sandbox of the caller governs (its thread limit and
    policy), and gives 0.  The schedulers that refuse code that may not
    control threads use this (qore_check_thread_callable()).
*/
DLLLOCAL QoreParseOptions qore_callable_authored_restrictions_po(const QoreValue v);

//! Returns the restricting options of a Program that is not a module's: those of the code that it authors (qore#7087)
DLLLOCAL QoreParseOptions qore_program_authored_restrictions_po(const QoreProgram* pgm);

//! Returns the functional-domain restrictions of the code that creates an object or call reference now (qore#6520)
DLLLOCAL QoreParseOptions qore_creation_origin_restrictions();
//! Records in \a ctx the restrictions that a Program that the code that creates an object now would create takes
/** For the restrictions that an object records for its methods (qore#7039): if the restrictions of the calling code
    cannot be resolved, nothing is recorded, and the origin restrictions count (fails closed); see
    QoreSandboxContext::program_creation

    @param module_code true for an object of a module's class (see qore_resolve_program_creation_record())
*/
DLLLOCAL void qore_record_program_creation_restrictions(QoreSandboxContext& ctx, bool module_code = false);
//! Resolves the restrictions that a Program that the code that runs now would create takes, without its restricted
//! state (qore_caller_program_creation_restrictions() without the lock; qore#7039)
/** For the restrictions that an object, a call reference, a thread or continued work records for the Programs that its
    code creates (qore_record_program_creation_restrictions(), QoreProgramCreationRecord): the Programs whose
    restrictions are left out, as they may lift the restrictions of their children, are recorded with them, so that
    the record holds only while they still may (QoreProgramCreationRecord::holds())

    @param rec set to the record if resolved; left unchanged otherwise
    @param module_code true if the record is for module code (the methods of an object of a module's class, a call
    reference to module code): the restrictions of a Program whose calls of module code pass its restrictions on (a
    sandboxed Program, see runtime_module_call_inherits_caller_restrictions()) count then, as they would for the module
    code that it calls itself

    @return 0 if resolved, -1 if not (the restrictions recorded with it must count then: fails closed)
*/
DLLLOCAL int qore_resolve_program_creation_record(QoreProgramCreationRecord& rec, bool module_code = false);
//! set once a Program ever had a restriction of a functional domain, never cleared (see SyncParseOptions.h)
DLLLOCAL extern std::atomic<bool> qore_program_restrictions_seen;
//! qore_thread_carries_program_creation() once a Program ever had a restriction (qore#8023)
DLLLOCAL bool qore_thread_carries_program_creation_seen();
//! Returns true if the code that runs now on the current thread runs for restrictions for the creation of Programs
//! (qore#8023)
/** The restrictions of the code that started the thread or submitted the work that it runs, the thread's record of
    the restrictions for the Programs created on it (ThreadData::thread_program_creation), the records of the objects
    and call references whose code runs now, and the restrictions of the Programs on the call stack (restricted code
    that calls code without restrictions of its own; looked up only once a Program ever had a restriction): they count
    for every Program created now, whatever code creates it, and so for what the code makes for later (threads, work,
    objects and call references of builtin or module code), which records them also when that code has no restrictions
    of its own

    Every such restriction comes from the options of a Program, so none exists while no Program ever had one
    (qore_program_restrictions_seen, set once and never cleared): the check then costs one load and a branch on the
    paths that create objects and call references
*/
DLLLOCAL inline bool qore_thread_carries_program_creation() {
    return qore_program_restrictions_seen.load(std::memory_order_relaxed) && qore_thread_carries_program_creation_seen();
}
//! Captures a runtime call reference without changing the public subclass layout.
DLLLOCAL void qore_capture_call_reference_provenance(const ResolvedCallReferenceNode* ref);
DLLLOCAL void qore_release_call_reference_provenance(const ResolvedCallReferenceNode* ref);
//! Returns a referenced context, or nullptr.
/** Once a host attestation exists, a reference or closure created on a thread whose chain origin was not clean
    (qore_capture_call_reference_origin()) gets a context with the attestation's tag: the context recorded for it, or
    a shared context that carries nothing else (qore#8257)
*/
DLLLOCAL QoreSandboxContext* qore_get_call_reference_provenance(const ResolvedCallReferenceNode* ref);
//! Makes qore_get_call_reference_provenance() count the flag of an unclean origin of references and closures; called
//! when a host attestation is created, before any Program gets its bit (qore#8257)
/** @return 0 for OK, -1 if no memory could be allocated (nothing is changed then)
*/
DLLLOCAL int qore_call_reference_provenance_note_attestation();
//! Returns the tenant of a sandbox: \c "d:<domain>" for a sandbox with an isolation domain, \c "s:<serials>" for one
//! without (a tenant of its own, identified by the serial numbers of its managers), a tenant that no other code has
//! (\c "x:<n>") for code that the sandboxes of more than one tenant govern, or an empty string for none
/** The runtime APIs that report on or act on the threads of the process give sandboxed code only the threads of its
    own tenant (qore#6750)

    @param sm the governing sandbox, or nullptr
    @param build_domain the domain of the tenant that entered the trusted build that the code runs in, if any: it
    counts when the sandbox has no domain of its own (qore#6536)
*/
DLLLOCAL std::string qore_sandbox_tenant_id(const QoreSandboxManager* sm, const std::string* build_domain = nullptr);

//! Returns the tenant (qore_sandbox_tenant_id()) of the sandbox that governs the calling code, or an empty string
DLLLOCAL std::string qore_caller_tenant_id();

//! Returns true if \a ref was created in a detached call (qore_sandbox_call_detached()) that left out the trusting
//! sandboxes of its creator, so that it records no provenance (qore#7882): a walk of the host follows the object that
//! it is bound to (see QoreRegisteredGraphMarker::skipsBoundObject())
DLLLOCAL bool qore_call_reference_created_detached(const ResolvedCallReferenceNode* ref);
//! Returns true if the thread is in a detached call (qore_sandbox_call_detached()) that leaves the sandbox of the given
//! Program out (qore#9709)
DLLLOCAL bool qore_thread_detach_omits_program(const ThreadData* td, QoreProgram* pgm);
//! Returns true if sandbox provenance or origin restrictions are recorded for the call reference, as
//! qore_get_call_reference_provenance() would return them; takes no reference
DLLLOCAL bool qore_call_reference_has_provenance(const ResolvedCallReferenceNode* ref);

#ifdef DEBUG
//! Returns true if the registry records a context for the call reference (not the tag of an unclean origin, which a
//! flagged reference gains when the first host attestation exists, qore#8257); takes no reference; for assertions
DLLLOCAL bool qore_call_reference_has_recorded_provenance(const ResolvedCallReferenceNode* ref);
#endif
DLLLOCAL ResolvedCallReferenceNode* qore_bind_sandbox_call(const ResolvedCallReferenceNode* callback, bool trusted,
    ExceptionSink* xsink, int64 relief_classes = 0);
//! Returns true if a sandbox that does not trust its code governs the code of the closure or call reference, or if
//! restricted code created it (see SandboxManager::isCodeFromRestrictedProgram())
DLLLOCAL bool qore_sandbox_code_is_restricted(const ResolvedCallReferenceNode* c);
//! Creates a capability that calls a fixed callback with the exception being handled and its places in trusted code
/** See SandboxManager::createExceptionOriginCall(); raises SANDBOX-CAPABILITY-ERROR and returns nullptr if the creation
    is refused
*/
DLLLOCAL ResolvedCallReferenceNode* qore_create_exception_origin_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink);
//! Creates a capability that runs a fixed callback as a trusted build (see SandboxManager::createTrustedBuildCall())
/** Raises SANDBOX-CAPABILITY-ERROR and returns nullptr if the creation is refused

    @param callback the callback
    @param xsink exceptions are raised here
    @param caller_policy the file-system and network policy that applies to the caller applies in the build as well
    (qore#9806)
*/
DLLLOCAL ResolvedCallReferenceNode* qore_create_trusted_build_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink, bool caller_policy = false);
//! Creates a capability that starts a fixed callback in a new thread that no sandbox governs
/** See SandboxManager::createSystemThreadCall(); raises SANDBOX-CAPABILITY-ERROR and returns nullptr if the creation is
    refused
*/
DLLLOCAL ResolvedCallReferenceNode* qore_create_system_thread_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink);
//! The immutable strong callback edge of a bound call reference, or nullptr for other call references.
DLLLOCAL const ResolvedCallReferenceNode* qore_get_sandbox_bound_callback(const AbstractQoreNode* callback);

//! A capability established outside sandbox execution may mask only pre-existing policy provenance.
class QoreSandboxTrustedPolicyHelper {
public:
    DLLLOCAL QoreSandboxTrustedPolicyHelper();
    DLLLOCAL ~QoreSandboxTrustedPolicyHelper();
    QoreSandboxTrustedPolicyHelper(const QoreSandboxTrustedPolicyHelper&) = delete;
    QoreSandboxTrustedPolicyHelper& operator=(const QoreSandboxTrustedPolicyHelper&) = delete;
private:
    const QoreSandboxProvenanceHelper* old_boundary;
    unsigned old_depth;
    const QoreSandboxContext* old_context;
    QoreSandboxPolicyBarrierHelper barrier;
};

#endif
