# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderSandboxState class definition

/*  DataProviderSandboxState.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Sandbox state shared by the factories and the action catalog (see @ref dataprovider_external_io)
/** The catalog reports the modules that register an app with
    @ref DataProvider::DataProviderAppInfo::external_io "external_io" and without
    @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware" in @ref uncontrolled_modules; a factory
    refuses a sandboxed caller a provider if a class of its own class hierarchy, or of the hierarchy of the class of
    the providers it creates, belongs to one of them (AbstractDataProviderFactory::checkSandboxCreate()).  A subclass
    defined elsewhere, a factory created directly, and a factory registered under another name are refused alike.

    This class is not exported: code that imports the module cannot change what it refuses.
*/
class DataProviderSandboxState {
    public {
        #! The modules that register an app with uncontrolled external I/O: module name -> True
        /** Read without a lock by the factories; changed only by setModuleUncontrolled()
        */
        static hash<string, bool> uncontrolled_modules = {};

        #! The modules that registered a deferred app that is not initialized yet: module name -> app name -> True
        /** Its declarations are not known yet; read without a lock by DataProviderSandboxCheck, changed only by
            setAppPending()
        */
        static hash<string, hash<string, bool>> pending_modules = {};

        #! Incremented after each change of @ref uncontrolled_modules or @ref pending_modules, so that
        #! DataProviderSandboxCheck objects can cache their decision
        static int generation = 0;

        #! The classes whose objects the publication of a type freezes (see publish(); qore#8245)
        const TypeClasses = ("DataProvider::AbstractDataProviderType", "DataProvider::AbstractDataField");

        #! The classes whose objects the publication of a factory freezes (see publish(); qore#8245)
        const FactoryClasses = ("DataProvider::AbstractDataProviderFactory",) + TypeClasses;
    }

    private:internal {
        #! Serializes the changes
        static Mutex lck();
    }

    #! Refuses a registration of a value in the process-wide catalog to restricted code, and to code that a sandbox
    #! governs if the value records the provenance of a sandbox (qore#7745)
    /** An app or factory name registered by restricted code would be taken from the module that owns it: that
        module's later registration would fail, denying its apps to everyone, or a restricted caller could decide the
        declarations of a name that it does not own; an action it registered would be decided by the declarations of
        an app it does not own, and a file API it registered would be attached to such an app.  Code that is
        restricted or acts for restricted code (Qore::SandboxManager::isRestricted(), also through a policy barrier
        or a system-policy capability) therefore registers nothing in the process-wide catalog: no app, pending app,
        action, pending or lazy action registration, file API, factory or type; modules register them in their
        initialization, which no sandbox governs.  It cannot remove them either: a dynamic app, a file API or a
        discovery inventory provider that it removed would be removed for every caller.

        Code that a trusted (governed) sandbox governs (one that allows uncontrolled APIs) registers only values that
        record no sandbox provenance and run no code of a sandboxed %Program
        (Qore::SandboxManager::isProcessWideRegistrationAllowedFor()), which it creates in
        Qore::SandboxManager::callDetached(): the catalog runs or uses them for every caller, which the sandbox's
        interrupts and limits would otherwise reach.  A removal passes no value.  The check fails closed: a
        registration is refused if the governing sandbox cannot be resolved.  A deferred initialization that trusted
        code registered (registerPendingApp(), registerLazyAppActions(), ...) may still register when it runs on a
        sandboxed reader's thread.

        @param what the kind of registration, for the error
        @param name the name registered or removed
        @param value the value registered (the factory, type, app, action, callback, ...); @ref nothing for a removal
        @param removal @ref True if the registration is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED the registration is refused
    */
    static checkRegistrationOf(string what, string name, auto value, *bool removal) {
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value)
                && !DataProviderSandboxState::inTrustedDeferredInit()
                && !DataProviderSandboxState::inCheckedRegistration()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot %s %s %y in the process-wide data provider catalog, nor code that a sandbox governs a value "
                "that records the provenance of a sandbox or runs the code of a sandboxed Program",
                removal ? "remove" : "register", what, name);
        }
        # the value that is registered is marked as registered by the value-aware check, which passes here as the
        # check above did (for code that no sandbox governs, it only marks the value): a later change of it by code
        # that a sandbox governs is then checked as the registration was (qore#7882)
        # a type that code that no sandbox governs registers is marked once the type cache has frozen it (see
        # DataProviderTypeEntry::freezeShared()), so that its own checks of what it holds come first
        if (!removal && exists value && !DataProviderSandboxState::inTrustedDeferredInit()
                && !DataProviderSandboxState::inCheckedRegistration()
                && (SandboxManager::isSandboxed() || !(value instanceof AbstractDataProviderType))) {
            SandboxManager::checkProcessWideRegistrationOf(sprintf("register %s %y in the process-wide data provider "
                "catalog", what, name), value);
        }
    }

    #! Refuses the publication of a factory or type in the process-wide catalog to restricted code, and to code that
    #! a sandbox governs if the value records the provenance of a sandbox (qore#8245)
    /** As checkRegistrationOf(), without its exception for a deferred initialization: the value is then published
        (see publish()), which registers it with the admission of the calling code.  A deferred initialization that
        trusted code registered runs on a thread that no sandbox governs and that is not restricted (the reader's own
        thread if the reader is neither, else the catalog worker; see DataProviderActionCatalog), where it is admitted
        as trusted code; one
        that code that a trusted (governed) sandbox registered runs when it is registered, detached from that sandbox,
        and is admitted by the governed rules

        @param what the kind of registration, for the error
        @param name the name registered
        @param value the value registered

        @throw DATA-PROVIDER-REGISTRATION-DENIED the registration is refused
    */
    static checkPublicationOf(string what, string name, auto value) {
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value)
                && !DataProviderSandboxState::inCheckedRegistration()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot register %s %y in the process-wide data provider catalog, nor code that a sandbox governs a "
                "value that records the provenance of a sandbox or runs the code of a sandboxed Program", what, name);
        }
    }

    #! Refuses an initialization that reaches what restricted code created, which would run later as the code of a
    #! registrant that no sandbox governs and that has no restrictions (qore#8245)
    /** A deferred initialization (a pending app or action, a lazy action registration or a static initializer) that
        code without restrictions registers runs later, for an unrelated caller, as the registrant's code; one that
        restricted code created, or that reaches what restricted code created, would run with the rights of the
        registrant.  It is refused to the registrant when Qore::SandboxManager::checkUnrestrictedOrigin() refuses it:
        when anything that it reaches, however it reaches it, records a restricted origin, or when it cannot be checked
        (fails closed).  The provenance of a sandbox is no restricted origin: code that no sandbox governs may register
        an initialization that calls the code of a sandboxed Program that it created, such as a module's reader of its
        private value (qore#6843); that code is checked as itself when it runs (see inTrustedDeferredInit())

        @param what the kind of registration, for the error
        @param name the name registered
        @param init the initialization

        @throw DATA-PROVIDER-REGISTRATION-DENIED \a init reaches what restricted code created, or cannot be checked;
        the message gives its cause and remedy, and \c arg is the \c arg of the refusal of
        Qore::SandboxManager::checkUnrestrictedOrigin() (its \c cause key gives the cause of a refusal for a
        restricted origin)
    */
    static checkTrustedInitialization(string what, string name, code init) {
        try {
            SandboxManager::checkUnrestrictedOrigin(init);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
                rethrow;
            }
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("the initialization of %s %y cannot be registered to "
                "run later as the code of the registrant: %s: %s", what, name, ex.err, ex.desc), ex.arg;
        }
    }

    #! Publishes a factory or type to every Program before the registry stores it (qore#8245)
    /** Registers the value process-wide and sets the shared mark on every object of the given classes that it
        reaches, with Qore::SandboxManager::freezePublishedObjects() (see @ref sandbox_published_objects), so that
        restricted code cannot change, delete, copy or serialize what every caller of the registry gets.  The registry
        publishes the value before any other thread can reach it through the registry, and holds no lock that the
        publication can wait for, so a lock that another thread holds (\c SANDBOX-REGISTRATION-BUSY) means that the
        value is in use elsewhere: it fails the registration, which is not retried

        @param what the kind of registration, for the error
        @param name the name registered
        @param value the value to publish
        @param classes the classes whose objects are frozen

        @throw DATA-PROVIDER-REGISTRATION-DENIED the publication was refused; the message gives its cause
    */
    static publish(string what, string name, auto value, list<string> classes) {
        try {
            SandboxManager::freezePublishedObjects(value, classes);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-REGISTRATION-ERROR" || ex.err == "SANDBOX-REGISTRATION-BUSY") {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("%s %y cannot be published in the process-wide "
                    "data provider catalog: %s: %s", what, name, ex.err, ex.desc);
            }
            rethrow;
        }
    }

    #! Returns True if the calling code may change a process-wide registry or cache
    /** Code that may not change a process-wide registry
        (Qore::SandboxManager::isProcessWideRegistrationAllowed(), which also covers code that a sandbox governs through
        a policy barrier) may not, except in a deferred initialization that trusted code registered (see
        checkRegistrationOf()) (qore#6747, qore#6744)
    */
    static bool mayRegisterShared() {
        return SandboxManager::isProcessWideRegistrationAllowed() || DataProviderSandboxState::inTrustedDeferredInit()
            || DataProviderSandboxState::inCheckedRegistration();
    }

    #! Returns True if the calling code may register the given value in a process-wide registry or cache (qore#7745)
    /** As mayRegisterShared(), with the value-aware rule of checkRegistrationOf(); @ref nothing for a removal or a
        setting that stores no code or object
    */
    static bool mayRegisterSharedValue(auto value) {
        return SandboxManager::isProcessWideRegistrationAllowedFor(value)
            || DataProviderSandboxState::inTrustedDeferredInit()
            || DataProviderSandboxState::inCheckedRegistration();
    }

    #! Returns True while the current thread runs a deferred initialization that trusted code registered, for code
    #! that is neither the code of a sandboxed Program nor restricted (qore#8245)
    /** A deferred initialization that trusted code registered (registerPendingApp(), registerLazyAppActions(), ...)
        runs as the registrant's code: its registrations are admitted as trusted code, also on the thread of a reader
        that a sandbox governs.  The trust extends only to the registrant's own code: code of a sandboxed or restricted
        Program that the initialization calls (a closure that such code created, for example) is checked as itself
        (Qore::SandboxManager::isCallingCodeSandboxed(), Qore::SandboxManager::isCallerRestricted()), so that it gets
        no registration that it could not make itself.  Reading a value with the code of a sandboxed module (qore#6843)
        registers nothing and is not affected.
    */
    static bool inTrustedDeferredInit() {
        return Priv::_trusted_deferred_init && !SandboxManager::isCallingCodeSandboxed()
            && !SandboxManager::isCallerRestricted(-1);
    }

    #! Returns True while the current thread runs a registration that the value-aware checks allowed (see
    #! runRegistration()), for code that is not restricted
    /** The checks of the same registration that the registry makes again while it runs pass; code that is restricted
        or acts for restricted code that runs in the registration (fails closed) is refused as outside of it
    */
    static bool inCheckedRegistration() {
        return Priv::_checked_registration && !SandboxManager::isRestricted();
    }

    #! Returns True if a registration that the value-aware checks allowed runs detached (see runRegistration())
    /** For code that a trusted (governed) sandbox governs, outside a registration that already runs detached and a
        deferred initialization that trusted code registered; restricted code registers nothing itself
    */
    static bool detachRegistration() {
        return !Priv::_checked_registration && !DataProviderSandboxState::inTrustedDeferredInit()
            && SandboxManager::isSandboxed()
            && !SandboxManager::isRestricted();
    }

    #! Runs a registration that the value-aware checks allowed for code that a trusted (governed) sandbox governs
    /** The catalog's registrations create objects of their own (cache entries, builders), which every later caller
        uses: they run in Qore::SandboxManager::callDetached(), so that these objects do not record the sandbox, whose
        interrupts and limits would otherwise reach every later caller (qore#7745); the registration still runs
        governed by it.  The checks of the same registration that the registry makes again while it runs pass, as the
        registration was checked with its value; it fails closed under a sandbox with an isolation domain, which
        refuses Qore::SandboxManager::callDetached()

        @param body the registration, called again by the method that checked it

        @return the value that \a body returns
    */
    static auto runRegistration(code body) {
        # invariant (qore#7745): no code that the caller supplied runs in the detached registration; the value-aware
        # check that the registration made first refused every value with the code of a sandboxed Program (its
        # closures, functions, methods and the objects of its classes, D1), so \a body and what it calls are library
        # code, and the nested checks that inCheckedRegistration() passes are the registry's own
        *bool save = Priv::_checked_registration;
        Priv::_checked_registration = True;
        on_exit Priv::_checked_registration = save;
        return SandboxManager::callDetached(body);
    }

    #! Returns True if the calling code may change a type or field that is shared by every Program of the process
    /** The rule of AbstractDataProviderType::checkChange() and AbstractDataField::checkChange(), in order (all fail
        closed; qore#7879, qore#7745):
        - the registry's own changes while a registration that the value-aware checks allowed runs detached
          (inCheckedRegistration()): allowed
        - restricted code and code that acts for it (Qore::SandboxManager::createsSharedObjects() is @ref False):
          refused
        - code that a sandbox with an isolation domain governs, or a mixed or unresolvable one (the admission of
          Qore::SandboxManager::callDetached()): the isolation domain is the tenant boundary for process-wide state,
          so it changes only the objects that its sandbox created (Qore::SandboxManager::isObjectOwnedByCaller())
        - other code, also code that a trusted (governed) sandbox without an isolation domain governs: allowed

        @param obj the shared type or field
    */
    static bool mayChangeShared(object obj) {
        if (DataProviderSandboxState::inCheckedRegistration()) {
            return True;
        }
        if (!SandboxManager::createsSharedObjects()) {
            return False;
        }
        return SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)
            || SandboxManager::isObjectOwnedByCaller(obj);
    }

    #! Raises the error of a change of a shared type or field that mayChangeShared() refused
    /** @param what what the caller tried to do, for the error

        @throw SANDBOX-REGISTRATION-ERROR always
    */
    static refuseSharedChange(string what) {
        if (!SandboxManager::createsSharedObjects()) {
            throw "SANDBOX-REGISTRATION-ERROR", sprintf("code that is restricted or acts for restricted code cannot "
                "%s, which is shared by every Program of the process", what);
        }
        throw "SANDBOX-REGISTRATION-ERROR", sprintf("code that a sandbox with an isolation domain governs cannot %s, "
            "which is shared by every Program of the process and which its sandbox did not create", what);
    }

    #! Refuses a change of a process-wide registry or cache of a standard module to restricted code, and to code that a
    #! sandbox governs if the value records the provenance of a sandbox (qore#7745)
    /** The value-aware form of checkSharedRegistration(), see checkRegistrationOf()

        @param registry the registry, for the error
        @param what the kind of entry, for the error
        @param name the name of the entry
        @param value the value registered; @ref nothing for a removal
        @param removal @ref True if the entry is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED the change is refused
    */
    static checkSharedRegistrationOf(string registry, string what, string name, auto value, *bool removal) {
        if (!DataProviderSandboxState::mayRegisterSharedValue(value)) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot %s %s%s in the process-wide %s, nor code that a sandbox governs a value that records the "
                "provenance of a sandbox or runs the code of a sandboxed Program", removal ? "remove" : "register",
                what, name.val() ? sprintf(" %y", name) : "", registry);
        }
    }

    #! Refuses a change of a process-wide registry or cache of a standard module to sandboxed code
    /** The entries of such a registry are used by every caller of the module, so an entry that one sandboxed tenant
        placed, replaced or removed would change what the module does for other tenants (qore#6747).

        @param registry the registry, for the error
        @param what the kind of entry, for the error
        @param name the name of the entry
        @param removal @ref True if the entry is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED sandboxed code registers, replaces or removes an entry
    */
    static checkSharedRegistration(string registry, string what, string name, *bool removal) {
        if (!DataProviderSandboxState::mayRegisterShared()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("sandboxed code cannot %s %s%s in the process-wide "
                "%s", removal ? "remove" : "register", what, name.val() ? sprintf(" %y", name) : "", registry);
        }
    }

    #! The module now does, or no longer does, register an app with uncontrolled external I/O
    static setModuleUncontrolled(string module_name, bool uncontrolled) {
        AutoLock al(lck);
        if (uncontrolled) {
            uncontrolled_modules{module_name} = True;
        } else {
            remove uncontrolled_modules{module_name};
        }
        # after the change: a factory that read the old generation scans the modules again
        ++generation;
    }

    #! The module's deferred app is now, or is no longer, pending
    /** @param module_name the module that registered the app
        @param app the app
        @param pending @ref True if the app is pending, @ref False if it was initialized or removed
    */
    static setAppPending(string module_name, string app, bool pending) {
        AutoLock al(lck);
        if (pending) {
            pending_modules{module_name}{app} = True;
        } else {
            if (!exists pending_modules{module_name}{app}) {
                return;
            }
            remove pending_modules{module_name}{app};
            if (!pending_modules{module_name}) {
                remove pending_modules{module_name};
            }
        }
        ++generation;
    }

    #! The app is no longer pending, in whichever module registered it
    static clearAppPending(string app) {
        AutoLock al(lck);
        bool changed;
        foreach string module_name in (keys pending_modules) {
            if (exists pending_modules{module_name}{app}) {
                remove pending_modules{module_name}{app};
                if (!pending_modules{module_name}) {
                    remove pending_modules{module_name};
                }
                changed = True;
            }
        }
        if (changed) {
            ++generation;
        }
    }

    #! Returns the deferred apps of the given modules that are still pending
    static hash<string, bool> getPendingApps(list<string> modules) {
        hash<string, bool> rv = {};
        map rv += pending_modules{$1}, modules, pending_modules{$1};
        return rv;
    }

    #! Returns the names of the modules of the given classes and of all of their parent classes, each once
    /** @param classes the classes whose hierarchies are walked

        @return the module names; a class that belongs to no module contributes none
    */
    static list<string> getHierarchyModules(list<Class> classes) {
        hash<string, bool> modules = {};
        hash<string, bool> seen = {};
        while (classes) {
            Class cls = shift classes;
            string name = cls.getPathName();
            if (seen{name}) {
                continue;
            }
            seen{name} = True;
            if (*string module_name = cls.getModuleName()) {
                modules{module_name} = True;
            }
            map classes += cast<Class>($1.cls), cls.getParentClasses();
        }
        return keys modules;
    }
}
}
