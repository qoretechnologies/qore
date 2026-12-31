# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderImplicitModuleTransaction.qc provides the DataProvider catalog API

/* DataProviderImplicitModuleTransaction.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
*/

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
# A rollback closure of ImplicitModuleTransaction (qore#10144)
hashdecl ModuleRollbackInfo {
    # the closure
    code rollback;
    # the module that was being loaded when the closure was added, if any
    *string mod;
}

#! Implements a mechanism to roll back changes made in external module initialization if an error occurs
/** Rollback closures accumulate across module loads in a thread_local. The savepoint mechanism
    ensures that only closures added during a specific module load are rolled back or committed,
    without affecting closures from previous successful loads.

    @par Usage in tryLoad():
    @code{.py}
    int sp = ImplicitModuleTransaction::savepoint();
    try {
        load_module(name);
        ImplicitModuleTransaction::commit(sp);
    } catch (hash<ExceptionInfo> ex) {
        ImplicitModuleTransaction::rollback(sp);
    }
    @endcode

    The closures of a thread undo registrations of the whole process, which the host can have made on the thread (a
    thread of a pool that the host reuses, for example).  So savepoint(), commit() and rollback() raise
    \c DATA-PROVIDER-REGISTRATION-DENIED for code that a sandbox governs: rolling the closures back would remove the
    host's registrations, and committing them would keep the registrations of a module whose load fails; such code
    loads no module, so it needs no savepoint.  The initialization of a pending connection scheme that the host
    registered and that a lookup of such code, or of code restricted from process control, runs is run by the
    \c ConnectionProvider module in a scope of keepRegistrations(), so that what it registers leaves no closure on the
    caller's thread either; only that module's code opens and ends scopes, and only that trusted initialization
    reaches the closures added in its scope (qore#9062)
*/
public class ImplicitModuleTransaction {
    public {}

    private {
        list<hash<ModuleRollbackInfo>> rollback_list();
    }

    # the state of the scopes and savepoints of the thread, which only the methods of the class reach (qore#9062)
    private:internal {
        #! the savepoints of the scopes of keepRegistrations() that are open on the thread, innermost last
        /** Kept in the object, so that its destructor knows them whatever the order in which the thread's data is
            released (qore#9062)
        */
        list<int> bases();

        #! the number of open savepoints when each scope in \c bases was opened
        list<int> base_sps();

        #! the savepoints that are open on the thread: opened and not yet committed or rolled back, innermost last
        /** A module load opens one (see savepoint()) and ends it (see commit() and rollback()); the registrations of
            a pending initialization that runs while none is open are kept (see hasOpenSavepoint(); qore#9062)
        */
        list<int> open_sps();
    }

    private:internal {
        #! the token that registerScopeOwner() gave each %Program, by its ID; later calls of the %Program get nothing
        #! (qore#9062)
        /** A refusal is not kept, so restricted code, which can create %Programs without bound, adds no entry; the
            \c ConnectionProvider module asks only once, so a refusal of its initialization is final (qore#9062)
        */
        static hash<string, auto> scope_tokens = {};

        #! the lock of scope_tokens
        static Mutex scope_owner_lock();
    }

    #! Executes the rollback code if there is an active exception in module initialization
    /** The rollback code runs in the reverse order of its addition, as a later registration can depend on what an
        earlier one created (qore#8961).  The closures added in a scope of keepRegistrations() that is still open are
        kept, as when the scope ends: they belong to a run whose registrations are kept (qore#9062).  Every closure
        that runs is executed even if one raises an exception; the first exception is raised afterwards (qore#9071)
    */
    destructor() {
        if (active_exception()) {
            # no scope is open when the object is destroyed: each Priv::RegistrationScope holds a strong reference to
            # the object and ends its scope in its own destructor before it releases the reference, so the object is
            # destroyed only after every scope has ended, whoever holds the scope (also code that read the token by
            # reflection), and a scope is stored only once it is opened in full (see openScopeImpl()); the clamp is
            # defence in depth for that invariant (qore#9062)
            int end = bases ? bases[0] : rollback_list.size();
            if (end < rollback_list.size()) {
                rollback_list = end ? rollback_list[0..end - 1] : new list<hash<ModuleRollbackInfo>>();
            }
            rollbackImpl(0);
        }
    }

    #! Internal helper used by static transaction methods
    addImpl(code rb_code) {
        rollback_list += <ModuleRollbackInfo>{
            "rollback": rb_code,
            "mod": get_module_context_name(),
        };
    }

    #! Internal helper used by static transaction methods
    int savepointImpl() {
        int sp = rollback_list.size();
        open_sps += sp;
        return sp;
    }

    #! Internal helper used by static transaction methods: returns @ref True if a savepoint is open
    bool hasOpenSavepointImpl() {
        return boolean(open_sps);
    }

    #! Ends the innermost open savepoint at \a sp and the savepoints opened after it
    /** \c open_sps does not decrease, as a savepoint is the size of the list of closures when it is opened, and the
        list shrinks only to a savepoint that is ended then (or to the start of a scope, which ends the savepoints
        opened in it)
    */
    private:internal closeSavepoint(int sp) {
        int keep = (select open_sps, $1 < sp).size();
        int same = (select open_sps, $1 == sp).size();
        if (same > 1) {
            keep += same - 1;
        }
        open_sps = keep ? open_sps[0..keep - 1] : new list<int>();
    }

    #! Runs rollback closures and returns the first exception raised, if any
    /** The closures of a module that was initialized are not run: it stays loaded, so its initialization does not run
        again and could not restore the registrations.  This is a module that the failed module requires, or the module
        itself if only the code that loaded it was stopped, after the initialization (qore#10144)

        A module is known by its name.  A compiled module is registered before it is initialized, so one whose load
        failed other than by its init closure counts as initialized too: its closure has not run then, or has ended,
        so it left no partial registrations.  The registrations of a private copy of a module that is loaded already
        (see Program::loadApplyToUserModule()) are kept as well if only the copy fails
    */
    private:internal static *hash<ExceptionInfo> runRollback(list<hash<ModuleRollbackInfo>> to_rollback) {
        hash<string, hash<auto>> modules = get_module_hash();
        *hash<ExceptionInfo> first;
        # every closure runs, even if one raises an exception; the first one is raised afterwards (qore#6337); in the
        # reverse order of the registrations, as a later one can depend on what an earlier one created (qore#8961)
        foreach hash<ModuleRollbackInfo> info in (reverse(to_rollback)) {
            if (info.mod && modules{info.mod} && !modules{info.mod}.init_failed) {
                continue;
            }
            try {
                info.rollback();
            } catch (hash<ExceptionInfo> ex) {
                if (!first) {
                    first = ex;
                }
            }
        }
        return first;
    }

    #! Internal helper used by static transaction methods
    rollbackImpl(int sp) {
        closeSavepoint(sp);
        if (sp < rollback_list.size()) {
            list<hash<ModuleRollbackInfo>> to_rollback = rollback_list[sp..];
            rollback_list = sp > 0 ? rollback_list[0..sp - 1] : new list<hash<ModuleRollbackInfo>>();
            # with cancellation, interrupts and limits deferred: they can be what ended the load, and a stopped rollback
            # would leave registrations of a module that is not usable (qore#10144)
            *hash<ExceptionInfo> first = defer_thread_cancel(\ImplicitModuleTransaction::runRollback(), to_rollback);
            if (first) {
                throw first.err, first.desc, first.arg;
            }
        }
    }

    #! Internal helper used by static transaction methods
    commitImpl(int sp) {
        closeSavepoint(sp);
        if (sp < rollback_list.size()) {
            rollback_list = sp > 0 ? rollback_list[0..sp - 1] : new list<hash<ModuleRollbackInfo>>();
        }
    }

    #! Internal helper of the scopes of keepRegistrations(): opens a scope at the current savepoint
    /** Both lists of the scope are made before either is stored, and no check point (where a sandbox's limits are
        raised; an allocation itself never raises them) lies between the two stores, so no half-opened scope is ever
        stored (qore#9062)
    */
    int openScopeImpl() {
        int base = rollback_list.size();
        list<int> new_bases = bases + base;
        list<int> new_base_sps = base_sps + open_sps.size();
        bases = new_bases;
        base_sps = new_base_sps;
        return base;
    }

    #! Internal helper of the scopes of keepRegistrations(): ends the innermost scope opened at the savepoint, and the
    #! scopes opened in it, and discards the closures added since the savepoint
    /** Contains no check point (no loop statement, lock or wait) and raises no exception, so that a cancellation, an
        interrupt or a sandbox limit that is pending cannot leave the scope open (qore#9062); a scope that is not open
        is ignored
    */
    endScopeImpl(int base) {
        *int i = (select xrange(bases.size()), bases[$1] == base).last();
        if (!exists i) {
            return;
        }
        # scopes end in the reverse order of their opening, as the objects that keep them are local; a scope that ends
        # before a scope opened in it ends that scope too (the splices below remove the entries from i on), and nothing
        # here asserts the order, as nothing in the end of a scope may raise an exception
        # the savepoints opened in the scope and not ended end with it
        int sps = base_sps[i];
        splice bases, i;
        splice base_sps, i;
        if (open_sps.size() > sps) {
            open_sps = sps ? open_sps[0..sps - 1] : new list<int>();
        }
        if (base < rollback_list.size()) {
            rollback_list = base ? rollback_list[0..base - 1] : new list<hash<ModuleRollbackInfo>>();
        }
    }

    #! Adds a rollback closure to be executed if there is an active exception in module initialization
    /** Outside a scope of keepRegistrations(), a closure is not recorded:
        - on any thread, when the code that calls this method is restricted from process control
          (\c PO_NO_PROCESS_CONTROL): the %Program of its caller has the restriction, or the code that called the
          library code that calls it does (SandboxManager::isCallerRestricted(), which answers for the nearest %Program
          that is not a module's); so a closure that module code adds for a registration that it makes for such code is
          not recorded either, and the rollback of a failed module load of the host does not remove that registration;
        - on a thread that a sandbox governs, when its code is of a %Program that a sandbox that does not trust its
          code governs (SandboxManager::isCodeFromRestrictedProgram()), also when trusted code adds it, and when
          restricted code that is not a module's adds it (the immediate caller, see
          SandboxManager::getImmediateCaller(), is restricted and reports no module).

        Such a closure could only run when the thread ends with an exception, or in a rollback of the host's savepoint,
        where it would run in the host's rollback: a closure of restricted code, or one that library code created
        while it served restricted code, which keeps that code's restrictions, could make the rollback fail, and
        restricted code would grow the host thread's list without bound (qore#9062).  The check fails closed.

        A registration that module code makes for restricted code and that a failed load of the host keeps would be
        kept by a successful load too, as the registrations that modules make outside a module load are.  There are
        few:
        - the process-wide registries that take code or a class refuse code that is restricted or acts for restricted
          code;
        - a lazy value (DataProviderActionCatalog::registerLazyValue()) that such code registers while a module is
          loaded is kept: it is an owner-scoped registration, which belongs to the %Program of the code that registered
          it, so only that code reads it (DataProviderActionCatalog::getLazyValue()), and the value reaches no other
          code;
        - the pending registrations that run for such code run in a scope;
        - the initialization of a module that its lookup loads is library code that is not a call by it (the call
          chain is not looked up past it), whose closures are recorded.

        The closures of the initialization that a scope runs are recorded too, and the end of the scope discards them.
        On a thread that code restricted by its parse options started, the closures of the registrations that the
        host's own code makes are recorded (the nearest %Program that is not a module's is the host's): the rollback
        of a savepoint that the host's code opened there removes them
    */
    static add(code rb_code) {
        if (!(rb && rb.bases)) {
            # the code that calls this method, through the call chain, which library code that calls it for restricted
            # code does not hide (fails closed); the check of the Program of the caller answers nothing that the check
            # of the call chain does not (restricted code that calls this method itself is the nearest Program that is
            # not a module's), and it is kept only because the standard modules pair every such check with the check
            # of the call chain (security/function-call-context.qtest)
            if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
                return;
            }
            if (SandboxManager::isSandboxed()) {
                if (SandboxManager::isCodeFromRestrictedProgram(rb_code)) {
                    return;
                }
                *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
                if (caller && caller.restricted && !caller.module) {
                    return;
                }
            }
        }
        if (!rb) {
            rb = new ImplicitModuleTransaction();
        }
        rb.addImpl(rb_code);
    }

    #! Opens a scope whose registrations are not rolled back through the rollback closures of the current thread; for
    #! the \c ConnectionProvider module only
    /** The scope is the object returned, and it ends when the object is released (when the variable that holds it goes
        out of scope, on every path): the rollback closures added in it are discarded then, so that what was registered
        in it stays registered, also when the thread later rolls back a savepoint opened before the scope or ends with
        an exception.  The object's destructor runs with cancellation and interrupts deferred (see
        @ref cancel_destructors), and ending the scope has no check point, so a cancellation, an interrupt or a sandbox
        limit (which is not deferred there) that is pending when the run ends cannot leave the scope open; if the thread
        ends while a scope is open, its closures are kept as well.  In the scope, savepoint(), commit() and rollback()
        reach only the closures added in it: a savepoint before the scope raises \c DATA-PROVIDER-REGISTRATION-DENIED;
        trusted code that the scope runs for a caller that a sandbox governs (the host's initialization) reaches those
        closures, and the sandboxed code itself is refused as outside a scope.  On a thread that sandboxed code started,
        the host's code is restricted as well (see SandboxManager::getImmediateCaller()): an initialization that runs
        for a lookup on such a thread cannot open a savepoint of its own (\c DATA-PROVIDER-REGISTRATION-DENIED); the
        module loads that it makes through this module (DataProvider::loadModule() and the others, which use the
        savepoints of the scope) roll back their own failures all the same, while the closures of a module that it loads
        with load_module() are recorded in the scope, and the end of the scope discards them.

        \c ConnectionSchemeCache uses it for the initialization of a pending scheme that trusted code registered and
        that runs for a caller that a sandbox governs or that is restricted from process control: what the
        initialization registers is the host's, and its closures on the caller's thread would let the caller's code
        remove it for the whole process by ending the thread with an exception (qore#9062).  It holds the scope in a
        local variable of the call that runs the initialization, so that no scope outlives that call.

        Only the code of the \c ConnectionProvider module may call it, and it must give the token that its %Program
        was given by registerScopeOwner() when the module was loaded, which the module keeps in a member that only its
        own class reaches (\c private:internal).  The scope is a capability of that token, not of the code that calls:
        a function of the module that calls code that its caller gives it (a call reference to this method, for
        example) makes the module's code the immediate caller (SandboxManager::getImmediateCaller()), but the caller
        cannot give the token, so no relay through the module's code opens a scope.  The immediate caller must also be
        the code of a module named \c ConnectionProvider in the %Program that the token was given to, so a token that
        other trusted code was given opens no scope either.  A module named \c ConnectionProvider that restricted code
        loaded (a sandbox that may read a directory can load one by its path when no module of that name is in the
        module path) is given no token, as its code is restricted.  This holds wherever the module was loaded from (a
        module directory, or a path that the host prepended), and sandboxed code cannot open a scope (except a
        sandbox that allows uncontrolled APIs and so may use the reflection API, which is trusted code, qore#7737: it
        can read the module's token, and the scope that it opens ends with its call): a scope that other code opened
        and kept would keep the closures of the registrations that the host makes on the thread afterwards
        from the rollback of the host's savepoints, and would clamp them (qore#9062).  It declares no functional domain,
        as the module calls it also for code restricted from process control.

        @param token the token that registerScopeOwner() gave the %Program of the \c ConnectionProvider module

        @return the scope, which ends when it is released

        @throw DATA-PROVIDER-REGISTRATION-DENIED \a token is not the token of the %Program of the immediate caller, or
        the immediate caller is not the code of a module named \c ConnectionProvider

        @since DataProvider 3.25
    */
    static object keepRegistrations(*object token) {
        ImplicitModuleTransaction::checkScopeCaller(token);
        if (!rb) {
            rb = new ImplicitModuleTransaction();
        }
        return new Priv::RegistrationScope(rb);
    }

    #! Returns the current savepoint (number of rollback closures registered so far)
    /** Call this before \c load_module() to mark the boundary between pre-existing
        rollback closures and new ones added during the module load.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox, unless it is the trusted
        code that a scope of keepRegistrations() runs, or a scope is open and the savepoint is one before it
        (qore#9062)
    */
    static int savepoint() [dom=PROCESS_CONTROL] {
        ImplicitModuleTransaction::checkCaller("open a savepoint of");
        if (!rb) {
            rb = new ImplicitModuleTransaction();
        }
        return rb.savepointImpl();
    }

    #! Returns @ref True if a savepoint is open on the current thread: opened with savepoint() and not yet ended with
    #! commit() or rollback() (as in a module load)
    /** A registration made while no savepoint is open on the thread cannot be rolled back by a failed module load, and
        its rollback closure would only run if the thread ended with an exception: the initialization of a pending
        connection scheme that runs then is run in a scope of keepRegistrations(), as for a restricted caller, so that
        the death of a thread that restricted code started, which made the lookup through a function of the host,
        cannot remove the host's scheme (qore#9062).  A registration that trusted code makes while a savepoint is open
        is recorded in it, whoever opened the savepoint, unless it runs in a scope of keepRegistrations() (the pending
        initializations that run for a caller that a sandbox governs or that is restricted from process control): if
        the savepoint is rolled back (a failed module load, for example), its rollback removes the registration too,
        also a pending registration of the host that the load ran; the closures of restricted code are not recorded
        (see add(); qore#9062).
        A savepoint that its opener never ends stays open until the thread ends.

        It reveals only the state of the current thread's own transaction, so it declares no functional domain.

        @since DataProvider 3.25
    */
    static bool hasOpenSavepoint() {
        return rb ? rb.hasOpenSavepointImpl() : False;
    }

    #! Executes rollback closures added since the given savepoint and removes them
    /** Call this when module loading fails to clean up partial registrations from the
        failed module without affecting registrations from previous successful loads.

        The closures run in the reverse order of their addition, as a later registration can depend on what an
        earlier one created, such as the entries of a type path (qore#8961)

        The registrations of a module that was initialized are kept: such a module stays loaded for the process, and
        its initialization does not run again.  This concerns a module that the failed module requires, and a module
        whose load was stopped only after its initialization
        (<a href="https://github.com/qoretechnologies/qore/issues/10144">issue 10144</a>)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox, outside of
        a scope of keepRegistrations() as the trusted code that the scope runs, or the savepoint is one before the
        innermost scope (qore#9062)
    */
    static rollback(int sp) [dom=PROCESS_CONTROL] {
        ImplicitModuleTransaction::checkCaller("roll back", sp);
        if (!rb) {
            return;
        }
        # execute closures added after the savepoint in reverse order
        rb.rollbackImpl(sp);
    }

    #! Discards rollback closures added since the given savepoint (module loaded successfully)
    /** Call this after a successful module load to discard the rollback closures
        for that module, since its registrations should be kept.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox, outside of
        a scope of keepRegistrations() as the trusted code that the scope runs, or the savepoint is one before the
        innermost scope (qore#9062)
    */
    static commit(int sp) [dom=PROCESS_CONTROL] {
        ImplicitModuleTransaction::checkCaller("commit", sp);
        if (!rb) {
            return;
        }
        rb.commitImpl(sp);
    }

    #! Refuses the rollback closures of the thread to code that a sandbox governs, and the closures added before the
    #! innermost scope of keepRegistrations() in the scope (qore#9062)
    /** In a scope, the immediate caller is allowed if it is trusted (not restricted, see
        SandboxManager::getImmediateCaller()): the host's initialization that \c ConnectionProvider runs in the scope
        for a sandboxed lookup, not the sandboxed code

        @param what the operation, for the error
        @param sp the savepoint of a commit or rollback
    */
    private:internal static checkCaller(string what, *int sp) {
        bool in_scope = rb && rb.bases;
        if (in_scope) {
            int base = rb.bases.last();
            if (exists sp && sp < base) {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("cannot %s savepoint %d: only the rollback closures "
                    "added since savepoint %d can be reached in the scope of a pending initialization", what, sp,
                    base);
            }
        }
        if (SandboxManager::isSandboxed()) {
            *hash<ImmediateCallerInfo> caller;
            if (in_scope) {
                caller = SandboxManager::getImmediateCaller();
            }
            if (!caller || caller.restricted) {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("sandboxed code cannot %s the rollback closures of "
                    "process-wide registrations; module transactions are restricted to trusted host code", what);
            }
        }
    }

    #! Gives the %Program of the \c ConnectionProvider module the token with which its code opens the scopes of
    #! keepRegistrations(); for the module, when it is loaded
    /** Only the first call of each %Program is answered: the immediate caller (SandboxManager::getImmediateCaller())
        must be known and not restricted, and its %Program is given a token, which no other code is given; a caller
        that is unknown or restricted is refused.  Every later call of a %Program that was given a token gets nothing.
        A refusal is not kept, so that restricted code, which can create %Programs without bound, adds no entry, and a
        later call of restricted code is refused again.  The module calls it only once, when it is loaded, before any
        other code can call the module's code, so a refusal of its initialization is final (see
        ConnectionProvider::ConnectionSchemeCache::initScopeOwner()), and keeps the token in a member that only its
        own class reaches
        (\c private:internal), so code that calls a function of the module that calls code that it gives (a call
        reference to this method, for example), which makes the module's code the immediate caller, gets nothing.
        Any other unrestricted code can be given a token for its own %Program, which opens no scope, as its code is
        not the code of a module named \c ConnectionProvider (see keepRegistrations()); restricted code, such as
        sandboxed code or a module of that name that restricted code loaded, is given none.  This holds wherever the
        module was loaded from (qore#9062)

        @return the token of the caller's %Program, or nothing if the caller is unknown or restricted (a copy of the
        module that restricted code loaded, for example, whose sandboxed and restricted callers then cannot run the
        host's pending initializations), or if its %Program was given a token before

        @note A token is kept for the life of the process: one small entry for each %Program that is given one.  A
        refusal is not kept, so restricted code adds no entry, and a %Program whose restricted call was refused is
        given a token on a later call of unrestricted code; this matters only for the module named
        \c ConnectionProvider (only its token opens a scope), which asks only once, in its initialization (see
        ConnectionProvider::ConnectionSchemeCache::initScopeOwner())

        @since DataProvider 3.25
    */
    static *object registerScopeOwner() {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller) {
            return;
        }
        AutoLock owner_guard(scope_owner_lock);
        if (exists scope_tokens{caller.program_id}) {
            return;
        }
        if (caller.restricted) {
            # a refusal is not kept, so restricted code, which can create Programs without bound, adds no entry; the
            # ConnectionProvider module asks only once (ConnectionSchemeCache::initScopeOwner()), so a refusal of its
            # initialization is final (qore#9062)
            return;
        }
        return scope_tokens{caller.program_id} = new Priv::RegistrationScopeToken();
    }

    #! Refuses the scopes of keepRegistrations() to any caller but the code of the \c ConnectionProvider module that
    #! gives the token of its %Program (qore#9062)
    /** The token is what is checked: code that calls the module's code through a call reference is reported as the
        module's code, and cannot give the token.  The immediate caller must also be the code of a module named
        \c ConnectionProvider in the %Program of the token.  The immediate caller's restriction is not checked, as the
        module's code that is not library code is restricted on a thread that sandboxed code started, and the module
        opens a scope only in the call that runs a pending initialization, which holds it in a local variable

        @param token the token that the caller gives
    */
    private:internal static checkScopeCaller(*object token) {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        auto owner_token;
        if (token && caller && caller.module == "ConnectionProvider") {
            AutoLock owner_guard(scope_owner_lock);
            owner_token = scope_tokens{caller.program_id};
        }
        if (!owner_token || owner_token !== token) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", "cannot open a scope of rollback closures: scopes are opened "
                "only by the ConnectionProvider module for the pending scheme initializations that it runs";
        }
    }
}
}

#! Private definitions
namespace Priv {
# Holds and optionally executes rollback code
thread_local ImplicitModuleTransaction rb;

#! The token with which the code of the \c ConnectionProvider module opens the scopes of
#! ImplicitModuleTransaction::keepRegistrations(); compared by its identity (qore#9062)
/** Only ImplicitModuleTransaction::registerScopeOwner() creates one, once for each %Program; the class is not exported
*/
class RegistrationScopeToken {
}

#! A scope of ImplicitModuleTransaction::keepRegistrations(): ends when the object is released
/** Its destructor runs with cancellation and interrupts deferred, as the class is defined by the module's Program,
    which no sandbox governs (see @ref cancel_destructors); sandbox limits (wall time, CPU time, memory) are not
    deferred there, and what covers them is that the destructor and ImplicitModuleTransaction::endScopeImpl() have no
    check point: a limit that is exceeded while the scope is open is raised at the first check point after its end
    (qore#9062)
*/
class RegistrationScope {
    private:internal {
        ImplicitModuleTransaction tx;
        int base;
    }

    constructor(ImplicitModuleTransaction tx) {
        self.tx = tx;
        # nothing may raise an exception between the opening of the scope and the assignment, as the destructor, which
        # ends the scope, runs only for an object whose constructor finished (qore#9062)
        base = tx.openScopeImpl();
    }

    destructor() {
        tx.endScopeImpl(base);
    }
}
}
