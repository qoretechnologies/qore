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

        #! The library modules whose code builds types for the tenant of the calling code in a tenant type build
        /** See runTenantTypeBuild(); the types that the code of another module creates in the build are classified as
            outside of it (qore#8966).  Besides the schema modules, the Mapper and TableMapper modules and the SqlUtil
            modules (SqlUtil and the drivers that build the types of numeric columns) build the types of the records
            and columns that they describe in a build for the tenant (qore#9189).  A driver is listed only if its code
            creates a type itself, in its getNumericTypeImpl(): MysqlSqlUtil (MysqlNumberDataType), PgsqlSqlUtilBase
            (PgsqlNumberDataType), OracleSqlUtilBase (OracleNumberDataType) and MssqlSqlUtilBase (MssqlNumberDataType);
            the SQLite and Firebird drivers get theirs from AbstractDataProviderType::get(), which returns a shared
            type that is not built for the tenant
        */
        const TenantBuildModules = {
            "RestSchemaValidator": True,
            "OpenApi3": True,
            "Swagger": True,
            "RestSchemaActions": True,
            "Mapper": True,
            "TableMapper": True,
            "SqlUtil": True,
            "MysqlSqlUtil": True,
            "PgsqlSqlUtilBase": True,
            "OracleSqlUtilBase": True,
            "MssqlSqlUtilBase": True,
        };

        #! The names of the @ref TenantBuildModules "schema modules", for the walks past their frames
        const TenantBuildModuleList = keys TenantBuildModules;
    }

    private:internal {
        #! Serializes the changes
        static Mutex lck();

        #! The classes whose type constants markModuleTypeConstants() has marked: class path -> True
        static hash<string, bool> type_marked_classes;

        #! The (module, namespace) pairs whose namespace type constants markModuleTypeConstants() has marked
        static hash<string, bool> type_marked_namespaces;

        #! The lock of type_marked_classes and type_marked_namespaces
        static Mutex type_mark_lock();
    }

    #! Refuses a registration of a value in the process-wide catalog to restricted code, and to code that a sandbox
    #! governs if the value records the provenance of a sandbox (qore#7745)
    /** An app or factory name registered by restricted code would be taken from the module that owns it: that
        module's later registration would fail, denying its apps to everyone, or a restricted caller could decide the
        declarations of a name that it does not own; an action it registered would be decided by the declarations of
        an app it does not own, and a file API it registered would be attached to such an app.  Code that is
        restricted or acts for restricted code (Qore::SandboxManager::isRestricted(), also through a policy barrier
        or a system-policy capability: a restricting sandbox governs it; code restricted only with parse options, as
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", that no sandbox governs registers as any code
        that no sandbox governs) therefore registers nothing in the process-wide catalog: no app, pending app,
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
        # Always check a non-NOTHING value when the caller is not restricted, even under
        # inTrustedDeferredInit() or inCheckedRegistration() (qore#6948).
        bool caller_bypass = (DataProviderSandboxState::inTrustedDeferredInit() || DataProviderSandboxState::inCheckedRegistration())
            && (!exists value || SandboxManager::isRestricted());
        # code that no sandbox governs registers a value that the value-aware check below (or, for a type, the one
        # that the type cache makes when it freezes it) accepts and marks: an object that trusted sandboxed code
        # created of a class of the host or a module, with no code of a sandboxed Program, is accepted with what it
        # holds checked, and stays protected by the marks, which the decision without marks cannot give it
        # (isProcessWideRegistrationAllowedFor() refuses it; qore#6948)
        # a deferred initialization that trusted code registered keeps the decision below, which marks nothing, as
        # before: it registers what the module's own code made, which the marks need not protect, and marking it on
        # each of the many registrations of a module's first read made that read slower; the checks that a checked
        # registration makes again while it runs detached still mark, as the objects that the registry creates there
        # are made in Qore::SandboxManager::callDetached(), which the decision that marks nothing refuses (qore#6948)
        bool marks = !DataProviderSandboxState::inTrustedDeferredInit();
        bool host_caller = marks && !SandboxManager::isSandboxed() && !SandboxManager::isRestricted();
        if (host_caller) {
            # a type is checked and marked once the type cache has frozen it (see below)
            if (!removal && exists value && !(value instanceof AbstractDataProviderType)) {
                DataProviderSandboxState::markRegistration(what, name, value);
            }
            return;
        }
        # the value that is registered is checked and marked as registered by the value-aware check: a later change
        # of it by code that a sandbox governs is then checked as the registration was (qore#7882); it makes the
        # decision that marks nothing (isProcessWideRegistrationAllowedFor()) without refusing an object that trusted
        # sandboxed code created in SandboxManager::callDetached(), which the marks protect (qore#6948)
        # a type that code that no sandbox governs registers is marked once the type cache has frozen it (see
        # DataProviderTypeEntry::freezeShared()), so that its own checks of what it holds come first
        # the same check is made again in the registration that it allowed and that runs detached
        # (runRegistration()), so that the value is accepted there as it was
        if (marks && !removal && exists value && !SandboxManager::isRestricted()
                && (SandboxManager::isSandboxed() || !(value instanceof AbstractDataProviderType))) {
            DataProviderSandboxState::markRegistration(what, name, value);
            return;
        }
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value) && !caller_bypass) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot %s %s %y in the process-wide data provider catalog, nor can any caller register a value "
                "that records the provenance of a sandbox or runs the code of a sandboxed Program",
                removal ? "remove" : "register", what, name);
        }
    }

    #! Checks the initialization of a deferred registration in the process-wide catalog (qore#6948, qore#8245)
    /** The initialization that code with restrictions and no sandbox registers runs at once, not as trusted code, and
        is not kept: only the caller is checked.  That of other code is checked and marked as checkRegistrationOf()
        checks and marks it: it runs later, for another caller, also on the thread of a sandboxed reader

        @throw DATA-PROVIDER-REGISTRATION-DENIED the registration is refused
    */
    static checkDeferredInitOf(string what, string name, code init) {
        # the initialization of code with restrictions and no sandbox runs at once, not as trusted code, and is not
        # kept (qore#8245): only the caller is checked, as for a registration that stores nothing
        if (DataProviderSandboxState::isRestrictedDeferredRegistrant()) {
            if (!SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)) {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted "
                    "code cannot register %s %y in the process-wide data provider catalog", what, name);
            }
            return;
        }
        DataProviderSandboxState::checkRegistrationOf(what, name, init);
    }

    #! Returns True if the calling code registers a deferred initialization that runs at once as restricted code
    #! (qore#8245)
    /** Code with restrictions and no sandbox, outside a deferred initialization and a checked registration

        ConnectionProvider::ConnectionSchemeCache has the same rule for pending schemes, which a change of it changes
        too
    */
    static bool isRestrictedDeferredRegistrant() {
        return !SandboxManager::isSandboxed() && SandboxManager::isCallerRestricted(-1)
            && !DataProviderSandboxState::inTrustedDeferredInit()
            && !DataProviderSandboxState::inCheckedRegistration();
    }

    #! Checks and marks a value that code that no sandbox governs registers in the process-wide catalog (qore#6948)
    /** Raises the error of the catalog for a refusal, as the decision that marks nothing did

        @throw DATA-PROVIDER-REGISTRATION-DENIED the value cannot be registered
    */
    static markRegistration(string what, string name, auto value) {
        try {
            SandboxManager::checkProcessWideRegistrationOf(sprintf("register %s %y in the process-wide data provider "
                "catalog", what, name), value);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
                rethrow;
            }
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("%s %y cannot be registered in the process-wide data "
                "provider catalog: %s", what, name, ex.desc);
        }
    }

    #! Returns True if the value that a process-wide registry stores is checked and marked (markSharedValue()) (qore#6948)
    /** For a value that code that is not restricted registers (restricted code registers nothing): code that a sandbox
        governs, also in the checks that a checked registration makes again while it runs detached, and code that no
        sandbox governs, whose value is marked so that code that a sandbox governs that the host lends an object of
        the value cannot change it unchecked, and that is refused a value that runs the code of a sandboxed Program
        or holds an object of a class that sandboxed code declared.  A
        deferred initialization that trusted code registered keeps the decision that marks nothing
        (mayRegisterSharedValue()), also on the thread of a sandboxed reader that runs it: it registers what the
        module's own code made, which can hold builtin objects of the module whose private data the marking walk
        cannot read (ex: the programs of module-v8's TypeScript apps)
    */
    static bool marksSharedValue(auto value) {
        return exists value && !SandboxManager::isRestricted() && !DataProviderSandboxState::inTrustedDeferredInit();
    }

    #! Checks and marks a value that a process-wide registry stores (qore#6948)
    /** @param err the error raised for a refusal
        @param what what the registration does, for the error
        @param value the value registered

        @throw err the value cannot be registered
    */
    static markSharedValue(string err, string what, auto value) {
        try {
            SandboxManager::checkProcessWideRegistrationOf(what, value);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
                rethrow;
            }
            throw err, sprintf("cannot %s: %s", what, ex.desc);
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
        # code that is not restricted: the value-aware check of checkRegistrationOf(), which accepts an object that
        # trusted sandboxed code created in Qore::SandboxManager::callDetached() and marks it; the decision that marks
        # nothing refuses such an object (qore#6948).  For code that a sandbox governs it checks and marks the value
        # here; the value of code that no sandbox governs is judged by the publication (see publish()), as a type by
        # the type cache when it freezes it
        if (exists value && !SandboxManager::isRestricted()) {
            if (SandboxManager::isSandboxed()) {
                DataProviderSandboxState::markRegistration(what, name, value);
            }
            return;
        }
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value)
                && !DataProviderSandboxState::inCheckedRegistration()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot register %s %y in the process-wide data provider catalog, nor code that a sandbox governs a "
                "value that records the provenance of a sandbox or runs the code of a sandboxed Program", what, name);
        }
    }

    #! Refuses an initialization that cannot be checked, which would run later as the code of a registrant that no
    #! sandbox governs and that has no restrictions (qore#8245)
    /** A deferred initialization (a pending app or action, a lazy action registration or a static initializer) that
        code without restrictions registers runs later, for an unrelated caller, as the registrant's code.  It is
        refused to the registrant when Qore::SandboxManager::checkUnrestrictedOrigin() refuses it: when it cannot be
        checked to the end (fails closed).  What code restricted only by parse options created is accepted, as such
        restrictions refuse nothing without a sandbox, and so is the code of a sandboxed Program, such as a module's
        reader of its private value (qore#6843): that code runs restricted in its own Program, and is checked as itself
        when it runs (see inTrustedDeferredInit())

        @param what the kind of registration, for the error
        @param name the name registered
        @param init the initialization

        @throw DATA-PROVIDER-REGISTRATION-DENIED \a init cannot be checked; the message gives its cause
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
        @param strict if @ref True, every other object that the value reaches must be frozen already (a strict
        publication, see Qore::SandboxManager::freezePublishedObjects()), as every caller of the registry would share
        it; the value is then refused, and nothing is marked (qore#8992)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the publication was refused; the message gives its cause
    */
    static publish(string what, string name, auto value, list<string> classes, bool strict = False) {
        try {
            SandboxManager::freezePublishedObjects(value, classes, strict);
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

    #! Returns True if the calling code may publish what it builds for every caller of the process
    /** Code that may publish what it builds runs the callbacks that trusted code registered in a process-wide
        registry (ex: the deferred output types and options of actions), and publishes what they build for every
        caller.  It may not if:
        - a sandbox governs it, also through a policy barrier (Qore::SandboxManager::isSandboxed())
        - it may not change a process-wide registry (mayRegisterShared())
        - what it creates now records its provenance (Qore::SandboxManager::recordsCreationProvenance()): the code is
          sandboxed or acts for sandboxed code (a closure of the host's code that a sandboxed %Program is given, for
          example), and records any restriction of the creating code, of every functional domain, or the restrictions
          for the creation of Programs that the thread carries; code that only parse options restrict records none; what it builds
          could not be registered for every caller (Qore::SandboxManager::isProcessWideRegistrationAllowedFor())
          (qore#8804)
        - the process-wide registration of a value is refused to it
          (Qore::SandboxManager::isProcessWideRegistrationAllowedFor())

        Its callbacks run on a thread that it does not govern instead, as the catalog worker
        (see @ref dataprovider_deferred_output_types)

        This is a rule for the reader, which decides which thread calls a callback that code registered; it does not
        change whose value the callback builds: a callback that code restricted only with
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS" registered, which checkRegistrationOf() allows as
        for any code that no sandbox governs, is a closure of that code's %Program and builds a value that records
        its restrictions on whichever thread calls it (qore#8853)
    */
    static bool mayPublishShared() {
        return !SandboxManager::isSandboxed() && DataProviderSandboxState::mayRegisterShared()
            && !SandboxManager::recordsCreationProvenance()
            && SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING);
    }

    #! Returns True if the calling code may register the given value in a process-wide registry or cache (qore#7745)
    /** As mayRegisterShared(), with the value-aware rule of checkRegistrationOf(); @ref nothing for a removal or a
        setting that stores no code or object
    */
    static bool mayRegisterSharedValue(auto value) {
        bool caller_bypass = (DataProviderSandboxState::inTrustedDeferredInit() || DataProviderSandboxState::inCheckedRegistration())
            && (!exists value || SandboxManager::isRestricted());
        return SandboxManager::isProcessWideRegistrationAllowedFor(value) || caller_bypass;
    }

    #! Returns True while the current thread runs a deferred initialization that trusted code registered, for code
    #! that is neither the code of a sandboxed Program nor restricted (qore#8245)
    /** A deferred initialization that trusted code registered (registerPendingApp(), registerLazyAppActions(), ...)
        runs as the registrant's code: its registrations are admitted as trusted code, also on the thread of a reader
        that a sandbox governs.  The trust extends only to the registrant's own code: code of a sandboxed or restricted
        Program that the initialization calls (a closure that such code created, for example) is checked as itself
        (Qore::SandboxManager::isCallingCodeSandboxed(), isSandboxRestricted()), so that it gets
        no registration that it could not make itself.  Reading a value with the code of a sandboxed module (qore#6843)
        registers nothing and is not affected.
    */
    static bool inTrustedDeferredInit() {
        return Priv::_trusted_deferred_init && !SandboxManager::isCallingCodeSandboxed()
            && !DataProviderSandboxState::isSandboxRestricted();
    }

    #! Returns True if a sandbox governs the calling code (or it acts for code that one governs) and it is restricted
    /** Only a sandbox needs protection: code that only parse options restrict (@ref Qore::PO_NO_UNCONTROLLED_APIS
        "PO_NO_UNCONTROLLED_APIS", for example), with no sandbox, is not restricted for the decisions of the process-wide
        registries and caches, which it may change as trusted code does (qore#8245); the parse options themselves
        still apply to what the code does.  Fails closed: true if the governing sandbox cannot be resolved
    */
    static bool isSandboxRestricted() {
        return !SandboxManager::isProcessWideRegistrationAllowed() && SandboxManager::isCallerRestricted(-1);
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
        closed; qore#7879, qore#7745, qore#7938):
        - the registry's own changes while a registration that the value-aware checks allowed runs detached
          (inCheckedRegistration()): allowed
        - a registered object (Qore::SandboxManager::isRegisteredObject()) changed by any code that a sandbox governs
          (Qore::SandboxManager::isSandboxed()), trusted or restricted: refused (qore#7938)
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
        if (SandboxManager::isSandboxed() && SandboxManager::isRegisteredObject(obj)) {
            return False;
        }
        if (!SandboxManager::createsSharedObjects()) {
            return False;
        }
        return SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)
            || SandboxManager::isObjectOwnedByCaller(obj);
    }

    #! Gives a type or field that is being created to the tenant of the calling code, if library code creates it for that tenant in a tenant build scope
    /** A type or field that library code creates for code that the sandbox of an isolation domain governs (the
        tenant boundary for process-wide state) in a static method or a function is owned by no sandbox (see
        @ref Qore::SandboxManager::transferObjectToCaller() "SandboxManager::transferObjectToCaller()"), so the tenant
        could not change it.  It is handed to the tenant only where library code builds it for the tenant: in a
        tenant build scope, which DataProvider alone opens on the current thread, in the static factories of
        AbstractDataProviderType (openFactoryScope()) and in the type builds of the schema modules
        (runTenantTypeBuild()).  A scope is bound to the frame of the code that it builds for: an object is handed
        over only if the code that creates it is that code (see isInTenantBuild()), so the objects that other code,
        such as a module that keeps types in a process-wide cache of its own, creates while the scope is open are
        classified as outside of it.  Such a type or field is not a shared object: only its tenant (and code that no
        sandbox governs) changes it (see AbstractDataProviderType::checkChange()), and it cannot be frozen (see
        AbstractDataProviderType::freeze()) or published, as it records the provenance of the tenant's sandbox
        (qore#8966).

        It fails closed: outside of a scope, for code without a tenant (see callerHasTenant()), for an object that
        other code than the code of the scope creates (such as the tenant's own code, whose objects are the tenant's
        by the owner rule of the core and keep the classification that they had before, so that the tenant can freeze
        them), and for an object that cannot be handed over (one that was not created while the caller was served,
        such as a copy of another object), the object is not given to the tenant, and it is classified as before: a
        shared object if the caller creates shared objects.  An object that the code of the scope creates in a method
        of an object that the tenant owns is the tenant's by the owner rule already, and belongs to it as one that is
        handed over does.

        @param obj the type or field being created; called by its constructor and by its copy() method

        @return @ref True if the tenant of the calling code owns \a obj as a type or field that library code created
        for it, @ref False if not
    */
    static bool takeForCallerTenant(object obj) {
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        if (!scope || !DataProviderSandboxState::isInTenantBuild(scope) || !callerHasTenant()) {
            return False;
        }
        # created by the library code of the scope in a method of an object that the tenant owns, which made it the
        # tenant's already
        if (SandboxManager::isObjectOwnedByCaller(obj)) {
            return True;
        }
        try {
            SandboxManager::transferObjectToCaller(obj);
        } catch (hash<ExceptionInfo> ex) {
            # not created while the caller was served (such as a copy of another object): stays as before
            if (ex.err == "SANDBOX-ACCESS-ERROR") {
                return False;
            }
            rethrow;
        }
        return True;
    }

    #! Returns @ref True if the code that creates an object now is the code that the tenant build scope builds for
    /** - a factory scope (see openFactoryScope()): the code that called the factory, in the same frame
        - a build scope (see runTenantTypeBuild()): the library code of one of the
          @ref TenantBuildModules "schema modules", called from the frame of runTenantTypeBuild() that runs the build
          through the code of the schema modules alone
          (@ref Qore::SandboxManager::isCalledPastModulesFrom() "SandboxManager::isCalledPastModulesFrom()"); the
          frames below it, between it and the tenant's code, were checked when the scope was opened

        Code of another %Program or module is not, nor is the code of the schema modules that such code calls in the
        build: for example the code that the tenant's own code, called back in the build (a method of a type of the
        tenant's that the build calls), calls through another module that keeps the types that it has built for
        every caller.  The frames are not checked for the call references and closures that restricted code created:
        one of the tenant's that calls the code of the schema modules directly has no frame of its own, and what that
        code creates is handed to the tenant, as it is when the tenant's code calls the schema modules itself; a type
        build of a schema that does not build types for the tenant (such as one that trusted code shares, whose schema
        object the tenant reaches from a schema of its own) runs outside of the scope (see
        AbstractDataProviderType::runNonTenantTypeBuild()), so that such a schema never caches what is handed over.
        It fails closed: an unknown immediate caller is not

        @param scope the scope of the current thread
    */
    private static bool isInTenantBuild(hash<TenantBuildScope> scope) {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller) {
            return False;
        }
        if (scope.factory) {
            # bound to the frame of the tenant's call of the factory: code that the factory would run in another
            # frame creates nothing for the tenant; no factory runs code of the caller's Program today: get(Type)
            # evaluates no hashdecl member default (getFields() does, after the factory returns), and the restoring
            # factories check default values only against types that this module resolves by name, which are never
            # the caller's hashdecls; so this guards a future such path
            return caller.program_id == scope.program_id && caller.frame == scope.frame;
        }
        # the code of a schema module is library code, which is restricted only in a frame in which a closure that
        # code serving the tenant created was called, such as the build or the update of a shared cache that the
        # schema modules create while they serve the tenant; it is not checked for such closures, as the frames
        # passed below are not (the walk checks that only the schema modules lie between the code and the frame of
        # the build, so a caller at or below the frame of the build, which the walk does not pass, is refused there)
        # defence in depth: the walk below reaches the frame of the build only through the schema modules, so another
        # module's code fails there too: the frame of the build is that of runTenantTypeBuild() in this module, in
        # which no other module's code runs
        if (!caller.library || !exists caller.module || !TenantBuildModules{caller.module}) {
            return False;
        }
        # only the schema modules lie between the code that creates the object and the frame of runTenantTypeBuild()
        # that runs the build, below which the opening walk passed only the schema modules to the tenant's code: no
        # other module, and no re-entry of the tenant's code, which could hand the object to other code.  The frames
        # passed are not checked for callbacks of restricted code: the closures that the schema modules create while
        # they serve the tenant (the build, the update of a shared cache) count as such, while a callback of another
        # Program's code runs in a frame of its own, which ends the walk
        return SandboxManager::isCalledPastModulesFrom(TenantBuildModuleList, scope.build_frame);
    }

    #! Opens a factory scope of a static factory of AbstractDataProviderType for the code that calls it (qore#8966)
    /** A scope is opened only if the immediate caller of the factory is the tenant's code: the restricted code of a
        %Program, not of a module (whose objects every %Program that imports the module shares), that the sandbox of
        one isolation domain governs at the enforcement level of tenant isolation (see callerHasTenant()).  The
        objects that the factory creates in the frame of that code are then handed to the tenant (see
        takeForCallerTenant()); a factory that library code or the code of a module calls hands over nothing, so
        what such code keeps for every caller is classified as before.  No scope is opened for a factory that the
        code of this module calls for itself (Priv::get_data_type()): the calls within this module's %Program are
        no frames, so its immediate caller is then the tenant's code too, and what it creates there, such as the
        default field type of a hash type that the tenant's code creates, would be the tenant's, which the tenant
        could then not freeze with its own type.  The scope is closed with
        closeTenantBuildScope() on every path out of the factory, also an exception, and it is not inherited by a
        thread that the factory starts (it is thread-local).

        @param saved set to the scope of the current thread before the call

        @return @ref True if a scope was opened, which the caller closes with closeTenantBuildScope()
    */
    static bool openFactoryScope(reference<*hash<TenantBuildScope>> saved) {
        # a factory that the code of this module calls for itself, such as for the default field type of a hash
        # type that the tenant's code creates: the immediate caller is the tenant's code then too, as the calls
        # within this module's Program are no frames, but the factory does not build for it; a scope that is open
        # already stays in force (see Priv::get_data_type())
        if (Priv::_internal_factory_call || !SandboxManager::isSandboxed() || !callerHasTenant()) {
            return False;
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller || caller.library || exists caller.module || !caller.restricted) {
            return False;
        }
        saved = Priv::_tenant_build_scope;
        Priv::_tenant_build_scope = <TenantBuildScope>{
            "factory": True,
            "program_id": caller.program_id,
            "frame": caller.frame,
        };
        return True;
    }

    #! Closes a tenant build scope that openFactoryScope() opened, restoring the scope that it replaced
    /** @param saved the scope that openFactoryScope() returned in its reference argument
    */
    static closeTenantBuildScope(*hash<TenantBuildScope> saved) {
        Priv::_tenant_build_scope = saved;
    }

    #! Returns @ref True if a tenant build scope is open on the current thread
    static bool inTenantBuildScope() {
        return exists Priv::_tenant_build_scope;
    }

    #! Runs a type build of a schema module for the tenant of the calling code in a tenant build scope (qore#8966)
    /** For code that a sandbox governs, only the unrestricted code of one of the @ref TenantBuildModules
        "schema modules" can call it.  The build runs in a build scope only if the tenant's own code called it through
        the code of the schema modules alone (Qore::SandboxManager::getImmediateCallerPast(): the restricted code of a
        %Program, not of a module, that has a tenant, see callerHasTenant()): the scope is bound to the frame of that
        code, and the types and fields that the code of the schema modules creates in the build above
        that frame are handed to the tenant (see takeForCallerTenant()).  If the code of any other library or module
        lies between them (such as a module that keeps the types that it has built for every caller), or a call
        reference or closure of restricted code, or the caller is not known, the build runs without a scope, also
        without one that an outer
        build opened on the thread, and what it creates is classified as before (fail closed); so is what the code of
        other modules and of the tenant creates in a scope, and what the code of the schema modules creates for such
        code (see isInTenantBuild()).  The scope is closed on every path out of the build, also an exception, and it
        is not inherited by a thread that the build starts.  Code that no sandbox governs runs the build directly

        @param build the build

        @return the value that \a build returns

        @throw DATA-PROVIDER-TENANT-BUILD-ERROR the immediate caller is not the unrestricted code of a schema module
    */
    static auto runTenantTypeBuild(code build) {
        if (!SandboxManager::isSandboxed()) {
            return DataProviderSandboxState::runOutsideTenantBuildScope(build);
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        # the library, restricted and trusted_frame terms are defence in depth for isolation, as
        # getTenantBuildCaller() below also fails closed for a caller that acts for restricted code; they make
        # such a caller fail with the error below instead of running the build outside of a scope
        if (!caller || !caller.library || caller.restricted || !exists caller.trusted_frame
            || !exists caller.module || !TenantBuildModules{caller.module}) {
            throw "DATA-PROVIDER-TENANT-BUILD-ERROR", sprintf("a tenant type build is run only by the unrestricted "
                "code of the schema modules (%y), not by code that is sandboxed or acts for sandboxed code",
                keys TenantBuildModules);
        }
        # the tenant's own code, which called the build through the code of the schema modules only
        *hash<ImmediateCallerInfo> tenant = getTenantBuildCaller();
        if (!tenant) {
            return DataProviderSandboxState::runOutsideTenantBuildScope(build);
        }
        *hash<TenantBuildScope> saved = Priv::_tenant_build_scope;
        Priv::_tenant_build_scope = <TenantBuildScope>{
            "factory": False,
            "program_id": tenant.program_id,
            "frame": tenant.frame,
            # the frame of this code, directly above its immediate caller (the code of this module calls the build:
            # the calls within its Program are no frames); if this module's code had more than one frame there, the
            # objects of the build would not be found to be called from it, and would not be handed over (fail closed)
            "build_frame": caller.frame + 1,
        };
        on_exit Priv::_tenant_build_scope = saved;
        return build();
    }

    #! Returns @ref True if a type build that the schema modules run now builds the types of the tenant of the calling code
    /** It does if the calling code has a tenant (see callerHasTenant()) and either:
        - the code of the schema modules that calls this is the code that a tenant build scope that is open on the
          current thread builds for (see isInTenantBuild()): the code that runs the build that the tenant's own code
          started (see runTenantTypeBuild()), also where the walk of the callers ends at the start of a build nested
          in it, or
        - the tenant's own code called the code of the schema modules alone (see getTenantBuildCaller()), in a scope
          or not, as a callback of the tenant's that a build calls does when it calls the schema modules itself.

        The code of another module or %Program that the tenant's code calls in its build (such as a module that keeps
        what it gets from a schema that trusted code shares) is neither, nor is the code of the schema modules that
        such code calls: it gets the frozen types and fields of no tenant, never what is kept for the tenant.  Called
        by the code of the schema modules (qore#8966)
    */
    static bool buildsForCallerTenant() {
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        if (scope) {
            return callerHasTenant() && (DataProviderSandboxState::isInTenantBuild(scope)
                || exists getTenantBuildCaller());
        }
        return exists getTenantBuildCaller();
    }

    #! Returns the tenant's own code that called the code of the schema modules that calls this module, if it has a tenant
    /** The restricted code of a %Program, not of a module, that has a tenant (see callerHasTenant()), and that called
        the code of the schema modules alone (Qore::SandboxManager::getImmediateCallerPast()); anything else between
        them, such as another library or module, trusted code that calls a method of an object of the tenant's (which
        acts for the tenant, as the object has the tenant's provenance), a call reference or closure of restricted code,
        or a caller that is not known, gives @ref nothing (fail closed) (qore#8966)
    */
    private static *hash<ImmediateCallerInfo> getTenantBuildCaller() {
        if (!callerHasTenant()) {
            return NOTHING;
        }
        *hash<ImmediateCallerInfo> tenant = SandboxManager::getImmediateCallerPast(TenantBuildModuleList);
        if (!tenant || tenant.library || exists tenant.module || !tenant.restricted) {
            return NOTHING;
        }
        return tenant;
    }

    #! Runs a type build that builds for no tenant: a tenant build scope that is open on the current thread is suspended for it
    /** A build that runs without a scope of its own (see runTenantTypeBuild()) may run within the scope of another
        build, when the code that the outer build calls back (such as a method of a type of the tenant's) calls other
        library code that runs it, or when the outer build reaches a schema object of another schema, such as one
        that the tenant took from a shared schema into its own: what it creates is not handed to the tenant of the
        outer scope (fail closed).  The scope is restored on every path out of the build, also an exception; it can
        only take objects away from a tenant, so any code can call it

        @param build the build

        @return the value that \a build returns
    */
    static auto runOutsideTenantBuildScope(code build) {
        *hash<TenantBuildScope> saved = remove Priv::_tenant_build_scope;
        on_exit Priv::_tenant_build_scope = saved;
        return build();
    }

    #! Returns @ref True if the types and fields that library code creates for the calling code belong to its tenant
    /** The calling code has a tenant if the sandbox of one isolation domain governs it at the enforcement level of
        tenant isolation and it may create shared objects (it is not restricted); see takeForCallerTenant().  Decided
        only by the state of the sandboxes that govern the calling code; it fails closed: code that no sandbox
        governs, restricted code, code that sandboxes govern only for code safety, code without a domain, and code
        that the sandboxes of more than one domain govern together have no tenant, and their objects are classified
        as before (qore#8966)

        @return @ref True if the calling code has a tenant, @ref False if not
    */
    static bool callerHasTenant() {
        # restricted code's objects are not shared and stay its own; code that no sandbox governs has no tenant, and
        # code that sandboxes govern only for code safety is not isolated from other tenants
        if (!SandboxManager::createsSharedObjects() || !SandboxManager::isSandboxed()
            || !SandboxManager::isTenantIsolated()) {
            return False;
        }
        try {
            return boolean(SandboxManager::getCallerIsolationDomain());
        } catch (hash<ExceptionInfo> ex) {
            # the sandboxes of more than one domain govern the caller together: it belongs to no tenant
            if (ex.err == "SANDBOX-ISOLATION-ERROR") {
                return False;
            }
            rethrow;
        }
    }

    #! Raises an exception if the calling code cannot change a type or field that the tenant of an isolation domain owns
    /** See takeForCallerTenant(); code that no sandbox governs, and the code of the tenant that owns \a obj, can change
        it; other sandboxed code cannot: the code of another tenant or domain, code that the sandboxes of more than
        one domain govern together, restricted code and code that acts for it, and code that a sandbox without an
        isolation domain governs (qore#8966)

        @param obj the type or field
        @param what what is changed, for the error message

        @throw SANDBOX-OBJECT-ACCESS-ERROR the calling code's sandbox does not own \a obj
    */
    static checkTenantChange(object obj, string what) {
        if (!SandboxManager::isObjectOwnedByCaller(obj)) {
            throw "SANDBOX-OBJECT-ACCESS-ERROR", sprintf("code that is sandboxed or acts for sandboxed code cannot %s, "
                "which belongs to the tenant of an isolation domain: only that tenant's code and code that no sandbox "
                "governs can change it", what);
        }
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
        # a value that code that is not restricted registers is checked and marked: the decision that marks nothing
        # refuses an object made in Qore::SandboxManager::callDetached(), which the marks protect, and leaves what
        # the host registers unmarked, so that code that a sandbox governs that the host lends it could change it
        # unchecked (qore#6948)
        if (!removal && DataProviderSandboxState::marksSharedValue(value)) {
            DataProviderSandboxState::markSharedValue("DATA-PROVIDER-REGISTRATION-DENIED",
                sprintf("register %s%s in the process-wide %s", what, name.val() ? sprintf(" %y", name) : "", registry),
                value);
            return;
        }
        if (!DataProviderSandboxState::mayRegisterSharedValue(value)) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("cannot %s %s%s in the process-wide %s: the caller is "
                "restricted or acts for restricted code, or the value records the provenance of a sandbox, runs the "
                "code of a sandboxed Program, or cannot be checked", removal ? "remove" : "register",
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

    #! Marks the type, or the types and fields of the hash, that a data provider hands out as registered (qore#7938)
    /** A type that a data provider hands out (its request, response, error response, pipeline processor, event,
        message and record types) is in most data providers a constant of its class, which every %Program of the
        process shares: once it is marked as registered, code that a sandbox governs, also trusted code, cannot change
        it in place, as for the values of the process-wide registries (see
        @ref Qore::SandboxManager::isRegisteredObject() "SandboxManager::isRegisteredObject()").  A value that is
        registered already is returned at once.  A value that the calling code could not register is not marked: a type
        that code that a sandbox governs created (the type of its own data provider, or one built for its call) stays
        its own, and code that is restricted marks nothing; such a type is marked when other code hands it out.

        @param value the type, or a hash of types, message infos or fields, that the data provider returns

        @return \a value
    */
    static auto publishType(auto value) {
        DataProviderSandboxState::markRegistered(value);
        return value;
    }

    #! Marks the return and argument types of expression descriptions handed to sandboxed code as registered (qore#7938)
    static publishExpressionTypes(*hash<string, hash<DataProviderExpressionInfo>> exps) {
        foreach hash<DataProviderExpressionInfo> exp in (exps.iterator()) {
            if (exp.return_type) {
                DataProviderSandboxState::publishType(exp.return_type);
            }
            foreach hash<DataProviderSignatureTypeInfo> arg in (exp.args) {
                if (arg.type) {
                    DataProviderSandboxState::publishType(arg.type);
                }
            }
        }
    }

    #! Marks the option types of option descriptions handed to sandboxed code as registered (qore#7938)
    static publishOptionTypes(*hash<string, hash<DataProviderOptionInfo>> opts) {
        foreach hash<DataProviderOptionInfo> opt in (opts.iterator()) {
            if (opt.type) {
                DataProviderSandboxState::publishType(opt.type);
            }
        }
    }

    #! Marks the expression, event, message and option types of a DataProviderInfo hash handed to sandboxed code (qore#7938)
    static publishProviderInfo(hash<DataProviderInfo> info) {
        if (info.expressions) {
            DataProviderSandboxState::publishExpressionTypes(info.expressions);
        }
        if (info.events) {
            DataProviderSandboxState::publishType(info.events);
        }
        if (info.messages) {
            DataProviderSandboxState::publishType(info.messages);
        }
        foreach string key in (DataProviderInfoOptionMembers) {
            if (*hash<string, hash<DataProviderOptionInfo>> opts = info{key}) {
                DataProviderSandboxState::publishOptionTypes(opts);
            }
        }
    }

    #! Marks the value as registered if it is not registered already and the calling code could register it
    private static markRegistered(auto value) {
        if (!exists value || DataProviderSandboxState::isTypePublished(value)) {
            return;
        }
        # the walk of the registration check marks the whole graph of the value; the check passes here as the test
        # above did
        if (SandboxManager::isProcessWideRegistrationAllowedFor(value)) {
            SandboxManager::checkProcessWideRegistrationOf("hand out a data provider type", value);
        }
    }

    #! Marks the data provider types that the classes of a module hold in constants as registered (qore#7938)
    /** Called by DataProvider::registerFactory() for the module of the factory's class, which every data provider
        module registers in its initialization: the request, response and record types that its providers keep in
        constants are then registered before any code can get them by name, not only once a data provider hands them
        out (see publishType()).  The classes of the module are those that the module declares in the top-level namespace
        of the factory's class and its children; each class is read once.  Nothing is marked for code that a sandbox
        governs: what it creates records its provenance, so it could not be marked.

        @param cls the class of the factory that the module registers
    */
    static markModuleTypeConstants(Class cls) {
        # only for code that no sandbox governs, as a module's initialization: what code that a sandbox governs
        # creates records its provenance and cannot be marked, and Reflection reads the classes of its Program with its
        # restrictions
        if (SandboxManager::isSandboxed()) {
            return;
        }
        *string mod = cls.getModuleName();
        if (!exists mod) {
            return;
        }
        # the namespace of the class in the module's own Program: the Program of the caller (this module) does not
        # import the module that is being initialized
        Namespace ns = cls.getNamespace();
        while (*Namespace parent = ns.getParentNamespace()) {
            # the root namespace is the parent of the top-level namespaces
            if (!exists parent.getParentNamespace()) {
                break;
            }
            ns = parent;
        }
        DataProviderSandboxState::markNamespaceTypeConstants(ns, mod);
    }

    #! Marks the data provider types in the constants of the namespace and its classes and child namespaces; see
    #! markModuleTypeConstants()
    private static markNamespaceTypeConstants(Namespace ns, string mod) {
        bool mark_ns = False;
        {
            string ns_key = mod + "::" + ns.getPathName();
            AutoLock al(type_mark_lock);
            if (!type_marked_namespaces{ns_key}) {
                type_marked_namespaces{ns_key} = True;
                mark_ns = True;
            }
        }
        if (mark_ns) {
            foreach Constant c in (ns.getConstants()) {
                if (c.getModuleName() != mod) {
                    continue;
                }
                auto v = c.getValue();
                if (DataProviderSandboxState::holdsDataProviderType(v)) {
                    DataProviderSandboxState::markRegistered(v);
                }
            }
        }
        foreach Class cls in (ns.getClasses()) {
            if (cls.getModuleName() != mod) {
                continue;
            }
            # each class once, also when the module registers more than one factory
            {
                string path = cls.getPathName();
                AutoLock al(type_mark_lock);
                if (type_marked_classes{path}) {
                    continue;
                }
                type_marked_classes{path} = True;
            }
            foreach ClassConstant c in (cls.getConstants()) {
                auto v = c.getValue();
                if (DataProviderSandboxState::holdsDataProviderType(v)) {
                    DataProviderSandboxState::markRegistered(v);
                }
            }
        }
        foreach Namespace child in (ns.getNamespaces()) {
            DataProviderSandboxState::markNamespaceTypeConstants(child, mod);
        }
    }

    #! Returns True if the value is, or holds in hashes or lists, an AbstractDataProviderType or AbstractDataField
    private static bool holdsDataProviderType(auto value) {
        switch (value.typeCode()) {
            case NT_OBJECT:
                return value instanceof AbstractDataProviderType || value instanceof AbstractDataField;
            case NT_HASH:
                foreach auto v in (value.iterator()) {
                    if (DataProviderSandboxState::holdsDataProviderType(v)) {
                        return True;
                    }
                }
                return False;
            case NT_LIST:
                foreach auto v in (value) {
                    if (DataProviderSandboxState::holdsDataProviderType(v)) {
                        return True;
                    }
                }
                return False;
        }
        return False;
    }

    #! Returns True if the value that a data provider hands out is registered: the type, or each type and field of a hash or list
    private static bool isTypePublished(auto value) {
        switch (value.typeCode()) {
            case NT_OBJECT:
                return SandboxManager::isRegisteredObject(value);
            case NT_HASH:
                foreach auto v in (value.iterator()) {
                    if (!DataProviderSandboxState::isTypePublished(v)) {
                        return False;
                    }
                }
                return True;
            case NT_LIST:
                foreach auto v in (value) {
                    if (!DataProviderSandboxState::isTypePublished(v)) {
                        return False;
                    }
                }
                return True;
        }
        return True;
    }
}
}

namespace Priv {
#! A tenant build scope of the current thread; see DataProviderSandboxState::takeForCallerTenant()
hashdecl TenantBuildScope {
    #! @ref True for the scope of a static factory, @ref False for the scope of a type build
    bool factory;
    #! The ID of the %Program of the code that the scope builds for
    int program_id;
    #! The frame of the code that the scope builds for
    int frame;
    #! For the scope of a type build: the frame of the code of runTenantTypeBuild() that runs the build
    /** The objects that the code of the schema modules creates in the frames above it, which it calls through the
        code of the schema modules alone, are handed over (see DataProviderSandboxState::isInTenantBuild())
    */
    *int build_frame;
}

#! The tenant build scope of the current thread, if any (qore#8966); module-private, so that no other code can open,
#! extend or forge it, and thread-local, so that a thread started in it does not inherit it
thread_local *hash<TenantBuildScope> _tenant_build_scope;

#! @ref True while the code of this module calls a static factory of AbstractDataProviderType for itself (see
#! get_data_type()), in which no factory scope is opened (qore#8966); module-private and thread-local
thread_local *bool _internal_factory_call;
}
