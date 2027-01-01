# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaActionOperation.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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
#! One schema operation resolved and presented as an application action
/** This class owns everything about an action that does not depend on a REST client: it locates the
    operation in the schema, flattens the transport groupings into a single form, applies the UX overlay, and
    derives the request and response types.  A
    @ref RestSchemaActions::RestSchemaActionDataProvider "RestSchemaActionDataProvider" then adds a client
    and executes it.

    @section rsa_flattening Request Flattening

    A schema-derived REST request type groups parameters by where they travel: \c query and \c header become
    nested hashes, the request body becomes a \c body field, and path variables do not appear in the request
    type at all - they are supplied through the \c path_vars request option.  None of that is meaningful to
    somebody filling in an action form, so this class lifts every value to a single flat level and keeps a
    reverse map (@ref getFlatMap()) so that @ref unflatten() can rebuild the exact transport request.

    Fields are presented in transport order - path variables, then body properties, then query arguments,
    then headers - which puts the values that identify the object first and the rarely-used transport
    controls last.  @ref RestSchemaActions::RestSchemaActionInfo::field_order "field_order" overrides this.

    Flattening is conservative: it removes transport groupings, never meaningful domain objects.  A body
    property that is itself an object stays an object.

    @note When the request body is optional, the requiredness of the properties lifted out of it is relaxed
    to optional, because a request that omits the body entirely is valid; @ref unflatten() sends no body at
    all when no body-located option was supplied.  A partially supplied body is still rejected, by the
    schema's own request validation, with a precise error.

    @section rsa_collisions Collisions

    Two transport locations can carry the same name - a path variable \c id and a body property \c id, say.
    Rather than silently choose one, the collision is reported, and the manifest resolves it by renaming
    either side through a location-qualified overlay key (\c "body.id").
*/
public class RestSchemaActionOperation inherits DataProvider::PublishedSchemaObject {
    public {
        #! The order in which transport locations contribute fields to the action request
        /** The host key comes first: it names the object the request is addressed to, and until it has a
            value there is no host for the request to go to at all.
        */
        const LocationOrder = (RSAL_HOST, RSAL_PATH, RSAL_BODY, RSAL_BODY_ROOT, RSAL_QUERY, RSAL_HEADER);

        #! The response media types that are sequences of JSON records, one per line; see isRecordSequence()
        const RecordSequenceMediaTypes = {
            "application/x-ndjson": True,
        };
    }

    private {
        #! The schema owning the operation
        AbstractRestSchemaValidator schema;

        #! The manifest entry for this action
        hash<RestSchemaActionInfo> info;

        #! The path item object for the operation
        OpenApi3::PathItemObject pio;

        #! The operation object
        OpenApi3::OperationObject op;

        #! The request type and what the action's options are converted with
        /** Read only with getRequestValues(), which builds them if the constructor left them to be built on first
            use
        */
        hash<RestSchemaRequestValues> request_values;

        #! @ref True while @ref request_values is still to be built
        bool request_pending = False;

        #! @ref True if the constructor left the request type to be built on first use
        bool request_deferred = False;

        #! The declarations of the action set that name options of this action; see checkDeclarations()
        *hash<RestSchemaActionDeclarationInfo> declarations;

        #! The action output type: the success response body, unwrapped
        *AbstractDataProviderType response_type;

        #! The schema of the success response body the output type is built from, while it is not built yet
        *RestSchemaValidator::AbstractSchemaObject response_schema;

        #! @ref True while the output type is still to be built from @ref response_schema
        bool response_pending = False;

        #! @ref True if the constructor left the output type to be built on first use
        bool response_deferred = False;

        #! Response value conversion tree for the response body
        *hash<auto> response_conv;

        #! The HTTP status code of the response published as the output type
        *string response_code;

        #! Path variable names in the order they appear in the URI path template
        list<string> path_var_names = ();

        #! The host source this action takes its request host from, if any
        *hash<RestSchemaHostSourceInfo> host_source;
    }

    #! Resolves the manifest entry against the schema and derives the action's types
    /** @param schema the schema owning the operation
        @param info the manifest entry
        @param host_source the host source named by
        @ref RestSchemaActions::RestSchemaActionInfo::host_from "host_from", resolved by the action set;
        required whenever the manifest entry names one, because the action gains an option from it
        @param lazy_response if @ref True, the output type is built on the first call of getResponseType()
        rather than here; the response it is built from is still selected here, so an ambiguous output contract
        is still reported here, while an unwrap path or a response overlay that does not apply is reported by
        the first call of getResponseType()
        @param lazy_request if @ref True, the request type and all that the action's options are converted with are
        built when they are first needed rather than here; an overlay that does not apply to the request is then
        reported by the first call that needs them
        @param declarations the declarations of the action set that name options of this action; they are checked by
        checkDeclarations()

        @throw REST-SCHEMA-ACTION-ERROR the operation cannot be resolved, the overlay does not apply, or the
        output contract is ambiguous

        @since
        - RestSchemaActions 1.0 the \a lazy_response parameter
        - RestSchemaActions 1.21 the \a lazy_request and \a declarations parameters
    */
    constructor(AbstractRestSchemaValidator schema, hash<RestSchemaActionInfo> info,
            *hash<RestSchemaHostSourceInfo> host_source, *bool lazy_response, *bool lazy_request,
            *hash<RestSchemaActionDeclarationInfo> declarations) {
        self.schema = schema;
        self.info = info;
        self.host_source = host_source;
        self.declarations = declarations;
        on_error rethrow $1.err, sprintf("%s (while building action %y from \"%s %s\")", $1.desc, info.action,
            info.method.upr(), info.path);

        if (!(schema instanceof OpenApi3Schema)) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("schema class %y is not supported; application actions "
                "can currently only be generated from OpenAPI 3 schemas (class \"OpenApi3Schema\")",
                schema.className());
        }
        resolveOperation();
        if (lazy_request && hasRequestSources()) {
            request_pending = True;
            request_deferred = True;
        } else {
            request_values = buildRequestValues();
        }
        selectResponse();
        if (response_pending) {
            if (lazy_response) {
                response_deferred = True;
            } else {
                buildResponseType();
            }
        }
        # an operation that trusted code builds belongs to a set that is shared by every Program of the process:
        # sandboxed code cannot change or delete it, nor the types that it gives (qore#7714)
        # an operation that the tenant of an isolation domain builds over a schema that it owns keeps the types of
        # that tenant, which only it changes (qore#8966): the tenant creates shared objects, but the mark guards only
        # the operation's own members, as an object that a shared object holds is shared only if it is marked itself;
        # the tenant's types are not marked, are refused by freeze() and by the process-wide registries, and refuse
        # a change by any other caller, so that code that the tenant hands the operation to reads them only.  Such an
        # operation is a shared object (SandboxManager::isSharedObject()) whose types are not: that the operation is
        # shared does not make what it gives safe to keep for every caller; code that keeps its types process-wide
        # freezes them (freeze() fails for the tenant's types) or checks them with isSharedObject() itself
        if (SandboxManager::createsSharedObjects()) {
            if (request_values.type) {
                request_values.type.freezeForCaller();
            }
            if (response_type) {
                response_type.freezeForCaller();
            }
            SandboxManager::shareObject(self);
        }
    }

    #! Copies the operation
    /** The copy shares the type objects of the operation copied, which are frozen if it is shared (qore#7714)

        @since RestSchemaActions 1.0
    */
    copy() {
        # no own guarded state: the types of a shared operation are frozen
    }

    #! Returns the stable action ID
    string getAction() {
        return info.action;
    }

    #! Returns the manifest entry
    hash<RestSchemaActionInfo> getInfo() {
        return info;
    }

    #! Returns the host source this action takes its request host from, if any
    *hash<RestSchemaHostSourceInfo> getHostSource() {
        return host_source;
    }

    #! Returns the published name of the option naming the object whose host the request goes to, if any
    /** The option is synthesized from the host source rather than derived from the schema, so it is the
        one option an action can have that the schema knows nothing about; it is consumed when the host is
        resolved and never sent.

        @return the option name, or @ref nothing when the action sends to the connection's own host

        @throw REST-SCHEMA-ACTION-ERROR see getRequestType()

        @see @ref RestSchemaActions::RSAL_HOST "RSAL_HOST"
    */
    *string getHostKeyOption() {
        return getRequestValues().host_key_option;
    }

    #! Returns the HTTP method in UPPER case
    string getMethod() {
        return info.method.upr();
    }

    #! Returns the OpenAPI path template
    string getPath() {
        return info.path;
    }

    #! Returns the schema operation object
    OpenApi3::OperationObject getOperation() {
        return op;
    }

    #! Returns the schema path item object
    OpenApi3::PathItemObject getPathItem() {
        return pio;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the flattened request type, or @ref nothing if the action takes no input
    /** A request type that was not built at construction is built by the first call that needs it, once; a build that
        fails throws and leaves nothing behind, and the next call builds it again.

        @throw REST-SCHEMA-ACTION-ERROR an overlay of the manifest does not apply to the request, or a declaration of
        the action set names an option that the action does not have; only possible if the request type was not built
        at construction
    */
    *AbstractDataProviderType getRequestType() {
        return getRequestValues().type;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the request type and what the action's options are converted with, building them if necessary
    /** Every reader of these values uses this method.  As for getResponseValues(), what a sandboxed caller builds is
        private to that caller, and only the build of a caller that may change shared state is kept (qore#7104).

        @throw REST-SCHEMA-ACTION-ERROR see getRequestType()
    */
    private hash<RestSchemaRequestValues> getRequestValues() {
        if (request_pending) {
            *hash<RestSchemaRequestValues> built;
            schema.runTypeBuild(sub () {
                # another thread may have built them while this one waited for the build lock
                if (request_pending) {
                    on_error rethrow $1.err, sprintf("%s (while building the options of action %y from "
                        "\"%s %s\")", $1.desc, info.action, info.method.upr(), info.path);
                    hash<RestSchemaRequestValues> values = buildRequestValues();
                    checkDeclaredOptions(values);
                    built = values;
                    # a shared operation is changed only by code that may change shared state (qore#7714)
                    if (DataProvider::mayRegisterShared() && (!SandboxManager::isSharedObject(self)
                            || SandboxManager::isProcessWideRegistrationAllowed())) {
                        if (values.type && SandboxManager::isSharedObject(self)
                                && SandboxManager::isRegisteredObject(self)
                                && DataProvider::deferPublishedObject(values.type, sub () {
                                    schema.runTypeBuild(sub () {
                                        # also if another thread resolved this operation directly while the batch of
                                        # the catalog published values.type: the operation then keeps the type that
                                        # the catalog has (qore#6947)
                                        if (request_pending || (request_values.type !== values.type
                                                && SandboxManager::isRegisteredObject(values.type))) {
                                            values.type.freeze();
                                            request_values = values;
                                            request_pending = False;
                                        }
                                    });
                                }, schema)) {
                            # published with the catalog batch and committed after it; see getResponseValues()
                        } else {
                            publishRequestValues(values);
                        }
                    }
                }
            });
            if (built) {
                return built;
            }
        }
        return request_values;
    }

    #! Keeps the values that buildRequestValues() built
    private publishRequestValues(hash<RestSchemaRequestValues> values) {
        # the types of a shared operation are shared with it (qore#7714); only code that may change it publishes them
        if (values.type && SandboxManager::isSharedObject(self)) {
            if (SandboxManager::isRegisteredObject(self)) {
                DataProvider::freezePublishedObjects(values.type);
            }
            values.type.freeze();
        }
        request_values = values;
        request_pending = False;
    }

    #! Returns @ref True if the constructor left the request type to be built on first use
    /** The result does not change once the type is built, so an action definition generated from the operation is the
        same before and after.  An operation without parameters, body and host source has nothing to defer.

        @since RestSchemaActions 1.21
    */
    bool isRequestTypeDeferred() {
        return request_deferred;
    }

    #! Returns @ref True if the request type is still to be built
    /** @since RestSchemaActions 1.21
    */
    bool isRequestTypePending() {
        return request_pending;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the action output type, or @ref nothing if the operation returns no body
    /** An output type that was not built at construction is built by the first call, once; a build that fails
        throws and leaves nothing behind, and the next call builds it again.  Concurrent first calls wait for one
        build and return its type.

        @throw REST-SCHEMA-ACTION-ERROR an unwrap path or a response overlay of the manifest does not apply to the
        response; only possible if the output type was not built at construction
    */
    *AbstractDataProviderType getResponseType() {
        return getResponseValues().type;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the output type and the response conversions of the action, building them if they are not built yet
    /** A set can be shared between callers with different restrictions, and so can the output type that it keeps:
        what a sandboxed caller builds is private to that caller and is not kept in the operation for the others;
        only an unsandboxed caller's build is kept (qore#7104).  A sandboxed caller therefore builds the type
        again on each call, until an unsandboxed caller has built and kept it.

        @return a hash with the keys \c type (the output type, if any) and \c conv (the response conversions, if any)

        @throw REST-SCHEMA-ACTION-ERROR an unwrap path or a response overlay of the manifest does not apply to the
        response; only possible if the output type was not built at construction
    */
    private hash<auto> getResponseValues() {
        if (response_pending) {
            hash<auto> built;
            schema.runTypeBuild(sub () {
                # another thread may have built it while this one waited for the build lock
                if (response_pending) {
                    on_error rethrow $1.err, sprintf("%s (while building the output type of action %y from "
                        "\"%s %s\")", $1.desc, info.action, info.method.upr(), info.path);
                    built = buildResponseValues();
                    # a shared operation is changed only by code that may change shared state (qore#7714)
                    if (DataProvider::mayRegisterShared() && (!SandboxManager::isSharedObject(self)
                            || SandboxManager::isProcessWideRegistrationAllowed())) {
                        if (built.type && SandboxManager::isSharedObject(self)
                                && SandboxManager::isRegisteredObject(self)
                                && DataProvider::deferPublishedObject(built.type, sub () {
                                    schema.runTypeBuild(sub () {
                                        if (response_pending) {
                                            built.type.freeze();
                                            response_type = built.type;
                                            response_conv = built.conv;
                                            remove response_schema;
                                            response_pending = False;
                                        } else if (response_type !== built.type
                                                && SandboxManager::isRegisteredObject(built.type)) {
                                            # Another thread resolved this operation directly while the catalog's
                                            # batch was publishing built.type; align the operation's cached type
                                            # with the published type the catalog just stored (qore#6947).
                                            built.type.freeze();
                                            response_type = built.type;
                                            response_conv = built.conv;
                                        }
                                    });
                                }, schema)) {
                            # published with the catalog batch with the schema's type build lock held, so that a
                            # type build of another thread does not change the schema while the walk reads it, and
                            # committed after
                        } else {
                            publishResponseValues(built);
                        }
                    }
                }
            });
            if (built) {
                return built;
            }
        }
        return {"type": response_type, "conv": response_conv};
    }

    #! Returns @ref True if the constructor left the output type to be built by getResponseType()
    /** The result does not change once the type is built, so an action definition generated from the operation
        is the same before and after.

        @since RestSchemaActions 1.0
    */
    bool isResponseTypeDeferred() {
        return response_deferred;
    }

    #! Returns @ref True if the output type is still to be built by getResponseType()
    /** @since RestSchemaActions 1.0
    */
    bool isResponseTypePending() {
        return response_pending;
    }

    #! Returns the HTTP status code of the response published as the output type, if any
    *string getResponseCode() {
        return response_code;
    }

    #! Returns the header values the connection is expected to supply
    /** These are the headers the overlay dropped with
        @ref RestSchemaActions::RestSchemaFieldOverlayInfo::ignore "ignore".  Dropping one hides it from the
        action, which is the point, but the schema may still declare it required - so the request is filled
        in from the REST client's own default headers rather than being sent without it.

        @see @ref RestSchemaActions::RestSchemaActionDataProvider "RestSchemaActionDataProvider"
    */
    list<hash<RestSchemaConnectionHeaderInfo>> getConnectionHeaders() {
        return getRequestValues().connection_headers;
    }

    #! Returns the reverse map from action option name to transport location
    hash<string, hash<RestSchemaFlatFieldInfo>> getFlatMap() {
        return getRequestValues().flat_map;
    }

    #! Returns @ref True if a schema object explicitly allows JSON \c null
    /** A missing schema or a property declared without a type (whose \c nullable flag is not set) is refused so
        both flat-body and list-body updates behave identically.
    */
    private static bool schemaAllowsNull(auto s) {
        return s instanceof RestSchemaValidator::AbstractSchemaObject && boolean(s.nullable);
    }

    #! Returns the schema for the named action option, or @ref nothing if none is declared
    private auto getOptionSchema(string option) {
        *hash<RestSchemaFlatFieldInfo> fi = getRequestValues().flat_map{option};
        if (!fi) {
            return NOTHING;
        }
        return fi.lift_into.val()
            ? RestSchemaActionOperation::getSchemaProperty(getValueSchema(fi.loc, fi.wire_path, fi.lift_into),
                fi.wire_name)
            : getValueSchema(fi.loc, fi.wire_path, fi.wire_name);
    }

    #! Returns @ref True if the schema for the named option allows JSON \c null
    bool optionAllowsNull(string option) {
        return RestSchemaActionOperation::schemaAllowsNull(getOptionSchema(option));
    }

    #! Returns @ref True if the named property of a list option's element schema allows JSON \c null
    bool listOptionPropertyAllowsNull(string list_option, string property) {
        auto list_schema = getOptionSchema(list_option);
        if (!(list_schema instanceof RestSchemaValidator::AbstractSchemaObject) || !exists list_schema.items) {
            return False;
        }
        return RestSchemaActionOperation::schemaAllowsNull(
            RestSchemaActionOperation::getSchemaProperty(list_schema.items, property));
    }

    #! Returns the action's request fields in presentation order
    *hash<string, AbstractDataField> getRequestFields() {
        *AbstractDataProviderType type = getRequestValues().type;
        return type ? type.getFields() : NOTHING;
    }

    #! Validates a value for an action option against the option's schema, as the request validator does
    /** A parameter is checked against its parameter declaration, and a body property or a property of the value
        an option is lifted into against its property schema, so that a value the API rejects (ex: a page size
        above the operation's maximum, or a value outside an enumeration) is found without making the request;
        an option without a schema declaration is checked against its derived type.

        @param option the action option name
        @param value the value to check

        @throw REST-SCHEMA-ACTION-ERROR the action has no such option
        @throw SCHEMA-VALIDATION-ERROR the schema rejects the value

        @since RestSchemaActions 1.0
    */
    checkOptionValue(string option, auto value) {
        checkOptionValueIntern(getRequestValues(), option, value);
    }

    #! Validates a value for an action option; see checkOptionValue()
    private checkOptionValueIntern(hash<RestSchemaRequestValues> rq, string option, auto value) {
        *hash<RestSchemaFlatFieldInfo> fi = DataProvider::AbstractDataProvider::isEncodingInvalid(option) ? NOTHING
            : rq.flat_map{option};
        if (!fi) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y has no option %s; options: %y", info.action,
                DataProvider::AbstractDataProvider::getErrorName(option), sort(keys rq.flat_map));
        }
        if (!fi.lift_into.val() && (fi.loc == RSAL_PATH || fi.loc == RSAL_QUERY || fi.loc == RSAL_HEADER)) {
            # a parameter is checked as the request validator checks it, including a query argument's conversion
            *OpenApi3::ParameterBase param = op.parameters{fi.wire_name} ?? pio.parameters{fi.wire_name};
            if (param && param.inLoc == fi.loc) {
                param.check(False, True, info.path, info.method.upr(), fi.wire_name, \value);
                return;
            }
        } else {
            auto schema = fi.lift_into.val()
                ? RestSchemaActionOperation::getSchemaProperty(getValueSchema(fi.loc, fi.wire_path, fi.lift_into),
                    fi.wire_name)
                : getValueSchema(fi.loc, fi.wire_path, fi.wire_name);
            if (schema instanceof RestSchemaValidator::AbstractSchemaObject) {
                schema.check(False, True, info.path, info.method.upr(), fi.wire_name, \value);
                return;
            }
        }
        # no schema declaration to check against: the derived type of the option
        *AbstractDataField field = rq.type ? rq.type.getFields(){option} : NOTHING;
        if (field) {
            field.getType().acceptsValue(value);
        }
    }

    #! Returns @ref True if the operation has anything that an option can be derived from
    private bool hasRequestSources() {
        return info.host_from.val() || info.fields || pio.parameters || op.parameters || op.body || pio.body
            || path_var_names ? True : False;
    }

    #! Checks the declarations of the action set that name options of this action
    /** If the request type was not built yet, only names are checked that need no types: those of options that come
        from the operation's parameters, and those of the reference data that the action's overlay names.  What cannot
        be decided without types is checked when the request type is built.

        @throw REST-SCHEMA-ACTION-ERROR a declaration names an option that the action does not have, or gives an
        option a value that its schema rejects

        @since RestSchemaActions 1.21
    */
    checkDeclarations() {
        if (!declarations) {
            return;
        }
        if (request_pending) {
            checkDeclaredNames();
        } else {
            checkDeclaredOptions(request_values);
        }
    }

    #! Checks the names of the declarations that need no types; see checkDeclarations()
    private checkDeclaredNames() {
        foreach hash<auto> i in (info.fields.pairIterator()) {
            # such a value is no option of its own, so it has no dropdown
            if (i.value.ignore || i.value.lift || i.value.value_from.val()) {
                continue;
            }
            foreach string key in (("ref_data", "element_ref_data")) {
                if (i.value{key}.val() && !exists declarations.reference_data{i.value{key}}) {
                    throwUndeclaredReferenceData(i.value.name ?? i.key, key, i.value{key});
                }
            }
        }
        *hash<string, bool> names = getParameterOptionNames();
        if (!exists names) {
            return;
        }
        foreach hash<RestSchemaReferenceDataInfo> rd in (declarations.listings) {
            checkListingNames(rd, names);
        }
        foreach hash<RestSchemaHostSourceInfo> hs in (declarations.host_sources) {
            checkHostSourceNames(hs, names);
        }
    }

    #! Checks the declarations with the options of the action; see checkDeclarations()
    private checkDeclaredOptions(hash<RestSchemaRequestValues> rq) {
        if (!declarations) {
            return;
        }
        hash<string, bool> names = (map {$1: True}, keys rq.flat_map) ?? {};
        foreach hash<RestSchemaHostSourceInfo> hs in (declarations.host_sources) {
            checkHostSourceNames(hs, names);
        }
        # the option the host is resolved from is synthesized when the request type is built, so every action
        # naming a host source has one; a manifest that dropped it with "ignore" would leave the host
        # unresolvable, and that is worth catching here rather than at the moment a request is made
        if (info.host_from.val() && !rq.host_key_option.val()) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y takes its host from host source %y, but "
                "publishes no option to resolve it from; an overlay that drops the key option leaves "
                "the request with no host to go to", info.action, info.host_from);
        }
        # a fixed option that the listing action does not accept, or a value that its schema rejects (ex: a
        # page size above the operation's maximum), would fail only when a user opened a dropdown, so check
        # it now
        foreach hash<RestSchemaReferenceDataInfo> rd in (declarations.listings) {
            checkListingNames(rd, names);
            foreach hash<auto> o in (rd.options.pairIterator()) {
                try {
                    checkOptionValueIntern(rq, o.key, o.value);
                } catch (hash<ExceptionInfo> ex) {
                    # the check did not end: a schema error would be kept for the next readers
                    if (is_reader_failure(ex.err)) {
                        rethrow;
                    }
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data %y passes %s in option %y to action "
                        "%y, which its schema rejects: %s: %s", rd.name,
                        DataProvider::AbstractDataProvider::getErrorValue(o.value), o.key, info.action, ex.err,
                        ex.desc);
                }
            }
        }
        checkReferenceDataFields(rq.type ? rq.type.getFields() : NOTHING);
    }

    #! Checks that every option that reference data listed by the action names is one of the given options
    private checkListingNames(hash<RestSchemaReferenceDataInfo> rd, hash<string, bool> names) {
        if (rd.options_reference.val() && !names{rd.reference_option}) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("invalid reference partition option for %y", rd.name);
        }
        foreach string opt in (keys rd.options) {
            if (!names{opt}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data %y passes option %s to action %y, "
                    "which does not declare it; options: %y", rd.name,
                    DataProvider::AbstractDataProvider::getErrorName(opt), info.action, sort(keys names));
            }
        }
        foreach string opt in (keys rd.options_from) {
            if (!names{opt}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("reference data %y forwards a value into option "
                    "%s of action %y, which does not declare it; options: %y", rd.name,
                    DataProvider::AbstractDataProvider::getErrorName(opt), info.action, sort(keys names));
            }
        }
    }

    #! Checks that every option that a host source resolved by the action names is one of the given options
    private checkHostSourceNames(hash<RestSchemaHostSourceInfo> hs, hash<string, bool> names) {
        string lookup_option = hs.lookup_option ?? hs.key_option;
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(lookup_option) || !names{lookup_option}) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y passes the lookup key to option %s "
                "of action %y, which does not declare it; options: %y", hs.name,
                DataProvider::AbstractDataProvider::getErrorName(lookup_option), info.action, sort(keys names));
        }
        foreach string opt in (keys hs.options) {
            if (!names{opt}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("host source %y passes option %s to action %y, "
                    "which does not declare it; options: %y", hs.name,
                    DataProvider::AbstractDataProvider::getErrorName(opt), info.action, sort(keys names));
            }
        }
    }

    #! Checks the reference data that the action's options name
    /** Every reference data name must be declared, or the dropdown would silently stay empty.  The listing action is
        not built here: an action whose listing action has a mistake is usable without its dropdown.
    */
    private checkReferenceDataFields(*hash<string, AbstractDataField> fields) {
        foreach hash<auto> f in (fields.pairIterator()) {
            *hash<auto> attr = f.value.getAttributes();
            foreach string key in (("ref_data", "element_ref_data")) {
                if (!attr{key}.val()) {
                    continue;
                }
                *hash<RestSchemaReferenceDataInfo> rd = declarations.reference_data{attr{key}};
                if (!rd) {
                    throwUndeclaredReferenceData(f.key, key, attr{key});
                }
                # a forwarded value has to come from somewhere: an action offering a dropdown scoped by
                # a value it does not itself have would show an empty list and no reason for it
                list<string> sources = map $1, rd.options_from.iterator();
                sources += map $1, rd.filter_from.iterator();
                foreach string from in (sources) {
                    if (!exists fields{from}) {
                        throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y option %y declares %s %y, "
                            "which is scoped by option %y; action %y does not declare that option, so the "
                            "dropdown could never be populated; options: %y", info.action, f.key, key,
                            attr{key}, from, info.action, sort(keys fields));
                    }
                }
            }
        }
    }

    #! Throws the exception for an option that names reference data that no set of the application declares
    private throwUndeclaredReferenceData(string option, string key, string name) {
        throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y option %y declares %s %y, which is "
            "not declared in the reference data of this action set or any of its peers; "
            "declared reference data: %y", info.action, option, key, name,
            sort(keys declarations.reference_data));
    }

    #! Returns the names of the action's options if all of them come from parameters, without building types
    /** @return @ref nothing if the action has options whose names are known only once its types are built: those of
        a request body, and the properties of a value that is published as several options
    */
    private *hash<string, bool> getParameterOptionNames() {
        if ((op.body ?? pio.body).schema || info.host_from.val()) {
            return;
        }
        hash<string, bool> rv = {};
        *hash<string, OpenApi3::ParameterBase> params = pio.parameters + op.parameters;
        foreach OpenApi3::ParameterBase param in (params.iterator()) {
            switch (param.inLoc) {
                case RSAL_PATH:
                case RSAL_QUERY:
                case RSAL_HEADER: {
                    hash<RestSchemaFieldOverlayInfo> ov = getFieldOverlay(info.fields, param.inLoc, param.name);
                    if (ov.ignore || ov.value_from.val()) {
                        break;
                    }
                    if (ov.lift) {
                        return;
                    }
                    rv{ov.name ?? param.name} = True;
                    break;
                }
            }
        }
        return rv;
    }

    #! Returns the schema of a value in the request: a parameter or a property of the body, or @ref nothing
    /** @param loc the value's transport location
        @param wire_path the path to the enclosing object within the request body, for a body property
        @param name the value's name in its location
    */
    private auto getValueSchema(string loc, *list<string> wire_path, string name) {
        switch (loc) {
            case RSAL_PATH:
            case RSAL_QUERY:
            case RSAL_HEADER: {
                *OpenApi3::ParameterBase param = op.parameters{name} ?? pio.parameters{name};
                return param && param.inLoc == loc ? param.getSchema() : NOTHING;
            }
            case RSAL_BODY: {
                *OpenApi3::ParameterObject body = op.body ?? pio.body;
                auto s = body.schema;
                foreach string level in (wire_path) {
                    s = RestSchemaActionOperation::getSchemaProperty(s, level);
                }
                return RestSchemaActionOperation::getSchemaProperty(s, name);
            }
        }
    }

    #! Converts flat action options into the transport request
    /** @param options the action options, keyed by action option name

        @return a hash with the following keys:
        - \c req: the request to pass to
          @ref RestSchemaDataProvider::RestSchemaRequestDataProvider "RestSchemaRequestDataProvider"
        - \c path_vars: the URI path variables to pass as a request option

        @throw REST-SCHEMA-ACTION-ERROR an unknown option was supplied or a path variable is missing
    */
    hash<auto> unflatten(*hash<auto> options) {
        hash<RestSchemaRequestValues> rq = getRequestValues();
        hash<auto> req = {};
        hash<auto> path_vars = {};

        # every option is validated before anything is assembled, because the values assembled for lifted
        # options below are placed in this hash and would otherwise be indistinguishable from supplied ones
        foreach string name in (keys options) {
            if (!exists rq.flat_map{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y has no option %s; known options: %y",
                    info.action, DataProvider::AbstractDataProvider::getErrorName(name), sort(keys rq.flat_map));
            }
        }
        validateOptionGroups(rq, options);
        # a value whose properties were published in its place is assembled from them here, so that it
        # travels as the single value the schema declares
        foreach hash<RestSchemaLiftedValueInfo> lv in (rq.lifted_values) {
            hash<auto!> assembled = {};
            foreach hash<auto> i in (lv.options.pairIterator()) {
                if (options.hasKey(i.value)) {
                    assembled{i.key} = options{i.value};
                    options -= i.value;
                }
            }
            if (!assembled) {
                continue;
            }
            auto value = assembled;
            if (lv.conv) {
                value = RestSchemaActionOperation::convertValue(value, lv.conv, True);
                # a codec that converts to nothing is saying there is nothing to send
                if (!exists value) {
                    continue;
                }
            }
            placeRequestValue(\req, \path_vars, lv.loc, lv.wire_name, lv.wire_path, value);
        }

        foreach hash<auto> i in (options.pairIterator()) {
            hash<RestSchemaFlatFieldInfo> fi = rq.flat_map{i.key};
            auto value = i.value;
            if (value instanceof hash<RestSchemaRawValue>) {
                # the value is already what the wire takes - a record table's rendered query is - so the
                # option's codec is not applied to it a second time
                placeRequestValue(\req, \path_vars, fi.loc, fi.wire_name, fi.wire_path,
                    cast<hash<RestSchemaRawValue>>(value).value);
                continue;
            }
            if (*hash<auto> node = rq.request_conv{i.key}) {
                value = RestSchemaActionOperation::convertValue(value, node, True);
                # a codec that converts to nothing is saying there is nothing to send: placing it anyway
                # would put an empty value in the request, which a schema that constrains the argument
                # rejects - and an option the caller never filled in would be making the call fail
                if (!exists value) {
                    continue;
                }
            }
            placeRequestValue(\req, \path_vars, fi.loc, fi.wire_name, fi.wire_path, value);
        }
        # an operation declaring a required object body must send one even when no property of it was
        # supplied: the minimal valid request is an empty object, and sending no body at all fails the
        # schema's own request validation before the request is made
        if (rq.body_required_object && !exists req.body) {
            req.body = {};
        }

        # the values the envelope fixes are added once some part of the body has been supplied; an action
        # whose body is entirely optional and left unset sends no body at all
        if (rq.request_wrap_fixed && exists req.body) {
            foreach hash<RestSchemaRequestWrapValueInfo> fv in (rq.request_wrap_fixed) {
                req.body = RestSchemaActionOperation::setNested(req.body, fv.path, fv.name, fv.value);
            }
        }

        # a value that follows another option is filled in once every supplied option has been placed, so
        # that it carries exactly what the request will send rather than what the caller typed
        foreach hash<RestSchemaDerivedValueInfo> dv in (rq.derived_values) {
            *hash<RestSchemaFlatFieldInfo> src = rq.flat_map{dv.source};
            if (!src) {
                continue;
            }
            auto value;
            switch (src.loc) {
                case RSAL_PATH: value = path_vars{src.wire_name}; break;
                case RSAL_QUERY: value = req.query{src.wire_name}; break;
                case RSAL_HEADER: value = req.header{src.wire_name}; break;
                case RSAL_BODY:
                    value = RestSchemaActionOperation::getNested(req.body, src.wire_path, src.wire_name);
                    break;
                case RSAL_BODY_ROOT: value = req.body; break;
            }
            if (!exists value) {
                continue;
            }
            placeRequestValue(\req, \path_vars, dv.loc, dv.wire_name, dv.wire_path, value);
        }

        # every path variable must resolve, or the request would be made against a URI path still containing
        # a literal "{name}" placeholder
        foreach string name in (path_var_names) {
            if (!exists path_vars{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y is missing a value for URI path variable "
                    "%y in path %y", info.action, name, info.path);
            }
        }
        return {
            "req": req,
            "path_vars": path_vars,
        };
    }

    #! Converts a transport request back into flat action options
    /** The inverse of @ref unflatten(); given valid action options,
        \c flatten(unflatten(options)) returns the original options, except for values a wire codec converts.

        @param wire a hash as returned by @ref unflatten()

        @return the action options

        @throw REST-SCHEMA-ACTION-ERROR the request contains a value the action does not declare
    */
    hash<auto> flatten(hash<auto> wire) {
        hash<RestSchemaRequestValues> rq = getRequestValues();
        # index the reverse map by location and wire name; an option published in another value's place
        # does not travel on its own, so it is not addressable here - the value it is assembled into is
        hash<string, hash<string, string>> rmap = {};
        map rmap{$1.loc}{$1.wire_name} = $1.name, rq.flat_map.iterator(), !$1.lift_into.val();

        hash<auto> rv = {};
        code add = sub (string loc, string wire_name, auto value) {
            *string name = rmap{loc}{wire_name};
            if (!name) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y does not declare a %s value named %y; "
                    "declared %s values: %y", info.action, loc, wire_name, loc, sort(keys rmap{loc}));
            }
            if (*hash<auto> node = rq.request_conv{name}) {
                value = RestSchemaActionOperation::convertValue(value, node, False);
            }
            rv{name} = value;
        };

        # a lifted value is read from the request and split back into the options published in its place,
        # before the locations it came from are walked, so that it is not reported as undeclared there
        hash<string, hash<string, bool>> lifted_seen = {};
        foreach hash<RestSchemaLiftedValueInfo> lv in (rq.lifted_values) {
            lifted_seen{lv.loc}{lv.wire_name} = True;
            auto value;
            switch (lv.loc) {
                case RSAL_QUERY: value = wire.req.query{lv.wire_name}; break;
                case RSAL_HEADER: value = wire.req.header{lv.wire_name}; break;
                case RSAL_PATH: value = wire.path_vars{lv.wire_name}; break;
                case RSAL_BODY:
                    value = RestSchemaActionOperation::getNested(wire.req.body, lv.wire_path, lv.wire_name);
                    break;
            }
            if (!exists value) {
                continue;
            }
            if (lv.conv) {
                value = RestSchemaActionOperation::convertValue(value, lv.conv, False);
            }
            if (value.typeCode() != NT_HASH) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y publishes the properties of %s value %y "
                    "as options, but the request carries %y there rather than an object", info.action, lv.loc,
                    lv.wire_name, value.type());
            }
            foreach hash<auto> i in (value.pairIterator()) {
                *string opt = lv.options{i.key};
                if (!opt) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y does not publish a property named %y "
                        "of %s value %y; published properties: %y", info.action, i.key, lv.loc, lv.wire_name,
                        sort(keys lv.options));
                }
                rv{opt} = i.value;
            }
        }

        code addUnlifted = sub (string loc, string wire_name, auto value) {
            if (lifted_seen{loc}{wire_name}) {
                return;
            }
            add(loc, wire_name, value);
        };
        map addUnlifted(RSAL_PATH, $1.key, $1.value), wire.path_vars.pairIterator();
        map addUnlifted(RSAL_QUERY, $1.key, $1.value), wire.req.query.pairIterator();
        map addUnlifted(RSAL_HEADER, $1.key, $1.value), wire.req.header.pairIterator();
        if (exists wire.req.body) {
            if (rmap{RSAL_BODY_ROOT}) {
                add(RSAL_BODY_ROOT, "body", wire.req.body);
            } else {
                # the body may be nested, because the manifest can lift the action's options out of a fixed
                # envelope; each value is looked up by the full path it was found at
                hash<string, string> at_path = RestSchemaActionOperation::getBodyPathMap(rq);
                hash<string, bool> envelope = RestSchemaActionOperation::getBodyEnvelopePaths(rq);
                code walk = sub (auto node, list<string> path) {
                    foreach hash<auto> i in (node.pairIterator()) {
                        list<string> here = path + i.key;
                        string key = here.join(".");
                        if (exists at_path{key}) {
                            # a lifted value has already been split into the options published in its place
                            if (at_path{key}.val()) {
                                if (*hash<auto> cnode = rq.request_conv{at_path{key}}) {
                                    rv{at_path{key}} = RestSchemaActionOperation::convertValue(i.value, cnode,
                                        False);
                                } else {
                                    rv{at_path{key}} = i.value;
                                }
                            }
                            continue;
                        }
                        if (envelope{key} && i.value.typeCode() == NT_HASH) {
                            walk(i.value, here);
                            continue;
                        }
                        throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y does not declare a %s value named "
                            "%y; declared %s values: %y", info.action, RSAL_BODY, key, RSAL_BODY,
                            sort(keys at_path));
                    }
                };
                walk(wire.req.body, ());
            }
        }
        return rv;
    }

    #! Returns the option name carried by each body path, empty for a lifted or fixed value
    /** A lifted value and a value the envelope fixes are not options, but they are declared, so they map
        to an empty name rather than being absent: absent is what makes a value undeclared.
    */
    private static hash<string, string> getBodyPathMap(hash<RestSchemaRequestValues> rq) {
        hash<string, string> rv = {};
        foreach hash<RestSchemaFlatFieldInfo> fi in (rq.flat_map.iterator()) {
            if (fi.loc != RSAL_BODY || fi.lift_into.val()) {
                continue;
            }
            rv{((fi.wire_path ?? ()) + fi.wire_name).join(".")} = fi.name;
        }
        map rv{(($1.wire_path ?? ()) + $1.wire_name).join(".")} = "", rq.lifted_values.iterator(),
            $1.loc == RSAL_BODY;
        map rv{($1.path + $1.name).join(".")} = "", rq.request_wrap_fixed.iterator();
        return rv;
    }

    #! Returns every envelope level a body value sits below, as a set of dotted paths
    /** Each level of each path is included, so that walking a nested body can tell an envelope level it is
        expected to descend through from a value nobody declared.
    */
    private static hash<string, bool> getBodyEnvelopePaths(hash<RestSchemaRequestValues> rq) {
        hash<string, bool> rv = {};
        code add = sub (*list<string> path) {
            list<string> here = ();
            foreach string level in (path) {
                here += level;
                rv{here.join(".")} = True;
            }
        };
        map add($1.wire_path), rq.flat_map.iterator(), $1.loc == RSAL_BODY && !$1.lift_into.val();
        map add($1.wire_path), rq.lifted_values.iterator(), $1.loc == RSAL_BODY;
        map add($1.path), rq.request_wrap_fixed.iterator();
        return rv;
    }

    #! Places a value in the transport request at its location, descending into the body when it is nested
    private placeRequestValue(reference<hash<auto>> req, reference<hash<auto>> path_vars, string loc,
            string wire_name, *list<string> wire_path, auto value) {
        switch (loc) {
            case RSAL_PATH:
                path_vars{wire_name} = value;
                break;
            case RSAL_QUERY:
                req.query{wire_name} = value;
                break;
            case RSAL_HEADER:
                req.header{wire_name} = value;
                break;
            case RSAL_BODY:
                req.body = RestSchemaActionOperation::setNested(req.body ?? {}, wire_path, wire_name, value);
                break;
            case RSAL_BODY_ROOT:
                req.body = value;
                break;
            case RSAL_HOST:
                # the host key is not sent: it was consumed when the request host was resolved
                break;
        }
    }

    #! Enforces the same nonempty alternatives and exclusions advertised by the action's form
    private validateOptionGroups(hash<RestSchemaRequestValues> rq, *hash<auto> options) {
        hash<string, bool> groups;
        *hash<string, AbstractDataField> fields = rq.type ? rq.type.getFields() : NOTHING;
        foreach hash<auto> entry in (fields.pairIterator()) {
            *hash<auto> attr = entry.value.getAttributes();
            bool supplied = exists options{entry.key} && options{entry.key}.val();
            foreach string group in (attr.required_groups) {
                groups{group} = groups{group} || supplied;
            }
            if (supplied) {
                foreach string other in (attr.exclusive_with) {
                    if (exists options{other} && options{other}.val()) {
                        throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y: options %y and %y cannot "
                            "be supplied together", info.action, entry.key, other);
                    }
                }
            }
        }
        foreach hash<auto> group in (groups.pairIterator()) {
            if (!group.value) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y: at least one option in required "
                    "group %y must have a value", info.action, group.key);
            }
        }
    }

    #! Returns the hash with the value set at the given path below it, creating the levels it names
    private static hash<auto> setNested(hash<auto> h, *list<string> path, string name, auto value) {
        if (!path) {
            # "auto!" so that a hash whose values happen to share a type does not narrow and then reject
            # a value of another type
            hash<auto!> rv = h;
            rv{name} = value;
            return rv;
        }
        string head = path[0];
        hash<auto> below = {};
        if (h{head}.typeCode() == NT_HASH) {
            below = h{head};
        }
        hash<auto!> rv = h;
        rv{head} = RestSchemaActionOperation::setNested(below, path.size() > 1 ? path[1..] : NOTHING, name,
            value);
        return rv;
    }

    #! Returns the value at the given path below the hash, or @ref nothing if any level is missing
    private static auto getNested(auto h, *list<string> path, string name) {
        foreach string level in (path) {
            if (h.typeCode() != NT_HASH) {
                return;
            }
            h = h{level};
        }
        return h.typeCode() == NT_HASH ? h{name} : NOTHING;
    }

    #! Applies response unwrapping and any response wire codecs to a response body
    /** @param body the success response body

        @return the value to publish as the action's output
    */
    auto processResponse(auto body) {
        # the response conversions are derived with the output type
        hash<auto> response_values = getResponseValues();
        if (isRecordSequence()) {
            list<auto> records = RestSchemaActionOperation::parseRecordSequence(body, info.action);
            if (response_values.conv) {
                records = map RestSchemaActionOperation::convertValue($1, response_values.conv, False), records;
            }
            return records;
        }
        foreach string name in (info.response_unwrap) {
            if (!exists body) {
                break;
            }
            if (body.typeCode() != NT_HASH) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y cannot unwrap response field %y: the "
                    "enclosing value has type %y, not a hash (unwrap path: %y)", info.action, name,
                    body.type(), info.response_unwrap);
            }
            body = body{name};
        }
        if (response_values.conv && exists body) {
            body = RestSchemaActionOperation::convertValue(body, response_values.conv, False);
        }
        return body;
    }

    #! Returns @ref True if the selected response media type is a sequence of JSON records (newline-delimited JSON)
    bool isRecordSequence() {
        return RecordSequenceMediaTypes{info.response_content_type ?? ""} ?? False;
    }

    #! Returns the records of a newline-delimited JSON response body
    /** Each line that is not blank is one JSON value; a body that the client already decoded (a single record, or
        a list of records) is returned as a list.

        @param body the response body
        @param action the action, for error messages

        @return the records

        @throw REST-SCHEMA-ACTION-ERROR a line is not valid JSON
    */
    static list<auto> parseRecordSequence(auto body, string action) {
        switch (body.typeCode()) {
            case NT_NOTHING:
                return ();
            case NT_LIST:
                return body;
            case NT_HASH:
                return (body,);
            case NT_BINARY:
                body = body.toString("UTF-8");
                break;
            case NT_STRING:
                break;
            default:
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y received a %y response body, which is not "
                    "newline-delimited JSON", action, body.type());
        }
        list<auto> records = ();
        int line_no = 0;
        foreach string line in (body.split("\n")) {
            ++line_no;
            line = trim(line);
            if (!line.val()) {
                continue;
            }
            try {
                records += (parse_json(line, json_peer_parse_options()),);
            } catch (hash<ExceptionInfo> ex) {
                if (is_reader_failure(ex.err)) {
                    rethrow;
                }
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y received a newline-delimited JSON response "
                    "whose line %d is not valid JSON: %s: %s", action, line_no, ex.err, ex.desc);
            }
        }
        return records;
    }

    #! Resolves the manifest entry to a path item and operation in the schema
    private resolveOperation() {
        OpenApi3Schema openapi3 = cast<OpenApi3Schema>(schema);
        *OpenApi3::PathItemObject p;
        *string match_error;
        if (openapi3.paths) {
            try {
                # without the method: the manifest names a declared path, and a missing operation is an error of
                # this path, not a reason to take the operation of another one that fits it
                p = openapi3.paths.tryMatch(info.path);
            } catch (hash<ExceptionInfo> ex) {
                # an unmatched path component is reported as a validation error rather than by returning
                # nothing; the detail says which components exist, so it is worth keeping
                if (ex.err != "SCHEMA-VALIDATION-ERROR") {
                    rethrow;
                }
                match_error = ex.desc;
            }
        }
        if (!p) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("path %y is not declared in the schema%s", info.path,
                match_error.val() ? ": " + match_error : "");
        }
        pio = p;
        string method = info.method.lwr();
        hash<string, bool> methods = (map {$1: True}, pio.getMethods()) ?? {};
        if (!methods{method}) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("path %y declares no %y operation; declared operations: "
                "%y", info.path, info.method.upr(), (map $1.upr(), sort(keys methods)));
        }
        op = pio.getOperation(method, info.path);

        # the operationId locates an operation and is checked for drift, but is never action identity; a
        # rename upstream must be reported here rather than silently renaming an action in use
        if (info.operation_id.val() && op.operationId != info.operation_id) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("the schema declares operationId %y for \"%s %s\", but the "
                "manifest expects %y; this is upstream schema drift: confirm the operation is still the same "
                "one and update the manifest", op.operationId, info.method.upr(), info.path, info.operation_id);
        }

        # record path variables in the order they appear in the path template
        path_var_names = info.path =~ x/\{([^}]+)\}/g ?? ();
    }

    #! Builds the flattened request type with the overlay applied
    /** The schema's fields are built in a type build of the schema, so that a schema that is shared by every Program
        keeps them for every caller (qore#6843).  Nothing is set: the caller keeps the result with
        publishRequestValues() or uses it for itself.
    */
    private hash<RestSchemaRequestValues> buildRequestValues() {
        return schema.runTypeBuild(hash<RestSchemaRequestValues> sub () {
            hash<RestSchemaRequestValues> rq = <RestSchemaRequestValues>{};
            buildRequestValuesIntern(\rq);
            return rq;
        });
    }

    #! Builds the flattened request type with the overlay applied; see buildRequestValues()
    private buildRequestValuesIntern(reference<hash<RestSchemaRequestValues>> rq) {
        *hash<string, OpenApi3::ParameterBase> params = pio.parameters + op.parameters;

        # collect the derived fields per location, in transport order
        hash<string, list<hash<auto>>> derived = {};
        addHostKeyField(\derived);
        foreach hash<auto> i in (params.pairIterator()) {
            OpenApi3::ParameterBase param = i.value;
            switch (param.inLoc) {
                case RSAL_PATH:
                case RSAL_QUERY:
                case RSAL_HEADER:
                    derived{param.inLoc} += {
                        "wire_name": param.name,
                        # a path variable is part of the URI and is therefore always required
                        "required": param.inLoc == RSAL_PATH || param.required ? True : False,
                        "field": schema.getFieldFromSchema(param.name, param.desc, param.schema,
                            param.inLoc == RSAL_PATH || param.required),
                    };
                    break;
            }
        }
        addBodyFields(\rq, \derived);

        # a path variable declared in the path template but not described by any parameter object would
        # otherwise be silently unfillable
        hash<string, bool> have_path = (map {$1.wire_name: True}, derived{RSAL_PATH}) ?? {};
        foreach string name in (path_var_names) {
            if (!have_path{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("URI path %y contains variable %y, but the schema "
                    "declares no path parameter with that name; declared path parameters: %y", info.path, name,
                    (map $1.wire_name, derived{RSAL_PATH}));
            }
        }

        # apply the overlay, resolve renames, and detect collisions
        hash<string, AbstractDataField> fields = {};
        hash<string, string> origin = {};
        foreach string loc in (LocationOrder) {
            foreach hash<auto> entry in (derived{loc}) {
                # a value lifted out of an envelope is addressed in the overlay by its path within the
                # body, so that two levels of the envelope can both declare a property of the same name
                string derived_name = entry.ov_name ?? entry.wire_name;
                hash<RestSchemaFieldOverlayInfo> ov = getFieldOverlay(info.fields, loc, derived_name);
                if (entry.base_overlay) {
                    # the host source describes its key option once, for every action that names it; an
                    # action's own overlay refines that rather than replacing it, so that a manifest does
                    # not repeat the same display name and dropdown on two dozen actions
                    ov = RestSchemaActionOperation::mergeOverlay(entry.base_overlay, ov);
                }
                if (ov.ignore) {
                    # a header the action does not ask for is one the connection supplies; the schema may
                    # still require it, and dropping it from the action must not produce a request the
                    # schema rejects
                    if (loc == RSAL_HEADER) {
                        rq.connection_headers += <RestSchemaConnectionHeaderInfo>{
                            "wire_name": derived_name,
                            "required": entry.required ?? False,
                            "connection_option": ov.connection_option,
                        };
                    }
                    continue;
                }
                if (ov.value_from.val()) {
                    # not an option: the value follows another one and is filled in when the request is
                    # built
                    rq.derived_values += <RestSchemaDerivedValueInfo>{
                        "source": ov.value_from,
                        "loc": loc,
                        "wire_name": entry.wire_name,
                        "wire_path": entry.wire_path,
                    };
                    continue;
                }
                string name = ov.name ?? entry.wire_name;
                if (!ov.lift && exists fields{name}) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("option %y is produced by both the %s and the %s "
                        "value named %y; rename one of them with a location-qualified overlay key "
                        "(ex: \"%s.%s\") giving a \"name\"", name, origin{name}, loc, derived_name, loc,
                        derived_name);
                }
                *hash<auto> node;
                AbstractDataField field = applyFieldOverlay(entry.field, ov, name,
                    sprintf("%s value %y", loc, derived_name), \node, loc + "/" + derived_name);
                if (ov.lift) {
                    liftFieldOptions(field, loc, entry, node, sprintf("%s value %y", loc, derived_name),
                        \rq, \fields, \origin);
                    continue;
                }
                fields{name} = field;
                if (node) {
                    rq.request_conv{name} = node;
                }
                origin{name} = loc;
                if (loc == RSAL_HOST) {
                    rq.host_key_option = name;
                }
                rq.flat_map{name} = <RestSchemaFlatFieldInfo>{
                    "name": name,
                    "loc": loc,
                    "wire_name": loc == RSAL_BODY_ROOT ? "body" : entry.wire_name,
                    "wire_path": entry.wire_path,
                    "codec": ov.codec,
                };
            }
        }

        # every overlay entry must resolve, so that an upstream rename cannot silently drop an override
        checkOverlayTargets(info.fields, derived, keys fields);

        # a value that follows an option the action does not have could never be filled in, and the
        # request would go out missing something the API requires
        foreach hash<RestSchemaDerivedValueInfo> dv in (rq.derived_values) {
            if (!exists rq.flat_map{dv.source}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the %s value %y takes its value from option %y, "
                    "which this action does not declare; options: %y", dv.loc, dv.wire_name, dv.source,
                    sort(keys rq.flat_map));
            }
        }

        if (!fields) {
            return;
        }
        fields = orderFields(fields);
        bool required = False;
        foreach AbstractDataField f in (fields.values()) {
            if (fieldIsRequired(f)) {
                required = True;
                break;
            }
        }
        rq.type = new HashDataType(required ? AutoHashType : AutoHashOrNothingType,
            sprintf("%s: request", info.action), fields);
    }

    #! Adds the option naming the object whose host the request goes to, for an action that has a host source
    /** The option is synthesized rather than derived, because the operation does not describe it: an API
        that shards its data plane per object addresses the object with the <b>host</b>, so its description
        declares no parameter for it anywhere.  Without this the action would offer no way to say which
        object it is for, and the host could never be resolved.

        It is a required string, presented first, and carries whatever presentation the host source
        declares - a display name, a description, and usually a
        @ref RestSchemaActions::RestSchemaFieldOverlayInfo::ref_data "ref_data" dropdown backed by the same
        API's listing, so that the user picks the object by name and never sees a host at all.

        A schema that happens to declare a value of the same name collides with it, and is reported exactly
        as any other collision between two locations is.

        @param derived the derived field map, added to here
    */
    private addHostKeyField(reference<hash<string, list<hash<auto>>>> derived) {
        if (!info.host_from.val()) {
            return;
        }
        if (!host_source) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y takes its host from host source %y, but no "
                "such host source was supplied; it has to be declared by this action set or one of its "
                "peers", info.action, info.host_from);
        }
        hash<RestSchemaFieldOverlayInfo> base = host_source.key_overlay ?? <RestSchemaFieldOverlayInfo>{};
        if (!base.desc.val()) {
            base.desc = host_source.desc ?? sprintf("Names the object whose host this request is sent to; "
                "resolved by the `%s` action.", host_source.action);
        }
        if (!exists base.required) {
            base.required = True;
        }
        derived{RSAL_HOST} += {
            "wire_name": host_source.key_option,
            "required": True,
            "base_overlay": base,
            "field": new QoreDataField(host_source.key_option, base.desc,
                AbstractDataProviderTypeMap."string"),
        };
    }

    #! Returns an overlay with every value the second one actually sets applied over the first
    /** A hashdecl always carries every key, so a plain hash addition would let the unset keys of the
        refining overlay erase the values of the base one.

        @param base the overlay to start from
        @param over the overlay refining it

        @return the merged overlay
    */
    private static hash<RestSchemaFieldOverlayInfo> mergeOverlay(hash<RestSchemaFieldOverlayInfo> base,
            hash<RestSchemaFieldOverlayInfo> over) {
        # "auto!" because the overlay's values are of every type
        hash<auto!> rv = base;
        foreach hash<auto> i in (over.pairIterator()) {
            if (exists i.value) {
                rv{i.key} = i.value;
            }
        }
        return cast<hash<RestSchemaFieldOverlayInfo>>(rv);
    }

    #! Adds the request body's contribution to the derived field map
    private addBodyFields(reference<hash<RestSchemaRequestValues>> rq,
            reference<hash<string, list<hash<auto>>>> derived) {
        *OpenApi3::ParameterObject body = op.body ?? pio.body;
        if (!body || !body.schema) {
            return;
        }
        bool body_required = body.required ?? False;
        AbstractDataField body_field = op.getRequestBodyField(pio);
        AbstractDataProviderType body_type = body_field.getType();
        *hash<string, AbstractDataField> union_fields;
        if (info.flatten_body && body_type instanceof QoreUnionDataType) {
            union_fields = RestSchemaActionOperation::getUnionBodyFields(body_type);
        }

        # an object body is flattened to its properties; anything else -- an array or a scalar -- has no
        # properties to lift and is presented whole.  The distinction is the base type, not whether any
        # fields came back: an object body declaring no properties contributes no options at all, and
        # presenting an empty envelope as a "body" option would be worse than useless.  Some schemas
        # declare exactly that on operations that take no input.
        if (!info.flatten_body || body_type.getBaseTypeCode() != NT_HASH
                || (body_type instanceof QoreUnionDataType && !union_fields)) {
            derived{RSAL_BODY_ROOT} += {
                "wire_name": "body",
                "field": body_field,
            };
            return;
        }
        # a required object body still has to be sent when every property of it is optional and none was
        # supplied; see body_required_object
        rq.body_required_object = body_required;

        # a body wrapped in a fixed envelope is lifted from inside it rather than from its top level; see
        # RestSchemaActionInfo::request_unwrap
        auto landing_schema = body.schema;
        if (info.request_unwrap) {
            body_type = buildRequestUnwrap(\rq, body.schema, body_type, \landing_schema, \derived, body_required);
            union_fields = body_type instanceof QoreUnionDataType
                ? RestSchemaActionOperation::getUnionBodyFields(body_type) : NOTHING;
        }

        *hash<string, AbstractDataField> body_fields = union_fields ?? body_type.getFields();
        if (!body_fields) {
            return;
        }
        hash<string, bool> fixed = getFixedProperties(landing_schema);
        foreach hash<auto> i in (body_fields.pairIterator()) {
            # a read-only property, which only responses have, has no field in a request type, so it is never an
            # option, and no overlay can name it
            if (fixed{i.key}) {
                # a discriminator the level the options were lifted to fixes is filled in rather than
                # published, exactly as one beside the path is: there is nothing for a caller to choose,
                # and publishing it as a required option would make every existing call fail
                rq.request_wrap_fixed += <RestSchemaRequestWrapValueInfo>{
                    "path": rq.request_wrap ?? (),
                    "name": i.key,
                    "value": RestSchemaActionOperation::getSchemaEnum(
                        RestSchemaActionOperation::getSchemaProperty(landing_schema, i.key))[0],
                };
                continue;
            }
            AbstractDataField f = i.value;
            if (!body_required && fieldIsRequired(f)) {
                # omitting the body entirely is valid, so a property of it cannot be required at the action
                # level; a partially supplied body is still rejected by the schema's request validation
                f = f.getOrNothingType();
            }
            # a property at the level the options were lifted to is "the body" as far as the action is
            # concerned, so it is addressed by its own name; only a property of an outer envelope level
            # needs the path to tell it apart from one of the same name further in
            derived{RSAL_BODY} += {
                "wire_name": i.key,
                "wire_path": rq.request_wrap,
                "field": f,
            };
        }
    }

    #! Collects the editable fields of object alternatives without choosing a request variant
    /** Only fields required in every alternative remain required. Branch-specific defaults are omitted
        so that opening a form cannot select a model or add options belonging to a different model.
        The original composed schema still validates the complete, reassembled request before I/O.
        Mixed scalar/object and open-object unions remain whole body options.
    */
    private static *hash<string, AbstractDataField> getUnionBodyFields(AbstractDataProviderType type) {
        if (!(type instanceof QoreUnionDataType)) {
            return type.getBaseTypeCode() == NT_HASH ? type.getFields() : NOTHING;
        }
        list<AbstractDataProviderType> branches = cast<QoreUnionDataType>(type).getUnionTypes();
        hash<string, list<AbstractDataField>> members = {};
        foreach AbstractDataProviderType branch in (branches) {
            *hash<string, AbstractDataField> fields = RestSchemaActionOperation::getUnionBodyFields(branch);
            if (!fields) {
                return;
            }
            foreach hash<auto> f in (fields.pairIterator()) {
                members{f.key} += f.value;
            }
        }
        hash<string, AbstractDataField> rv = {};
        foreach hash<auto> member in (members.pairIterator()) {
            list<AbstractDataField> fields = member.value;
            AbstractDataField first = fields[0];
            hash<auto!> cfg = first.getConfigInfo();
            list<AbstractDataProviderType> types = map $1.getType(), fields;
            bool same_type = True;
            bool required = fields.size() == branches.size();
            bool same_default = required;
            bool same_remote_default = True;
            bool finite = True;
            list<hash<AllowedValueInfo>> allowed = ();
            hash<string, bool> seen = {};
            foreach AbstractDataField field in (fields) {
                same_type = same_type && field.getType() == first.getType();
                required = required && fieldIsRequired(field);
                same_default = same_default && field.getDefaultValue() == first.getDefaultValue();
                same_remote_default = same_remote_default
                    && field.getRemoteDefaultValue() === first.getRemoteDefaultValue();
                finite = finite && !!field.getAllowedValues() && !field.getAllowedValuesCreatable();
                foreach hash<AllowedValueInfo> value in (field.getAllowedValues() ?? ()) {
                    string key = make_json(value.value);
                    if (!seen{key}) {
                        seen{key} = True;
                        allowed += value;
                    }
                }
                if (field.getAttributes().sensitive) {
                    cfg.attr.sensitive = True;
                }
                if (field.getAttributes().sensitive_entries) {
                    if (!cfg.attr.sensitive_entries) {
                        cfg.attr.sensitive_entries = field.getAttributes().sensitive_entries;
                    } else if (cfg.attr.sensitive_entries != field.getAttributes().sensitive_entries) {
                        # the entries of the field are declared in different ways
                        cfg.attr.sensitive = True;
                    }
                }
            }
            @assert(types.size() > 0);
            AbstractDataProviderType field_type = (types.size() == 1 || same_type)
                ? first.getType() : new QoreUnionDataType(types);
            cfg.type = required ? field_type : field_type.getOrNothingType();
            cfg.attr.required = required;
            cfg.default_value = same_default ? first.getDefaultValue() : NOTHING;
            # alternatives that document different defaults have no one default to show
            cfg.remote_default_value = same_remote_default ? first.getRemoteDefaultValue() : NOTHING;
            cfg.allowed_values = finite ? allowed : NOTHING;
            cfg.allowed_values_creatable = !finite;
            # Element restrictions from just one branch must not constrain every alternative.
            if (!same_type) {
                remove cfg{"element_allowed_values", "element_allowed_values_creatable", "example_value"};
            }
            rv{member.key} = new QoreDataField(cfg);
        }
        return rv;
    }

    #! Returns the properties of a schema object that are required and permit exactly one value
    /** Only meaningful under @ref RestSchemaActions::RestSchemaActionInfo::request_unwrap "request_unwrap":
        an application that does not lift its body out of an envelope has not declared that the body is one,
        so a fixed property of it is still the caller's to send.
    */
    private hash<string, bool> getFixedProperties(auto level_schema) {
        hash<string, bool> rv = {};
        if (!info.request_unwrap) {
            return rv;
        }
        hash<string, bool> req = RestSchemaActionOperation::getSchemaRequired(level_schema);
        foreach hash<auto> i in ((RestSchemaActionOperation::getSchemaProperties(level_schema) ?? {})
                .pairIterator()) {
            if (req{i.key} && RestSchemaActionOperation::getSchemaEnum(i.value).size() == 1) {
                rv{i.key} = True;
            }
        }
        return rv;
    }

    #! Returns a schema object's declared properties, whatever schema class it is
    private static *hash<auto> getSchemaProperties(auto s) {
        return exists s.properties && s.properties.typeCode() == NT_HASH ? s.properties : NOTHING;
    }

    #! Returns a schema object's named property
    private static auto getSchemaProperty(auto s, string name) {
        *hash<auto> props = RestSchemaActionOperation::getSchemaProperties(s);
        return props{name};
    }

    #! Returns a schema object's required property names as a set
    private static hash<string, bool> getSchemaRequired(auto s) {
        hash<string, bool> rv = {};
        auto req = s.required;
        switch (req.typeCode()) {
            case NT_HASH:
                # some schema classes carry "required" as a set already
                map rv{$1} = True, keys req;
                break;
            case NT_LIST:
                map rv{$1.toString()} = True, req;
                break;
        }
        return rv;
    }

    #! Returns the values a schema object permits, if it fixes them
    /** A schema class stores these in \c enumValues; a plain deserialized schema hash spells it \c "enum".
        The two are read separately because accessing a member an object does not declare throws.
    */
    private static *softlist<auto> getSchemaEnum(auto s) {
        auto e = s.typeCode() == NT_HASH ? (s.enumValues ?? s."enum") : s.enumValues;
        switch (e.typeCode()) {
            case NT_HASH:
                return keys e;
            case NT_LIST:
                return e;
        }
    }

    #! Descends the request body's envelope and records how to rebuild it
    /** @param body_schema the request body's schema
        @param body_type the type derived from it
        @param landing_schema receives the schema at the end of the unwrap path
        @param derived receives the derived request fields
        @param body_required whether the request body is required

        @return the type at the end of the unwrap path, whose fields become the action's body options

        @throw REST-SCHEMA-ACTION-ERROR the path does not resolve, or a required sibling of the path cannot
        be filled in automatically and the manifest does not supply it

        @see @ref RestSchemaActions::RestSchemaActionInfo::request_unwrap "request_unwrap"
    */
    private AbstractDataProviderType buildRequestUnwrap(reference<hash<RestSchemaRequestValues>> rq,
            auto body_schema, AbstractDataProviderType body_type,
            reference<auto> landing_schema, reference<hash<string, list<hash<auto>>>> derived,
            bool body_required) {
        AbstractDataProviderType t = body_type;
        auto s = body_schema;
        list<string> walked = ();
        foreach string name in (info.request_unwrap) {
            *hash<string, AbstractDataField> fields = t.getFields();
            *AbstractDataField f = fields{name};
            if (!f) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y cannot lift the request body through "
                    "%y: the value at %y declares no such property; it declares %y (unwrap path: %y)",
                    info.action, name, walked ? walked.join(".") : "the body root",
                    fields ? sort(keys fields) : (), info.request_unwrap);
            }
            AbstractDataProviderType next = f.getType();
            if (next.getBaseTypeCode() != NT_HASH) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y cannot lift the request body through "
                    "%y: that property has type %y, not an object (unwrap path: %y)", info.action, name,
                    next.getName(), info.request_unwrap);
            }
            # every property beside the path is accounted for, or the rebuilt body would be missing
            # something the API accepts in a way only the API would report
            recordUnwrapSiblings(\rq, s, t, name, walked, \derived, body_required);
            walked += name;
            s = RestSchemaActionOperation::getSchemaProperty(s, name);
            t = next;
        }
        rq.request_wrap = info.request_unwrap;
        landing_schema = s;
        return t;
    }

    #! Accounts for the values a level of the request envelope carries beside the unwrap path
    /** A property the schema declares required with exactly one permitted value is filled in here, because
        there is nothing for a caller to choose - JSON:API's \c type discriminator is always this shape.
        Every other property becomes an option of the action at the level it belongs to, so that lifting the
        body does not withdraw part of the request contract: JSON:API carries the identity of the object
        being changed as \c data.id beside the attributes, and an update that could not send it would not
        work at all.
    */
    private recordUnwrapSiblings(reference<hash<RestSchemaRequestValues>> rq,
            auto level_schema, AbstractDataProviderType level_type, string next,
            list<string> walked, reference<hash<string, list<hash<auto>>>> derived, bool body_required) {
        *hash<auto> props = RestSchemaActionOperation::getSchemaProperties(level_schema);
        if (!props) {
            return;
        }
        *hash<string, AbstractDataField> tfields = level_type.getFields();
        hash<string, bool> req = RestSchemaActionOperation::getSchemaRequired(level_schema);
        foreach hash<auto> i in (props.pairIterator()) {
            if (i.key == next) {
                continue;
            }
            *softlist<auto> allowed = RestSchemaActionOperation::getSchemaEnum(i.value);
            if (req{i.key} && allowed.size() == 1) {
                rq.request_wrap_fixed += <RestSchemaRequestWrapValueInfo>{
                    "path": walked,
                    "name": i.key,
                    "value": allowed[0],
                };
                continue;
            }
            *AbstractDataField f = tfields{i.key};
            if (!f) {
                # the schema declares the property but the derived type does not carry it, so there is no
                # type to publish an option with; the manifest cannot address what is not there
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y lifts the request body through %y, and "
                    "the envelope at %y declares %y beside it, which the derived type does not carry; it "
                    "carries %y (unwrap path: %y)", info.action, next,
                    walked ? walked.join(".") : "the body root", i.key,
                    tfields ? sort(keys tfields) : (), info.request_unwrap);
            }
            # a property of an envelope level is only ever as required as the body itself
            if (!body_required && fieldIsRequired(f)) {
                f = f.getOrNothingType();
            }
            derived{RSAL_BODY} += {
                "wire_name": i.key,
                "wire_path": walked,
                "ov_name": (walked + i.key).join("."),
                "field": f,
            };
        }
    }

    #! Selects the success response the action output type is derived from
    /** Sets the output type when it needs no schema; otherwise records the schema and leaves the type to
        buildResponseType().

        @throw REST-SCHEMA-ACTION-ERROR the manifest selects a response code or media type the operation does not
        declare, or the operation declares several success responses with a body and the manifest selects none
    */
    private selectResponse() {
        RestSchemaValidator::AbstractResponsesObject responses = op.getResponses();
        *hash<string, RestSchemaValidator::AbstractResponseObject> resp_hash = responses.getResponses();

        # success responses that carry a body; a response without one (204, say) cannot be an output contract
        list<string> codes = sort(map $1.key, resp_hash.pairIterator(),
            $1.key =~ /^2/ && $1.value && $1.value.getSchema());

        *RestSchemaValidator::AbstractResponseObject resp;
        if (info.response_code.val()) {
            resp = resp_hash{info.response_code};
            if (!resp) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the manifest selects response code %y, which the "
                    "operation does not declare; declared response codes: %y", info.response_code,
                    sort(keys resp_hash));
            }
            if (!resp.getSchema() && !info.response_envelope) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the manifest selects response code %y, which "
                    "declares no response body and therefore cannot provide an output type",
                    info.response_code);
            }
            response_code = info.response_code;
        } else if (codes.size() > 1) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("the operation declares %d success responses with a body "
                "(%y), so a single output contract cannot be derived; set \"response_code\" in the manifest to "
                "select one", codes.size(), codes);
        } else if (codes) {
            response_code = codes[0];
            resp = resp_hash{response_code};
        } else {
            if (info.response_envelope) {
                response_type = makeResponseEnvelopeType(NOTHING);
            }
            return;
        }

        if (!resp.getSchema()) {
            response_type = makeResponseEnvelopeType(NOTHING);
            return;
        }

        RestSchemaValidator::AbstractSchemaObject selected_schema = resp.getSchema();
        if (info.response_content_type.val()) {
            if (!(resp instanceof OpenApi3::ResponseObject)
                    || !cast<OpenApi3::ResponseObject>(resp).contentTypes{info.response_content_type}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the manifest selects response media type %y, "
                    "which response %y does not declare", info.response_content_type, response_code);
            }
            *OpenApi3::SchemaObject selected = cast<OpenApi3::ResponseObject>(resp)
                .getContentSchema(info.response_content_type);
            if (!selected) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("response media type %y declares no schema",
                    info.response_content_type);
            }
            selected_schema = selected;
        }
        response_schema = selected_schema;
        response_pending = True;
    }

    #! Builds the action output type from the success response selected by selectResponse()
    /** Nothing is set unless the build succeeds, so a build that fails can be repeated.

        @throw REST-SCHEMA-ACTION-ERROR an unwrap path or a response overlay of the manifest does not apply to the
        response
    */
    private buildResponseType() {
        publishResponseValues(buildResponseValues());
    }

    #! Builds the action output type and the response conversions from the success response selected by selectResponse()
    /** Nothing is set: the caller keeps the result with publishResponseValues() or uses it for itself.

        @return a hash with the keys \c type (the output type) and \c conv (the response conversions, if any)

        @throw REST-SCHEMA-ACTION-ERROR an unwrap path or a response overlay of the manifest does not apply to the
        response
    */
    private hash<auto> buildResponseValues() {
        # the schema's fields are built in a type build of the schema, so that a schema that is shared by every
        # Program keeps them for every caller (qore#6843)
        return schema.runTypeBuild(hash<auto> sub () { return buildResponseValuesIntern(); });
    }

    #! Builds the output type and the response conversions; see buildResponseValues()
    private hash<auto> buildResponseValuesIntern() {
        # the type of a response value has the read-only properties that request types have no field for, and has
        # no write-only property; a schema without such properties gives its shared cached type, as for Stripe's
        # large graph of expandable objects
        AbstractDataField body_field = schema.getResponseFieldFromSchema("body", "REST response body argument",
            response_schema);
        AbstractDataProviderType type = body_field.getType();
        # Materialize the top-level response fields here so top-level schema errors are reported when the output type
        # is built, while referred nested object types remain lazy until first read (qore#10474).
        if (type instanceof HashDataType) {
            type.getFields();
        }

        if (info.response_unwrap && isRecordSequence()) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("action %y cannot unwrap the response %y: it is a sequence of "
                "records", info.action, info.response_content_type);
        }
        foreach string name in (info.response_unwrap) {
            *hash<string, AbstractDataField> tfields = type.getFields();
            if (!tfields{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot unwrap response field %y: the response type "
                    "%y has no such field; fields: %y (unwrap path: %y)", name, type.getName(),
                    tfields ? sort(keys tfields) : (), info.response_unwrap);
            }
            type = tfields{name}.getType();
        }

        *hash<auto> conv;
        if (info.response_fields) {
            *hash<auto> node;
            type = applyTypeOverlay(type, info.response_fields, "response body", \node, "response");
            conv = node;
        }
        # a response that is a sequence of records (NDJSON) is published as the list of its records, each of the
        # type that the schema declares (qore#6503)
        if (isRecordSequence()) {
            type = new ListDataType(type);
        }
        return {
            "type": info.response_envelope ? makeResponseEnvelopeType(type) : type,
            "conv": conv,
        };
    }

    #! Keeps the output type and the response conversions that buildResponseValues() built
    private publishResponseValues(hash<auto> values) {
        # the types of a shared operation are shared with it (qore#7714); only code that may change it publishes them
        if (values.type && SandboxManager::isSharedObject(self)) {
            if (SandboxManager::isRegisteredObject(self)) {
                DataProvider::freezePublishedObjects(values.type);
            }
            values.type.freeze();
        }
        response_type = values.type;
        response_conv = values.conv;
        remove response_schema;
        response_pending = False;
    }

    #! Builds a typed HTTP envelope without inventing a body for a bodyless response
    private AbstractDataProviderType makeResponseEnvelopeType(*AbstractDataProviderType body_type) {
        HashDataType result("RestSchemaResponseEnvelope");
        result.addQoreFields({
            "status_code": {"type": IntType, "display_name": "HTTP status",
                "desc": "HTTP response status code."},
            "headers": {"type": AutoHashType, "display_name": "Response headers",
                "desc": "Response headers, including job locations and retry guidance."},
            "body": {"type": body_type ?? AbstractDataProviderType::get(new Type("nothing")),
                "display_name": "Response body", "desc": "The typed response body, when present."},
        });
        return result;
    }

    #! Applies nested field overrides to each branch of a union that declares them
    /** A union's branches are alternative shapes for the same value, so an entry belongs to every branch
        that declares it and to no others; an entry no branch declares is a manifest error, exactly as it is
        for an object.

        A wire conversion is permitted only when every branch produces the same conversion tree. For
        example, a timestamp shared by complete responses and stream chunks can use one date codec.
        Branch-specific conversions are refused because selecting a conversion by field name would be
        ambiguous. Presentation-only overlays may still apply to a subset of the branches.

        @param type the union type
        @param ovl the nested field overrides
        @param ctx a description of the value for error messages
        @param node the common conversion applied to the assembled value, if any
        @param location the technical location of the value in the action; see applyTypeOverlay()

        @return the union rebuilt over the overlaid branches

        @throw REST-SCHEMA-ACTION-ERROR an entry names no branch's field, or conversions differ across branches
    */
    private AbstractDataProviderType applyUnionOverlay(DataProvider::QoreUnionDataType type,
            hash<string, hash<RestSchemaFieldOverlayInfo>> ovl, string ctx, reference<*hash<auto>> node,
            string location) {
        hash<string, bool> matched = {};
        list<AbstractDataProviderType> branches = ();
        list<*hash<auto>> conversions = ();
        foreach AbstractDataProviderType branch in (type.getUnionTypes()) {
            *hash<string, AbstractDataField> bfields = branch.getFields();
            hash<string, hash<RestSchemaFieldOverlayInfo>> bovl = ovl{keys (bfields ?? {})};
            if (!bovl) {
                branches += branch;
                push conversions, NOTHING;
                continue;
            }
            map matched{$1} = True, keys bovl;
            *hash<auto> bnode;
            branches += applyTypeOverlay(branch, bovl,
                sprintf("%s alternative %y", ctx, branch.getName()), \bnode, location + "|" + branch.getName());
            push conversions, bnode;
        }
        foreach *hash<auto> conversion in (conversions) {
            if (conversion != conversions[0]) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the overlay for %s requires different wire "
                    "conversions across union alternatives; every alternative must use the same conversion",
                    ctx);
            }
        }
        foreach string key in (keys ovl) {
            if (!matched{key}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("overlay entry %y does not name a field of any "
                    "alternative of %s; alternatives: %y", key, ctx,
                    (map $1.getName(), type.getUnionTypes()));
            }
        }
        node = conversions[0];
        if (node) {
            hash<auto> conversion = node;
            return new RestSchemaConvertedUnionDataType(type, branches, conversion);
        }
        return type.copyWithUnionTypes(branches);
    }

    #! Returns the overlay for a derived field, preferring a location-qualified key
    private hash<RestSchemaFieldOverlayInfo> getFieldOverlay(*hash<string, hash<RestSchemaFieldOverlayInfo>> ovl,
            string loc, string derived_name) {
        return ovl{loc + "." + derived_name} ?? ovl{derived_name} ?? <RestSchemaFieldOverlayInfo>{};
    }

    #! Verifies that every overlay entry names a field the action actually has
    private checkOverlayTargets(*hash<string, hash<RestSchemaFieldOverlayInfo>> ovl,
            hash<string, list<hash<auto>>> derived, *list<string> final_names) {
        if (!ovl) {
            return;
        }
        hash<string, bool> valid = {};
        foreach hash<auto> i in (derived.pairIterator()) {
            foreach hash<auto> entry in (i.value) {
                string name = entry.ov_name ?? entry.wire_name;
                valid{name} = True;
                valid{i.key + "." + name} = True;
            }
        }
        foreach string key in (keys ovl) {
            if (!valid{key}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("overlay entry %y does not name any value the "
                    "operation declares; addressable values: %y", key, sort(keys valid));
            }
        }
    }

    #! Publishes an object-valued field's properties as options in place of the field itself
    /** @param field the field the overlay has already been applied to
        @param loc the transport location the value travels in
        @param entry the derived field entry
        @param node the conversion applied to the assembled value, if the overlay gave it a codec or
        overrode any of its properties
        @param ctx a description of the field for error messages
        @param rq the request values being built, added to here
        @param fields the action's fields, added to here
        @param origin the location each field came from, added to here

        @throw REST-SCHEMA-ACTION-ERROR the value is not an object, declares no properties, or one of them
        collides with an option the action already has

        @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::lift "lift"
    */
    private liftFieldOptions(AbstractDataField field, string loc, hash<auto> entry, *hash<auto> node,
            string ctx, reference<hash<RestSchemaRequestValues>> rq,
            reference<hash<string, AbstractDataField>> fields, reference<hash<string, string>> origin) {
        AbstractDataProviderType type = field.getType();
        if (type.getBaseTypeCode() != NT_HASH) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot publish the properties of %s as options: it has "
                "type %y, which is not an object; a codec or a type override can present it as one",
                ctx, type.getName());
        }
        *hash<string, AbstractDataField> tfields = type.getFields();
        if (!tfields) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot publish the properties of %s as options: it "
                "declares none", ctx);
        }
        # a property of a value that may be omitted entirely cannot be required at the action level, for the
        # same reason a property of an optional body cannot be
        bool required = fieldIsRequired(field);
        hash<string, string> opts = {};
        foreach hash<auto> i in (tfields.pairIterator()) {
            string name = i.value.getName();
            if (exists fields{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("option %y is produced by both the %s value of that "
                    "name and property %y of %s; rename one of them", name, origin{name}, i.key, ctx);
            }
            AbstractDataField f = i.value;
            if (!required && fieldIsRequired(f)) {
                f = f.getOrNothingType();
            }
            fields{name} = f;
            origin{name} = loc;
            opts{i.key} = name;
            rq.flat_map{name} = <RestSchemaFlatFieldInfo>{
                "name": name,
                "loc": loc,
                "wire_name": i.key,
                "lift_into": entry.wire_name,
            };
        }
        rq.lifted_values += <RestSchemaLiftedValueInfo>{
            "name": entry.wire_name,
            "loc": loc,
            "wire_name": entry.wire_name,
            "wire_path": entry.wire_path,
            "conv": node,
            "options": opts,
        };
    }

    #! Applies a field overlay to a derived field and returns the field to publish
    /** @param field the field the schema derives
        @param ov the overlay
        @param name the name of the published field
        @param ctx a description of the field for error messages
        @param node the conversion of the field's value, if any
        @param location the technical location of the field in the action; see applyTypeOverlay()

        @return the field to publish
    */
    private AbstractDataField applyFieldOverlay(AbstractDataField field, hash<RestSchemaFieldOverlayInfo> ov,
            string name, string ctx, reference<*hash<auto>> node, string location) {
        on_error rethrow $1.err, sprintf("%s (while applying the overlay for %s)", $1.desc, ctx);

        bool required = fieldIsRequired(field);
        if (exists ov.required) {
            if (ov.required) {
                required = True;
            } else if (required) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the overlay makes %s optional, but the schema "
                    "declares it required; an action may present a narrower contract than the API, never a "
                    "wider one", ctx);
            }
        }

        # the schema-derived field is cached and shared, so always work on a copy; renaming produces one too
        AbstractDataField base = field.getName() == name && !ov.display_name.val()
            ? field.copy()
            : field.getRenamedField(name, ov.display_name);
        if (!(base instanceof QoreDataField)) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot apply an overlay to %s: field class %y does not "
                "support type replacement", ctx, base.className());
        }
        QoreDataField rv = cast<QoreDataField>(base);

        AbstractDataProviderType type = rv.getType();
        *string codec_desc;
        # a codec or a type override replaces the schema-derived type, which makes the schema's own allowed
        # values and default value descriptions of the *wire* value rather than of what the action presents
        bool type_replaced = False;
        if (ov.codec.val()) {
            hash<RestSchemaWireCodecInfo> codec = RestSchemaActionCodecs::getCodecEx(ov.codec);
            type = codec.type;
            node.codec = codec;
            codec_desc = codec.desc;
            type_replaced = True;
        }
        if (ov.type) {
            type = ov.type;
            type_replaced = True;
        }
        if (ov.fields) {
            *hash<auto> nested;
            type = applyTypeOverlay(type, ov.fields, ctx, \nested, location);
            if (nested.fields) {
                node.fields = nested.fields;
            }
            if (nested.merge) {
                node.merge = nested.merge;
            }
        }
        # Presence and nullability are separate schema constraints. Preserve a schema-derived
        # nullable type on a required property; only a deliberate narrowing or replacement changes it.
        rv.updateFieldType(!required ? type.getOrNothingType()
            : (type_replaced || (ov.required && !fieldIsRequired(field))) ? type.getMandatoryType() : type);

        # attributes are what DataProviderActionCatalog::getActionOptionFromFields() reads, so requiredness
        # derived from the type has to be published there as well
        hash<auto> attr = {};
        if (required) {
            attr += {
                "required": True,
                "preselected": True,
            };
        }
        if (ov.preselected) {
            attr.preselected = True;
        }
        map attr{$1.key} = $1.value, ov{"sensitive", "sensitive_entries", "required_groups", "exclusive_with",
            "ref_data", "element_ref_data", "depends_on", "has_dependents", "on_change", "validation_regex",
            "validation_regex_desc", "ui_type", "supports_custom_values"}.pairIterator(), exists $1.value;
        if (ov.attr) {
            attr += ov.attr;
        }
        if (attr) {
            rv.setAttributes(attr);
        }
        if (type_replaced || ov.short_desc.val() || ov.desc.val() || exists ov.example_value
            || codec_desc.val()) {
            # AbstractDataField has no setters for descriptions or example values, so rebuild the field
            rv = rebuildField(rv, ov, codec_desc, type_replaced);
        }

        # an action may offer a narrower choice than the API accepts, never a wider one: a value the schema
        # rejects could be chosen, but never sent.  A codec or a type override makes the choices values of what
        # the action presents, which the schema does not describe.
        if (!type_replaced) {
            AbstractDataProviderType schema_type = field.getType();
            if (exists ov.allowed_values) {
                checkOverlayChoices(schema_type, ov.allowed_values, "allowed_values");
            }
            if (exists ov.element_allowed_values) {
                if (*AbstractDataProviderType element_type = schema_type.getElementType()) {
                    checkOverlayChoices(element_type, ov.element_allowed_values, "element_allowed_values");
                }
            }
        }

        # the overlay's own allowed values and default describe what the action presents, so they are set
        # after any rebuild that dropped the schema's, which describe what the wire carries
        if (exists ov.default_value) {
            rv.setDefaultValue(ov.default_value);
        }
        if (exists ov.allowed_values) {
            # the overlay's values replace the schema's enumeration, which the type would otherwise enforce
            AbstractDataProviderType field_type = rv.getType();
            if (*hash<DataTypeConstraintInfo> constraints = field_type.getConstraints()) {
                if (constraints.enum_values) {
                    # a type left without constraints has none, not an empty set of them
                    *hash<DataTypeConstraintInfo> rest = constraints - "enum_values";
                    rv.updateFieldType(field_type.copyWithConstraints(rest ? rest : NOTHING));
                }
            }
            rv.setAllowedValues(ov.allowed_values, ov.allowed_values_creatable);
        }
        if (exists ov.element_allowed_values) {
            rv.setElementAllowedValues(ov.element_allowed_values, ov.element_allowed_values_creatable);
        }
        return rv;
    }

    #! Throws an exception if the schema-derived type rejects a value an overlay offers
    /** An overlay that applies to the alternatives of a union applies to each of them, so a choice that only
        one alternative accepts is refused for the others: the alternatives of a discriminated union each accept
        only their own discriminator value.

        @param type the schema-derived type of the field, or of its elements
        @param choices the values the overlay offers: raw values or
        @ref Util::AllowedValueInfo "AllowedValueInfo" records, as for @ref DataProvider::AbstractDataField::setAllowedValues()
        "AbstractDataField::setAllowedValues()"
        @param key the overlay key that offers them

        @throw REST-SCHEMA-ACTION-ERROR the schema-derived type rejects a value the overlay offers
    */
    private static checkOverlayChoices(AbstractDataProviderType type, list<auto> choices, string key) {
        bool records = choices[0] instanceof hash<AllowedValueInfo>
            || (choices[0].typeCode() == NT_HASH && choices[0].hasKey("value")
                && (type.getBaseTypeCode() != NT_HASH));
        foreach auto choice in (choices) {
            auto value = records ? choice.value : choice;
            try {
                type.acceptsValue(value);
            } catch (hash<ExceptionInfo> ex) {
                # the check did not end: a schema error would be kept for the next readers
                if (is_reader_failure(ex.err)) {
                    rethrow;
                }
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("%s offers %y, which the schema does not accept (%s: "
                    "%s); an action may offer a narrower choice than the API, never a wider one", key, value,
                    ex.err, ex.desc);
            }
        }
    }

    #! Applies nested field overrides to a derived type without replacing the type
    /** The type the overlay gives is a copy of the schema-derived type with the overlaid fields.  An overlay is
        written for one location in an action, so its copy can describe its fields differently from the
        schema-derived type that the action reaches elsewhere, and from the copy of another overlay of the same
        type: the copy's @ref DataProvider::AbstractDataProviderType::getSchemaIdentity() "schema identity" is the
        schema-derived type's with the location of the overlay added, so that each has its own catalog messages.

        @param type the schema-derived type
        @param ovl the overrides of its fields
        @param ctx a description of the value for error messages
        @param node the conversion of the value, if any
        @param location the technical location of the value in the action: the location and name of the option
        that publishes it (ex: \c "body/Invoices") or \c "response", followed by the names of the fields below it
        (\c "/Contact"), \c "/items" for a list element, and \c "|" and the type name for a union alternative

        @return the overlaid type
    */
    private AbstractDataProviderType applyTypeOverlay(AbstractDataProviderType type,
            hash<string, hash<RestSchemaFieldOverlayInfo>> ovl, string ctx, reference<*hash<auto>> node,
            string location) {
        # a list type carries its shape in its element type
        if (type.getBaseTypeCode() == NT_LIST) {
            *AbstractDataProviderType etype = type.getElementType();
            if (!etype) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot override fields of %s: it is a list with no "
                    "element type", ctx);
            }
            *hash<auto> enode;
            AbstractDataProviderType new_etype = applyTypeOverlay(etype, ovl, ctx + " element", \enode,
                location + "/items");
            node = enode;
            # the copy keeps the kind of the list, such as a soft list, which accepts a single element, and its
            # description and constraints; only its element type is replaced
            if (type instanceof ListDataType) {
                return cast<ListDataType>(type).copyWithElementType(new_etype);
            }
            return new ListDataType(type.getName(), new_etype, !type.isMandatory());
        }

        # a discriminated body is a union of one object per kind, and the field being overridden belongs to
        # whichever branches declare it: a webhook channel's signing secret is a field of the webhook branch
        # and of no other
        if (type instanceof DataProvider::QoreUnionDataType) {
            return applyUnionOverlay(cast<DataProvider::QoreUnionDataType>(type), ovl, ctx, \node, location);
        }

        *hash<string, AbstractDataField> tfields = type.getFields();
        if (!tfields) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot override fields of %s: type %y has no fields",
                ctx, type.getName());
        }
        if (!(type instanceof HashDataType)) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot override fields of %s: type %y has class %y, "
                "which does not support field replacement", ctx, type.getName(), type.className());
        }
        hash<string, AbstractDataField> new_fields = {};
        hash<string, hash<auto>> conv = {};
        hash<string, bool> renamed = {};
        list<hash<auto>> merged = ();
        foreach hash<auto> i in (tfields.pairIterator()) {
            *hash<RestSchemaFieldOverlayInfo> ov = ovl{i.key};
            if (!ov) {
                # a merged object that comes first can have published a property of this name
                if (exists new_fields{i.key}) {
                    throw "REST-SCHEMA-ACTION-ERROR", sprintf("merging a field of %s into it would produce two "
                        "properties named %y", ctx, i.key);
                }
                new_fields{i.key} = i.value;
                continue;
            }
            if (ov.ignore) {
                continue;
            }
            if (ov.merge) {
                mergeFieldUp(i.value, ov, i.key, ctx, \new_fields, \conv, \merged, location);
                continue;
            }
            string name = ov.name ?? i.key;
            if (exists new_fields{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("the overlay renames %s field %y to %y, which "
                    "collides with another field of the same type", ctx, i.key, name);
            }
            *hash<auto> fnode;
            new_fields{name} = applyFieldOverlay(i.value, ov, name, sprintf("%s field %y", ctx, i.key), \fnode,
                location + "/" + i.key);
            if (fnode) {
                conv{name} = fnode;
            }
            if (name != i.key) {
                renamed{i.key} = True;
            }
        }
        foreach string key in (keys ovl) {
            if (!tfields{key}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("overlay entry %y does not name a field of %s; "
                    "fields: %y", key, ctx, sort(keys tfields));
            }
        }
        if (renamed) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("the overlay renames nested %s field(s) %y; nested fields "
                "cannot be renamed, because the wire name would be lost", ctx, sort(keys renamed));
        }
        if (conv) {
            node.fields = conv;
        }
        if (merged) {
            node.merge = merged;
        }
        HashDataType rv = cast<HashDataType>(type).copyWithFields(new_fields);
        rv.setSchemaIdentity((type.getSchemaIdentity() ?? "") + "#overlay:" + location);
        return rv;
    }

    #! Publishes an object-valued field's properties beside it rather than inside it
    /** @param field the field to merge up
        @param ov the overlay for it
        @param key the field's name
        @param ctx a description of the enclosing type for error messages
        @param new_fields the enclosing type's fields, added to here
        @param conv the enclosing type's conversion tree, added to here
        @param merged the merges recorded on the enclosing type, added to here
        @param location the technical location of the enclosing type in the action; see applyTypeOverlay()

        @throw REST-SCHEMA-ACTION-ERROR the field is not an object, declares no properties, or one of them
        collides with a property the enclosing object already has

        @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::merge "merge"
    */
    private mergeFieldUp(AbstractDataField field, hash<RestSchemaFieldOverlayInfo> ov, string key, string ctx,
            reference<hash<string, AbstractDataField>> new_fields, reference<hash<string, hash<auto>>> conv,
            reference<list<hash<auto>>> merged, string location) {
        *hash<auto> fnode;
        AbstractDataField applied = applyFieldOverlay(field, ov - "merge", key,
            sprintf("%s field %y", ctx, key), \fnode, location + "/" + key);
        AbstractDataProviderType type = applied.getType();
        if (type.getBaseTypeCode() != NT_HASH) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot merge %s field %y into the object that "
                "contains it: it has type %y, which is not an object", ctx, key, type.getName());
        }
        *hash<string, AbstractDataField> mfields = type.getFields();
        if (!mfields) {
            throw "REST-SCHEMA-ACTION-ERROR", sprintf("cannot merge %s field %y into the object that "
                "contains it: it declares no properties", ctx, key);
        }
        foreach hash<auto> i in (mfields.pairIterator()) {
            if (exists new_fields{i.key}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("merging %s field %y into the object that "
                    "contains it would produce two properties named %y", ctx, key, i.key);
            }
            new_fields{i.key} = i.value;
        }
        # the merged properties sit at the enclosing level now, so any conversion declared for one of them
        # is re-keyed there too, and the tree stays a description of the shape it is applied to
        map conv{$1.key} = $1.value, (fnode.fields ?? {}).pairIterator();
        # the envelopes that were merged into this one stay with it: they are opened and closed inside it, where
        # their names cannot be taken for those of properties of the enclosing level
        hash<string, bool> names = map {$1: True}, keys mfields;
        merged += {
            "name": key,
            "fields": names,
            "merge": fnode.merge,
        };
    }

    #! Rebuilds a field with overridden descriptions and example value
    /** @param field the field to rebuild
        @param ov the overlay supplying the overrides
        @param codec_desc a description of any wire conversion, appended to the field description so that the
        difference between the presented value and the wire value is documented where it is read
        @param type_replaced whether the overlay replaces the field type
    */
    private QoreDataField rebuildField(AbstractDataField field, hash<RestSchemaFieldOverlayInfo> ov,
            *string codec_desc, *bool type_replaced) {
        hash<DataFieldInfo> fi = field.getLocalInfo();
        hash<auto!> h = {
            "name": field.getName(),
            "display_name": ov.display_name ?? fi.display_name,
            "type": field.getType(),
            "attr": fi.attr,
        };
        *string desc = ov.desc ?? fi.desc;
        if (codec_desc.val()) {
            desc = (desc.val() ? desc + "\n\n" : "") + "This value is " + codec_desc + ".";
        }
        if (desc.val()) {
            h.desc = desc;
        }
        if (ov.short_desc.val() || fi.short_desc.val()) {
            h.short_desc = ov.short_desc ?? fi.short_desc;
        }
        if (exists ov.example_value) {
            h.example_value = ov.example_value;
        } else if (!type_replaced && exists fi.example_value) {
            h.example_value = fi.example_value;
        }
        # a value the schema fixed for the wire form cannot be assigned to a type that replaced it, and
        # would be describing something the action no longer presents
        if (!type_replaced) {
            if (exists field.getDefaultValue()) {
                h.default_value = field.getDefaultValue();
            }
            if (exists fi.remote_default_value) {
                h.remote_default_value = fi.remote_default_value;
            }
            if (fi.allowed_values) {
                h.allowed_values = fi.allowed_values;
                h.allowed_values_creatable = fi.allowed_values_creatable;
            }
            if (fi.element_allowed_values) {
                h.element_allowed_values = fi.element_allowed_values;
                h.element_allowed_values_creatable = fi.element_allowed_values_creatable;
            }
        }
        return new QoreDataField(h);
    }

    #! Returns the request fields in presentation order
    private hash<string, AbstractDataField> orderFields(hash<string, AbstractDataField> fields) {
        if (!info.field_order) {
            return fields;
        }
        hash<string, AbstractDataField> rv = {};
        foreach string name in (info.field_order) {
            if (DataProvider::AbstractDataProvider::isEncodingInvalid(name) || !exists fields{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("\"field_order\" names option %s, which the action "
                    "does not have; options: %y", DataProvider::AbstractDataProvider::getErrorName(name), sort(keys fields));
            }
            if (exists rv{name}) {
                throw "REST-SCHEMA-ACTION-ERROR", sprintf("\"field_order\" names option %s more than once",
                    DataProvider::AbstractDataProvider::getErrorName(name));
            }
            rv{name} = fields{name};
        }
        map rv{$1.key} = $1.value, fields.pairIterator(), !exists rv{$1.key};
        return rv;
    }

    #! Returns @ref True if the field is required
    /** Requiredness reaches a derived field two ways: a mandatory type, and a \c "required" attribute set by
        the schema loader for object-valued and composed schemas.
    */
    private static bool fieldIsRequired(AbstractDataField field) {
        return field.getType().isMandatory() || (field.getAttributes().required ?? False);
    }

    #! Converts a value through an immutable operation conversion tree
    /** Used by schema actions and converted union types to retain the same wire contract.
        @param value the value to convert
        @param node the conversion tree constructed from field overlays
        @param to_wire convert to wire form when true, to action form otherwise
        @return the converted value
        @throw REST-SCHEMA-CODEC-ERROR a codec cannot convert the value
    */
    static auto convertValue(auto value, hash<auto> node, bool to_wire) {
        if (!exists value) {
            return value;
        }
        *hash<RestSchemaWireCodecInfo> codec = node.codec.typeCode() == NT_STRING
            ? RestSchemaActionCodecs::getCodecEx(node.codec) : node.codec;
        # a codec replaces the whole value, so nested conversions only make sense on the action-facing side:
        # convert children first when going out, and last when coming back
        if (!to_wire && codec) {
            value = codec.from_wire(value);
        }
        if (node.fields || node.merge) {
            switch (value.typeCode()) {
                case NT_HASH:
                    value = RestSchemaActionOperation::convertObject(value, node, to_wire);
                    break;
                case NT_LIST: {
                    # the overlay describes the element shape, so it applies to every element; the codec
                    # applied to the list itself must not be applied again to each of them
                    hash<auto> enode = node - "codec";
                    list<auto> converted = ();
                    foreach auto element in (value) {
                        converted += RestSchemaActionOperation::convertValue(element, enode, to_wire);
                    }
                    value = converted;
                    break;
                }
            }
        }
        if (to_wire && codec) {
            value = codec.to_wire(value);
        }
        return value;
    }

    #! Converts the properties of an object through a conversion tree in either direction
    /** A merged envelope is opened before the properties inside it are converted, and closed after they
        have been converted back, so the conversion tree always describes the shape it is applied to.
    */
    private static hash<auto> convertObject(hash<auto> value, hash<auto> node, bool to_wire) {
        # "auto!" because the converted values need not share a type with the ones they replace
        hash<auto!> rv = value;
        if (!to_wire && node.merge) {
            rv = RestSchemaActionOperation::openMerged(rv, node.merge);
        }
        foreach hash<auto> i in ((node.fields ?? {}).pairIterator()) {
            if (rv.hasKey(i.key)) {
                rv{i.key} = RestSchemaActionOperation::convertValue(rv{i.key}, i.value, to_wire);
            }
        }
        if (to_wire && node.merge) {
            rv = RestSchemaActionOperation::closeMerged(rv, node.merge);
        }
        return rv;
    }

    #! Lifts the properties of each merged envelope into the object that carries it
    /** All envelopes are taken out first, so that a property of one of them can have the name of another one.  The
        envelopes merged into an envelope are opened inside it.  A property that an envelope does not declare does not
        replace a value.
    */
    private static hash<auto> openMerged(hash<auto> value, list<hash<auto>> merged) {
        # "auto!" because the merged properties need not share a type with the ones already there
        hash<auto!> rv = value;
        hash<auto!> envelopes = {};
        foreach hash<auto> m in (merged) {
            envelopes{m.name} = remove rv{m.name};
        }
        foreach hash<auto> m in (merged) {
            auto inner = envelopes{m.name};
            if (inner.typeCode() != NT_HASH) {
                continue;
            }
            if (m.merge) {
                inner = RestSchemaActionOperation::openMerged(inner, m.merge);
            }
            map rv{$1.key} = $1.value, inner.pairIterator(), m.fields{$1.key} || !rv.hasKey($1.key);
        }
        return rv;
    }

    #! Puts the properties of each merged envelope back inside it
    /** The inverse of @ref openMerged().  Only the properties the envelope declares are moved back, so a
        value carrying something else keeps it where it is rather than having it swept into the envelope.
    */
    private static hash<auto> closeMerged(hash<auto> value, list<hash<auto>> merged) {
        hash<auto!> rv = value;
        # added after the properties of all envelopes have been taken out, as one can have the name of an envelope
        hash<auto!> envelopes = {};
        foreach hash<auto> m in (merged) {
            hash<auto!> inner = {};
            foreach string name in (keys m.fields) {
                if (rv.hasKey(name)) {
                    inner{name} = remove rv{name};
                }
            }
            if (inner) {
                envelopes{m.name} = m.merge ? RestSchemaActionOperation::closeMerged(inner, m.merge) : inner;
            }
        }
        return rv + envelopes;
    }
}
}
