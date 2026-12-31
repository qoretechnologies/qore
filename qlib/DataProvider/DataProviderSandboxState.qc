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
#! A deferred app of a module; see DataProviderSandboxState::pending_modules
hashdecl DataProviderPendingAppInfo {
    #! The path of the module
    string module_path;

    #! If trusted code states that the app's declarations let sandboxed code use it
    /** Set only from what DataProviderActionCatalog::registerPendingApp() accepts
    */
    bool sandbox_allowed = False;
}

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

        #! The modules with a deferred app that is not initialized yet: module name -> app name -> the app's state
        /** Its declarations are not known yet; read without a lock by DataProviderSandboxCheck, changed only by
            setAppPending(), restoreAppPending(), dropAppStatement() and clearAppPending().  An app whose
            initialization failed stays here until it is registered or removed
        */
        static hash<string, hash<string, hash<DataProviderPendingAppInfo>>> pending_modules = {};

        #! Incremented after each change of @ref uncontrolled_modules or @ref pending_modules, so that
        #! DataProviderSandboxCheck objects can cache their decision
        static int generation = 0;

%ifdef QoreDebug
        #! The test hook called after a check read a state (see DataProviderSandboxCheck::dbgSetReadHook())
        static *code<nothing(string, string)> dbg_read_hook;
%endif

        #! The most times that a check reads a state that changes meanwhile; a sandboxed caller is refused after them
        /** A limit for the work of one check: a round takes no lock and reads a few values, while each change takes the
            lock of the catalog, so more than a few rounds are not expected.  DataProviderSandboxCheck::check() and each
            decision that it makes have this limit, so in the worst case one check reads the state 100 * 100 times
        */
        const MaxCheckRounds = 100;

        #! The classes whose objects the publication of a type freezes (see publish(); qore#8245)
        /** With the schema objects that a type holds (DataProvider::PublishedSchemaObject, such as the schema object of a
            REST schema type), which are published with it (see DataProvider::PublishedObjectClasses; qore#6947)
        */
        const TypeClasses = ("DataProvider::AbstractDataProviderType", "DataProvider::AbstractDataField",
            "DataProvider::PublishedSchemaObject");

        #! The classes whose objects the publication of a factory freezes (see publish(); qore#8245)
        const FactoryClasses = ("DataProvider::AbstractDataProviderFactory",) + TypeClasses;

        #! The library modules whose code builds types for the tenant of the calling code in a tenant type build
        /** See runTenantTypeBuild(); the types that the code of another module creates in the build are classified as
            outside of it (qore#8966).  Besides the schema modules, the Mapper, TableMapper, DbDataProvider and SqlUtil
            modules (SqlUtil and the drivers that build the types of numeric columns) build the types of the records,
            columns and requests that they describe in a build for the tenant (qore#9189, qore#9135).  A driver is
            listed only if its code creates a type itself, in its getNumericTypeImpl(): MysqlSqlUtil
            (MysqlNumberDataType), PgsqlSqlUtilBase (PgsqlNumberDataType), OracleSqlUtilBase (OracleNumberDataType) and
            MssqlSqlUtilBase (MssqlNumberDataType); the SQLite and Firebird drivers get theirs from
            AbstractDataProviderType::get(), which returns a shared type that is not built for the tenant
        */
        const TenantBuildModules = {
            "RestSchemaValidator": True,
            "OpenApi3": True,
            "Swagger": True,
            "RestSchemaActions": True,
            "Mapper": True,
            "TableMapper": True,
            "DbDataProvider": True,
            "SqlUtil": True,
            "MysqlSqlUtil": True,
            "PgsqlSqlUtilBase": True,
            "OracleSqlUtilBase": True,
            "MssqlSqlUtilBase": True,
        };

        #! The names of the @ref TenantBuildModules "schema modules", for the walks past their frames
        const TenantBuildModuleList = keys TenantBuildModules;

        #! The library modules whose code builds types in a build with runImmutableTypeBuild()
        /** The modules of the REST schemas, and those with their data providers, which make the types of requests and
            responses from those of the schema in a type build of the schema
        */
        const ImmutableBuildModules = {
            "RestSchemaValidator": True,
            "OpenApi3": True,
            "Swagger": True,
            "RestSchemaActions": True,
            "OpenApi3DataProvider": True,
            "RestSchemaDataProvider": True,
            "SwaggerDataProvider": True,
        };

        #! The names of the @ref ImmutableBuildModules "modules", for the walks past their frames
        const ImmutableBuildModuleList = keys ImmutableBuildModules;
    }

    private:internal {
        #! The IDs of the scopes of runImmutableTypeBuild()
        static Sequence immutable_build_ids(1);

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
    /** It is checked and marked as checkRegistrationOf() checks and marks it: it is kept and runs later, for another
        caller, also on the thread of a sandboxed reader; that of code that only parse options restrict too, as such
        code registers as any code that no sandbox governs (its initialization runs later as trusted code)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the registration is refused
    */
    static checkDeferredInitOf(string what, string name, code init) {
        DataProviderSandboxState::checkRegistrationOf(what, name, init);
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

    #! Checks the caller and the actual value before a registration runs detached
    /** Callers that publish through freezePublishedObjects() leave marking to the publication walk: with
        \a publication, the value of code that is not restricted is judged by the check of the publication
        (checkPublishable()), which accepts an object that trusted sandboxed code created in
        Qore::SandboxManager::callDetached(), as the publication marks what it holds; the decision that marks nothing
        refuses such an object (qore#6948)
    */
    static checkRegistrationAdmission(string what, string name, auto value, *bool removal, bool publication = False) {
        if (DataProviderSandboxState::inTrustedDeferredInit() || DataProviderSandboxState::inCheckedRegistration()) {
            return;
        }
        if (publication && exists value && !SandboxManager::isRestricted()) {
            DataProviderSandboxState::checkPublishable(what, name, value);
            return;
        }
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value)) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot %s %s %y in the process-wide data provider catalog, nor code that a sandbox governs a value "
                "that records the provenance of a sandbox or runs the code of a sandboxed Program",
                removal ? "remove" : "register", what, name);
        }
        if (publication) {
            DataProviderSandboxState::checkPublishable(what, name, value);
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

    #! Checks a factory, type or value that a registry will publish, before the registry runs any of its code (qore#6947)
    /** Walks \a value as publish() does, without marking anything, so that a value that the caller may not publish
        is refused before the registry calls a method of it; the refusal is given as publish() gives it, so that a
        registration gives the same error whether the check or the publication refuses the value

        @param what the kind of registration, for the error
        @param name the name registered
        @param value the value to check

        @throw DATA-PROVIDER-REGISTRATION-DENIED the publication of \a value would be refused, also because another
        thread holds a lock that the walk needs (\c SANDBOX-REGISTRATION-BUSY in the message); the message gives its
        cause
    */
    static checkPublishable(string what, string name, auto value) {
        try {
            SandboxManager::checkPublication(value);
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
        if (!scope || scope.immutable_id || !DataProviderSandboxState::isInTenantBuild(scope) || !callerHasTenant()) {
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

    #! Returns the ID of the build that creates a type or field that nobody changes once the build has ended
    /** Called by the constructor and the copy() method of a type or field where a build scope is open

        @return the ID of the scope of runImmutableTypeBuild() if the code of the schema modules that runs in it
        creates the object, or @ref nothing for any other object
    */
    static *int getImmutableBuildId() {
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        return scope.immutable_id && DataProviderSandboxState::isInTenantBuild(scope) ? scope.immutable_id : NOTHING;
    }

    #! Returns @ref True if the calling code is the build that creates the type or field with the given build ID
    /** It is that build only in the thread and in the scope of runImmutableTypeBuild() that the object was created
        in, and only for the code of the schema modules that the build runs (see isInTenantBuild()): code that the
        build calls back, another thread, a build of another schema in the build, and any code once the build has
        ended, also with an exception, cannot change the object

        @param id the ID of the build (see getImmutableBuildId())
    */
    static bool isInImmutableBuild(int id) {
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        return scope.immutable_id == id && DataProviderSandboxState::isInTenantBuild(scope);
    }

    #! Returns @ref True if the calling code is not in a build with runImmutableTypeBuild(), but needs one
    /** As code with a tenant (see callerHasTenant()) that is not the code of the build that is open on the current
        thread, if any, such as the code of a schema module that code of another module calls in the build
    */
    static bool needsImmutableBuild() {
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        return callerHasTenant() && !(scope.immutable_id && DataProviderSandboxState::isInTenantBuild(scope));
    }

    #! Raises the error of a change of a type or field that only the build that created it changes
    /** @param what what the caller tried to do, for the error

        @throw SANDBOX-REGISTRATION-ERROR always
    */
    static refuseImmutableChange(string what) {
        throw "SANDBOX-REGISTRATION-ERROR", sprintf("cannot %s, which only the schema build that created it "
            "changes", what);
    }

    #! Returns @ref True if the code that creates an object now is the code that the tenant build scope builds for
    /** - a factory scope (see openFactoryScope()): the code that called the factory, in the same frame
        - a build scope (see runTenantTypeBuild() and runImmutableTypeBuild()): the library code of one of the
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
        if (!caller.library || !exists caller.module || !(scope.immutable_id
                ? ImmutableBuildModules{caller.module}
                : TenantBuildModules{caller.module})) {
            return False;
        }
        # only the schema modules lie between the code that creates the object and the frame of runTenantTypeBuild()
        # that runs the build, below which the opening walk passed only the schema modules to the tenant's code: no
        # other module, and no re-entry of the tenant's code, which could hand the object to other code.  The frames
        # passed are not checked for callbacks of restricted code: the closures that the schema modules create while
        # they serve the tenant (the build, the update of a shared cache) count as such, while a callback of another
        # Program's code runs in a frame of its own, which ends the walk
        return SandboxManager::isCalledPastModulesFrom(scope.immutable_id
            ? ImmutableBuildModuleList
            : TenantBuildModuleList, scope.build_frame);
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
        *hash<TenantBuildScope> scope = Priv::_tenant_build_scope;
        return scope && !scope.immutable_id;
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

    #! Runs a type build of a shared schema for code with a tenant, whose types nobody changes afterwards
    /** The types that library code creates for code with a tenant (see callerHasTenant()) outside of a tenant build
        scope are shared objects from their creation, which such code cannot change, so the build could not complete
        them.  The types and fields that the code of the @ref ImmutableBuildModules "schema modules" creates in
        this build are not shared objects and belong to no tenant: only the build itself changes them (see
        isInImmutableBuild()), and nobody does once it has ended, neither the tenant nor any other code.  The scope
        is closed on every path out of the build, also an exception, and it is not inherited by a thread that the
        build starts.  What other code creates in the build is classified as before.

        For code without a tenant the build runs directly; so it does for a caller that is not the code of a schema
        module, for which no scope is opened (fail closed)

        @param build the build

        @return the value that \a build returns
    */
    static auto runImmutableTypeBuild(code build) {
        if (!SandboxManager::isSandboxed() || !callerHasTenant()) {
            return build();
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        # the code of a schema module counts as restricted here where a closure runs that it created while it serves
        # the tenant (the update of a shared cache; see isInTenantBuild()); the scope gives the tenant nothing
        if (!caller || !caller.library || !exists caller.module || !ImmutableBuildModules{caller.module}) {
            return build();
        }
        *hash<TenantBuildScope> saved = Priv::_tenant_build_scope;
        Priv::_tenant_build_scope = <TenantBuildScope>{
            "factory": False,
            "program_id": caller.program_id,
            "frame": caller.frame,
            # see runTenantTypeBuild()
            "build_frame": caller.frame + 1,
            "immutable_id": immutable_build_ids.next(),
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
            if (!callerHasTenant()) {
                return False;
            }
            if (DataProviderSandboxState::isInTenantBuild(scope)) {
                # the types of a build of runImmutableTypeBuild() belong to no tenant
                return !scope.immutable_id;
            }
            return exists getTenantBuildCaller();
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
    /** No cancellation point, like setAppPending() and clearAppPending(): the catalog makes the change with others that
        belong to it, and a stop of the thread is raised after them.  Each of these methods takes one lock for a few
        assignments, and runs no code of a caller
    */
    static setModuleUncontrolled(string module_name, bool uncontrolled) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            if (uncontrolled) {
                uncontrolled_modules{module_name} = True;
            } else {
                remove uncontrolled_modules{module_name};
            }
            # after the change: a factory that read the old generation scans the modules again
            ++generation;
        });
    }

    #! The module's deferred app is now pending
    /** No cancellation point; see setModuleUncontrolled()

        An app has one path for each module name: if two files of modules with the same name register it as pending
        one after the other, the path of the second one replaces that of the first, which does not become an owner of
        the app; the checks go by the name of the module.

        The catalog calls this before it stores the registration, and a mark without a registration counts like a
        pending app that cannot be initialized, until the app is registered again.

        @param module_name the module that registered the app
        @param app the app
        @param module_path the path of the module
        @param sandbox_allowed if trusted code states that the app's declarations let sandboxed code use it; ignored
        if the app is still known for another module with the same name, as the statement can be about that one's app
    */
    static setAppPending(string module_name, string app, string module_path, bool sandbox_allowed) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            *hash<DataProviderPendingAppInfo> other = pending_modules{module_name}{app};
            pending_modules{module_name}{app} = <DataProviderPendingAppInfo>{
                "module_path": module_path,
                "sandbox_allowed": sandbox_allowed && (!other || other.module_path == module_path),
            };
            ++generation;
        });
    }

    #! The module's deferred app is pending again, as its initialization was stopped or has to wait
    /** The statement about its declarations counts only if this registration made one and the app is still known for
        the module with one: the app can have been registered or removed meanwhile, or registered as pending by
        another call

        No cancellation point; see setModuleUncontrolled()

        @param module_name the module that registered the app
        @param app the app
        @param module_path the path of the module
        @param sandbox_allowed if trusted code stated for this registration that the app's declarations let sandboxed
        code use it
    */
    static restoreAppPending(string module_name, string app, string module_path, bool sandbox_allowed) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            *hash<DataProviderPendingAppInfo> known = pending_modules{module_name}{app};
            pending_modules{module_name}{app} = <DataProviderPendingAppInfo>{
                "module_path": module_path,
                "sandbox_allowed": sandbox_allowed && known.sandbox_allowed && known.module_path == module_path,
            };
            ++generation;
        });
    }

    #! Returns the modules in which the app is pending: module path -> module name
    /** No cancellation point: the catalog calls it between the walk of the values of an app and the record of the app
    */
    static hash<string, string> getPendingOwners(string app) {
        return defer_thread_cancel(hash<string, string> sub () {
            AutoLock al(lck);
            hash<string, string> rv = {};
            map rv{$1.value{app}.module_path} = $1.key, pending_modules.pairIterator(), exists $1.value{app};
            return rv;
        });
    }

    #! Returns the statement about the declarations of a module's pending app; nothing if the app is not pending there
    static *bool getAppStatement(string module_name, string app) {
        AutoLock al(lck);
        return pending_modules{module_name}{app}.sandbox_allowed;
    }

    #! The app is no longer pending in one module
    /** No cancellation point; see setModuleUncontrolled()
    */
    static clearAppPendingFor(string module_name, string app) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            if (!exists pending_modules{module_name}{app}) {
                return;
            }
            remove pending_modules{module_name}{app};
            if (!pending_modules{module_name}) {
                remove pending_modules{module_name};
            }
            ++generation;
        });
    }

    #! The app is no longer pending, in whichever module registered it
    /** No cancellation point; see setModuleUncontrolled()
    */
    static clearAppPending(string app) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            bool changed;
            # also if an exception ends the loop: no decision made before a change counts after it
            on_exit if (changed) {
                ++generation;
            }
            foreach string module_name in (keys pending_modules) {
                if (exists pending_modules{module_name}{app}) {
                    changed = True;
                    remove pending_modules{module_name}{app};
                    if (!pending_modules{module_name}) {
                        remove pending_modules{module_name};
                    }
                }
            }
        });
    }

    #! The statement about the declarations of an app does not count any more, in whichever module registered it
    /** For an app whose initialization ended without an error and without registering it: the statement was about
        declarations that do not exist

        No cancellation point; see setModuleUncontrolled()
    */
    static dropAppStatement(string app) {
        defer_thread_cancel(sub () {
            AutoLock al(lck);
            bool changed;
            # also if an exception ends the loop: no decision made before a change counts after it
            on_exit if (changed) {
                ++generation;
            }
            foreach string module_name in (keys pending_modules) {
                if (pending_modules{module_name}{app}.sandbox_allowed) {
                    changed = True;
                    pending_modules{module_name}{app}.sandbox_allowed = False;
                }
            }
        });
    }

    #! Returns the names of the pending apps of the given modules that must be initialized before a decision
    /** Their declarations are not known, and no trusted code stated that they let sandboxed code use the app.  Takes no
        lock, as DataProviderSandboxCheck does not
    */
    static list<string> getUndeclaredApps(list<string> modules) {
        hash<string, bool> rv = {};
        foreach string module_name in (modules) {
            *hash<string, hash<DataProviderPendingAppInfo>> apps = pending_modules{module_name};
            map rv{$1.key} = True, apps.pairIterator(), !$1.value.sandbox_allowed;
        }
        return (keys rv) ?? ();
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

    #! The deepest nesting of lists and hashes that toPlainData() follows (qore#9682)
    /** A value nested deeper is replaced by toPlainData(): only a weak reference can make a container hold itself,
        and the copy follows weak references
    */
    const PlainDataMaxDepth = 256;

    #! The most values that a copy visits: those past it are not visited (qore#9682)
    /** A value whose lists and hashes are shared would be copied once for each path that reaches them, which can be
        exponential in the nodes of the value: the copy, which only describes the value in a failure record, stops
        there.  The bound is on the values visited, not only on those copied: a list or hash ends with one
        \c "<truncated>" at the bound, and the elements after it are not visited, so the work and the size of the
        copy of a failure are bounded by it, for all of its values together (see toPlainFailure())
    */
    const PlainDataMaxValues = 100000;

    #! The most values that a copy of a failure visits when it is made again, because a stop of the thread ended the
    #! first one (see toPlainFailure()); it runs with the cancellation of the thread deferred, so its work is small
    const PlainDataStoppedMaxValues = 1000;

    #! The longest string, in bytes, that a copy keeps whole; and the largest binary (qore#9682)
    /** A longer string is cut to at most PlainDataMaxString bytes, at a character, followed by \c "<truncated>", or
        replaced by \c "<string of N bytes>" when it has an invalid character in the part that would be kept; a larger
        binary is replaced by \c "<binary of N bytes>"; a longer hash key is cut or replaced as a string is
    */
    const PlainDataMaxString = 65536;

    #! The most bytes of strings, binaries and hash keys that a copy keeps, for all of its values together (qore#9682)
    /** Each string, binary and hash key that a copy keeps counts with its size, also when it is the same value as
        another one (a list that refers to one string many times is copied with one string for each reference): once
        the bound is reached, a string or a binary is replaced by \c "<truncated>", one that would pass it is cut to
        what is left of it, and a list or a hash ends with \c "<truncated>", so that the size of the copy of a failure
        (its error, description and argument together; see toPlainFailure()) is bounded by it
    */
    const PlainDataMaxBytes = 1048576;

    #! Returns a copy of a value with plain data in place of code and objects (qore#9682)
    /** For a value that the catalog keeps as information only, such as the argument of an exception that a failure
        record retains: code becomes \c "<code>", an object \c "<object of class NAME>" (\c "<deleted object>" for
        one that is deleted, also by another thread while it is copied), a value of any other type
        that is not plain data (a reference, for example) \c "<TYPE>" (its type name), a value nested deeper than
        @ref PlainDataMaxDepth, as a value that holds itself through a weak reference is, \c "<recursive>", the
        values past the first @ref PlainDataMaxValues \c "<truncated>", the strings, binaries and hash keys larger
        than @ref PlainDataMaxString are cut or replaced, and so are those past @ref PlainDataMaxBytes for the whole
        copy; the hashes and lists of the copy are its own (an empty hash or
        list stays empty), which every reader of the catalog can be given.  It calls no code of the value: the type of
        each value is read with \c type(), not with a method call such as \c typeCode(), which would call a method of
        the same name of an object, or code that a hash holds under that key.

        It raises no exception, as it runs where a failure is recorded: should the copy fail, the value is replaced by
        \c "<value that cannot be copied>", so that the failure is still recorded.  This includes a stop of the thread
        (a cancellation, an interrupt, a limit of its sandbox) that a cancellation point of the copy (a loop) raises:
        the copy can be stopped, and is not run with the cancellation of the thread deferred, so that the stop and
        the limits of a sandbox apply to it; such a stop is a request that stays pending, and the next cancellation
        point raises it again, after the caller has recorded the failure with the cancellation deferred (only the
        record is deferred, which is bounded).  The copy of a failure is then made again with the cancellation
        deferred and a small bound (see toPlainFailure()).  A \c STACK-LIMIT-EXCEEDED is not raised again: the
        failure is recorded with the text in place of the value

        @param value the value to copy

        @return the copy, with plain data only
    */
    static auto toPlainData(auto value) {
        PlainDataCopy copy();
        auto rv = DataProviderSandboxState::toPlainDataWith(copy, value);
        # made again, as a copy of a failure is (see toPlainFailure())
        if (copy.failed) {
            rv = defer_thread_cancel(\DataProviderSandboxState::toPlainDataWith(),
                new PlainDataCopy(PlainDataStoppedMaxValues), value);
        }
        return rv;
    }

    #! Returns a string for a value that a failure record gives as text, such as an exception's error (qore#9682)
    /** An exception can be raised with any value as its error code or description; a string is returned as it is
        (cut as by toPlainData()), any other value as the text of toPlainData(), cut as a string is, and counted in
        the bound of the copy; calls no code of the value and raises no exception (see toPlainData())

        @param value the value

        @return the string
    */
    static string toPlainString(auto value) {
        PlainDataCopy copy();
        string rv = DataProviderSandboxState::toPlainStringWith(copy, value);
        # made again, as a copy of a failure is (see toPlainFailure())
        if (copy.failed) {
            rv = defer_thread_cancel(\DataProviderSandboxState::toPlainStringWith(),
                new PlainDataCopy(PlainDataStoppedMaxValues), value);
        }
        return rv;
    }

    #! Returns a copy of an exception with its error, description and argument as plain data (qore#9682)
    /** For a failure that the catalog retains and gives to every caller of the process, or that the catalog worker
        raises to the reader that it ran a job for: the error and the description as with toPlainString(), the
        argument as with toPlainData(), with one bound of @ref PlainDataMaxValues and one of @ref PlainDataMaxBytes for
        the three; the other members of
        the exception (its location, call stack and chained exception) are not kept.  Calls no code of the
        exception's values and raises no exception (see toPlainData())

        A copy that a stop of the thread, or another failure, ended is made once more with the cancellation of the
        thread deferred and a bound of @ref PlainDataStoppedMaxValues values (qore#9682): the stop is raised at the
        next cancellation point after it, and a small argument is complete in the copy, not replaced by
        \c "<value that cannot be copied>"

        @param ex the exception

        @return the copy
    */
    static hash<ExceptionInfo> toPlainFailure(hash<ExceptionInfo> ex) {
        PlainDataCopy copy();
        hash<ExceptionInfo> rv = DataProviderSandboxState::toPlainFailureWith(copy, ex);
        if (copy.failed) {
            rv = defer_thread_cancel(\DataProviderSandboxState::toPlainFailureWith(),
                new PlainDataCopy(PlainDataStoppedMaxValues), ex);
        }
        return rv;
    }

    #! toPlainFailure() with the bound of the copy given
    private:internal static hash<ExceptionInfo> toPlainFailureWith(PlainDataCopy copy, hash<ExceptionInfo> ex) {
        return <ExceptionInfo>{
            "err": DataProviderSandboxState::toPlainStringWith(copy, ex.err),
            "desc": DataProviderSandboxState::toPlainStringWith(copy, ex.desc),
            "arg": DataProviderSandboxState::toPlainDataWith(copy, ex.arg),
        };
    }

    #! toPlainData() with the bound of a copy that also copies other values (see toPlainFailure())
    static auto toPlainDataWith(PlainDataCopy copy, auto value) {
        try {
            return DataProviderSandboxState::toPlainDataIntern(copy, value, 0);
        } catch (hash<ExceptionInfo> ex) {
            # a failure of the copy, or a stop of the thread, does not lose the failure that the copy describes; the
            # exception of a failure of the copy itself holds no value of the copy (the naming of each value raises
            # none), so its release raises nothing
            copy.failed = True;
        }
        return "<value that cannot be copied>";
    }

    #! toPlainString() with the bound of a copy that also copies other values (see toPlainFailure())
    static string toPlainStringWith(PlainDataCopy copy, auto value) {
        int bytes = copy.bytes;
        try {
            auto plain = DataProviderSandboxState::toPlainDataIntern(copy, value, 0);
            if (type(plain) == Qore::Type::String) {
                return plain;
            }
            # the copy holds plain data only, whose text calls no code; the text is longer than the copy (quotes,
            # separators), so it is cut and counted as a string of the copy is, in place of the copy's own strings
            copy.bytes = bytes;
            return DataProviderSandboxState::keepString(copy, sprintf("%y", plain));
        } catch (hash<ExceptionInfo> ex) {
            # as in toPlainDataWith()
            copy.failed = True;
        }
        return "<value that cannot be copied>";
    }

    #! Returns the text of an object for toPlainData()
    /** get_class_name() raises for an object that is deleted: also for one that another thread deletes after its type
        was read, so the name is read in a try block, not after a check of the object
    */
    private:internal static string nameObject(auto value) {
        try {
            return sprintf("<object of class %s>", get_class_name(value));
        } catch (hash<ExceptionInfo> ex) {
        }
        return "<deleted object>";
    }

    #! Returns a string as a copy keeps it: cut to @ref PlainDataMaxString bytes and to what is left of
    #! @ref PlainDataMaxBytes, and counted there
    /** Cut at a character, not inside one: a cut of as many characters as the bound has bytes is shortened until its
        bytes fit (each step by the ratio of its bytes to its characters, so a few steps), and only a string that was
        cut is marked with \c "<truncated>"; a string that cannot be cut, as it has an invalid character in the part
        that would be kept, is replaced by \c "<string of N bytes>"
    */
    private:internal static string keepString(PlainDataCopy copy, string value) {
        int room = copy.max_bytes - copy.bytes;
        if (room <= 0) {
            return "<truncated>";
        }
        int limit = min(PlainDataMaxString, room);
        if (value.size() > limit) {
            string cut;
            try {
                cut = value.substr(0, limit);
                while (cut.size() > limit) {
                    int chars = cut.length();
                    cut = cut.substr(0, min(chars - 1, chars * limit / cut.size()));
                }
            } catch (hash<ExceptionInfo> ex) {
                # a string with an invalid character in the part that is kept cannot be cut at a character
                if (ex.err != "INVALID-ENCODING") {
                    rethrow;
                }
                return DataProviderSandboxState::keepString(copy, sprintf("<string of %d bytes>", value.size()));
            }
            value = cut + "<truncated>";
        }
        copy.bytes += value.size();
        return value;
    }

    #! Returns a copy of a value with plain data only; see toPlainData()
    /** The type is read with type(), which calls nothing; the types that are not plain data, and those that are not
        known here, are replaced by text (fails closed).  Each value visited is counted, and a list or a hash ends
        with one \c "<truncated>" at the bound, so that the elements past it are not visited
    */
    private:internal static auto toPlainDataIntern(PlainDataCopy copy, auto value, int depth) {
        if (++copy.values > copy.max_values) {
            return "<truncated>";
        }
        string t = type(value);
        switch (t) {
            case Qore::Type::Hash: {
                if (depth >= PlainDataMaxDepth) {
                    return "<recursive>";
                }
                hash<auto> rv = {};
                # the keys are read one at a time, so that the work at the bound does not depend on the size of the
                # hash
                HashKeyIterator i(value);
                while (i.next()) {
                    if (copy.values >= copy.max_values || copy.bytes >= copy.max_bytes) {
                        rv{"<truncated>"} = "<truncated>";
                        break;
                    }
                    string k = i.getValue();
                    # a key counts in the bound as a string does, and is cut as one is; a cut key that another one
                    # cut gave already loses its value, which the hash marks
                    string key = DataProviderSandboxState::keepString(copy, k);
                    if (key != k && rv.hasKey(key)) {
                        rv{"<truncated>"} = "<truncated>";
                        continue;
                    }
                    rv{key} = DataProviderSandboxState::toPlainDataIntern(copy, value{k}, depth + 1);
                }
                return rv;
            }
            case Qore::Type::List: {
                if (depth >= PlainDataMaxDepth) {
                    return "<recursive>";
                }
                list<auto> rv = ();
                foreach auto e in (value) {
                    if (copy.values >= copy.max_values || copy.bytes >= copy.max_bytes) {
                        push rv, "<truncated>";
                        break;
                    }
                    push rv, DataProviderSandboxState::toPlainDataIntern(copy, e, depth + 1);
                }
                return rv;
            }
            case Qore::Type::String:
                return DataProviderSandboxState::keepString(copy, value);
            case Qore::Type::Binary:
                if (value.size() > PlainDataMaxString) {
                    return DataProviderSandboxState::keepString(copy, sprintf("<binary of %d bytes>", value.size()));
                }
                if (copy.bytes + value.size() > copy.max_bytes) {
                    copy.bytes = copy.max_bytes;
                    return "<truncated>";
                }
                copy.bytes += value.size();
                return value;
            # the texts that replace values count in the bound of the bytes, as the strings of the copy do
            case Qore::Type::Object:
                return DataProviderSandboxState::keepString(copy, DataProviderSandboxState::nameObject(value));
            case Qore::Type::Closure:
            case Qore::Type::CallReference:
                return DataProviderSandboxState::keepString(copy, "<code>");
            case Qore::Type::NothingType:
            case Qore::Type::NullType:
            case Qore::Type::Boolean:
            case Qore::Type::Int:
            case Qore::Type::Float:
            case Qore::Type::Number:
            case Qore::Type::Date:
                return value;
        }
        return DataProviderSandboxState::keepString(copy, sprintf("<%s>", t));
    }
}

#! The state of a copy of toPlainData() (DataProviderSandboxState::toPlainData())
class PlainDataCopy {
    public {
        #! the values visited
        int values = 0;
        #! the bound of \a values: @ref DataProviderSandboxState::PlainDataMaxValues, or less (see
        #! DataProviderSandboxState::toPlainFailure())
        int max_values;
        #! the bytes of the strings, binaries, hash keys and texts kept
        int bytes = 0;
%ifdef QoreDebug
        #! the bound of \a bytes: @ref DataProviderSandboxState::PlainDataMaxBytes, or the bound that a test sets
        int max_bytes = test_max_bytes ?? DataProviderSandboxState::PlainDataMaxBytes;

        #! the bound that a test sets (DataProviderActionCatalog::setPlainDataMaxBytes(), debug builds only)
        static *int test_max_bytes;
%else
        #! the bound of \a bytes: @ref DataProviderSandboxState::PlainDataMaxBytes
        int max_bytes = DataProviderSandboxState::PlainDataMaxBytes;
%endif
        #! set when the copy of a value failed, or a stop of the thread ended it
        bool failed = False;
    }

    constructor(int max_values = DataProviderSandboxState::PlainDataMaxValues) {
        self.max_values = max_values;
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
    #! For the scope of DataProviderSandboxState::runImmutableTypeBuild(): its ID, which is never used again
    /** What is created in it belongs to no tenant */
    *int immutable_id;
}

#! The tenant build scope of the current thread, if any (qore#8966); module-private, so that no other code can open,
#! extend or forge it, and thread-local, so that a thread started in it does not inherit it
thread_local *hash<TenantBuildScope> _tenant_build_scope;

#! @ref True while the code of this module calls a static factory of AbstractDataProviderType for itself (see
#! get_data_type()), in which no factory scope is opened (qore#8966); module-private and thread-local
thread_local *bool _internal_factory_call;
}
