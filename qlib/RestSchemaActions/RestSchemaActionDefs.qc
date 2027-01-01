# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaActionDefs.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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
/** @defgroup RestSchemaActionLocations REST Schema Action Transport Locations
    Identifies where a flattened action option belongs in the outgoing HTTP request.

    Every field in an action's request type carries one of these locations in its
    @ref RestSchemaActions::RestSchemaFlatFieldInfo "RestSchemaFlatFieldInfo" entry, which is what lets
    @ref RestSchemaActions::RestSchemaActionOperation::unflatten() "unflatten()" rebuild the transport
    request from a flat hash of user-supplied options.
*/
#/@{
#! Transport location: an OpenAPI path template variable
public const RSAL_PATH = "path";

#! Transport location: a URI query argument
public const RSAL_QUERY = "query";

#! Transport location: an HTTP header
public const RSAL_HEADER = "header";

#! Transport location: a property of an object-valued request body
public const RSAL_BODY = "body";

#! Transport location: nowhere - the option names the host the request is sent to
/** An option in this location is <b>not</b> sent: it names the object whose host the request goes to, and is
    consumed when that host is resolved.

    An API whose data plane is sharded per object usually does not describe the object in the operation at
    all - every one of Pinecone's 24 data-plane operations declares the index nowhere, because the index
    *is* the host - so the option cannot come from the schema and is synthesized from the action's
    @ref RestSchemaActions::RestSchemaActionInfo::host_from "host source" instead.  It is presented first,
    because nothing else about the request can be filled in sensibly before it.

    @see @ref RestSchemaActions::RestSchemaHostSourceInfo "RestSchemaHostSourceInfo"

    @since %RestSchemaActions 1.0
*/
public const RSAL_HOST = "host";

#! Transport location: the entire request body, which is not an object
/** Used when the request body schema is a scalar or an array, so that there are no properties to lift;
    the action then presents a single \c "body" option carrying the whole body.
*/
public const RSAL_BODY_ROOT = "body-root";

#! All valid transport locations
public const RestSchemaActionLocations = {
    RSAL_HOST: True,
    RSAL_PATH: True,
    RSAL_QUERY: True,
    RSAL_HEADER: True,
    RSAL_BODY: True,
    RSAL_BODY_ROOT: True,
};
#/@}

#! HTTP methods whose defined semantics are read-only
/** The comparison is performed against normalized protocol tokens, never action names or presentation text.
    Methods not listed here fail closed as potentially mutating.

    @since %RestSchemaActions 1.0
*/
public const RestSchemaReadOnlyHttpMethods = DataProviderReadOnlyHttpMethods;

#! Describes where one flattened action option belongs in the outgoing HTTP request
/** This is the reverse map that makes flattening lossless; it is the contract tested by
    @ref RestSchemaActions::RestSchemaActionOperation::flatten() "flatten()" /
    @ref RestSchemaActions::RestSchemaActionOperation::unflatten() "unflatten()" round-trip tests.
*/
public hashdecl RestSchemaFlatFieldInfo {
    #! The action-facing option name; unique within the action
    string name;

    #! The transport location
    /** @see @ref RestSchemaActionLocations
    */
    string loc;

    #! The name of the value in its transport location
    /** Differs from @ref name when the manifest renamed the field to resolve a collision or to improve
        the presentation.
    */
    string wire_name;

    #! The path to the enclosing object within the request body, for a value that is not at its top level
    /** Empty for an ordinary body property.  Set when the manifest lifted the action's options out of a
        fixed envelope, in which case it names the envelope levels the value sits at or beside.

        @see @ref RestSchemaActions::RestSchemaActionInfo::request_unwrap "request_unwrap"
    */
    *list<string> wire_path;

    #! The name of any wire codec applied to values of this field
    /** @see @ref RestSchemaActions::RestSchemaActionCodecs "RestSchemaActionCodecs"
    */
    *string codec;

    #! Names the value this option is a property of, when it is published in that value's place
    /** Such an option does not travel on its own: it is assembled into the named value, which is what the
        request carries.  @ref loc and @ref wire_name describe the property within that value rather than
        a location in the request.

        @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::lift "lift"
    */
    *string lift_into;
}

#! Wraps an option value that is already in wire form, so that its option's codec is not applied to it
/** A wire codec presents an option in a shape that is convenient to fill in on a form and converts that
    shape to what the API takes.  That is a <b>narrowing</b>: Klaviyo's \c filter argument accepts a whole
    filter expression, and the codec on it publishes four named fields, because those are the four the
    application it replaces offered.

    A record table needs the full argument.  It renders a search expression into the API's own query syntax,
    which means the value it produces is already exactly what the wire takes - and passing it through the
    codec a second time either mangles it or, in Klaviyo's case, converts it to @ref nothing and drops the
    filter, answering the search with the <b>unfiltered</b> collection and no error at all.

    Wrapping the value says so, and is the only thing that lets a table reuse the listing action the manifest
    already exports rather than declaring a second copy of the same path with the codec left off.

    @note This is not a way to bypass validation: the option must still be one the action declares, and it is
    checked as any other option is.  It says only that the value needs no conversion.

    @see @ref RestSchemaActions::RestSchemaRecordQueryInfo::option "RestSchemaRecordQueryInfo::option"

    @since RestSchemaActions 1.0
*/
public hashdecl RestSchemaRawValue {
    #! The value to place in the request unchanged
    auto value;
}

#! Describes a value whose properties are published as options in place of the value itself
/** The value is not an option, so it has no entry in
    @ref RestSchemaActions::RestSchemaActionOperation::getFlatMap() "the flat map"; everything needed to
    place it in the request is here instead.

    @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::lift "lift"
*/
public hashdecl RestSchemaLiftedValueInfo {
    #! The name identifying this value, which is the name the schema gives it
    string name;

    #! The transport location the assembled value travels in
    /** @see @ref RestSchemaActionLocations
    */
    string loc;

    #! The name of the assembled value in its transport location
    string wire_name;

    #! The path to the enclosing object within the request body, if the value is nested
    *list<string> wire_path;

    #! The conversion applied to the assembled value, if the overlay gave it a codec
    *hash<auto> conv;

    #! The published option names, keyed by the property name each one carries
    hash<string, string> options;
}

#! Describes a fixed value in the envelope a lifted request body is rebuilt into
/** @see @ref RestSchemaActions::RestSchemaActionInfo::request_unwrap "request_unwrap"
*/
public hashdecl RestSchemaRequestWrapValueInfo {
    #! The path within the envelope holding the value, empty for the body root
    list<string> path;

    #! The property name
    string name;

    #! The value, which is the only one the schema permits
    auto value;
}

#! Describes a value the request sends but the action does not ask for
/** @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::value_from "value_from"
*/
public hashdecl RestSchemaDerivedValueInfo {
    #! The action option this value follows
    string source;

    #! The transport location this value travels in
    /** @see @ref RestSchemaActionLocations
    */
    string loc;

    #! The name of this value in its transport location
    string wire_name;

    #! The path to the enclosing object within the request body, if the value is nested
    *list<string> wire_path;
}

#! Describes a bidirectional conversion between an action-facing value and its wire representation
/** A codec exists so that an action can present a semantically correct type - a %Qore
    @ref date "date", say - for a wire value that is something else, such as an integer count of
    seconds since the UNIX epoch, without the UX overlay having to carry executable code.

    @see @ref RestSchemaActions::RestSchemaActionCodecs "RestSchemaActionCodecs"
*/
public hashdecl RestSchemaWireCodecInfo {
    #! The unique codec name, as referenced from a field overlay
    string name;

    #! The action-facing type presented in place of the schema-derived type
    AbstractDataProviderType type;

    #! Converts an action-facing value to its wire representation
    /** Must return @ref nothing unchanged, so that an unset optional value stays unset.
    */
    code<auto(auto)> to_wire;

    #! Converts a wire value to its action-facing representation
    /** Must return @ref nothing unchanged, so that a value the service omitted stays unset.
    */
    code<auto(auto)> from_wire;

    #! A description of the conversion, used in generated field documentation
    *string desc;
}

#! A header the connection is expected to supply rather than the action
/** Produced for every header an overlay drops with
    @ref RestSchemaActions::RestSchemaFieldOverlayInfo::ignore "ignore", and used when the transport
    request is built.

    @see @ref RestSchemaActions::RestSchemaActionOperation::getConnectionHeaders() "getConnectionHeaders()"
*/
public hashdecl RestSchemaConnectionHeaderInfo {
    #! The header name, spelled as the schema spells it
    string wire_name;

    #! @ref True if the schema declares the header required
    /** A required header the connection does not send makes every call fail, so it is reported as the
        connection problem it is; an optional one is simply left out.
    */
    bool required = False;

    #! The connection option that supplies it, when the manifest names one
    *string connection_option;
}

#! A declarative UX override for a single field derived from a REST schema
/** Applied after the schema-derived request or response type has been flattened and before action options
    are generated, so that every override is visible to
    @ref DataProvider::DataProviderActionCatalog::getActionOptionFromFields() "getActionOptionFromFields()".

    An overlay expresses <b>presentation</b>: what a field is called, whether it is shown first, whether it
    offers a dropdown.  It must never be used to repair a schema - a missing or malformed reference belongs
    in a normalization step, and a valid construct %Qore cannot parse belongs in
    @ref openapi3intro "OpenApi3".
*/
public hashdecl RestSchemaFieldOverlayInfo {
    #! Drop the field from the action entirely
    /** Use for values the connection owns - an API key header, an account identifier fixed by the
        connection - which must never appear as an action option.
    */
    *bool ignore;

    #! The connection option that supplies an @ref ignore "ignored" header
    /** A header the connection owns is one the action cannot be asked for, so when the connection does
        not send it there is nothing in the action to point at: the schema rejects the request for a value
        the user never saw, fifteen frames down.  Naming the option that supplies it turns that into a
        sentence saying which connection option to set.

        Only meaningful together with @ref ignore on a header, and only used in that error.
    */
    *string connection_option;

    #! Rename the action-facing field
    /** The wire name is unchanged; the reverse map records the original.  This is how a collision between
        two transport locations is resolved.
    */
    *string name;

    #! Send this value, but take it from another option rather than asking for it
    /** Some APIs require the identity of the object being changed in <b>both</b> the URL and the request
        body: Confluence's page, blog post and task updates all declare a required \c id property beside
        the \c {id} path variable, and the two must always be equal.

        Presenting both would ask a user to type the same value twice and let them get it wrong; dropping
        the body one with @ref ignore would produce a request the API rejects.  Naming the option it
        follows resolves it: the field is not published as an option, and its wire value is copied from
        that option when the request is built.

        The named option must exist on the same action, which is checked when the action set is built.
    */
    *string value_from;

    #! The display name for the field
    *string display_name;

    #! The short description of the field in plain text
    *string short_desc;

    #! The description of the field with Markdown formatting
    *string desc;

    #! An example value for the field
    auto example_value;

    #! The default value for the field
    auto default_value;

    #! Static allowed values for the field
    /** They replace the schema's enumeration on the published field and may be narrower than it, never wider:
        unless @ref codec or @ref type replaces the schema-derived type, every value must be one that type
        accepts, or the action is refused with \c REST-SCHEMA-ACTION-ERROR.  An overlay of a union applies to
        every alternative that declares the field, so a value only one alternative accepts, such as the value of
        a discriminator, cannot be given here; such a value is labelled where its schema declares it, with
        @ref OpenApi3::SchemaObject::setEnumDisplayNames() "SchemaObject::setEnumDisplayNames()" or the
        \c x-enumNames extension.
    */
    *softlist<auto> allowed_values;

    #! Whether values outside @ref allowed_values may also be supplied
    *bool allowed_values_creatable;

    #! Static allowed values for the <b>elements</b> of a list-valued field
    /** A list field enumerates what each of its elements may be, not what the whole list may be, so a set of
        values restored onto one belongs here: @ref allowed_values on a list field describes whole values,
        which turns each entry into a one-element list and any real selection into a list of lists.

        This is the static counterpart of @ref element_ref_data, exactly as @ref allowed_values is of
        @ref ref_data.

        As for @ref allowed_values, every value must be one the schema-derived element type accepts.
    */
    *softlist<auto> element_allowed_values;

    #! Whether element values outside @ref element_allowed_values may also be supplied
    *bool element_allowed_values_creatable;

    #! Narrow the field to required
    /** Only narrowing is supported: an action may present a stricter contract than the API, but declaring a
        schema-required field optional would produce requests the server rejects, so it is an error.
    */
    *bool required;

    #! Show the field in the initial (unexpanded) action form
    *bool preselected;

    #! Mark the field as holding sensitive data
    *bool sensitive;

    #! Which entries of the field's hash value are sensitive, if the field is not sensitive as a whole
    /** @see @ref dataprovider_sensitive_entries

        @since RestSchemaActions 1.13
    */
    *hash<SensitiveEntriesInfo> sensitive_entries;

    #! Names the either/or groups this field participates in
    *softlist<string> required_groups;

    #! Names fields that may not be supplied together with this one
    *softlist<string> exclusive_with;

    #! The reference-data provider name supplying a dropdown for this field
    /** Resolved through @ref DataProvider::AbstractDataProvider::getSupportedReferenceData() "getSupportedReferenceData()"
        and @ref DataProvider::AbstractDataProvider::getReferenceDataImpl() "getReferenceDataImpl()"
    */
    *string ref_data;

    #! The reference-data provider name supplying a dropdown for elements of a list-valued field
    *string element_ref_data;

    #! Names fields whose values this field's presentation depends on
    *softlist<string> depends_on;

    #! Marks the field as one that other fields depend on
    *bool has_dependents;

    #! Declares that changing this field's value invalidates dependent fields
    auto on_change;

    #! A regular expression the value must match
    *string validation_regex;

    #! A description in plain words of the values that @ref validation_regex accepts
    /** Written to complete "Must be ...", for example \c "a two-letter language code, such as en"; it becomes the
        option's @ref DataProvider::ActionOptionBaseInfo::validation_regex_desc "validation_regex_desc"
    */
    *string validation_regex_desc;

    #! An explicit UI type hint
    *string ui_type;

    #! Allow a value to be entered by hand as well as chosen from @ref ref_data
    /** A dropdown is an aid, not a constraint: a workflow usually chains an identifier out of a previous
        step's output, and a credential scoped narrowly enough may not be able to list the values at all.
        Set this so that such a field is still usable.
    */
    *bool supports_custom_values;

    #! The name of a registered wire codec to apply to this field
    /** Replaces the schema-derived type with the codec's action-facing type and converts values in both
        directions.

        @see @ref RestSchemaActions::RestSchemaActionCodecs "RestSchemaActionCodecs"
    */
    *string codec;

    #! An explicit replacement for the schema-derived type
    /** Use for semantic string types such as
        @ref DataProvider::AbstractDataProviderTypeMap "AbstractDataProviderTypeMap.\"*uri\"".  A type
        override changes only how the value is presented and validated; it does not convert the value, so
        use @ref codec when the wire representation differs.
    */
    *AbstractDataProviderType type;

    #! Publish this object-valued field's properties as options in place of the field itself
    /** Flattening removes transport groupings and stops there, because a body property that is itself an
        object is usually a domain object worth supplying whole.  Some are not: an API that carries a
        postal address as a nested \c location object, or that accepts a compound query argument, is using
        the object as a grouping, and publishing it whole asks a user to build a hash by hand.

        Setting this publishes the object's properties as options of the action instead, and the object is
        assembled back from them when the request is built.  A property that collides with an option the
        action already has is reported, as any other collision is.

        Applied <b>after</b> @ref codec and @ref type, so a field whose wire form is not an object at all -
        a compound value the API spells as a single string, say - can be presented as a structured type by
        a codec and then lifted into individual options by this.

        @note Only the named field's own properties are lifted; a property that is itself an object stays
        one.  Use the nested overlay in @ref fields to reach into it.
    */
    *bool lift;

    #! Merge this object-valued field's properties into the object that contains it
    /** The response-side counterpart of @ref lift.  A vendor that wraps every resource in an envelope
        returns the thing itself one level down - JSON:API answers
        @code{.unparsed}
{"id": "01H…", "type": "profile", "attributes": {"email": …, "first_name": …}}
        @endcode
        - so a workflow reading an e-mail address has to know that \c attributes exists at all.

        Setting this publishes those properties beside \c id and \c type instead, and the value is
        reassembled when a request carries the same shape, so the conversion is reversible in both
        directions.  A property that collides with one the enclosing object already has is reported.
        An object inside the merged one can be merged as well, with an overlay for it in @ref fields.

        Use it through @ref RestSchemaActions::RestSchemaActionInfo::response_fields "response_fields",
        including nested inside a list of records - the element type is what a collection's overlay
        applies to.
    */
    *bool merge;

    #! Raw field attributes merged after every other override
    *hash<auto> attr;

    #! Overrides for fields nested inside this field's type
    /** Overriding a nested field rewrites only that field; the rest of the derived type is preserved.

        A <b>union</b> - a body a vendor describes as one object per kind, discriminated on a property - is
        overlaid one alternative at a time: an entry belongs to every alternative that declares that field
        and to no others, so marking a webhook subscription's signing secret sensitive leaves an email
        subscription untouched.  An entry no alternative declares is an error, exactly as it is for an
        object.  Only presentation and the field's type may be changed there: a wire codec is recorded per
        field name and the same name could need a different conversion in each alternative, so a codec on a
        union alternative is refused.
    */
    *hash<string, hash<RestSchemaFieldOverlayInfo>> fields;
}

#! Describes one operation exported from a REST schema as an application action
/** The manifest is the application's own list of what it exports.  It exists so that action identity is
    <b>stable</b>: an OpenAPI \c operationId may be used to locate an operation and is checked for drift, but it
    is never the source of persistent identity, because an upstream rename must be reported rather than
    silently rename an action that existing workflows call.

    It also makes additions deliberate - an endpoint that appears in an updated schema does not become a
    public action until somebody adds it here.
*/
public hashdecl RestSchemaActionInfo {
    #! The stable action ID; unique within the application
    string action;

    #! The HTTP method
    string method;

    #! Whether the action changes state, where its HTTP method does not say it (qore#7454)
    /** Unset, an action is read-only when its method is \c GET, \c HEAD, \c OPTIONS or \c TRACE and changes state
        otherwise (see @ref DataProvider::DataProviderActionInfo "DataProviderActionInfo" \c mutates_state).  Set it
        to @ref False for an operation with another method that only reads or computes - a search, a query, a
        validation, an inference that stores nothing - as its documentation shows, never because of its name or
        method alone; set it to @ref True for one that changes state although its method is read-only.
    */
    *bool mutates_state;

    #! Option conditions copied to @ref DataProvider::DataProviderActionBaseInfo::read_only_options
    *list<hash<DataProvider::DataProviderReadOnlyOption>> read_only_options;

    #! The OpenAPI path template, including any \c {variable} placeholders
    string path;

    #! The \c operationId the schema is expected to declare for this operation
    /** Checked when the operation is resolved and reported as drift when it changes; never used as action
        identity.
    */
    *string operation_id;

    #! Names the action this one is a deliberately narrowed variant of
    /** An operation may normally be exported only once, so that a copy-and-paste slip in the manifest is
        caught rather than producing two actions nobody meant to have.  Setting this declares the exception:
        a second action on the same operation whose overlay narrows it to one job - an "archive" action that
        is an update with the status fixed, say - where the general action remains available for everything
        else.

        The named action must be in the same manifest and must resolve to the same method and path, so that
        the marker cannot be used to wave through an unrelated duplicate.
    */
    *string variant_of;

    #! The action display name
    string display_name;

    #! The action short description in plain text
    string short_desc;

    #! The action description with Markdown formatting
    string desc;

    #! The action groups within the application
    *softlist<string> groups;

    #! The order in which options are presented
    /** Fields named here come first, in this order; any remaining fields follow in derived order.  Naming a
        field that the action does not have is an error, so that a rename upstream cannot silently drop the
        intended ordering.
    */
    *softlist<string> field_order;

    #! Request field overrides, keyed by derived (pre-rename) field name
    *hash<string, hash<RestSchemaFieldOverlayInfo>> fields;

    #! Response field overrides, keyed by field name in the success response body
    *hash<string, hash<RestSchemaFieldOverlayInfo>> response_fields;

    #! Lift the properties of an object-valued request body to the top level of the action request
    /** Set to @ref False for an operation whose body is a meaningful domain object that should be supplied
        as a whole.
    */
    bool flatten_body = True;

    #! The HTTP status code of the response to publish as the action output type
    /** Required only when the operation declares more than one success response with a body, in which case
        the output contract is ambiguous and registration fails without it.
    */
    *string response_code;

    #! The declared response media type selected by this action
    /** Use when an action deliberately selects one representation, such as a complete JSON response from an
        operation that also declares streamed events. The selected schema supplies the output contract and
        the request sends the corresponding \c Accept header. Omit to publish all declared representations.

        A sequence of JSON records, one per line (\c application/x-ndjson), is read as a complete response and
        published as the list of its records, each of the type that the schema declares; @ref response_fields
        apply to each record, and @ref response_unwrap cannot be given.
    */
    *string response_content_type;

    #! Publish the HTTP status, headers, and typed body together
    /** Useful for accepted asynchronous jobs whose identifier is returned in a response header,
        including responses with no body. The default continues to publish only the response body.
        Response unwrapping and codecs apply to the envelope's body member.
    */
    bool response_envelope = False;

    #! A path of field names to unwrap from the success response body
    /** Publishes a value nested inside the response body as the action output.  Use only when the enclosing
        object carries nothing a caller needs.
    */
    *softlist<string> response_unwrap;

    #! A path of field names to lift the request body's options out of
    /** The mirror of @ref response_unwrap, for the request.  @ref flatten_body lifts the properties of an
        object body to the top level of the action, which is the right depth for an API whose body *is* the
        object being sent.  It is the wrong depth for one that wraps every body in a fixed envelope: a
        JSON:API vendor sends
        @code{.unparsed}
{"data": {"type": "profile", "attributes": {"email": ..., "first_name": ...}}}
        @endcode
        and lifting one level yields a single \c "data" option with everything meaningful two levels inside
        it.  Naming <tt>(&quot;data&quot;</tt>, "attributes") here lifts the *attributes* instead, so the action offers
        \c email and \c first_name, and the envelope is rebuilt when the request is sent.

        A property the schema declares <b>required</b> with exactly one permitted value - JSON:API's \c type
        discriminator is always this - is filled in automatically wherever it appears in the envelope,
        because there is nothing for a caller to choose.

        Every other property of the envelope <b>is published as an option</b>, at the level it belongs to,
        so that nothing the API accepts is lost by lifting: JSON:API spells the identity of the object
        being changed as \c data.id beside the attributes, and an update that could not send it would be
        unusable.  Such an option is addressed in the overlay by its path within the body
        (\c "body.data.id"), which is also how it is renamed when it collides with a path variable of the
        same name - and a required one that must simply repeat a path variable is best given
        @ref RestSchemaActions::RestSchemaFieldOverlayInfo::value_from "value_from" naming it.

        This changes only which options the action publishes; the request contract is unchanged.
    */
    *softlist<string> request_unwrap;

    #! Names the host source supplying the host this action's requests are sent to
    /** Nearly every action sends to the connection's own host, and leaving this unset is what says so.

        Set it for an operation whose host is a function of the request rather than of the connection -
        Pinecone's data plane is sharded per index, and its own description declares the data-plane server
        as the template \c "https://{index_host}" - and the named
        @ref RestSchemaActions::RestSchemaHostSourceInfo "host source" says which action resolves the host
        and which option carries the lookup key.

        The named host source must be declared by this action set or one of its peers, and this action must
        declare the option the host source takes its key from; both are checked when the action set is
        built.

        @see @ref RestSchemaActions::RestSchemaHostSourceInfo "RestSchemaHostSourceInfo"
    */
    *string host_from;

    #! Free-form metadata attached to the generated action
    *hash<auto> metadata;
}

# private function
# returns True if an error ended the work of the thread, or belongs to the thread that got it, and so says nothing about
# the value or the schema that was read
#
# Such an error is raised unchanged: DataProviderActionCatalog runs a lazy registration that ended with it again for the
# next reader, but keeps any other error.  The codes are those of its TransientFailures; an exception can have any value
# as its code
bool sub is_reader_failure(auto err) {
    if (type(err) != Type::String) {
        return False;
    }
    switch (err) {
        case "SANDBOX-ERROR":
        case "INVALID-FUNCTION-ACCESS":
        case "SHARED-INIT-CYCLE":
        case "SANDBOX-REGISTRATION-BUSY":
            return True;
    }
    return AbstractDataProviderType::isCheckEnded(err);
}

#! The request type of an action and what its options are converted to the transport request with
/** Built as a whole, at construction or on first use, by
    @ref RestSchemaActions::RestSchemaActionOperation "RestSchemaActionOperation"

    @see @ref RestSchemaActions::RestSchemaActionSetOptionInfo::lazy_request_types "lazy_request_types"

    @since RestSchemaActions 1.21
*/
public hashdecl RestSchemaRequestValues {
    #! The flattened request type with the overlay applied; @ref nothing if the action takes no input
    *AbstractDataProviderType type;

    #! The reverse map from action option name to transport location
    hash<string, hash<RestSchemaFlatFieldInfo>> flat_map = {};

    #! Request value conversion tree, keyed by action option name
    hash<string, hash<auto>> request_conv = {};

    #! Values sent but not asked for, each following another option
    /** @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::value_from "value_from"
    */
    list<hash<RestSchemaDerivedValueInfo>> derived_values = ();

    #! The envelope the body options are rebuilt into, if the manifest lifted them out of one
    /** @see @ref RestSchemaActions::RestSchemaActionInfo::request_unwrap "request_unwrap"
    */
    *list<string> request_wrap;

    #! The fixed values that envelope carries beside the lifted body
    list<hash<RestSchemaRequestWrapValueInfo>> request_wrap_fixed = ();

    #! The operation declares a <b>required</b> object body whose properties were flattened into options
    /** An operation can declare a required body every property of which is optional, and then the
        minimal valid request carries an empty object rather than no body at all: Pinecone's index
        statistics take an optional metadata filter and nothing else, so the ordinary call - "how
        many records are in this index" - supplies no option and must still send \c {}.

        Sending nothing there fails the schema's own request validation before the request is made,
        which reads as the action being broken.  An <b>optional</b> body is unaffected and still sends
        nothing when nothing is supplied.
    */
    bool body_required_object = False;

    #! Values assembled from options published in their place
    /** @see @ref RestSchemaActions::RestSchemaFieldOverlayInfo::lift "lift"
    */
    list<hash<RestSchemaLiftedValueInfo>> lifted_values = ();

    #! Header values dropped by the overlay, which the connection is expected to supply
    /** An ignored header is one the connection owns - an API key, the tenant a Xero connection works
        in - so the action must not ask for it, and the request must still carry it.  These are
        filled in from the REST client's own default headers when the request is built, and a
        required one the connection does not send is reported as the connection problem it is.
    */
    list<hash<RestSchemaConnectionHeaderInfo>> connection_headers = ();

    #! The published name of the synthesized host key option, if this action has one
    /** Not the same as @ref RestSchemaActions::RestSchemaHostSourceInfo::key_option "key_option" when
        an overlay renamed it, which is what the request carries.
    */
    *string host_key_option;
}

#! The declarations of an action set that name options of one action
/** The action checks them when it has its options, at construction or on first use; see
    @ref RestSchemaActions::RestSchemaActionOperation::checkDeclarations() "checkDeclarations()"

    @since RestSchemaActions 1.21
*/
public hashdecl RestSchemaActionDeclarationInfo {
    #! The reference data that the action lists
    list<hash<RestSchemaReferenceDataInfo>> listings = ();

    #! The host sources that the action resolves
    list<hash<RestSchemaHostSourceInfo>> host_sources = ();

    #! All reference data that an overlay of the action can name, keyed by reference data name
    hash<string, hash<RestSchemaReferenceDataInfo>> reference_data = {};
}
}
