# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaActionSet.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestSchemaActions module
public namespace RestSchemaActions {
#! Describes a dropdown populated by calling another action in the same set
/** An identifier presented as a free-text field is one of the clearest signs of an action generated straight
    from a schema.  A schema knows that \c customer is a string; it does not know that the string is the ID of
    an object the same API can list.

    Declaring that relationship here turns the field into a dropdown without any application code: the
    reference data is produced by executing another action from the same manifest and mapping its records.

    @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::ref_data "RestSchemaFieldOverlayInfo::ref_data"
*/
public hashdecl RestSchemaReferenceDataInfo {
    #! The reference data name, as named by a field overlay's \c ref_data or \c element_ref_data
    string name;

    #! The action in this set that lists the values
    string action;

    #! Fixed options passed to that action
    /** Typically a page size, so that populating a dropdown does not walk the whole collection: set it to the
        listing's own maximum, as declared by its operation, which can differ between listings of the same API.

        Each value is checked against its option's schema when the action set is built (a page size above the
        operation's maximum, for example, raises \c REST-SCHEMA-ACTION-ERROR), as the request validator would
        reject it every time the dropdown is filled.
    */
    *hash<auto> options;

    #! Options taken from the action being filled in, keyed by the listing action's option name
    /** Turns a dropdown that can only list globally into one scoped by what the user has already chosen:
        the branches of the selected project, the pages of the selected space.  Each entry names an option
        of the listing action, and the value names the option of the <b>calling</b> action supplying it.

        Every named value is required: until the user has filled in the option it depends on, the listing
        cannot be made at all, so the dropdown is empty rather than listing the wrong thing.  Pair this with
        @ref RestSchemaActions::RestSchemaFieldOverlayInfo::depends_on "depends_on" on the field, so that the
        UI knows to re-read the dropdown when the value it is scoped by changes.

        Both sides are validated when the action set is built: the key must be an option of the listing
        action, and the value must be an option of every action whose overlay names this reference data.
    */
    *hash<string, string> options_from;

    #! A path of field names leading from the action's output to the list of records
    /** Not needed when the action's output is itself the list.
    */
    *softlist<string> records_path;

    #! Treat the value at records_path as one record, for identity endpoints
    bool single_record = False;

    #! Exact field values used to filter records locally, such as a model task
    *hash<auto> record_filter;

    #! Record filters supplied by calling action options, keyed by record field
    *hash<string, string> filter_from;

    #! A nested collection to expand from each matching record, such as a model's voices
    *softlist<string> children_path;

    #! The record field supplying the value
    /** A \c "." separated path reaches into a nested record: a Bitbucket workspace membership carries the
        identity as \c "user.uuid", not at the top level, and a dropdown that could only read top-level
        fields would have nothing to offer.
    */
    string value_field;

    #! Formats a resource name from record fields using literal {field} placeholders
    /** When set, replaces the value_field result. All placeholders must name scalar record fields.
        For example, projects/{projectId}/models/{id} preserves the resource's owning project.
    */
    *string value_template;

    #! The record field supplying the display name
    /** Falls back to @ref value_field when absent, or when a record does not carry it - many APIs allow the
        human-readable name of an object to be unset.  A \c "." separated path reaches into a nested record,
        as for @ref value_field.
    */
    *string display_field;

    #! Option sets to run the listing once for each of, in addition to @ref options
    /** Some APIs will not list a collection whole.  Klaviyo's campaign listing <b>requires</b> a filter on the
        message channel and accepts only \c equals there, so an account's campaigns are only reachable one
        channel at a time - and a dropdown offering half the account is worse than no dropdown at all.

        Each entry here is merged over @ref options and produces one call, and the results are concatenated
        and de-duplicated exactly as one call's are.  The application being replaced did this by hand, with
        two calls and a merge.

        A dropdown scoped by @ref options_from still resolves that first: a variant partitions the listing,
        it does not widen it.
    */
    *list<hash<auto>> option_sets;

    #! A reference-data listing whose values supply the partitions to enumerate
    /** For project-scoped API keys addressed globally by ID: enumerate projects, then list keys once
        per project. Set reference_option as well. Mutually exclusive with option_sets.
    */
    *string options_reference;

    #! The listing option receiving each value from options_reference
    *string reference_option;

    #! A description of the reference data
    *string desc;
}

#! Options for an action set
/** @since RestSchemaActions 1.0
*/
public hashdecl RestSchemaActionSetOptionInfo {
    #! Builds each action's output type when it is first needed rather than when the set is constructed
    /** Most of the time a schema-derived action set spends at construction, and most of the memory it takes, goes
        on output types: a response is usually a much larger graph than the request that produces it.  With this
        option the constructor still resolves every operation, builds every request type and selects the response
        each output type is derived from, and the output types are built by
        @ref RestSchemaActions::RestSchemaActionOperation::getResponseType(), once each.

        The action definitions then carry a \c get_output_type callback in place of an \c output_type (see
        @ref DataProvider::DataProviderActionCatalog "DataProviderActionCatalog" for when the catalog calls it), and
        an unwrap path or a response overlay that does not apply to its response is reported when the output type
        is first built instead of by the constructor; an application test suite should build every output type,
        for example by calling getActionInfo() and resolving each action through the catalog.

        @note An output type kept after its action or action set has been replaced raises \c SCHEMA-DOCUMENT-DESTROYED
        at the first read of a deferred field that has not been built yet.

        @see setEagerResponseTypes()
    */
    bool lazy_response_types = False;

    #! Builds each action's request type and options when they are first needed rather than when the set is constructed
    /** The constructor still resolves every operation, and checks the declarations of the set as far as this needs no
        types: the actions, reference data and host sources that they name, and the options of actions whose options all
        come from parameters.

        The action definitions then carry a \c get_options callback in place of \c options (see
        @ref DataProvider::DataProviderActionCatalog "DataProviderActionCatalog" for when the catalog calls it), and an
        overlay, reference data or a host source that does not fit the options of an action is reported when the
        options of that action are first built, naming the action, instead of by the constructor.  An application test
        suite should build all types with setEagerResponseTypes().

        A definition with \c message_formats, which are checked against the options when the action is registered, has
        its options built when it is generated.

        @note A request or output type kept after its action or action set has been replaced raises
        \c SCHEMA-DOCUMENT-DESTROYED at the first read of a deferred field that has not been built yet.

        @see setEagerResponseTypes()

        @since RestSchemaActions 1.21
    */
    bool lazy_request_types = False;
}

#! An application's set of schema-derived actions
/** Owns the manifest, resolves every entry against the schema, and generates the
    @ref DataProvider::DataProviderActionInfo "DataProviderActionInfo" hashes an application registers.

    All validation happens in the constructor, so a manifest that has drifted from its schema - an operation
    that no longer exists, an overlay entry that no longer resolves, a reference-data entry naming an action
    that was removed - fails when the module is loaded rather than when a user opens the action.  The one
    exception is a set constructed with
    @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types" or
    @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types", whose
    output types or request types, and the checks of the manifest entries that shape them, are deferred to first use.
*/
public class RestSchemaActionSet inherits DataProvider::PublishedSchemaObject {
    public {
        #! The options of a set that builds its output types on first use
        /** @see @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types"

            @since RestSchemaActions 1.0
        */
        const LazyResponseTypes = <RestSchemaActionSetOptionInfo>{"lazy_response_types": True};

        #! The options of a set that builds its request types and its output types on first use
        /** @see
            - @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types"
            - @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types"

            @since RestSchemaActions 1.21
        */
        const LazyTypes = <RestSchemaActionSetOptionInfo>{
            "lazy_response_types": True,
            "lazy_request_types": True,
        };
    }

    private {
        #! Builds every type at construction, even for a set constructed with lazy response or request types
        static bool eager_response_types = False;

        #! The number of sets constructed in the process; see getConstructionCount()
        static int construction_count = 0;

        #! Output types are built on first use
        bool lazy_response_types;

        #! Request types and options are built on first use
        bool lazy_request_types;

        #! The options callbacks of the action definitions, keyed by action ID; see @ref output_type_callbacks
        hash<string, code> options_callbacks = {};

        #! The output-type callbacks of the action definitions, keyed by action ID
        /** Created by the first definition generated for an action and reused, so that every definition generated
            for the action is the same
        */
        hash<string, code> output_type_callbacks = {};

        #! Serializes the creation of the output-type and options callbacks
        Mutex callback_lock();

        #! The schema the actions are derived from
        AbstractRestSchemaValidator schema;

        #! The manifest, in declaration order
        list<hash<RestSchemaActionInfo>> manifest;

        #! Resolved operations, keyed by action ID
        hash<string, RestSchemaActionOperation> opmap = {};

        #! Reference data declarations, keyed by reference data name
        hash<string, hash<RestSchemaReferenceDataInfo>> refdata;

        #! Other sets in the same application whose reference data this one may use
        list<RestSchemaActionSet> peers = ();

        #! Host source declarations, keyed by host source name
        hash<string, hash<RestSchemaHostSourceInfo>> host_sources;
    }

    #! Resolves and validates an application's manifest against a schema
    /** @param schema the schema the actions are derived from
        @param manifest the operations the application exports
        @param refdata reference data declarations, keyed by reference data name
        @param peers other sets in the same application whose reference data this one may use
        @param host_sources host source declarations, keyed by host source name; declared by the set that
        exports the action resolving the host, and reachable from a peer exactly as reference data is
        @param opts set options; see @ref RestSchemaActions::RestSchemaActionSetOptionInfo

        An application whose API is split across documents needs one set per document, because a set binds
        one schema and the request URI takes its prefix from that schema's base path.  Its dropdowns do not
        split the same way: a Xero project names a <b>contact</b>, and contacts are declared in the accounting
        document while projects are declared in the projects one.  Naming the peer sets lets a field in this
        set declare reference data another set produces, and the listing then runs against the schema that
        actually declares it.

        Peers are given at construction rather than added later so that every declaration is still checked
        once, in one place.  That means they have to be built in dependency order, which is what makes a
        cycle between two sets impossible to express.

        @throw REST-SCHEMA-ACTION-ERROR the manifest is inconsistent, or an entry does not resolve

        @since RestSchemaActions 1.0 the \a opts parameter
    */
    constructor(AbstractRestSchemaValidator schema, list<hash<RestSchemaActionInfo>> manifest,
            *hash<string, hash<RestSchemaReferenceDataInfo>> refdata, *softlist<RestSchemaActionSet> peers,
            *hash<string, hash<RestSchemaHostSourceInfo>> host_sources, *hash<RestSchemaActionSetOptionInfo> opts) {
        self.schema = schema;
        lazy_response_types = opts.lazy_response_types && !eager_response_types;
        lazy_request_types = opts.lazy_request_types && !eager_response_types;
        if (lazy_response_types || lazy_request_types) {
            bool shared = SandboxManager::isSharedObject(schema);
            if (!shared || (!SandboxManager::isRegisteredObject(schema) && SandboxManager::canShareObjects())) {
                schema.setLazyReferredFields(True);
            }
        }
        self.manifest = manifest;
        self.refdata = refdata ?? {};
        self.peers = peers ?? ();
        self.host_sources = host_sources ?? {};

        # the declarations that name options of an action are checked by its operation, which has its options now or on
        # first use
        *hash<string, list<hash<RestSchemaReferenceDataInfo>>> listings;
        map listings{$1.action} += ($1,), self.refdata.iterator();
        *hash<string, list<hash<RestSchemaHostSourceInfo>>> resolved_hosts;
        map resolved_hosts{$1.action} += ($1,), self.host_sources.iterator();
        hash<string, hash<RestSchemaReferenceDataInfo>> reachable_refdata = {};
        map reachable_refdata{$1} = getReferenceDataDecl($1), keys getAllReferenceDataDecls();

        hash<string, string> seen_ops = {};
        # manifest entries by action ID, for resolving "variant_of" against what came before
        hash<string, hash<RestSchemaActionInfo>> variant_base = {};
        foreach hash<RestSchemaActionInfo> info in (manifest) {
            if (exists opmap{info.action}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y is declared more than once in the manifest",
                    info.action);
            }
            string opkey = info.method.upr() + " " + info.path;
            if (exists seen_ops{opkey} && !info.variant_of.val()) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("operation \"%s\" is exported twice: as action %y and "
                    "as action %y; if the second is a deliberately narrowed variant of the first, say so with "
                    "\"variant_of\"", opkey, seen_ops{opkey}, info.action);
            }
            if (info.variant_of.val()) {
                *hash<RestSchemaActionInfo> base = variant_base{info.variant_of};
                if (!base) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y declares itself a variant of action %y, "
                        "which is not declared before it in the manifest", info.action, info.variant_of);
                }
                if (base.method.upr() != info.method.upr() || base.path != info.path) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y declares itself a variant of action %y, "
                        "but exports \"%s\" where %y exports \"%s %s\"; a variant must narrow the same "
                        "operation", info.action, info.variant_of, opkey, info.variant_of,
                        base.method.upr(), base.path);
                }
            }
            variant_base{info.action} = info;
            if (!exists seen_ops{opkey}) {
                seen_ops{opkey} = info.action;
            }
            # an action with a host source gains an option from it, so the declaration has to be in hand
            # before the operation is built; peers are already set, so a data-plane set can reach the
            # declaration its control-plane peer makes
            *hash<RestSchemaHostSourceInfo> hs;
            if (info.host_from.val()) {
                hs = getHostSourceDecl(info.host_from);
                if (!hs) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y takes its host from host source %y, "
                        "which is not declared in this action set or any of its peers; declared host "
                        "sources: %y", info.action, info.host_from, sort(keys getAllHostSourceDecls()));
                }
            }
            # the operation is not referenced again here: releasing a reference to an object in the graph of
            # cached schema types makes the reference cycle detection scan the graph, which every operation
            # built from the schema extends, so doing it for each operation would scan the graph once per
            # operation
            opmap{info.action} = new RestSchemaActionOperation(schema, info, hs, lazy_response_types,
                lazy_request_types, <RestSchemaActionDeclarationInfo>{
                    "listings": listings{info.action} ?? (),
                    "host_sources": resolved_hosts{info.action} ?? (),
                    "reference_data": reachable_refdata,
                });
        }
        checkReferenceData();
        checkHostSources();
        map $1.checkDeclarations(), opmap.iterator();
        # the output-type callbacks of the actions whose output types are built on first use are created here, by
        # the code that builds the set, so that a callback that every caller uses carries no caller's sandbox
        # (qore#7714)
        foreach hash<auto> i in (opmap.pairIterator()) {
            if (i.value.isResponseTypeDeferred()) {
                output_type_callbacks{i.key} = RestSchemaActionSet::makeOutputTypeCallback(i.value, schema);
            }
            if (i.value.isRequestTypeDeferred()) {
                options_callbacks{i.key} = RestSchemaActionSet::makeOptionsCallback(i.value, schema);
            }
        }
        ++construction_count;
        # a set that trusted code builds, such as the process-wide set that a module builds from its vendored
        # schema, is shared by every Program of the process: sandboxed code cannot change or delete it, nor its
        # operations, which are marked when they are built (qore#7714); the types of the operations of a set that
        # the tenant of an isolation domain builds are that tenant's, which the mark does not share (see
        # RestSchemaActionOperation::constructor(); qore#8966)
        if (SandboxManager::createsSharedObjects()) {
            SandboxManager::shareObject(self);
        }
    }

    #! Copies the set with a lock of its own
    /** The operations, the output-type callbacks, the schema and the peers of the copy are those of the set copied,
        which the code that built the set created (qore#7714)

        @since RestSchemaActions 1.0
    */
    copy() {
        callback_lock = new Mutex();
    }

    #! Returns the number of action sets constructed in the process
    /** A set is counted once its construction has succeeded.  This lets a test verify that loading a module whose
        actions are registered lazily builds no action set, and that the first read of the module's actions does;
        see the DataProvider module's \c DataProviderActionCatalog::registerLazyAppActions().

        @return the number of action sets constructed in the process

        @par Example:
        @code{.py}
%requires DataProvider
int before = RestSchemaActionSet::getConstructionCount();
load_module("StripeDataProvider");
# loading the module builds no action set; reading its actions does
if (RestSchemaActionSet::getConstructionCount() != before) {
    throw "TEST-ERROR", "loading the module constructed an action set";
}
DataProviderActionCatalog::getActions("Stripe");
if (RestSchemaActionSet::getConstructionCount() <= before) {
    throw "TEST-ERROR", "reading the actions did not construct an action set";
}
        @endcode

        @since RestSchemaActions 1.0
    */
    static int getConstructionCount() {
        return construction_count;
    }

    #! Returns the schema the actions are derived from
    AbstractRestSchemaValidator getSchema() {
        return schema;
    }

    #! Returns @ref True if the set builds output types on first use
    /** @see @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types"

        @since RestSchemaActions 1.0
    */
    bool hasLazyResponseTypes() {
        return lazy_response_types;
    }

    #! Returns @ref True if the set builds request types and options on first use
    /** @see @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types"

        @since RestSchemaActions 1.21
    */
    bool hasLazyRequestTypes() {
        return lazy_request_types;
    }

    #! Makes the action sets constructed afterwards build all their types at construction
    /** Overrides @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types" and
        @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types" (since
        RestSchemaActions 1.21) for every set constructed in the process while it is set, so that a test suite can
        validate every manifest at load or compare the types built at construction with those built on first use.

        @param eager @ref True to build all types at construction, @ref False to honor each set's options

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it

        @par Example:
        @code{.py}
RestSchemaActionSet::setEagerResponseTypes(True);
load_module("StripeDataProvider");
# the module registers its actions lazily: they and their action sets are built when they are first read
DataProviderActionCatalog::getActions("Stripe");
        @endcode

        @since RestSchemaActions 1.0
    */
    static setEagerResponseTypes(bool eager) {
        # the setting is process-wide: sandboxed code does not change it for every other caller (qore#7394)
        SandboxManager::checkProcessWideRegistrationOf("change how action sets build output types", NOTHING);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot change how action sets build output types from a context with "
                "restricted process control";
        }
        eager_response_types = eager;
    }

    #! Returns the action IDs in manifest order
    list<string> getActionNames() {
        return keys opmap;
    }

    #! Returns the operation for the given action ID, if any
    *RestSchemaActionOperation getOperation(string action) {
        return opmap{action};
    }

    #! Returns the operation for the given action ID
    /** @throw REST-SCHEMA-ACTION-ERROR the action is unknown
    */
    RestSchemaActionOperation getOperationEx(string action) {
        *RestSchemaActionOperation rv = opmap{action};
        if (!rv) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y is unknown; known actions: %y", action,
                keys opmap);
        }
        return rv;
    }

    #! Returns the reference data declarations
    hash<string, hash<RestSchemaReferenceDataInfo>> getReferenceDataDecls() {
        return refdata;
    }

    #! Returns the host source declarations made by this set
    hash<string, hash<RestSchemaHostSourceInfo>> getHostSourceDecls() {
        return host_sources;
    }

    #! Returns the action definitions to register for the given application
    /** @param app the application name
        @param common values merged into every generated action definition

        @return the action definitions, in manifest order
    */
    list<hash<DataProviderActionInfo>> getActionInfoList(string app, *hash<auto> common) {
        list<hash<DataProviderActionInfo>> rv = ();
        foreach hash<RestSchemaActionInfo> info in (manifest) {
            rv += getActionInfo(app, info.action, common);
        }
        return rv;
    }

    #! Returns the action definition to register for a single action
    /** @param app the application name
        @param action the action ID
        @param common values merged into the generated action definition

        @return the action definition; for a set with
        @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_response_types "lazy_response_types", an
        action whose output type is built on first use has a \c get_output_type callback in place of an
        \c output_type; for a set with
        @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types", an action
        whose options are built on first use has a \c get_options callback in place of \c options

        @note In a registration scope of the calling thread (a deferred action registration of the catalog, or
        @ref DataProvider::DataProvider::runRegistrationScope() "DataProvider::runRegistrationScope()"), the set's
        schema is recorded as the owner of the definition's application and action, so that its registration
        publishes it with the schema's type build lock held (see
        @ref DataProvider::DataProvider::noteRegistrationOwner() "DataProvider::noteRegistrationOwner()"); register
        the definitions of each schema's set in a list of their own
    */
    hash<DataProviderActionInfo> getActionInfo(string app, string action, *hash<auto> common) {
        RestSchemaActionOperation op = getOperationEx(action);
        hash<RestSchemaActionInfo> info = op.getInfo();
        on_error rethrow $1.err, sprintf("%s (while generating action %y for app %y)", $1.desc, action, app);

        hash<DataProviderActionInfo> rv = <DataProviderActionInfo>{
            "app": app,
            "action": action,
            "path": "/" + action,
            "display_name": info.display_name,
            "short_desc": info.short_desc,
            "desc": info.desc,
            "action_code": DPAT_API,
            # the manifest's own value when it gives one, otherwise the method's (qore#7454)
            "mutates_state": info.mutates_state ?? !RestSchemaReadOnlyHttpMethods{op.getMethod()},
        };
        if (info.read_only_options) {
            rv.read_only_options = info.read_only_options;
        }
        if (info.groups) {
            rv.groups = info.groups;
        }
        if (info.metadata) {
            rv.metadata = info.metadata;
        }
        if (op.isRequestTypeDeferred() && !exists common.message_formats && !common.hasKey("options")
                && !common.hasKey("get_dynamic_options")) {
            # built when the catalog first returns the action, which publishes them as the options
            rv.get_options = getOptionsCallback(action, op);
        } else if (*hash<string, AbstractDataField> fields = op.getRequestFields()) {
            rv.options = DataProviderActionCatalog::getActionOptionFromFields(fields);
        }
        if (op.isResponseTypeDeferred()) {
            # built when the catalog first returns the action, which publishes it as the output type
            rv.get_output_type = getOutputTypeCallback(action, op);
        } else if (*AbstractDataProviderType type = op.getResponseType()) {
            rv.output_type = type;
        }
        if (common) {
            rv += common;
        }
        # in a registration scope, the registration of the definition publishes it with the schema's type build lock
        # held (see DataProvider::DataProvider::runRegistrationScope()); the definition reaches the schema through its
        # output type or the operation that its callback holds (qore#6947)
        if (rv.app.typeCode() == NT_STRING && rv.action.typeCode() == NT_STRING) {
            DataProvider::noteRegistrationOwner(rv.app, rv.action, schema);
        }
        return rv;
    }

    #! Returns the callback building an action's output type, which the set created when it was built
    private code getOutputTypeCallback(string action, RestSchemaActionOperation op) {
        # created when the set was built (qore#7714)
        AutoLock al(callback_lock);
        return output_type_callbacks{action}
            ?? (output_type_callbacks{action} = RestSchemaActionSet::makeOutputTypeCallback(op, schema));
    }

    #! Returns a new callback building an operation's output type
    /** Static, so that the closure refers to the operation and the schema only and the set holding it creates no
        reference cycle

        An output type that is already committed when the catalog calls the callback (another thread read it from the
        operation first, or committed it while this thread waited for the schema's type build lock) is named for the
        catalog's batch with the schema as its owner and nothing to commit: the batch then walks it with the schema's
        type build lock held, as it walks a deferred type, so that a type build of another thread, which writes the
        schema, does not make the walk fail as busy (qore#6947)
    */
    private static code makeOutputTypeCallback(RestSchemaActionOperation op, AbstractRestSchemaValidator schema) {
        return *AbstractDataProviderType sub () {
            *AbstractDataProviderType rv = op.getResponseType();
            # a deferred type is still pending: it is committed by the batch
            if (rv && !op.isResponseTypePending() && SandboxManager::isSharedObject(op)
                    && SandboxManager::isRegisteredObject(op)) {
                DataProvider::deferPublishedObject(rv, sub () {}, schema);
            }
            return rv;
        };
    }

    #! Returns the callback building an action's options, which the set created when it was built
    private code getOptionsCallback(string action, RestSchemaActionOperation op) {
        # created when the set was built (qore#7714)
        AutoLock al(callback_lock);
        return options_callbacks{action}
            ?? (options_callbacks{action} = RestSchemaActionSet::makeOptionsCallback(op, schema));
    }

    #! Returns a new callback building an operation's options; see makeOutputTypeCallback()
    private static code makeOptionsCallback(RestSchemaActionOperation op, AbstractRestSchemaValidator schema) {
        return *hash<string, hash<ActionOptionInfo>> sub () {
            *AbstractDataProviderType type = op.getRequestType();
            if (!type) {
                return;
            }
            # a deferred type is still pending: it is committed by the batch
            if (!op.isRequestTypePending() && SandboxManager::isSharedObject(op)
                    && SandboxManager::isRegisteredObject(op)) {
                DataProvider::deferPublishedObject(type, sub () {}, schema);
            }
            return DataProviderActionCatalog::getActionOptionFromFields(type.getFields());
        };
    }

    #! Registers every action in the set for the given application in one publication pass
    /** All actions in the set are published together as a single list through
        @ref DataProvider::DataProviderActionCatalog::registerActions() so the shared schema and type graph is walked
        once per set rather than once per action, with the schema's type build lock held, so that a type build of
        the schema in another thread waits for the walk instead of making it fail as busy (see
        @ref DataProvider::DataProvider::runRegistrationScope() "DataProvider::runRegistrationScope()").

        @param app the application name
        @param common values merged into every generated action definition
    */
    registerActions(string app, *hash<auto> common) [dom=PROCESS_CONTROL] {
        DataProvider::runRegistrationScope(sub () {
            DataProviderActionCatalog::registerActions(getActionInfoList(app, common));
        });
    }

    #! Verifies that every action in the set resolves to a data provider under the given root
    /** An action definition names a data provider path; if that path does not resolve, the action exists in
        the catalog but cannot be executed.  Applications should call this from their test suites.

        @param root the application's root data provider

        @throw REST-SCHEMA-ACTION-ERROR an action path does not resolve, or resolves to a provider that does
        not support the request API
    */
    validateActionPaths(AbstractDataProvider root) {
        foreach string action in (keys opmap) {
            *AbstractDataProvider child = root.getChildProvider(action);
            if (!child) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y declares data provider path \"/%s\", which "
                    "does not resolve under provider %y; children: %y", action, action, root.getName(),
                    root.getChildProviderNames());
            }
            if (!child.getInfo().supports_request) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y resolves to provider %y, which does not "
                    "support the request API", action, child.getName());
            }
        }
    }

    #! Returns every reference data declaration reachable from this set, including its peers'
    hash<string, hash<RestSchemaReferenceDataInfo>> getAllReferenceDataDecls() {
        hash<string, hash<RestSchemaReferenceDataInfo>> rv = {};
        foreach RestSchemaActionSet peer in (peers) {
            rv += peer.getAllReferenceDataDecls();
        }
        # this set's own declarations win, so a peer cannot shadow one
        return rv + refdata;
    }

    #! Returns the reference data declaration of the given name, from this set or a peer
    /** @param name the reference data name

        @return the declaration, or @ref nothing if no set in the application declares it
    */
    *hash<RestSchemaReferenceDataInfo> getReferenceDataDecl(string name) {
        if (*hash<RestSchemaReferenceDataInfo> rv = refdata{name}) {
            return rv;
        }
        foreach RestSchemaActionSet peer in (peers) {
            if (*hash<RestSchemaReferenceDataInfo> rv = peer.getReferenceDataDecl(name)) {
                return rv;
            }
        }
    }

    #! Returns the set that produces the given reference data, from this set or a peer
    /** The listing has to run against the schema that declares it, because the request URI takes its prefix
        from that schema's base path.

        @param name the reference data name

        @return the set, or @ref nothing if no set in the application declares it
    */
    *RestSchemaActionSet getReferenceDataSet(string name) {
        if (exists refdata{name}) {
            return self;
        }
        foreach RestSchemaActionSet peer in (peers) {
            if (*RestSchemaActionSet rv = peer.getReferenceDataSet(name)) {
                return rv;
            }
        }
    }

    #! Returns every host source declaration reachable from this set, including its peers'
    hash<string, hash<RestSchemaHostSourceInfo>> getAllHostSourceDecls() {
        hash<string, hash<RestSchemaHostSourceInfo>> rv = {};
        foreach RestSchemaActionSet peer in (peers) {
            rv += peer.getAllHostSourceDecls();
        }
        # this set's own declarations win, so a peer cannot shadow one
        return rv + host_sources;
    }

    #! Returns the host source declaration of the given name, from this set or a peer
    /** @param name the host source name

        @return the declaration, or @ref nothing if no set in the application declares it
    */
    *hash<RestSchemaHostSourceInfo> getHostSourceDecl(string name) {
        if (*hash<RestSchemaHostSourceInfo> rv = host_sources{name}) {
            return rv;
        }
        foreach RestSchemaActionSet peer in (peers) {
            if (*hash<RestSchemaHostSourceInfo> rv = peer.getHostSourceDecl(name)) {
                return rv;
            }
        }
    }

    #! Returns the set that resolves the given host source, from this set or a peer
    /** An application whose data plane is described in a different document than its control plane declares
        the host source in the <b>control</b> set, because that is where the action resolving the host lives;
        the data-plane set names it as a peer.  The lookup has to run against the schema that declares it,
        for the same reason a reference-data listing does: the request URI takes its prefix from that
        schema's base path.

        @param name the host source name

        @return the set, or @ref nothing if no set in the application declares it
    */
    *RestSchemaActionSet getHostSourceSet(string name) {
        if (exists host_sources{name}) {
            return self;
        }
        foreach RestSchemaActionSet peer in (peers) {
            if (*RestSchemaActionSet rv = peer.getHostSourceSet(name)) {
                return rv;
            }
        }
    }

    #! Validates the host source declarations against the manifest and the overlays
    /** Everything a host source needs to work is checked, so that a manifest that has drifted from its
        schema fails when the module is loaded rather than at the moment a request would be sent to the
        wrong host.  The options that it names are checked by RestSchemaActionOperation::checkDeclarations().

        @throw REST-SCHEMA-ACTION-ERROR a declaration is inconsistent, does not resolve, or omits the
        host suffixes that bound where the connection's credentials may be sent
    */
    private checkHostSources() {
        foreach hash<auto> i in (host_sources.pairIterator()) {
            hash<RestSchemaHostSourceInfo> hs = i.value;
            if (hs.name != i.key) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source is registered under key %y but names "
                    "itself %y", i.key, hs.name);
            }
            if (!exists opmap{hs.action}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y is resolved by action %y, which "
                    "the manifest does not export; exported actions: %y", i.key, hs.action, keys opmap);
            }
            if (!hs.host_field) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y declares no \"host_field\", so "
                    "there is nothing to read the host out of the lookup response with", i.key);
            }
            # not optional: the resolved host is where the connection's credentials are sent, and an
            # unbounded host source would make the connection URL stop bounding that
            if (!hs.allowed_host_suffixes) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y declares no "
                    "\"allowed_host_suffixes\"; a host taken from a response is a host the service chose, "
                    "and the request that follows carries the connection's credentials to it, so the "
                    "permitted hosts have to be stated", i.key);
            }
            if (hs.scheme != "http" && hs.scheme != "https") {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y declares scheme %y; only \"http\" "
                    "and \"https\" are supported", i.key, hs.scheme);
            }
            RestSchemaActionOperation lop = opmap{hs.action};
            # a lookup whose own host had to be resolved first could never be made
            if (lop.getInfo().host_from.val()) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y is resolved by action %y, which "
                    "itself takes its host from host source %y; the lookup could never be made", i.key,
                    hs.action, lop.getInfo().host_from);
            }
            string lookup_option = hs.lookup_option ?? hs.key_option;
            if (exists hs.options{lookup_option}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y both fixes option %s and passes "
                    "the lookup key into it; one of the two would silently win", i.key,
                    DataProvider::AbstractDataProvider::getErrorName(lookup_option));
            }
        }
    }

    #! Validates the reference data declarations against the manifest
    /** The options that they name are checked by RestSchemaActionOperation::checkDeclarations()
    */
    private checkReferenceData() {
        foreach hash<auto> i in (refdata.pairIterator()) {
            hash<RestSchemaReferenceDataInfo> rd = i.value;
            if (rd.name != i.key) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data is registered under key %y but names "
                    "itself %y", i.key, rd.name);
            }
            if (!exists opmap{rd.action}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data %y is produced by action %y, which "
                    "the manifest does not export; exported actions: %y", i.key, rd.action, keys opmap);
            }
            if (rd.options_reference.val().toBool() != rd.reference_option.val().toBool()) {
                throw "REST-SCHEMA-ACTION-ERROR", "options_reference and reference_option must be set together";
            }
            if (rd.options_reference.val()) {
                if (rd.option_sets || rd.options.hasKey(rd.reference_option)
                        || rd.options_from.hasKey(rd.reference_option)) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("invalid reference partition option for %y", i.key);
                }
                hash<string, bool> seen = {i.key: True};
                *string next = rd.options_reference;
                while (next.val()) {
                    if (seen{next}) {
                        throw "REST-SCHEMA-ACTION-ERROR", sprintf("cyclic reference-data partitions at %y", next);
                    }
                    seen{next} = True;
                    *hash<RestSchemaReferenceDataInfo> source = getReferenceDataDecl(next);
                    if (!source) {
                        throw "REST-SCHEMA-ACTION-ERROR", sprintf("unknown reference-data partition %y", next);
                    }
                    next = source.options_reference;
                }
            }
            foreach string opt in (keys rd.options_from) {
                if (exists rd.options{opt}) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data %y both fixes option %s and "
                        "forwards a value into it; one of the two would silently win", i.key, DataProvider::AbstractDataProvider::getErrorName(opt));
                }
            }
        }
    }
}
}
