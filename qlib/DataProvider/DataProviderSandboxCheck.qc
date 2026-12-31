# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderSandboxCheck class definition

/*  DataProviderSandboxCheck.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! A decision of a DataProviderSandboxCheck object
hashdecl DataProviderSandboxDecision {
    #! The DataProviderSandboxState::generation that the decision was made for
    int generation = -1;

    #! The module of the hierarchy that registers an app with uncontrolled external I/O, if any
    *string refused;

    #! The modules of the hierarchy that have deferred apps whose declarations are not known yet, if no module refuses
    *list<string> pending;

    #! If the state changed during each of the DataProviderSandboxState::MaxCheckRounds times it was read
    /** Such a decision refuses a sandboxed caller, and is not cached
    */
    bool undecided = False;
}

#! Refuses sandboxed callers an object of a module that registers an app with uncontrolled external I/O
/** An object that does I/O for its callers, such as a data provider factory or a connection, keeps one of these and
    calls check() in every method that does I/O or creates an object that does, for a sandboxed caller; needsCheck()
    tells, without building the arguments of check(), if the call is needed.  A trusted caller is not checked, so the
    common path is the caller's Qore::SandboxManager::isRestricted() call.  The object is refused to a sandboxed
    caller if a class of its class hierarchy belongs to a module that registers an app with
    @ref DataProvider::DataProviderAppInfo::external_io "external_io" and without
    @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware" (see @ref dataprovider_external_io), so a
    subclass defined elsewhere is refused like the class that it inherits, whatever name it is registered under, and
    whoever created the object: trusted code may create it, and a sandboxed caller is refused when it uses it.

    The object is created with the object that it checks, in a member initializer: its methods run with the
    provenance of the code that created it (see Qore::SandboxManager::callWithSystemPolicy()), so one created while
    serving a sandboxed caller would find every later caller sandboxed.

    The modules of the hierarchy are found once, and the decision is cached until the set of modules with
    uncontrolled I/O, or with deferred apps, changes; the common path compares a generation, with no lock.  The
    declarations of a deferred app (DataProviderActionCatalog::registerPendingApp()) are known only once it is
    initialized, so a sandboxed caller first initializes the deferred apps of the hierarchy's modules, and is refused
    if one of them still cannot be decided.  An app that trusted code registered with the statement that its
    declarations let sandboxed code use it is not initialized for this decision
    (see @ref dataprovider_pending_app_statement).  A decision that reads this state while it changes is made again.

    @par Example:
    @code{.py}
class MyConnection inherits AbstractConnection {
    private:internal {
        DataProviderSandboxCheck sandbox_check();
    }

    private object getImpl(bool connect = True, *hash<auto> rtopts) {
        # the common path is one call; a sandboxed caller builds the arguments only if the decision requires them
        if (SandboxManager::isRestricted() && sandbox_check.needsCheck(True)) {
            sandbox_check.check("connection", getName(), (Class::getClass(self),), True);
        }
        ...
    }
}
    @endcode

    @since %DataProvider 3.12
*/
public final class DataProviderSandboxCheck {
    private:internal {
        #! The modules of the class hierarchies, found on the first check
        *list<string> modules;

        #! The cached decision: \c generation, and the \c refused module or the \c pending modules, if any
        /** Replaced as a whole, so that a thread never reads the decision of one generation with the generation of
            another
        */
        hash<DataProviderSandboxDecision> decision();
    }

    #! Makes a copy of the check that decides again on its first use
    /** The cached state is not copied: the copy is an ordinary object, which finds the modules of the hierarchy and
        decides again (qore#7882)
    */
    copy() {
        remove modules;
        decision = new hash<DataProviderSandboxDecision>();
    }

    #! Returns @ref True if check() must be called
    /** The cached decision is checked first, so that a caller builds the arguments of check() only when the decision
        is not cached for the current state, or when it refuses a sandboxed caller

        @param sandboxed whether the caller is sandboxed; if not given, Qore::SandboxManager::isRestricted() decides

        @return @ref True if check() must be called, @ref False if it would not throw
    */
    bool needsCheck(*bool sandboxed) {
        hash<DataProviderSandboxDecision> d = decision;
        if (d.generation != DataProviderSandboxState::generation) {
            return True;
        }
        return (d.refused || d.pending) && (sandboxed ?? SandboxManager::isRestricted());
    }

    #! Refuses a sandboxed caller the object, as described for this class
    /** @param what what the object is, for the error (ex: \c "connection")
        @param name the name of the object, for the error
        @param classes the classes whose hierarchies decide; only used on the first call
        @param sandboxed whether the caller is sandboxed; if not given, Qore::SandboxManager::isRestricted() decides,
        as for DataProviderActionCatalog::checkSandboxAccess()

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and a module of the hierarchy registers an app with
        external I/O that is not sandbox-aware, or has a deferred app whose declarations cannot be known, or the apps of
        the modules change each time that the check reads their state
    */
    check(string what, string name, list<Class> classes, *bool sandboxed) {
        hash<DataProviderSandboxDecision> d = decision;
        if (d.generation != DataProviderSandboxState::generation) {
            *list<string> hierarchy_modules = modules;
            if (!exists hierarchy_modules) {
                hierarchy_modules = DataProviderSandboxState::getHierarchyModules(classes);
                cache(sub () { modules = hierarchy_modules; });
            }
            # decided from the modules computed here: a cache write that the checks of a registered object refuse is
            # skipped, and the check must not then decide from no modules (qore#8934)
            d = decide(hierarchy_modules);
        }
        if (!d.refused && !d.pending && !d.undecided) {
            return;
        }
        if (!(sandboxed ?? SandboxManager::isRestricted())) {
            return;
        }
        list<string> hierarchy = modules ?? DataProviderSandboxState::getHierarchyModules(classes);
        # the deferred apps that this check initialized
        hash<string, bool> initialized = {};
        for (int i = 0; i < DataProviderSandboxState::MaxCheckRounds && !d.undecided; ++i) {
            if (d.refused) {
                # returns only if the module's last such app was removed since the decision: another state decides then
                DataProviderActionCatalog::checkModuleSandboxAccess(what, name, d.refused, True);
            } else if (!d.pending) {
                return;
            } else {
                # the apps can have changed since the decision: without any, the state is read again
                list<string> pending_apps = DataProviderSandboxState::getUndeclaredApps(d.pending);
                list<string> new_apps = map $1, pending_apps, !initialized{$1};
                if (pending_apps && !new_apps) {
                    throw "APP-SANDBOX-ACCESS-DENIED", sprintf("%s %y belongs to module(s) %y, whose deferred "
                        "application(s) %y could not be initialized, so whether sandboxed code may use it cannot be "
                        "decided", what, name, d.pending, sort(pending_apps));
                }
                # the declarations of a deferred app are known once it is initialized; for a sandboxed reader, the
                # initialization that trusted code registered runs on the catalog worker.  Another app of the modules
                # can become pending meanwhile: it is initialized in the next round
                DataProviderActionCatalog::initLoadedApps(new_apps);
                initialized += map {$1: True}, new_apps;
            }
            d = decide(hierarchy);
        }
        throw "APP-SANDBOX-ACCESS-DENIED", sprintf("%s %y: the applications of its module(s) %y change each time that "
            "they are checked, so whether sandboxed code may use it cannot be decided", what, name, hierarchy);
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that a decision calls after each read of the state; a debug build only
    /** For tests that change the state between two reads.  The hook is process-wide, so only trusted code with process
        control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called without a lock after a state was read, on the thread of the check, or @ref nothing
        to remove it; its arguments are the name of the module and \c "uncontrolled" or \c "pending", or the name of
        the app and \c "app" for the check of an action (see DataProviderActionCatalog::checkActionSandboxAccess()) or
        \c "name" for the check of an app by name (see DataProviderActionCatalog::checkSandboxAccess())

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetReadHook(*code<nothing(string, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the read hook of sandbox checks", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the read hook of sandbox checks from a context with restricted "
                "process control";
        }
        DataProviderSandboxState::dbg_read_hook = hook;
    }
    #! @endcond
%endif

    #! Decides from the current state and the modules of the hierarchy, caches the decision and returns it
    /** The state is read without a lock, and a module, or the modules of a hierarchy, can pass from one state that
        refuses to another one while it is read: the reads would then find neither of the two.  No order of the reads
        excludes this for all changes: registerApp() records the uncontrolled app before the app stops being pending,
        and a caller that registers a pending app before it removes an uncontrolled one goes the other way.  Therefore
        the decision is made again if the generation changed while the state was read.  Such a passage takes two
        changes, each of which raises the generation after it and before the next one (see DataProviderSandboxState), so
        a decision with the same generation before and after its reads has not read a part of each.

        A change that raises the generation after the last read makes the next call decide again, as the generation of
        the decision is the one from before the reads
    */
    private:internal hash<DataProviderSandboxDecision> decide(list<string> hierarchy_modules) {
        for (int i = 0; i < DataProviderSandboxState::MaxCheckRounds; ++i) {
            hash<DataProviderSandboxDecision> d = readState(hierarchy_modules);
            if (d.generation == DataProviderSandboxState::generation) {
                cache(sub () { decision = d; });
                return d;
            }
        }
        return <DataProviderSandboxDecision>{"undecided": True};
    }

    #! Reads the state of the modules once; the generation is read before it
    private:internal hash<DataProviderSandboxDecision> readState(list<string> hierarchy_modules) {
        hash<DataProviderSandboxDecision> d({"generation": DataProviderSandboxState::generation});
        list<string> pending = ();
        foreach string module_name in (hierarchy_modules) {
            if (DataProviderSandboxState::uncontrolled_modules{module_name}) {
                d.refused = module_name;
                break;
            }
%ifdef QoreDebug
            if (DataProviderSandboxState::dbg_read_hook) {
                DataProviderSandboxState::dbg_read_hook(module_name, "uncontrolled");
            }
%endif
            if (DataProviderSandboxState::getUndeclaredApps((module_name,))) {
                pending += module_name;
            }
%ifdef QoreDebug
            if (DataProviderSandboxState::dbg_read_hook) {
                DataProviderSandboxState::dbg_read_hook(module_name, "pending");
            }
%endif
        }
        if (!d.refused && pending) {
            d.pending = pending;
        }
        return d;
    }

    #! Stores what the check caches, in an update scope if the object is shared
    /** A check that a process-wide registration accepted with the object that holds it caches its state for every
        caller, also a restricted one; the cache holds only what the check computes from the catalog.  A check that is
        registered but not shared gets no update scope: code that a sandbox governs stores it with the checks of a
        registered object, and a write that they refuse is skipped: the check then decides again at its next call
        (qore#8934)
    */
    private:internal cache(code c) {
        if (SandboxManager::isSharedObject(self)) {
            SandboxManager::updateSharedObject(self, c);
        } else {
            Priv::write_unshared_cache(self, c);
        }
    }
}
}
