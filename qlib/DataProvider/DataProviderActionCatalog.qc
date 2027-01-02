# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProviderActionCatalog.qc provides the DataProvider catalog API

/* DataProviderActionCatalog.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Where an app or action processes customer data (issue #6736)
/** Every field is optional; a missing field means unknown.  An action's value of a field overrides its app's (see
    @ref DataProviderActionCatalog::getActionProcessing()).

    @since %DataProvider 3.12
*/
public hashdecl DataProviderProcessingInfo {
    #! Whether customer data leaves to an external vendor; one of @ref DataProviderProcessingLocalityValues
    *string locality;

    #! The identity of the vendor that receives the data when \c locality is \c "external" (for example its domain)
    *string external_recipient;
}

#! How the use of an app or action is billed (issue #6736)
/** Every field is optional; a missing field means unknown.  An action's value of a field overrides its app's (see
    @ref DataProviderActionCatalog::getActionBilling()).  Rate amounts are deliberately not part of the metadata:
    public prices change without notice, and \c source points to the vendor's terms instead.

    @since %DataProvider 3.12
*/
public hashdecl DataProviderBillingInfo {
    #! The billing model; one of @ref DataProviderBillingModelValues
    *string model;

    #! The unit that is billed; one of @ref DataProviderBillingUnitValues
    *string unit;

    #! A URL or document reference for the terms
    *string source;

    #! The date from which the information is known to apply
    *date effective_date;
}

#! The allowed values of @ref DataProviderProcessingInfo::locality
/** @since %DataProvider 3.12
*/
public const DataProviderProcessingLocalityValues = (
    <AllowedValueInfo>{
        "value": "local",
        "display_name": "Local",
        "short_desc": "Customer data is processed locally and is not sent to an external vendor",
        "desc": "Customer data is processed locally and is not sent to an external vendor",
    },
    <AllowedValueInfo>{
        "value": "external",
        "display_name": "External",
        "short_desc": "Customer data is sent to an external vendor for processing",
        "desc": "Customer data is sent to an external vendor for processing; `external_recipient` identifies the "
            "vendor",
    },
);

#! The allowed values of @ref DataProviderBillingInfo::model
/** @since %DataProvider 3.12
*/
public const DataProviderBillingModelValues = (
    <AllowedValueInfo>{
        "value": "included",
        "display_name": "Included",
        "short_desc": "Use is not billed separately",
        "desc": "Use is not billed separately from the product or connection",
    },
    <AllowedValueInfo>{
        "value": "metered",
        "display_name": "Metered",
        "short_desc": "Use is billed per unit",
        "desc": "Use is billed per unit (see `unit`)",
    },
    <AllowedValueInfo>{
        "value": "subscription",
        "display_name": "Subscription",
        "short_desc": "Use is covered by a subscription",
        "desc": "Use is covered by a subscription with the vendor",
    },
    <AllowedValueInfo>{
        "value": "contract",
        "display_name": "Contract",
        "short_desc": "Use is billed according to a contract",
        "desc": "Use is billed according to an individual contract with the vendor",
    },
    <AllowedValueInfo>{
        "value": "unknown",
        "display_name": "Unknown",
        "short_desc": "The billing model is not known",
        "desc": "The billing model is explicitly not known",
    },
);

#! The allowed values of @ref DataProviderBillingInfo::unit
/** @since %DataProvider 3.12
*/
public const DataProviderBillingUnitValues = (
    <AllowedValueInfo>{
        "value": "request",
        "display_name": "Request",
        "short_desc": "Each request (API call) is billed",
        "desc": "Each request (API call) is billed",
    },
    <AllowedValueInfo>{
        "value": "page",
        "display_name": "Page",
        "short_desc": "Each page processed is billed",
        "desc": "Each page processed is billed",
    },
    <AllowedValueInfo>{
        "value": "document",
        "display_name": "Document",
        "short_desc": "Each document processed is billed",
        "desc": "Each document processed is billed",
    },
    <AllowedValueInfo>{
        "value": "conversion",
        "display_name": "Conversion",
        "short_desc": "Each conversion is billed",
        "desc": "Each conversion is billed",
    },
    <AllowedValueInfo>{
        "value": "record",
        "display_name": "Record",
        "short_desc": "Each record processed is billed",
        "desc": "Each record processed is billed",
    },
    <AllowedValueInfo>{
        "value": "character",
        "display_name": "Character",
        "short_desc": "Each character processed is billed",
        "desc": "Each character processed is billed",
    },
    <AllowedValueInfo>{
        "value": "token",
        "display_name": "Token",
        "short_desc": "Each token processed is billed",
        "desc": "Each token processed is billed",
    },
    <AllowedValueInfo>{
        "value": "mb",
        "display_name": "Megabyte",
        "short_desc": "Each megabyte of data is billed",
        "desc": "Each megabyte of data is billed",
    },
    <AllowedValueInfo>{
        "value": "gb",
        "display_name": "Gigabyte",
        "short_desc": "Each gigabyte of data is billed",
        "desc": "Each gigabyte of data is billed",
    },
    <AllowedValueInfo>{
        "value": "second",
        "display_name": "Second",
        "short_desc": "Each second of processing is billed",
        "desc": "Each second of processing is billed",
    },
    <AllowedValueInfo>{
        "value": "minute",
        "display_name": "Minute",
        "short_desc": "Each minute of processing is billed",
        "desc": "Each minute of processing is billed",
    },
    <AllowedValueInfo>{
        "value": "credit",
        "display_name": "Credit",
        "short_desc": "Use is billed in vendor credits",
        "desc": "Use is billed in vendor credits",
    },
);

#! Application information hash
/** Note that action paths are relative from the data provider created from the connection and optionally the subtype

    If both \c scheme and \c action.cls are missing, it implies that the data provider will be implicitly provided by
    the context where the action is used
*/
public hashdecl DataProviderAppInfo {
    #! Unique application name
    /** This technical name should have no spaces and be in camel case or all caps by convention
    */
    string name;

    #! The display name for the application
    string display_name;

    #! A short description for the app, plain text formatting
    string short_desc;

    #! Description of the application with markdown formatting
    string desc;

    #! Optional native i18n catalog domain for localized app and action presentation
    /** When omitted, @ref DataProviderPresentation::defaultCatalogDomain() derives a stable domain from \c name.
        The catalog changes presentation fields only; \c name and action identifiers remain exact technical
        identities.

        @since %DataProvider 3.7
    */
    *string presentation_catalog_domain;

    #! BCP 47 locale of the producer-owned presentation strings
    /** Omit this field when the producer language is unknown; consumers must then treat the source presentation as
        opaque instead of assuming a language.

        @since %DataProvider 3.7
    */
    *string presentation_source_locale;

    #! Any legal text, links, copyright notice(s), or disclaimer(s) related to the use of the app; markdown supported
    string legal;

    #! The application groups, if any
    *softlist<string> groups;

    #! Connection scheme for the application
    /** This is the connection scheme for the \c ConnectionProvider module and indicates that the given connection
        type produces a data provider which will be the base data provider for application actions
    */
    *string scheme;

    #! The application logo
    /** Must be an SVG or PNG; all logos must be square, and PNG must be 200x200 px
    */
    data logo;

    #! The logo file name
    string logo_file_name;

    #! The mime type for \c logo
    /** Must be one of:
        - SVG: \c image/svg+xml
        - PNG: \c image/png
    */
    string logo_mime_type;

    #! If the apps supports event actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_events = False;

    #! If the apps supports API actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_apis = False;

    #! If the apps supports message actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_messages = False;

    #! If the apps supports find actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_find = False;

    #! If the apps supports find_single actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_find_single = False;

    #! If the apps supports create actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_create = False;

    #! If the apps supports upsert actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_upsert = False;

    #! If the apps supports update actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_update = False;

    #! If the apps supports delete actions
    /** This attribute is filled automatically when actions are registered
    */
    bool supports_delete = False;

    #! If the app supports pipeline processor actions
    /** This attribute is filled automatically when actions are registered

        @since %DataProvider 3.3
    */
    bool supports_pipeline_processors = False;

    #! Was the application added dynamically?
    bool dynamic = False;

    #! Should this app be hidden in the front end?
    bool hidden = False;

    #! User-defined info about the app
    /** Since DataProvider 3.41, \c removed_actions can map former action names to migration messages for
        throwing lookups. These names do not appear in the action catalog.
    */
    *hash<auto> info;

    #! Where the app processes customer data, if known; an action's value of a field overrides it
    /** @since %DataProvider 3.12
    */
    *hash<DataProviderProcessingInfo> processing;

    #! How the use of the app is billed, if known; an action's value of a field overrides it
    /** @since %DataProvider 3.12
    */
    *hash<DataProviderBillingInfo> billing;

    #! Per-app connection options override
    /** When set, these options are used instead of @c ConnectionSchemeInfo.options for connection
        creation forms. This allows multiple apps to share the same connection scheme (e.g. @c "db")
        while presenting different form fields.

        @since %DataProvider 3.3
    */
    *hash<string, hash<ConnectionProvider::ConnectionOptionInfo>> connection_options;

    #! Per-app auto_url override
    /** When @ref True, the connection URL is generated automatically from options and the URL
        field is not shown in the connection creation form, regardless of the scheme's auto_url setting.

        @since %DataProvider 3.3
    */
    *bool auto_url;

    #! Disables the framework-injected generic "Make an API call" action for this app
    /** When @ref False (or unset, the default), the framework automatically registers a <tt>make-api-call</tt>
        DPAT_API action for every app whose connection scheme is REST-derived (the scheme's
        @c cls inherits @c RestClient::RestConnection). The action accepts arbitrary
        method/path/query/headers/body input and dispatches the request through the connection's
        authenticated REST client.

        Set this to @ref True for REST apps that should @em not expose the generic call action — for
        example apps that already provide an equivalent canonical action (e.g. GenericRest's own
        @c /call), or compliance-sensitive integrations where the framework's generic surface is
        undesirable.

        @note Non-REST apps (Db, FTP, WebSocket, MongoDB, Redis, Memcached, SSE, Filesystem, etc.) do
        @em not need this flag — they are automatically excluded by the positive REST predicate.

        @since %DataProvider 3.5
    */
    *bool disable_generic_api_call;

    #! The app does network or filesystem I/O that the %Qore sandbox does not see
    /** Set this to @ref True for an app whose actions open connections or files outside %Qore's own I/O: in Java
        code called through the \c jni module, in Python or JavaScript code, or in a native client library that
        connects or opens files itself.  The filesystem and network policy of a sandbox
        (@ref Qore::SandboxManager "SandboxManager") is enforced only for the I/O that goes through %Qore, so such
        I/O is not checked unless the app checks it itself (see "I/O That Qore Does Not See" in the %Qore sandboxing
        documentation).

        A sandboxed caller cannot use an app with this flag set unless the app also sets
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware"; see
        @ref DataProvider::DataProviderActionCatalog::checkSandboxAccess()
        "DataProviderActionCatalog::checkSandboxAccess()" and @ref dataprovider_external_io.

        @since %DataProvider 3.12
    */
    *bool external_io;

    #! The app checks all of its external I/O against the policy of its caller's sandbox
    /** Set this to @ref True only for an app whose external I/O has been audited to check every network destination
        and every path against the filesystem and network policy of the caller's sandbox before using it; for Java
        code this is done with the \c jni module's \c org.qore.jni.QoreSandbox class, following the audit rules in
        \c design/module-sandboxing-audit-guide.md.  It allows sandboxed callers to use an app with
        @ref DataProvider::DataProviderAppInfo::external_io "external_io" set; it has no effect on an app without it.

        @since %DataProvider 3.12
    */
    *bool sandbox_aware;
}

#! Data Provider Action Type Codes
/** Each action implements only one type, so these codes do not make up a bitfield

    @since %DataProvider 3.3 converted from individual constants to an enum
*/
public enum DataProviderActionType {
    #! Wait for an event
    DPAT_EVENT = 1,
    #! Make an API call
    DPAT_API = 2,
    #! Send a message
    DPAT_SEND_MESSAGE = 3,
    #! Find all matching records
    DPAT_FIND = 4,
    #! Find a single record
    DPAT_FIND_SINGLE = 5,
    #! Create a record
    DPAT_CREATE = 6,
    #! Upsert a record
    DPAT_UPSERT = 7,
    #! Update a record
    DPAT_UPDATE = 8,
    #! Delete a record
    DPAT_DELETE = 9,
    #! Pipeline processor
    DPAT_PIPELINE_PROCESSOR = 10
}

#! UI option view modes
/** Determines the default view for the option in the front end

    @since %DataProvider 3.3
*/
public enum UiOptionView {
    #! Template view
    Template = "template",
    #! Expression view
    Expression = "expression",
}

#! Maps string values to UiOptionView enum values for deserialization
/** @since DataProvider 3.3
*/
public const hash<auto> UiOptionViewMap = {
    "template": UiOptionView::Template,
    "expression": UiOptionView::Expression,
};

#! Maps DPAT_* action type codes to app action flags
public const hash<string, string> ActionCodeFlagMap = {
    DPAT_EVENT: "supports_events",
    DPAT_API: "supports_apis",
    DPAT_SEND_MESSAGE: "supports_messages",
    DPAT_FIND: "supports_find",
    DPAT_FIND_SINGLE: "supports_find_single",
    DPAT_CREATE: "supports_create",
    DPAT_UPSERT: "supports_upsert",
    DPAT_UPDATE: "supports_update",
    DPAT_DELETE: "supports_delete",
    DPAT_PIPELINE_PROCESSOR: "supports_pipeline_processors",
};

#! List of app action flags
public const AppActionFlags = ActionCodeFlagMap.values();

#! HTTP methods whose protocol semantics establish that an action is read-only
/** Comparisons must use normalized protocol tokens.  Action names, descriptions, and translated presentation text
    are never evidence of mutation behavior.  Methods not listed here fail closed as potentially mutating.

    @since %DataProvider 3.7
*/
public const hash<string, bool> DataProviderReadOnlyHttpMethods = {
    "GET": True,
    "HEAD": True,
    "OPTIONS": True,
    "TRACE": True,
};

#! Maps DPAT_* action type codes to a data provider attribute string
public const hash<string, string> ActionAttrMap = {
    DPAT_EVENT: "supports_observable",
    DPAT_API: "supports_request",
    DPAT_SEND_MESSAGE: "supports_messages",
    DPAT_FIND: "supports_read",
    DPAT_FIND_SINGLE: "supports_read",
    DPAT_CREATE: "supports_create",
    DPAT_UPSERT: "supports_upsert",
    DPAT_UPDATE: "supports_update",
    DPAT_DELETE: "supports_delete",
    DPAT_PIPELINE_PROCESSOR: "supports_pipeline_processor",
};

#! Maps DPAT_* action type codes to a user-friendly name
public const hash<string, string> ActionNameMap = {
    DPAT_EVENT: "EVENT",
    DPAT_API: "API",
    DPAT_SEND_MESSAGE: "MESSAGE",
    DPAT_FIND: "FIND",
    DPAT_FIND_SINGLE: "FIND_SINGLE",
    DPAT_CREATE: "CREATE",
    DPAT_UPSERT: "UPSERT",
    DPAT_UPDATE: "UPDATE",
    DPAT_DELETE: "DELETE",
    DPAT_PIPELINE_PROCESSOR: "PIPELINE_PROCESSOR",
};

#! Set of actions that support search expressions
public const hash<string, bool> ActionsWithSearch = {
    DPAT_FIND: True,
    DPAT_FIND_SINGLE: True,
    DPAT_UPDATE: True,
    DPAT_DELETE: True,
};

#! Data provider action option definition without its type
/** @see
    - @ref ActionOptionInfo for a registered action option with its type
    - @ref IndexedActionOptionInfo for an action option from the data provider index with its type description

    @since %DataProvider 3.8
*/
public hashdecl ActionOptionBaseInfo inherits BaseOptionInfo {
    #! The group names for the option, if any
    *softlist<string> groups;

    #! Is the option part of a required group?
    /** A required group is a group of options of which at least one must be set
    */
    *softlist<string> required_groups;

    #! Is the option exclusive with other options?
    *softlist<string> exclusive_with;

    #! An optional regex pattern for validating string values
    *string validation_regex;

    #! An optional description in plain words of the values that @ref validation_regex accepts
    /** Written to complete "Must be ...", so that a user interface can say why it refuses a value instead of saying
        that the value does not match the pattern, for example \c "a two-letter language code, such as en"; it
        describes the pattern only, and is not used for validation

        @since %DataProvider 3.11
    */
    *string validation_regex_desc;

    #! A tag allowing allowed values to be returned dynamically as reference data
    /** The value is the name of the reference data; if allowed_values are not present, calls will be made to
        @ref DataProvider::AbstractDataProvider::getReferenceData() "AbstractDataProvider::getReferenceData()"
        in the available DataProvider when resolving application actions if this attribute is set
    */
    *string ref_data;

    #! A tag allowing element allowed values to be returned dynamically as element reference data
    /** The value is the name of the element reference data; if allowed_values are not present, calls will be made to
        @ref DataProvider::AbstractDataProvider::getElementReferenceData() "AbstractDataProvider::getElementReferenceData()"
        in the available DataProvider when resolving application actions if this attribute is set
    */
    *string element_ref_data;

    #! A tag allowing the default value to be returned dynamically as reference data
    /** The value is the name of the reference data; if allowed_values are not present, calls will be made to
        @ref DataProvider::AbstractDataProvider::getReferenceDataValue() "AbstractDataProvider::getReferenceDataValue()"
        in the available DataProvider when resolving application actions if this attribute is set
    */
    *string default_ref_data;

    #! A tag allowing the type of the option to be retrieved at runtime
    *string dynamic_type;

    #! Does this option support templates?
    bool supports_templates = True;

    #! Does this option support literal values?
    bool supports_custom_values = True;

    #! Does this option support expressions?
    bool supports_expressions = True;

    #! Option location for record-based data providers and data providers provided by a class
    /** values:
        - \c where: in the where clause
        - \c options: in the options argument
        - \c set: in the set argument for update statements
        - \c constructor: option to be used in the class constructor
    */
    *string loc;

    #! Does the value of this option determine the structure of other options?
    bool structural_determinate;

    #! The default view for the option in the front end
    /** @since DataProvider 3.3
    */
    *enum<UiOptionView> default_view;
}

#! Data provider action option definition
public hashdecl ActionOptionInfo inherits ActionOptionBaseInfo {
    #! Data type of the option
    AbstractDataProviderType type;
}

#! Data provider action option definition from the data provider index
/** The option's type is described by plain data, so reading it never requires the provider module that defines
    the type.  A type object can be created from the description with
    @ref AbstractDataProviderType::get() "AbstractDataProviderType::get()", which returns a type
    with the described structure and constraints but not any custom behavior of the original type's class; the
    exact type is available from the registered action.

    @since %DataProvider 3.8
*/
public hashdecl IndexedActionOptionInfo inherits ActionOptionBaseInfo {
    #! Description of the data type of the option
    hash<DataTypeInfo> type_info;
}

#! DataProvider path var info
public hashdecl DataProviderPathVarInfo inherits DisplayDescInfo {
    #! An optional example value for the option
    *string example_value;
}

/** @defgroup dp_action_data_types DataProvider Action Data Type Codes

    The action data type indicates how the nature of the input or output data and how the declared type relates to it
*/
#/@{
#! Normal data
/** The type describes the input or output data directly
*/
public const string DPAD_NORMAL = "normal";

#! Record stream data
/** The data is a record stream, and the type describes the records provided by it. The data type is
    @ref DataProvider::AbstractDataProviderBulkRecordInterface "AbstractDataProviderBulkRecordInterface"
*/
public const string DPAD_RECORD_STREAM = "record-stream";

#! Record set data
/** The data is a hash of record info; keys are field names, values are lists of field values
*/
public const string DPAD_RECORD_SET = "record-set";

#! Pass-through data
/** The output type is the same as the input type; the processor passes records through unchanged
    (e.g., filter processors that drop non-matching records but do not modify matching ones)
*/
public const string DPAD_PASS_THROUGH = "pass-through";

#! Modified pass-through data
/** The output type is a modification of the input type based on the processor's configuration.
    The actual output type must be computed using
    @ref AbstractDataProvider::getPipelineProcessorOutputTypeWithInputType() "getPipelineProcessorOutputTypeWithInputType()" with the input type from the preceding
    pipeline state.

    @since %DataProvider 3.6
*/
public const string DPAD_MODIFIED_PASS_THROUGH = "modified-pass-through";

#! Create output data
/** Only valid for @ref DPAT_CREATE actions: the action creates the input records with the data provider, and its
    output is the single value the data provider generates from them, as returned by
    @ref AbstractDataProvider::finishCreate() "AbstractDataProvider::finishCreate()" and described by the action's
    output type (for example a spreadsheet generated in memory, described by @ref GeneratedDataOutputDataType),
    instead of the created records

    @since %DataProvider 3.9
*/
public const string DPAD_CREATE_OUTPUT = "create-output";
#/@}

#! Declares the option values for which one condition on a read-only action is satisfied
/** See @ref DataProviderActionBaseInfo::read_only_options.  The path and values are data so that an index can
    carry the same declaration as the registered action.

    @since %DataProvider 3.12
*/
public hashdecl DataProviderReadOnlyOption {
    #! Keys from the root of the configured action options to the value, for example <tt>("profile", "saveChanges")</tt>
    list<string> path;

    #! Exact typed values that allow read-only operation at this path
    list<auto> values;

    #! True if omission of the option, or an enclosing hash, also allows read-only operation
    bool allow_missing = True;

    #! Allow omission of an enclosing hash even when its terminal option is required if that hash is present
    bool allow_missing_parent = False;
}

#! DataProvider action definition without its options and output type
/** @see
    - @ref DataProviderActionInfo for a registered action
    - @ref DataProviderIndexedActionInfo for an action from the data provider index

    @since %DataProvider 3.8
*/
public hashdecl DataProviderActionBaseInfo {
    #! Name of the application that provides the action
    string app;

    #! The unique name for the action; unique in the application
    string action;

    #! The action groups within the app, if any
    *softlist<string> groups;

    #! Any data provider subtype
    /** This is the value that will be passed to \c AbstractConnection::getDataProvider(string subtype)
    */
    *string subtype;

    #! Data provider path to action
    /** The path is relative from the data provider provided by the application
    */
    string path;

    #! Description of any path variables
    /** Keys are path variables, values provide info about the path variable
    */
    *hash<string, hash<DataProviderPathVarInfo>> path_vars;

    #! The display name for the action
    string display_name;

    #! Action short description, plain text formatting
    string short_desc;

    #! Action long description, markdown formatting
    string desc;

    #! Optional native i18n catalog domain overriding the app presentation catalog
    /** @since %DataProvider 3.7
    */
    *string presentation_catalog_domain;

    #! Optional source-app identity for action presentation message IDs
    /** Set this only when the action is an exact structural projection of an
        action owned by another application.  Catalog lookup then uses the
        source application's action, option, and allowed-value message IDs
        while @c app remains the unchanged executable application identity.

        An action referring to another application's catalog should also set
        @c presentation_catalog_domain and @c presentation_source_locale
        explicitly so lookup and producer-language attribution do not depend
        on the executable application's presentation policy.

        @since %DataProvider 3.7
    */
    *string presentation_catalog_app;

    #! Optional BCP 47 locale overriding the app producer-presentation locale
    /** @since %DataProvider 3.7
    */
    *string presentation_source_locale;

    #! Action type code
    /** @see DataProviderActionType for valid values
    */
    int action_code;

    #! Whether executing the action can change provider or external state
    /** This is structural producer metadata for safety-sensitive consumers.  It must be derived from the
        action's implementation or protocol contract, never from its name, display name, description, or
        translated presentation text.

        If unset, @ref DataProviderActionCatalog::actionMutatesState() applies the action-code default.  In
        particular, generic @ref DPAT_API "DPAT_API" actions default to mutating so unknown actions fail
        closed.

        @since %DataProvider 3.7
    */
    *bool mutates_state;

    #! Conditions under which an otherwise mutating action is read-only for a particular configuration
    /** All conditions must match.  Only declare these when they account for every option-controlled change to
        external state.  Set @ref DataProviderActionBaseInfo::mutates_state to True for callers without the configured
        options.  See @ref DataProviderActionCatalog::actionMutatesState().

        @since %DataProvider 3.12
    */
    *list<hash<DataProviderReadOnlyOption>> read_only_options;

    #! True if the action's purpose is to execute caller-supplied SQL text
    /** Marks actions whose purpose is to accept and execute SQL text from the caller (such as \c DbDataProvider
        \c select-sql and \c exec-sql), which run on connections the caller holds unless refused by
        @ref Qore::SandboxManager::setRawSqlAllowed() "SandboxManager::setRawSqlAllowed(False)" or database-domain
        restrictions (\c DB-SANDBOX-ERROR / \c PERMISSION-DENIED via
        \c DbDataProviderBase::checkRawSqlAllowed() / \c DbDataProviderBase::checkSqlOnConnection()).  Callers listing
        actions for sandboxes that refuse SQL text, or hosts filtering raw-SQL tools, can use this metadata to identify
        and exclude them.  Structured actions that accept ordinary data (and separately reject embedded SQL fragments
        such as non-plain sequence expressions) do not declare \c raw_sql.

        @since %DataProvider 3.21
    */
    *bool raw_sql;

    #! Message or event type
    /** if \c action_code is:
        - @ref DPAT_EVENT "DPAT_EVENT": this is the event type
        - @ref DPAT_SEND_MESSAGE "DPAT_SEND_MESSAGE": this is the message type
    */
    *string action_val;

    #! The DataProvider class
    /** This is for the case when there is no application \c scheme and the application is not implied by the context.

        It is an error to supply both application \c scheme and \c cls.

        If the class is provided by a module that must be loaded at runtime, set \c cls_mod to the module name so
        that \c load_module() can be called before \c Class::forName() to ensure the class is available in the
        calling program's context.
    */
    *string cls;

    #! The module that provides the class in \c cls
    /** If set, \c load_module() will be called with this value before resolving the class with
        \c Class::forName().

        This is necessary because \c Class::forName() resolves in the calling program's context, and the module
        providing the class may not yet be loaded into that context.
    */
    *string cls_mod;

    #! Values to add to any "where" argument for record-based actions
    *hash<auto> where_add;

    #! Values to add to any "options" argument for record-based actions
    *hash<auto> options_add;

    #! Values to add to any "set" argument for record-based actions
    *hash<auto> set_add;

    #! Do options depend on the data for the call?
    bool data_dependent_options = False;

    #! Does the action support dynamic options?
    bool has_dynamic_options;

    #! Describes acceptable input data types for the action
    hash<string, bool> input_data_types;

    #! Describes the output data of the action and how the output type relates to it
    string output_data_type;

    #! If True, indicates the action can only be added when adding in the given action context
    /** This implies that the action also defines an \c action_context value.
    */
    *bool requires_action_context;

    #! Optional context set by this action for child actions
    *string action_context;

    #! If True, the UI should use a child eligibility API to determine which children can be added
    /** This is used for actions that can have child actions with specific constraints, such as data pipeline states.
    */
    *bool requires_child_eligibility_check;

    #! A free-form string giving information about the exec type
    *string exec_type;

    #! Free-form metadata for the action
    *hash<auto> metadata;

    #! Message formats this action can submit, keyed by destination/authorization variant and then format
    /** See @ref DataProviderMessageFormat for the declaration and upgrade-checking contract. An absent
        declaration or variant means unknown. Option labels are localized through the ordinary action
        option projection. Variant names, format names, option paths and selector values are stable data.
    */
    *hash<auto> message_formats;

    #! Processor capability bitfield (DPC_* constants) for pipeline processor actions
    /** @since %DataProvider 3.3
    */
    int processor_capabilities = 0;

    #! Where the action processes customer data, if known; a field given overrides the app's
    /** @see @ref DataProviderActionCatalog::getActionProcessing()

        @since %DataProvider 3.12
    */
    *hash<DataProviderProcessingInfo> processing;

    #! How the use of the action is billed, if known; a field given overrides the app's
    /** @see @ref DataProviderActionCatalog::getActionBilling()

        @since %DataProvider 3.12
    */
    *hash<DataProviderBillingInfo> billing;
}

#! DataProvider action definition
public hashdecl DataProviderActionInfo inherits DataProviderActionBaseInfo {
    #! Options that can be provided without a data provider
    /** An action with @ref get_options has no options here until the catalog has built them: "no options" is known only
        for an action without @ref get_options
    */
    *hash<string, hash<ActionOptionInfo>> options;

    #! In case the options are expensive to build, this closure can be used to set them
    /** The closure returns the options, or @ref nothing if the action has none.  It is called when a getter returning
        the action needs the options, and the result is published as \c options, always before the output type of the
        action is built; see @ref dataprovider_deferred_output_types.  It cannot be combined with \c options,
        \c message_formats or \c get_dynamic_options

        A reader that may not publish what it builds gets a closure of the catalog that acts for it in place of the
        registered one; see @ref dataprovider_reader_callbacks

        @see @ref DataProviderActionCatalog::resolveActionOptions() for code that is given an action

        @since %DataProvider 3.80
    */
    *code get_options;

    #! Data provider static info, useful for record-based data providers
    *hash<DataProviderInfo> data_provider_info;

    #! Output type for the action
    *AbstractDataProviderType output_type;

    #! In case the output type is expensive to acquire or requires I/O, this closure can be used to set it
    /** The closure is called when a getter returning the action needs the output type, and the result is published
        as \c output_type; see @ref dataprovider_deferred_output_types

        A reader that may not publish what it builds gets a closure of the catalog that acts for it in place of the
        registered one; see @ref dataprovider_reader_callbacks
    */
    *code get_output_type;

    #! For the case when options should be generated dynamically
    /** The closure is called with a reference to the action, which it completes; see
        DataProviderActionCatalog::checkAppActionOptions()

        The closure can also add a \c get_output_type closure to the action, which then gives the action's output type
        in place of any output type that it has, as one that the action was registered with does

        A reader that may not publish what it builds gets a closure of the catalog that acts for it in place of the
        registered one; that closure replaces the referenced action with the catalog's built action and ignores what
        the caller put in it; see @ref dataprovider_reader_callbacks
    */
    *code get_dynamic_options;
}

#! DataProvider action definition from the data provider index
/** The types of options and of the data provider info are described by plain data, and output types are not indexed,
    so an indexed action can be serialized, and reading it never requires the provider module that implements it;
    the registered action is available from
    @ref DataProviderActionCatalog::getAppAction() "DataProviderActionCatalog::getAppAction()".

    @since %DataProvider 3.8
*/
public hashdecl DataProviderIndexedActionInfo inherits DataProviderActionBaseInfo {
    #! Options that can be provided without a data provider
    *hash<string, hash<IndexedActionOptionInfo>> options;

    #! Data provider static info, useful for record-based data providers, with types described by plain data
    /** @see @ref DataProvider::DataProvider::restoreIndexedInfo() "DataProvider::restoreIndexedInfo()"
    */
    *hash<IndexedDataProviderInfo> data_provider_info;
}

#! The action-level record of an action from the data provider index
/** Holds the action-level members of an indexed action (its names, descriptions, codes, groups, metadata, and path
    variables) without its options or data provider info, whose type descriptions are only restored when the action
    itself is read, so the actions of every app can be listed and selected without restoring any type.

    @see
    - @ref ProviderIndexUtil::ProviderIndexUtil::tryGetActionSummariesForApp() "ProviderIndexUtil::tryGetActionSummariesForApp()"
    - @ref DataProviderIndexedActionInfo for the complete indexed action

    @since %DataProvider 3.8
*/
public hashdecl DataProviderIndexedActionSummaryInfo inherits DataProviderActionBaseInfo {
    #! The names of the action's options, in index order; empty if the action has no options
    list<string> option_names = ();

    #! @ref True if the action's data provider info declares expressions
    bool has_expressions = False;
}

/** @defgroup DataProviderFileReadModes Data Provider File API Read Modes
*/
#/@{
#! File API read mode: the response field named by \c read_data_field holds the file data
public const string DPFR_DATA = "data";

#! File API read mode: the response field named by \c read_data_field holds a URL to retrieve the file data from
/** Used by applications that return a short-lived pre-authenticated download URL rather than the file content
    itself; \c OneDrive is one such application
*/
public const string DPFR_URL = "url";
#/@}

/** @defgroup DataProviderFileWriteFormats Data Provider File API Write Formats
*/
#/@{
#! File API write format: the option takes a @ref DataProvider::FileDataType "FileDataType" hash
public const string DPFW_FILE = "file";

#! File API write format: the option takes base64-encoded data
public const string DPFW_BASE64 = "base64";

#! File API write format: the option takes raw string or binary data
public const string DPFW_RAW = "raw";
#/@}

#! Describes how an application's data provider actions map onto single-file read and write operations
/** Applications expose file operations under their own names -- \c get, \c get-file, \c download-file, and
    \c download_file all appear in the catalog for the same operation -- with option and response fields that
    differ as well.  This hash declares the mapping once per application so that generic consumers, notably the
    \c "conn://" scheme in the \c FileLocationHandler module, can read and write a file through any registered
    application without knowing its vocabulary.

    Register with @ref DataProviderActionCatalog::registerAppFileApi().

    @since %DataProvider 3.6
*/
public hashdecl DataProviderFileApiInfo {
    #! The name of the action that reads (downloads) a file
    string read_action;

    #! The option in the read action that takes the file path, object key, or ID
    string read_path_option;

    #! The option in the read action that takes a container (bucket, drive, or parent folder), if any
    *string read_container_option;

    #! How the read action returns the file data
    /** @see @ref DataProviderFileReadModes for valid values
    */
    string read_mode = DPFR_DATA;

    #! The response field holding the data (@ref DPFR_DATA) or the URL to retrieve it from (@ref DPFR_URL)
    string read_data_field;

    #! The encoding of \c read_data_field when \c read_mode is @ref DPFR_DATA
    /** Either \c "base64" or \c "raw"
    */
    string read_data_encoding = "base64";

    #! The response field holding the MIME type of the data, if any
    *string read_mime_type_field;

    #! The name of the action that writes (uploads) a file; if not set, the application is read-only
    *string write_action;

    #! The option in the write action that takes the file path, object key, or ID
    *string write_path_option;

    #! The option in the write action that takes a container (bucket, drive, or parent folder), if any
    *string write_container_option;

    #! The option in the write action that takes the file data
    *string write_data_option;

    #! The shape of the value passed in \c write_data_option
    /** @see @ref DataProviderFileWriteFormats for valid values
    */
    string write_data_format = DPFW_FILE;

    #! If \c write_path_option receives the parent directory rather than the whole path
    /** Some applications address a new file by a parent folder plus a name carried in the file value itself
        rather than by a single path; \c OneDrive, which takes a \c parent_id and a
        @ref DataProvider::FileDataType "FileDataType" holding the name, is one such application.

        When set, the last segment of the location path is taken as the filename and everything before it is
        passed in \c write_path_option.  This requires \c write_data_format to be @ref DPFW_FILE, as no other
        format carries a filename.
    */
    bool write_path_is_parent = False;

    #! If paths are opaque IDs rather than hierarchical paths
    /** Applications that address files by an immutable identifier rather than by name set this flag; consumers
        must not attempt to interpret, split, or normalize the value
    */
    bool path_is_id = False;

    #! Fixed options added to every read and write call
    *hash<auto> options_add;
}

#! Describes an application or action initialization failure retained by the data provider catalog
/** Deferred initialization normally allows healthy applications and actions to remain available after another
    registration fails. This record preserves the failed technical identity and the original exception (its error,
    description and argument as plain data) separately from any human-readable logging so that complete-catalog
    consumers can reject a partial result reliably.

    @since %DataProvider 3.7
*/
public hashdecl DataProviderInitializationFailureInfo {
    #! Initialization unit that failed; either \c app or \c action
    string kind;

    #! Exact technical application identifier
    string app;

    #! Exact technical action identifier; present when \c kind is \c action
    *string action;

    #! Original exception error code (its text if it is not a string)
    string error;

    #! Original exception description (its text if it is not a string)
    string description;

    #! Original exception argument, as plain data, for every reader, the host included: code is replaced by
    #! \c "<code>" and an object by \c "<object of class NAME>" (see
    #! @ref DataProviderActionCatalog::getInitializationFailures() "getInitializationFailures()")
    auto argument;

    #! Module path associated with the failed registration, when known
    *string module_context;
}

#! One exact app or app/action identity expected during a discovery generation
/** @since %DataProvider 3.8 */
public hashdecl DataProviderDiscoveryExpectedIdentityInfo {
    #! Exact technical application identifier
    string app;

    #! Exact technical action identifier; omit to require only the application
    *string action;
}

#! One structured discovery qualification failure
/** @since %DataProvider 3.8 */
public hashdecl DataProviderDiscoveryFailureInfo {
    #! Discovery generation
    int generation;

    #! Failing boundary: source, factory, app, action, or scheme
    string kind;

    #! Qualification phase
    string phase;

    #! Exact technical failure identity
    string identity;

    #! Exact technical application identifier, when applicable
    *string app;

    #! Exact technical action identifier, when applicable
    *string action;

    #! Original error code (its text if it is not a string)
    string error;

    #! Original error description (its text if it is not a string)
    string description;

    #! Original exception argument, as plain data, for every reader, the host included: code is replaced by
    #! \c "<code>" and an object by \c "<object of class NAME>"
    auto argument;

    #! Owner module path, when known
    *string module_context;
}

#! Immutable report for one sealed discovery generation
/** @since %DataProvider 3.8 */
public hashdecl DataProviderDiscoveryReportInfo {
    #! Discovery generation
    int generation;

    #! Catalog revision when discovery began
    int start_revision;

    #! Catalog revision when discovery was sealed
    int sealed_revision;

    #! Whether the generation is complete: no failure blocks it, and no application or action is unavailable
    bool complete;

    #! Exact expected identities supplied by discovery sources
    list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected;

    #! Exact application identities present when the generation was sealed
    list<string> apps;

    #! Exact app/action identities present when the generation was sealed
    list<string> actions;

    #! Structured failures that block the generation; empty for a qualified generation
    list<hash<DataProviderDiscoveryFailureInfo>> failures;

    #! Application and action failures recorded without blocking the generation
    /** A generation sealed with \c record_app_failures (see @ref DataProviderActionCatalog::sealDiscovery()) is
        qualified despite the failures of individual applications and actions (see
        @ref DataProviderActionCatalog::isAppDiscoveryFailure()); they are listed here, so that the consumer can
        record them, and the generation is not \c complete.  Always empty for a generation sealed without it.

        @since %DataProvider 3.9
    */
    list<hash<DataProviderDiscoveryFailureInfo>> unavailable = ();
}

#! Opaque handle for one open discovery generation
/** Instances can only be created by @ref DataProviderActionCatalog::beginDiscovery().
    @since %DataProvider 3.8
*/
public class DataProviderDiscoverySession {
    private {
        int generation;
    }

    #! Constructor used by DataProviderActionCatalog; externally constructed handles are rejected by identity
    /** @param generation discovery generation number */
    constructor(int generation) {
        self.generation = generation;
    }

    #! Returns the generation number
    /** @return the discovery generation number */
    int getGeneration() {
        return generation;
    }
}

#! Opaque proof that one discovery generation was complete at a catalog revision
/** Instances can only be created by @ref DataProviderActionCatalog::sealDiscovery(). A token becomes invalid after
    any catalog or retained-qualification mutation.

    @since %DataProvider 3.8
*/
public class DataProviderQualifiedDiscovery {
    private {
        int generation;
        int revision;
        hash<DataProviderDiscoveryReportInfo> report;
    }

    #! Constructor used by DataProviderActionCatalog; externally constructed handles are rejected by identity
    /** @param generation discovery generation number
        @param revision exact qualified catalog revision
        @param report immutable qualification report
    */
    constructor(int generation, int revision,
            hash<DataProviderDiscoveryReportInfo> report) {
        self.generation = generation;
        self.revision = revision;
        self.report = report;
    }

    #! Returns the qualified generation
    /** @return the qualified discovery generation */
    int getGeneration() {
        return generation;
    }

    #! Returns the exact qualified catalog revision
    /** @return the exact qualified catalog revision */
    int getRevision() {
        return revision;
    }

    #! Returns the immutable qualification report
    /** @return the immutable qualification report */
    hash<DataProviderDiscoveryReportInfo> getReport() {
        return report;
    }
}

#! Internal, strongly typed state for one open discovery generation
/** Keeping every collection strongly typed prevents empty-list values stored in
    an untyped hash from degrading to \c list<nothing> at a later merge.
*/
hashdecl DataProviderDiscoveryStateInfo {
    int start_revision;
    *int snapshot_revision;
    list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected;
    list<hash<DataProviderDiscoveryExpectedIdentityInfo>> base_expected;
    list<hash<DataProviderDiscoveryExpectedIdentityInfo>> producer_expected;
    list<hash<DataProviderDiscoveryFailureInfo>> failures;
    list<hash<DataProviderDiscoveryFailureInfo>> inventory_failures;
    DataProviderDiscoverySession session;
    *int inventory_revision;
    hash<string, bool> base_expected_keys;
    hash<string, bool> expected_keys;
    # the keys of base_expected that only pending registrations gave -> the name of the module that made the last one,
    # empty if no module did; they are not expected any more if the initialization of the module fails
    hash<string, string> declared_keys;
    *hash<string, bool> app_scope;
}

#! The state of the publication of an app batch of resolved output types (see
#! DataProviderActionCatalog::publishAppBatch())
class DataProviderBatchState {
    public {
        #! the results of the resolution, changed by the walks
        list<hash<auto>> results;
        #! @ref True if a walk of the batch was refused
        bool refused = False;
        #! @ref True once the output types of the app are stored
        bool stored = False;
        #! the failures recorded
        list<hash<DataProviderInitializationFailureInfo>> failures = ();
    }

    constructor(list<hash<auto>> results) {
        self.results = results;
    }
}

#! DataProvider action and application catalog class
/** @anchor dataprovider_deferred_output_types
    @par Deferred Output Types

    An action whose output type is expensive to build registers a \c get_output_type callback in place of an
    \c output_type.  The getter determines when the catalog calls the callback:
    - getAppAction(), getAppActionEx(), getActions() and getActionsEx() with \c resolve_output_type set to @ref False
      complete pending and lazy registrations without building output types.
      An unresolved action keeps \c get_output_type and has no \c output_type. An already resolved action
      keeps its \c output_type. getActionProcessing(),
      getActionBilling(), checkAppActionOptions() and getTypeForActionOptions() use this mode (DataProvider 3.17)
    - By default getAppAction() and getAppActionEx() resolve one action, and getActions(), getActionsEx(),
      getActionHash(), getActionHashEx(), getActionsForScheme() and the \c searchAppAction*() methods resolve the actions
      of the application they return.  If a callback fails, they throw an \c ACTION-OUTPUT-TYPE-ERROR exception
      (its argument is the list of the failure records, whose arguments are plain data for all that get them, the host
      included) once every action they return has been attempted, and each call attempts a failed callback again (a
      call by code that may publish what it builds; see below).  Code that a sandbox governs gets the exception and its
      records with general errors, as from getInitializationFailures() (since %DataProvider 3.74)
    - getAllActions(), searchActionRegex() and searchActionSubstr() resolve the output types that have not been
      attempted yet and never throw for an output type that cannot be built: a callback that failed is not attempted
      again by them, and its action is returned with \c get_output_type and no \c output_type
    - getAllApps(), getApp(), getAppEx(), searchAppRegex(), searchAppSubstr() and getDataProviderForAction() return
      no output types and do not resolve them (before %DataProvider 3.11 they resolved every deferred output type,
      so a callback that loaded a module registering further applications could add applications to their
      result; no callback in the modules distributed with %Qore does)
    - getActionsNoInit() and getAllAppsNoInit() never call callbacks: an action not resolved yet carries
      \c get_output_type and no \c output_type

    The catalog publishes the result of the callback before caching the type. The trusted catalog worker performs
    deferred resolution for a governed reader. A publication failure follows the same retry rules as a callback
    failure.

    A failed callback is retained like a failed deferred initialization:
    @ref DataProviderActionCatalog::getInitializationFailures() "getInitializationFailures()" returns it
    with kind \c "action" and the callback's error, description and argument (as plain data for every reader, the
    host included: code and objects are replaced by text that names them), and a discovery generation reports it,
    until the output type is resolved or the action is registered again.  Retrying a callback that fails the same way
    does not change the catalog revision.

    @anchor dataprovider_deferred_options
    An action whose options are expensive to build registers a \c get_options callback in place of \c options (since
    %DataProvider 3.80).  Everything said here about \c get_output_type holds for it as well, with these differences:
    - every getter that builds output types builds the options of the same actions, always before the output type; if
      the options cannot be built, the output type of the action is not attempted
    - the getters with \c resolve_output_type set to @ref False, checkAppActionOptions(), getTypeForActionOptions()
      and getDataProviderForAction() build the options, and no output type; getActionProcessing() and
      getActionBilling() build neither
    - an action has one failure record and one time of the next retry for both callbacks; the error code is
      \c ACTION-OUTPUT-TYPE-ERROR for both, and the description says which of the two could not be built
    - <b>an action with \c get_options has options that are not known yet, not none:</b> getActionsNoInit() gives such
      actions, and so do getAllActions(), searchActionRegex() and searchActionSubstr() after the callback failed; code
      that is given an action and reads its options calls resolveActionOptions() first.  An action whose callback
      returned nothing has neither key

    Callbacks run without the catalog lock held, so a callback can load provider modules.  Two threads asking for
    the same action can both call its callback; the first result is published, and both threads return it.

    Code that a sandbox governs, also a trusted (governed) sandbox, builds the output type of an action that it
    registers when it registers it.  Code restricted only with
    @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", which no sandbox governs, registers as any code that
    no sandbox governs does, so its callback stays deferred; the callback is a closure of its own %Program, which runs
    restricted there on whichever thread calls it, so the type that it builds records the restrictions of its
    registrar, as a type that the registrar registers directly does; such restrictions refuse nothing without a
    sandbox, so the type is published (qore#8245).  The rules for the readers below decide only
    which thread calls a callback, not whose the type is (qore#8853).  A reader that a sandbox governs, or that may
    not change a process-wide registry
    (Qore::SandboxManager::isProcessWideRegistrationAllowed(), which also fails closed), calls no callback that other
    code registered: the catalog worker, a thread that no sandbox governs, builds and publishes the output types for
    it while it waits, as it runs deferred registrations (an interrupt or limit of the reader ends only its wait), so
    that the type that every reader of the catalog gets records no reader's sandbox.  The worker attempts a callback
    once for such readers, and a reader whose callback a job attempts already waits for that job instead of queuing
    another one.  A getter that returns the actions of an application or one action throws the retained failure of a
    callback that failed, and has the worker attempt the callback again only when its retry is due: the first retry
    is due one second after the failure, and each failure doubles the time, up to one minute, so that the callback
    is attempted at most once in that time, however many readers there are and in whichever threads they run, and
    no sandboxed reader can keep the shared worker busy with a callback; a process whose readers are all sandboxed
    recovers from a callback that failed for a transient reason (an unavailable connection, for example) when a
    reader asks after the retry is due.  There is no timer: only a reader asks the worker to attempt a callback, and
    getAllActions(), searchActionRegex() and searchActionSubstr() never ask it for one that failed.  A reader that
    may publish what it builds attempts a callback that failed at every call, as before.  Such a reader that is
    loading a module cannot wait for the worker, which could need that module: the getters that return the actions of
    an application or one action throw \c DATA-PROVIDER-LAZY-INIT-ERROR for an output type that has not been built, as
    for a deferred registration (see @ref dataprovider_lazy_actions), and getAllActions(), searchActionRegex() and
    searchActionSubstr() return such actions with \c get_output_type and no \c output_type.  Like for a deferred
    registration, a reader waiting for the worker can get \c DATA-PROVIDER-LAZY-INIT-ERROR (no worker),
    \c DATA-PROVIDER-LAZY-WORKER-STOPPED or \c SHARED-INIT-CYCLE.  A reader whose only output types to attempt are
    retries of callbacks that failed needs no wait for them: when it is loading a module, or when no catalog worker
    can attempt them again (there is none, the workers were stopped, also while its retry was queued, or one could not
    start), it gets the retained failures, as before the retry was due.
    The worker publishes what it builds as below,
    one application at a time.  A reader whose code is restricted, also only with parse options, has the worker build
    the output types as well; the host's code that such a reader calls builds them on its own thread.

    @anchor dataprovider_deferred_output_type_publication
    When a getter resolves output types, the output types of each application are published together, in one
    publication walk, which a schema that the actions share is walked by once; this holds also for the one action
    that getAppAction() or getAppActionEx() resolves.  Each callback has a publication batch of its own, to which a
    shared object that the callback builds a value for adds the value and the commit that stores it (see
    DataProvider::DataProvider::deferPublishedObject()).  Only the
    values of an action that was not resolved, removed or replaced while its callback ran are published, and the
    commits of only those run, after the publication succeeded and without the catalog lock held.  If the publication
    of the batch is refused, the output types are published one at a time, so that only the actions whose output
    types are refused record a failure, and no deferred value is committed; if it is stopped (a cancellation, an
    interrupt, a limit) or a lock that it needs is busy, the exception is raised and the actions of the application
    stay unresolved.  The applications are published one after the other, each completely: the output types of an
    application published before the one whose publication is stopped or busy are stored, and its commits have run.

    A value deferred with an owner (the schema that built it, for the response types of RestSchemaActions) is
    published in a walk of its own with the lock that the owner's writers take held, the type build lock of a REST
    schema (see DataProvider::PublishedSchemaObject::runPublication()): a type build of another thread, whether it
    reads the catalog or not (a request that converts its response, or the action's data provider asked for its
    response type), waits for the publication instead of changing the schema while the walk reads it, which would make
    the walk fail as busy.  The walks of an application run one owner lock at a time (no thread holds two type build
    locks for a publication), each taken without the catalog lock, which is taken after it; the output types of the
    application are stored only once all its walks have succeeded, by the last one, whose commits run with its lock
    still held.  A resolution in a thread that holds an owner lock (one called in a type build) and a sandboxed
    resolution collect no batch.
    The batch of one callback holds the values of one owner at most: a value of a second owner is not deferred, and
    the object that built it publishes it itself, with its own owner's lock held, so that no walk reads the values of
    an owner whose lock it does not hold.

    @anchor dataprovider_registration_owner
    A registration publishes its actions with the lock of their owner held, as the batch does, when the action
    definitions were built in a registration scope of the registering thread (see
    DataProvider::DataProvider::runRegistrationScope()): there, the code that builds a definition that reaches a
    shared object (\c RestSchemaActionSet::getActionInfo() of the RestSchemaActions module, whose definitions reach
    the set's schema through their output types or the operations that their callbacks hold) records that object as
    the owner of the action with DataProvider::DataProvider::noteRegistrationOwner().  The catalog runs every
    deferred initialization (registerLazyAppActions()) in such a scope.  registerActions() and registerAction() take
    the record and clear it on every exit, and the record ends with its scope, so an owner recorded for a definition
    that is never registered is applied to no later registration.  An action takes its owner from the record of the
    same application and name only; a registration none of whose actions has one takes no owner's lock, as before.  A
    list whose actions name two or more owners takes none either (the thread never holds two such locks, and one
    lock would not exclude the writers of the other owner): register one list per owner, as the provider modules of
    %Qore with several schemas do.  The owner's lock is taken before the catalog lock, with the pending applications
    of the actions initialized first, and the changes of the registration are delivered after it is released; a
    registration of a sandboxed caller, and one in a thread that holds the lock of a schema object, take no owner's
    lock.

    @par Example
    @code{.py}
# throws ACTION-OUTPUT-TYPE-ERROR if the output type of the action cannot be built
hash<DataProviderActionInfo> action = DataProviderActionCatalog::getAppActionEx("stripe", "create-customer");
AbstractDataProviderType output_type = action.output_type;
    @endcode

    @anchor dataprovider_reader_callbacks
    @par Callbacks Given to Readers That May Not Publish

    The getters that return actions (getAppAction(), getAppActionEx(), getActions(), getActionsEx(),
    getActionsNoInit(), getActionHash(), getActionHashEx(), getActionsForScheme(), getAllActions(), the
    \c search*Action*() methods, checkAppActionOptions() and the \c actions of
    getPresentationContributionsForModule()) give a reader that may not publish what it builds (a
    reader that a sandbox governs, that may not change a process-wide registry, or whose creations record
    restrictions, also the host's code that a restricted %Program calls; see @ref dataprovider_deferred_output_types)
    no \c get_output_type, \c get_options or \c get_dynamic_options callback that a registration gave: it is code of the
    registering module, which runs with that code's rights wherever it is called.  The reader gets a copy of the
    action whose callbacks are closures of the catalog that act for their caller, under its own restrictions, when it
    calls them (qore#8882):
    - \c get_output_type returns the output type that getAppActionEx() resolves for its caller: the catalog worker
      builds it for a caller that may not publish what it builds, and a failure retained for the action is thrown
    - \c get_options returns the options that getAppActionEx() gives its caller in the same way
    - \c get_dynamic_options sets its argument to the action that checkAppActionOptions() returns for its caller,
      with the options that the catalog worker built for a caller that may not publish what it builds

    A closure that the catalog creates for such a reader records the reader's restrictions, as anything created for
    it does, so it keeps acting under them when other code, also trusted code, calls it later.  A reader that may
    publish what it builds gets the callbacks that the registration gave.  A key is present in the copy only when the
    registered action has the callback, so a reader that checks for them, for example to know whether the options of
    an action must still be built, sees the same as before.  Each call of a getter creates new closures, so two copies
    of the same action that such a reader gets are not equal (compareActions() reports them as different), and a
    copy that such a reader registers again is not the registered action's duplicate.

    @anchor dataprovider_lazy_actions
    @par Lazy Action Registration

    A module whose action definitions are expensive to build, such as actions generated from a REST schema,
    registers its application when it is loaded and the code that registers the actions with
    @ref DataProvider::DataProviderActionCatalog::registerLazyAppActions() "registerLazyAppActions()": the actions
    are built when the catalog is first asked for the application or its actions, so loading the module does not
    build them, and a program that never reads them never does.

    The getters that use the application run its lazy registrations first: getApp(), getAppEx(), getActions(),
    getActionsEx(), getActionHash(), getActionHashEx(), getAppAction(), getAppActionEx(), the search methods,
    getActionsForScheme(), getAllApps(), getAllActions() and getPresentationContributionsForModule(), and the
    discovery boundaries checkpointDiscoverySnapshot() and sealDiscovery() for the applications in their scope.
    They therefore return the same as if the module had registered the actions when it was loaded; only the order of
    getAllActions(), which lists actions in the order they were registered, follows the order in which the
    applications were first used.  The actions belong to the module that made the lazy registration (see
    getModulePathsForApp() and getPresentationContributionsForModule()).

    The \c NoInit getters, getActionsNoInit() and getAllAppsNoInit(), never run a deferred registration, pending or
    lazy, and never wait for one: they return what is registered when they are called.  For an application with
    lazy registrations that have not run (see hasLazyAppActions()), that is its definition with the capability flags
    of the actions registered so far, and those actions only.  Listings and other readers that need an
    application's actions without using it read them from the provider index, which holds them for every
    application, lazy or not.

    A reader that no sandbox governs runs the lazy registrations of an application on its own thread, as the module
    would have run them when it was loaded.  A sandboxed reader does not run trusted registrations: what a
    registration creates is shared by every reader of the catalog, and an object created while serving sandboxed
    code keeps that code's sandbox, including its interrupts.  The catalog worker runs them for it: a thread of the
    %DataProvider Program that no sandbox governs, started by the first sandboxed reader that needs it through a
    capability that the module creates when it is loaded (see Qore::SandboxManager::createSystemThreadCall()), so
    that no thread runs until one is needed.  The reader waits for the worker; an interrupt or limit of the reader
    ends only its wait, and a registration that has started runs to its end for every reader.  A worker is used for one
    job of an application at a time: other readers of it wait on their own threads, also while a thread that no
    sandbox governs initializes the application, and a job that no reader waits for any more is not started; what it
    would have run stays pending.  Readers that need different actions of one application are therefore served one after
    the other.  Four workers run at most: when each of them runs the registrations of another
    application, or waits for one, further sandboxed readers and the deliveries of catalog changes wait until one of
    them has ended.  If a worker waits, directly or through others, for the thread of the reader, a thread started for
    this job runs it (since %DataProvider 3.76).  This
    thread is not ended with the wait of the reader, and a thread that reads has at most one: if an interrupt or limit
    ended the wait of the reader and it reads again before the job has ended, it first waits for the end of that job.
    It is refused with \c SHARED-INIT-CYCLE if that job waits for the reader; what it needs stays pending, and the
    reader can read again when the job has ended.  If a registration made this read and does not handle the error, a
    lazy one is run again by the next reader, and a pending one (see @ref dataprovider_lazy_actions) has failed, as
    with any other error.
    If a registration made a read that no worker and no other thread could run, as none could be started, and ends
    with the error of that read, it has not failed: it stays pending, and the next request runs it again.  As long as
    no thread can be started, each read of the application runs the registration up to this read; a getter of all
    applications or actions can read an application more than once.  A reader that asked for one application or action
    gets \c DATA-PROVIDER-LAZY-INIT-ERROR, and a list comes without what the registration makes.  An error of its own is
    retained as any other.
    An exit hook (register_exit_hook()) stops the worker before the library waits for the threads of the process; the
    readers still waiting for it then get \c DATA-PROVIDER-LAZY-WORKER-STOPPED.  A sandboxed reader is refused with
    \c DATA-PROVIDER-LAZY-INIT-ERROR,
    and the registration stays pending, when there is no worker (after it was stopped, or when the module was
    loaded by code that may not create the capability) and when it is loading a module: a registration can load a
    module, which another thread cannot load until this thread has loaded its own, so it cannot wait for the worker.
    A module from the module path is library code: its initialization belongs to no sandbox, also when sandboxed code
    loads it first, so its registrations are trusted ones, and what they create belongs to no tenant (see Qore's
    module initialization in the sandboxing guide).  A registration made by code that a sandbox governs (the
    sandboxed code itself, or a module that it loaded by path, also under a policy barrier), lazy or pending, runs
    when it is made, on the registering thread, as before registrations were
    deferred, and so do the callbacks of an action that it registers (\c get_output_type, \c get_options,
    \c get_dynamic_options):
    no code registered under a sandbox runs later on another thread, where it could block other tenants or trusted
    code.  For the same reason, sandboxed code cannot add a catalog change listener, restricted code cannot set a
    process-wide callback (setSchemeLookupCallback(), setGenericApiCallActionBuilder()), and code that a trusted
    (governed) sandbox governs sets only one that records no sandbox (one that it created in
    Qore::SandboxManager::callDetached()), and the listeners, which belong to trusted code,
    never run on a sandboxed thread: a worker delivers the changes that it makes, and those made on a sandboxed
    thread. When the pool has capacity, a busy worker's next reader can start another worker. If that
    start fails, the reader gets \c DATA-PROVIDER-LAZY-INIT-ERROR and can retry the pending registration.
    If a thread starts but cannot register as a worker, another worker takes the queued jobs. If none is running
    or confirmed to start, all readers queued for that worker receive the same error and can retry.
    At the pool limit, readers queue for an existing worker.  The same \c DATA-PROVIDER-LAZY-INIT-ERROR applies when a
    reader that may not publish what it builds needs an output type or options that are not built yet from a
    getter that returns the actions of an application or one action while it is loading a module, or from a context
    that cannot wait for a catalog worker (one that holds the catalog lock); the callback stays pending for a later
    reader (see @ref dataprovider_deferred_output_types).
    A sandboxed or restricted reader in a type build of a REST schema (DataProvider::holdsSchemaLock()) is refused
    with it as well whenever it would wait for the worker, which can need the lock of that schema; a reader that no
    sandbox governs in such a type build is refused with \c SHARED-INIT-CYCLE when another thread initializes the
    application, whose registration can need the lock too.  Any other reader that runs registrations itself and must
    not wait for another thread, as it is loading a module or as the wait would close a cycle, gets what is registered
    so far: a list without the action that the other thread is registering, and no error.
    When an application's objects are being published outside the catalog mutex, concurrent writers for that
    application wait until the publication finishes, except when waiting would risk deadlock (an enclosing catalog-lock
    owner, a nested publication, or a module load context), in which case \c SANDBOX-REGISTRATION-BUSY is thrown and
    can be retried.  registerPendingAppAction() does not wait when it defers the registration.
    A reader can need a deferred registration that would have to wait like this (since %DataProvider 3.74): a list read
    while a module is loading can lack actions whose initialization has to wait; read again after the load.  A reader
    that asks for one application or action gets \c SANDBOX-REGISTRATION-BUSY.  In both cases the registration stays
    pending for the next reader.  A module whose initialization ends with this error cannot be loaded again in the
    process, so an initialization that asks for one application or action catches it.
    Every decision on where the code of a registration runs uses Qore::SandboxManager::isSandboxed(), so a
    registration that code restricted with parse options (ex: @ref Qore::PO_NO_UNCONTROLLED_APIS
    "PO_NO_UNCONTROLLED_APIS") makes is deferred as for any code that no sandbox governs, and its callbacks, which run
    in that code's own Program with its restrictions, run when a reader needs them, also on the catalog worker for a
    reader that may not publish what it builds; what they build records those restrictions, wherever they run, as
    the action that the code registered does, and never the reader's (qore#8853).  A reader that may not publish what
    it builds is handled as a sandboxed reader: also a reader whose creations record the restrictions of a sandboxed
    Program, of any functional domain, including code that is not restricted itself but that a sandboxed Program
    calls, such as a closure of the host's code (Qore::SandboxManager::recordsCreationProvenance(), see
    DataProviderSandboxState::mayPublishShared()), and a reader whose code is restricted in any functional domain, also
    only with parse options (the code that Qore::SandboxManager::isCallerRestricted() decides; not the host's code that
    such a Program calls, which is not restricted), as what trusted code registered must not run with the reader's
    restrictions (qore#8245): the worker runs the trusted registrations,
    output types and dynamic options (see checkAppActionOptions()) that it needs, and delivers the changes that it
    makes to the listeners
    (qore#8804).  There is no worker when the module was loaded first by code that may not
    create the worker's capability (restricted with \c PO_NO_UNCONTROLLED_APIS, or sandboxed code loading the module
    by path): then every deferred registration runs when it is registered, and so do the callbacks of an action.
    registerLazyValue() builds other shared values, such as types built from a vendored API description, on their
    first use, with @ref Qore::Thread::LazySharedValue "LazySharedValue", on the thread of the first reader, also a
    sandboxed one, with or without a worker: as trusted code for a module from the module path, and as the module's
    own code, with its provenance, for a module that sandboxed code loaded by its path, whose value is private.  Such
    a value is the exception to the rule above: the builder that a module loaded under a sandbox registered runs
    later, on the thread of its first reader, which can be another tenant or trusted code, and the other readers wait
    for it.  getLazyValue() gives a value only to the code of the %Program that registered it (the module's code, also
    when it serves a caller of the module), not to the code of a caller, of another module or of a tenant, also when
    the module's code calls that code back.  The check identifies the code that makes the call of getLazyValue(): a
    call that the module's code makes for a caller, with a callable and arguments that the caller gives it (a call
    reference to getLazyValue() itself, for example), is the module's call unless a sandboxed %Program created the
    callable (then it is a call of that %Program), so a module does not call a callable of a caller with the caller's
    arguments if they can include the ID of one of its values (issue #7601).

    The deferred initialization of an application, pending or lazy, runs on one thread at a time: a thread that
    uses the application while another thread initializes it waits until the initialization has ended.  A thread
    does not wait if it is loading a module, or if the wait would close a cycle with a thread initializing another
    application that waits for this one; a thread that holds the catalog lock runs no deferred registration.  These
    threads read what has been registered so far.  The registration of an action does not wait either when its
    application is registered already: the thread can be the one that the initialization waits for, such as a thread
    that starts the application for a module.

    A lazy registration that raises an exception is not run again, and the exception is retained as an
    initialization failure of the application (kind \c "app"); see getInitializationFailures().  When the actions
    were registered while the module was loaded, the same exception made the module fail to load.  A registration
    stopped because its thread was interrupted, cancelled or over a sandbox limit, or that ended without an
    exception, as when its thread exits, is not retained: the exception is raised to the reader, and the next reader
    runs the registration again, which replaces the actions that the stopped run registered (each run builds new
    objects for its actions, so they differ from the stopped run's).  Nothing is retained for an application
    deregistered while its registration ran.
*/
#! Holds the catalog lock for a scope, and calls a function once it has released it; for the catalog only
/** Like @ref Qore::Thread::AutoLock "AutoLock", it releases the lock when it goes out of scope, also when an
    exception is raised; then it calls the function given, which delivers the changes made while the lock was held to
    the catalog change listeners (see DataProviderActionCatalog::addCatalogChangeListener()).

    @since %DataProvider 3.11
*/
class DataProviderCatalogLock {
    private {
        Mutex lck;
        *code after_unlock;
    }

    constructor(Mutex lck, code after_unlock) {
        lck.lock();
        self.lck = lck;
        self.after_unlock = after_unlock;
    }

    #! Holds the catalog lock for a scope and leaves the delivery and the kept values to the caller
    /** For a section that runs in a lock that other threads wait for (a group of a publication batch, which runs
        with its owner's lock held): the caller delivers the changes and releases the values kept in the section
        after it has released that lock too (see DataProviderActionCatalog::runOutsideOwnerLock())
    */
    constructor(Mutex lck) {
        lck.lock();
        self.lck = lck;
    }

    #! Releases the lock, then delivers, then releases the values kept while the lock was held
    /** See DataProviderActionCatalog::keepUntilUnlocked(): a destructor of one of these values runs here, without the
        lock, and an exception that it raises is raised to the caller of the section; the values are released also
        when the function called after the unlock raises an exception, which is raised to the caller
    */
    destructor() {
        lck.unlock();
        if (!after_unlock) {
            return;
        }
        on_exit remove Priv::_catalog_released;
        call_function(after_unlock);
    }
}

#! A failure of a catalog change listener, retained by the catalog
/** @see DataProviderActionCatalog::getCatalogChangeListenerFailures()

    @since %DataProvider 3.11
*/
public hashdecl DataProviderCatalogChangeListenerFailureInfo {
    #! The listener's handle, as returned by @ref DataProviderActionCatalog::addCatalogChangeListener()
    int listener_id;
    #! The catalog revision the listener was called with
    int revision;
    #! When the listener failed
    date failed;
    #! The exception the listener raised, with its error, description and argument as plain data for all that get it,
    #! the host included: code and objects are replaced by text that names them (see
    #! @ref DataProviderActionCatalog::getCatalogChangeListenerFailures())
    hash<ExceptionInfo> error;
}

#! Receives the changes of the data provider catalog
/** Register an object of a subclass with @ref DataProviderActionCatalog::addCatalogChangeListener().  The catalog
    keeps only a weak reference to it: it is called while its owner keeps it, and is dropped once its owner releases
    it, so a listener never keeps an object or a @ref Qore::Program "Program" alive.

    @par Example
    @code{.py}
class ReferenceRearm inherits DataProviderCatalogChangeListener {
    catalogChanged(int revision) {
        # only records the change; the work runs elsewhere
        changes.push(revision);
    }
}
    @endcode

    @since %DataProvider 3.11
*/
public class DataProviderCatalogChangeListener {
    #! Called after the catalog revision advanced
    /** @param revision the catalog revision when the call was made; it is at least the revision of the change that
        caused the call; see @ref DataProviderActionCatalog::getCatalogRevision()

        @note
        - called on the thread that changed the catalog, after it released the catalog lock and the lock of any
          schema whose values it published (see @ref DataProvider::PublishedSchemaObject::runPublication()
          "PublishedSchemaObject::runPublication()"), so the listener may read the catalog and wait for a type build
          of a schema in another thread; it must return quickly and must not wait for another thread that may be
          changing the catalog
        - the listener must not use an app that is not in the catalog yet: the thread can be the one that registers it
        - calls for successive changes can run concurrently on different threads, and their revisions can arrive
          out of order; one call can stand for several changes
        - an exception raised here is retained by the catalog
          (@ref DataProviderActionCatalog::getCatalogChangeListenerFailures()) and never reaches the code that
          changed the catalog, or the other listeners
    */
    abstract catalogChanged(int revision);
}

public class DataProviderActionCatalog {
    public {
        #! Required application key set
        const hash<string, bool> RequiredAppKeys = {
            "name": True,
            "display_name": True,
            "short_desc": True,
            "desc": True,
            "groups": True,
            "logo": True,
            "logo_file_name": True,
            "logo_mime_type": True,
        };

        #! Required action key set (without action_code and path_vars, which are checked separately)
        const hash<string, bool> RequiredActionKeys = {
            "app": True,
            "action": True,
            "path": True,
            "display_name": True,
            "short_desc": True,
            "desc": True,
        };

        #! The shortest time, in microseconds, after which the catalog worker attempts an output-type callback that
        #! failed again for a reader that may not publish what it builds; it doubles with each failure up to
        #! @ref OutputTypeRetryMaxUs (see @ref dataprovider_deferred_output_types)
        const OutputTypeRetryBaseUs = 1000000;

        #! The longest time, in microseconds, between two attempts of an output-type callback that failed by the
        #! catalog worker for readers that may not publish what they build
        const OutputTypeRetryMaxUs = 60000000;

        #! How often a reader of an action has its options built again because the action was registered again meanwhile
        const MaxOptionsRounds = 10;
    }

    private:internal static reportModuleDiagnostic(LoggerLevel level, string fmt, ...) {
        if (*code sink = module_diagnostic_sink) {
            sink(level, fmt, argv);
        }
    }

    #! Runs code of a caller of the catalog (a callback, a registration, a provider) and returns its failure as plain
    #! data, or @ref nothing if it succeeded; never throws (qore#9682)
    /** The failure is copied with DataProviderSandboxState::toPlainFailure(), which is bounded, calls no code and
        raises nothing; it is not run with the cancellation of the thread deferred, so that a stop of the thread and
        the limits of its sandbox apply to it.  A stop that interrupts the copy leaves text in place of what was not
        copied, and stays pending: the next cancellation point raises it, after the caller has recorded the failure,
        which the callers do with the cancellation deferred (only the record is deferred, which takes one lock and
        calls no code of the caller).

        The original exception is released in the frame of runForFailureIntern(), which catches it, when it returns:
        a destructor that the release runs (of an object in its argument, whose last reference the exception holds,
        such as a lock that the thread still holds, whose destruction raises \c LOCK-ERROR) can raise an exception,
        which neither replaces the failure nor reaches the caller: it is reported to the module's diagnostics and
        released in a frame of its own, as is each exception that the release of the one before raises (see
        releaseQuietly()).  A try block of the same function around the try/catch is not used for this: in the
        \c ir, \c jit and \c tiered execution modes, an exception that the release of a caught exception (in a named
        catch variable) raises escapes the enclosing try block when the inner try/catch is the last statement of the
        outer try block (a bug of the core, found in the review of qore#9682); a helper that writes the failure
        through a reference argument and is called in a try block of its caller is contained in every mode.  A stop of
        the thread that such a destructor raises is not raised here either, whether it is a real one or only an error
        with its name: a real stop stays pending, and the next cancellation point raises it.

        The code is a closure of the caller, which sets what it builds in the caller's variables.  Should the copy
        not be made at all (\c STACK-LIMIT-EXCEEDED when it is called), the failure is
        \c DATA-PROVIDER-FAILURE-COPY-ERROR.

        Sites that give the caller its own exception (the host's call of a \c get_dynamic_options callback, see
        checkAppActionOptions()) do not use it: the caller's own error wins, and an error that a destructor raises when
        the caller releases it at the end of its own catch block is the caller's.
    */
    private:internal static *hash<ExceptionInfo> runForFailure(code c) {
        *hash<ExceptionInfo> failure;
        # an exception that the release of the original raised, released below in a frame of its own
        auto dropped;
        try {
            DataProviderActionCatalog::runForFailureIntern(c, \failure);
        } catch (hash<ExceptionInfo> ex) {
            dropped = ex;
            DataProviderActionCatalog::reportDropped(ex);
        }
        DataProviderActionCatalog::releaseQuietly(\dropped);
        return failure;
    }

    #! Runs the code of runForFailure() and copies its failure
    /** A function of its own, called in a try block of runForFailure(): the original exception is released when its
        frame ends, after the copy was set in \a failure, and an exception that its release raises is caught there in
        every execution mode (see runForFailure()); the placeholder is set first, so that a copy that cannot be made
        still gives a failure
    */
    private:internal static runForFailureIntern(code c, reference<*hash<ExceptionInfo>> failure) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            failure = FailureCopyError;
            failure = DataProviderSandboxState::toPlainFailure(ex);
        }
    }

    #! Calls a catalog change listener, and copies its failure (see deliverCatalogChanges())
    /** A function of its own, as runForFailureIntern(), so that the original exception is released when its frame
        ends; the failure keeps the listener's call stack, which has this function's frame
    */
    private:internal static callListener(DataProviderCatalogChangeListener listener, int revision,
            reference<*hash<ExceptionInfo>> failure) {
        try {
            listener.catalogChanged(revision);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err !== "OBJECT-ALREADY-DELETED") {
                failure = FailureCopyError;
                failure = DataProviderActionCatalog::copyListenerFailure(ex);
            }
        }
    }

    #! Releases a value that the catalog no longer needs; never throws
    /** An exception that a destructor raises when the value is released is reported (see reportDropped()) and
        released in a frame of its own, and so is one that its release raises, to a depth of
        @ref MaxReleaseDepth; one that is still raised there is kept for the life of the process, unreleased, so that
        nothing reaches the caller (see releaseIntern())
    */
    private:internal static releaseQuietly(reference<auto> v) {
        DataProviderActionCatalog::releaseIntern(\v, 0);
    }

    #! Releases a value, and in a frame of its own each exception that the release raises; see releaseQuietly()
    /** Recursive rather than a loop, as a loop is a cancellation point: a stop raised there would leave the exception
        held to the end of the frame, whose release would raise it to the caller
    */
    private:internal static releaseIntern(reference<auto> v, int depth) {
        # the exception that the release raised: held here, so that the end of the catch block does not release it
        auto next;
        try {
            remove v;
        } catch (hash<ExceptionInfo> ex) {
            next = ex;
            DataProviderActionCatalog::reportDropped(ex);
        }
        if (!exists next) {
            return;
        }
        if (depth < MaxReleaseDepth) {
            DataProviderActionCatalog::releaseIntern(\next, depth + 1);
            return;
        }
        # the last resort: kept, so that its release raises nothing here; it takes one lock and calls no code
        defer_thread_cancel(\DataProviderActionCatalog::keepUnreleased(), next);
    }

    #! Keeps an exception that releaseIntern() could not release without raising another, for the life of the process
    private:internal static keepUnreleased(auto v) {
        AutoLock al(unreleased_lck);
        push unreleased, v;
    }

    #! Reports an exception that the catalog does not raise (a release of a value that it no longer holds raised it,
    #! or the copy of a failure); never throws
    /** It is reported to the module's diagnostics, with its error and description as plain data; one that the report
        itself raises is dropped
    */
    private:internal static reportDropped(hash<ExceptionInfo> ex) {
        try {
            DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError, "the data provider catalog "
                "dropped an exception that the release of a value that it no longer holds, or the copy of a failure, "
                "raised: %s: %s", DataProviderSandboxState::toPlainString(ex.err),
                DataProviderSandboxState::toPlainString(ex.desc));
        } catch (hash<ExceptionInfo> ex1) {
        }
    }

    private:internal {
        #! Kept by the library; a subclass cannot obtain the host diagnostic sink.
        static *code module_diagnostic_sink = ProviderIndexUtil::getModuleDiagnosticSink();

        #! The deepest chain of exceptions that releaseQuietly() releases, each raised by the release of the one before
        const MaxReleaseDepth = 16;

        #! The failure that is recorded when the copy of a failure cannot be made (see runForFailure())
        const FailureCopyError = <ExceptionInfo>{
            "err": "DATA-PROVIDER-FAILURE-COPY-ERROR",
            "desc": "the failure could not be copied as plain data",
        };

        #! The exceptions that releaseQuietly() could not release without raising another (see keepUnreleased())
        static list<auto> unreleased = ();
        #! The lock of @ref unreleased
        static Mutex unreleased_lck();

        #! Static builder callback that constructs the framework-injected <tt>make-api-call</tt> action info hash
        /** Signature: <tt>hash<DataProviderActionInfo> sub (hash<DataProviderAppInfo> app)</tt>. The builder is
            normally registered once by the @c RestClientDataProvider module's init block via
            @ref setGenericApiCallActionBuilder().

            When the builder is registered, @ref registerApp() automatically calls it for every app
            whose connection scheme is REST-derived (the scheme's @c cls inherits
            @c RestClient::RestConnection) and which does not set @c disable_generic_api_call to
            @ref True. The returned action is then registered through @ref registerAction(). Apps
            that were registered before the builder was set are processed retroactively when the
            builder is first registered.

            @since DataProvider 3.5
        */
        static *code<hash<DataProviderActionInfo>(hash<DataProviderAppInfo>)> cb_build_generic_api_call_action;

        #! Name of the module that registers the generic @c make-api-call action builder
        /** Loaded on demand by @ref registerApp() when a REST-capable app is registered before the
            builder has been set — i.e. when the embedding application skipped
            @ref DataProvider::registerKnownFactories() (typically because it loaded the data-provider
            index from disk, so the persisted index advertises @c make-api-call but the live catalog
            never receives it). Loading this module runs its init block, which calls
            @ref setGenericApiCallActionBuilder() and drains the pending-app backlog.

            This is a runtime (string) load, not a @c %requires dependency, so it does not create a
            module cycle (@c RestClientDataProvider already @c %requires(reexport) @c DataProvider). The
            same name-based indirection to this module is used by @c DataProvider::FactoryMap.

            @since DataProvider 3.5
        */
        const string GenericApiCallBuilderModule = "RestClientDataProvider";

        #! The error code of a failure for code that may not read its details; see readsFailureDetails()
        const string GeneralFailureError = "DATA-PROVIDER-INITIALIZATION-FAILED";

        #! Late-bound scheme lookup hook — set by @c ConnectionProvider at init time
        /** Signature: <tt>*hash&lt;auto&gt; sub (string scheme)</tt>. Returns the
            @c ConnectionSchemeInfo hash (with @c cls) for the given scheme, or @ref NOTHING /
            throws if the scheme is unknown. Used by @ref isRestScheme() to walk the connection
            class hierarchy without forming a hard dependency on @c ConnectionProvider (which
            already @c %requires(reexport) @c DataProvider — a hard import here would create a
            cycle).

            @since DataProvider 3.5
        */
        static *code<*hash<auto>(string)> cb_lookup_scheme;

        #! Apps awaiting retroactive <tt>make-api-call</tt> registration once the builder is set
        /** Keys are app names. Populated by @ref registerApp() when a REST-capable app is registered before
            the generic API call action builder has been set; drained by @ref setGenericApiCallActionBuilder()
            and @ref clearGenericApiCallActionBuilder() when the builder becomes available.

            @since DataProvider 3.5
        */
        static hash<string, bool> pending_generic_api_call_apps = {};

        #! Apps whose <tt>make-api-call</tt> registration was stopped before its end
        /** Keys are app names.  Such an app is in the catalog without the action; the next registration of the app
            registers the action (see resumeGenericApiCallAction()).  Written without the catalog lock, as a stopped
            thread gets no lock.

            @since DataProvider 3.74
        */
        static hash<string, bool> stopped_generic_api_call_apps = {};

        #! Mutex for atomic operations
        /** Every critical section holds it with a DataProviderCatalogLock, whose destructor releases it and then
            delivers the changes made while it was held to the catalog change listeners (deliverCatalogChanges()); a
            section entered only when the lock is not held already releases it with unlockCatalog(), which does the
            same.

            No code of a caller that a sandbox governs or restricts runs with this lock held.  A thread that holds it
            starts no deferred registration and waits for none, as the thread that runs it needs the lock.  The mutex
            of the module manager may be taken with this lock held, never the other way round.
        */
        static Mutex lck();

        #! Guards the catalog change listeners; never held while a listener runs or the catalog lock is taken
        static Mutex listener_lck();

        #! Signalled when a call of a listener being removed has ended
        static Condition listener_cond();

        #! Applications currently being published outside the catalog mutex
        /** Each entry holds \c fork_gen (see Qore::get_fork_generation()) and \c done (a Counter) so concurrent
            writers wait until the native walk ends; not the PID, which is external information that the code calling
            the module may not read (qore#9153)
        */
        static hash<string, hash<auto>> publishing;

        #! Catalog change listeners by handle
        /** Each entry has \c listener (a weak reference), \c since (the revision when it was added; it is called
            only for later revisions), \c active (calls running), \c tids (thread ID -> calls running on that thread)
            and \c removed
        */
        static hash<string, hash<auto>> listeners = {};

        #! The last listener handle issued
        static int listener_seq = 0;

        #! The last catalog revision delivered to the listeners
        static int notified_revision = 0;

        #! Retained listener failures, oldest first, at most @ref MaxListenerFailures
        static list<hash<DataProviderCatalogChangeListenerFailureInfo>> listener_failures = ();

        #! Top-level master application cache keyed by application name
        static hash<string, hash<DataProviderAppInfo>> appcache = {};

        #! Master action cache, the key is \c app/action
        static hash<string, hash<DataProviderActionInfo>> top_actionmap = {};

        #! Action cache, the key is the application key, the second key is the action string
        static hash<string, hash<string, hash<DataProviderActionInfo>>> app_actionmap = {};

        #! Scheme map; keys are connection schemes
        static hash<string, list<hash<DataProviderActionInfo>>> smap = {};

        #! Actions whose options or output type are resolved on demand: app -> action -> state
        /** The options are always built before the output type, so one state is enough for both callbacks: it is that
            of \c get_options while the action has it, and that of \c get_output_type otherwise.  @ref True if the
            callback has not been called yet, @ref False if it was called and failed; an action leaves the map when it
            has neither callback any more
        */
        static hash<string, hash<string, bool>> resolve_output_types = {};

        #! The retries of the output-type callbacks that failed: app -> action -> \c attempts and \c due_us
        /** \c attempts is the number of failures since the callback was registered or last resolved, and \c due_us is
            the time on the monotonic clock, in microseconds, from which the catalog worker attempts the callback
            again for a reader that may not publish what it builds (see resolveOutputTypes()); set and removed with the
            failure that is retained (see recordDeferredFailure()), under the catalog lock
        */
        static hash<string, hash<string, hash<auto>>> output_type_retry = {};

        #! The callbacks that resolved output types: app -> action -> callback
        /** A registration of an action carrying the callback that resolved its output type is the same action
        */
        static hash<string, hash<string, code>> resolved_output_type_callbacks = {};

        #! The callbacks that resolved options (\c get_options): app -> action -> callback; as for the output types
        static hash<string, hash<string, code>> resolved_options_callbacks = {};

        #! The registrations of actions completed by their callbacks: app -> action -> registration
        /** A registration of an action equal to the one that its completed action came from is the same action: the
            registration is kept when a \c get_dynamic_options callback completes the action (see
            publishDynamicOptions()), and when registerAction() runs its callbacks at once; it keeps its callbacks, and
            what they reference, until the action is replaced or removed, as @ref resolved_output_type_callbacks does
        */
        static hash<string, hash<string, hash<DataProviderActionInfo>>> completed_registrations = {};

        #! Pending application init handler map: app -> init handler
        static hash<string, hash<auto>> initmap = {};

        #! Pending application action init handler map: app -> action -> init metadata
        static hash<string, hash<string, hash<auto>>> initactionmap = {};

        #! Lazy action registrations of registered applications: app -> registrations in registration order
        /** Each registration has the same keys as an entry of @ref initmap, with \c kind \c "app", the name of
            the registering module in \c module_name, and the registration serial of the app in \c serial; its
            \c init is the code registered; registrations made under a sandbox run when they are made, so none of
            these is bound to a sandbox; see registerLazyAppActions()
        */
        static hash<string, list<hash<auto>>> lazyactionmap = {};

        #! The last lazy registration ID; see registerLazyAppActions()
        static int lazy_reg_seq = 0;

        #! The actions registered by lazy registrations that have not ended: app -> action -> registration ID
        /** A registration that runs again, because a run was stopped (see doLazyInit()), replaces the actions that its
            stopped run registered: a run builds new objects for its actions, which differ from the stopped run's
        */
        static hash<string, hash<string, int>> lazy_action_regs = {};

        #! The registration serial of each registered application: app -> serial
        /** A lazy registration belongs to the registration of its app that it was made for; it is not retained or
            restored for an app that was deregistered, or deregistered and registered again, while it ran
        */
        static hash<string, int> app_serials = {};

        #! The last application registration serial
        static int app_serial = 0;

        #! The applications removed after a failed start, which wait for their next one: app -> the removal
        /** Set by deregisterFailedApp() and removed when the application is registered or removed with
            deregisterDynamicApp().  The deferred registrations of the actions of such an application do not run (see
            isHeld())
        */
        static hash<string, hash<DataProviderAwaitedAppInfo>> awaited_apps = {};

        #! The applications whose deferred initialization is running: app -> the initialization
        /** Each entry has the TID of the thread running the initialization in \c tid and, in \c done, a
            @ref Qore::Thread::Counter "Counter" that reaches zero when it ends.  An entry is added, under
            @ref init_lck, before the initialization removes the pending registrations it runs, and removed after
            they have run, so that another thread reading the app's state waits for it (see initPending()).  The
            entry is removed and the counter decremented without a lock, so that ending an initialization cannot
            fail, also for a thread that is interrupted, cancelled or exits
        */
        static hash<string, hash<auto>> init_owners = {};

        #! The application each thread waits to initialize: TID -> app; set under @ref init_lck
        /** Used to detect a cycle of waits between threads initializing different applications
        */
        static hash<string, string> init_waits = {};

        #! The threads that change a registry without the catalog lock: TID -> @ref True
        /** While there is one, no qualified result is published (see checkQualifiedRevision()), as the registry can be
            changed in part, and the revision advances only after the change.  An entry is added with the catalog lock
            held, so that no publication that holds the lock runs then, and removed without a lock after the revision
            has advanced, so that the end of a change cannot fail (see commitDiscoveryCatalogMutation())

            @since %DataProvider 3.74
        */
        static hash<string, bool> unlocked_mutations = {};

        #! The applications whose deferred registrations a thread runs while another thread initializes them:
        #! TID -> app -> @ref True
        /** A thread that must not wait for the thread in @ref init_owners runs what is still pending itself (see
            enterInit()).  Only hasOpenRegistrations() reads these entries: no thread waits for them, and the cycle
            check does not follow them.  An entry is added under @ref init_lck, before the thread takes a registration
            out of its table, and removed without a lock once the registrations have ended.  Only the thread itself
            writes the entries under its TID
        */
        static hash<string, hash<string, bool>> init_guests = {};

        #! Serializes taking an initialization and the cycle check; never held while an initialization runs
        static Mutex init_lck();

        #! The process that the deferred initialization state belongs to, as its fork generation (see
        #! Qore::get_fork_generation()), or -1 before the state is used; see checkFork()
        /** Not the PID, which is external information that the code calling the module may not read (qore#9153)
        */
        static int init_fork_gen = -1;

        #! The queue of the catalog worker, which runs lazy registrations for sandboxed readers; see runOnWorker()
        /** Created when the module is loaded; each job is a hash with the job's \c id and the \c app whose lazy action
            registrations run, or a delivery of catalog changes
        */
        static Queue lazy_jobs();

        #! Guards the catalog worker's state and the results of its jobs
        static Mutex lazy_worker_lck();

        #! Signalled when the catalog worker has ended a job
        static Condition lazy_job_cond();

        #! The jobs whose readers still wait: job ID -> the TID of the reader; removed by it, however its wait ends
        static hash<string, int> lazy_job_waiting = {};

        #! The results of the jobs whose readers wait: job ID -> \c error (@ref NOTHING if it succeeded)
        static hash<string, hash<auto>> lazy_job_results = {};

        #! The deferred output types and dynamic options that a queued or running job of the catalog worker attempts:
        #! \c "app/action" (an output type) or \c "options:app/action" (the dynamic options, see optionsJobKey()) ->
        #! job ID; set under @ref lazy_worker_lck
        /** A reader that may not publish what it builds waits for such a job instead of queuing another one that would
            call the same callback (see resolveOutputTypes() and checkAppActionOptions())
        */
        static hash<string, string> lazy_output_types = {};

        #! The retained failures of \c get_dynamic_options callbacks: app -> action -> the exception; set under
        #! @ref options_failure_lck
        /** A failure holds only for the registration of the action whose callback failed: registering the action
            (an equal registration of an action that is still registered is ignored and drops nothing), replacing,
            removing or completing it drops it (see setOptionsGeneration()); see checkAppActionOptions()
        */
        static hash<string, hash<string, hash<ExceptionInfo>>> options_failures = {};

        #! When the catalog worker calls a \c get_dynamic_options callback that failed again: app -> action ->
        #! \c attempts (the failures in a row) and \c due_us (see getRetryClockUs()); an action has an entry here
        #! exactly while it has one in @ref options_failures; set under @ref options_failure_lck
        static hash<string, hash<string, hash<auto>>> options_retry = {};

        #! The registration of each action with a \c get_dynamic_options callback: app -> action -> generation; set
        #! under @ref options_failure_lck
        /** A failure is retained only for the generation whose callback was called, so a callback of a registration
            that was replaced while it ran, also by an equal one, retains nothing
        */
        static hash<string, hash<string, int>> options_generations = {};

        #! The last generation given to a registration in @ref options_generations; set under @ref options_failure_lck
        static int options_generation = 0;

        #! Guards @ref options_failures, @ref options_retry and @ref options_generations; no other lock is acquired
        #! while it is held
        static Mutex options_failure_lck();

        #! The deferred output types that each queued or running job attempts: job ID -> \c "app/action" keys; set
        #! under @ref lazy_worker_lck
        static hash<string, list<string>> lazy_output_type_jobs = {};

        #! The last job ID
        static int lazy_job_seq = 0;

        #! The catalog workers running: TID -> @ref True; set under @ref lazy_worker_lck by each worker when it starts
        static hash<string, bool> lazy_workers = {};

        #! The catalog workers started that have not registered in @ref lazy_workers yet; see startLazyWorker()
        /** Includes a delivery start attempted without the lock by queueDelivery(). A thread must take a
            reservation to register (see lazyWorkerMain()).
        */
        static int lazy_workers_starting = 0;

        #! Successful starts made under the worker lock, still awaiting a worker's registration
        /** A delivery requested by an interrupted thread starts without the lock. Until a worker registers,
            readers cannot rely on that attempt succeeding. Only these TIDs and registered workers admit readers.
        */
        static hash<string, bool> lazy_confirmed_starts = {};

        #! The jobs queued or running: each worker runs one at a time; set under @ref lazy_worker_lck
        /** Counted when a job is queued and until it has ended, so that a job that a worker has taken from the queue
            but not started yet is counted (see startLazyWorker())
        */
        static int lazy_pending = 0;

        #! Requests coalesced while a delivery waits for a worker; see queueDelivery()
        /** Changed with atomic operations only, without a lock, which a thread whose sandbox is interrupted cannot take
        */
        static int lazy_delivery_requests = 0;
%ifdef QoreDebug
        #! Called when a thread that a sandbox governs requests a delivery, before it is queued (debug builds only)
        static *code delivery_test_hook;
%endif

        #! The jobs that catalog workers run: job ID -> the TID of the worker
        /** For a job on a host thread, the TID of that thread; for one that was withdrawn from the workers (see
            settleBlockedJobs()), the TID of its reader until its host thread has started: a wait for the job leads
            there.

            The checks for cycles of waits read it with @ref init_lck held, and startJob() sets it under that lock.
            startHostThread() and settleBlockedJobs() hold @ref lazy_worker_lck instead, as the two are never held
            together: the reader of the job waits then, and its wait leads to the job and back to the reader, which is
            not taken for a cycle
        */
        static hash<string, int> lazy_job_running = {};

        #! The jobs in the queue of the catalog workers that nobody has claimed: job ID -> the workers that ended
        #! without running it (see @ref MaxJobWorkerEnds); set under @ref lazy_worker_lck
        /** A job is claimed once: by the worker that took it from the queue (see claimJob()), or by
            settleBlockedJobs(), which withdraws it
        */
        static hash<string, int> lazy_job_worker_ends = {};

        #! The jobs withdrawn from the workers whose entry is still in the queue: job ID -> @ref True; set under
        #! @ref lazy_worker_lck
        /** The entry in the queue is dropped by the worker that takes it (see claimJob()), or when no worker is left
            (see settleLazyJobs())
        */
        static hash<string, bool> lazy_jobs_withdrawn = {};

        #! The jobs that run deferred registrations: app -> job ID, one for an app; guarded by @ref lazy_worker_lck
        /** Recorded from the time when the job is queued, or its host thread starts, until it has ended.  Another
            reader of the app waits for it (see waitForAppJob()); a reader that must not wait has a job that is not
            recorded
        */
        static hash<string, string> lazy_app_jobs = {};

        #! The readers that wait for the job of another reader for the same app: TID -> job ID
        /** Set under @ref lazy_worker_lck; removed by the reader without it, however its wait ends
        */
        static hash<string, string> lazy_job_joined = {};

        #! Raised with each catalog worker that ended or could not register, with @ref lazy_worker_lck held; see
        #! runOnWorker()
        static int lazy_worker_end_count = 0;

        #! The jobs that host threads run and that have not ended: job ID -> @ref True; set in startHostThread(), whose
        #! caller holds @ref lazy_worker_lck
        /** The entry stays when the wait of the reader ends, until the job has ended: a reader has at most one such
            job, whose ID it keeps in \c _host_job (see waitForHostJob())
        */
        static hash<string, bool> lazy_host_jobs = {};

        #! The process that the catalog workers run in, as its fork generation (see Qore::get_fork_generation())
        /** Not the PID, which is external information that the code calling the module may not read (qore#9153)
        */
        static int lazy_worker_fork_gen = get_fork_generation();

        #! Set by the exit hook: no worker is started afterwards, and a running one ends
        static bool lazy_worker_shutdown = False;

        #! The capability that starts the catalog worker in a thread that no sandbox governs, or @ref NOTHING
        /** Created when the module is loaded, with the exit hook that stops the worker; see initLazyWorker()
        */
        static *code lazy_worker_start = DataProviderActionCatalog::initLazyWorker();

        #! Serializes the handoff of the jobs of catalog workers to their host threads (qore#6947); see runOnWorker()
        static Mutex trusted_deferred_host_lck();

        #! Signals a spawned host thread that its TID entry is in @ref trusted_deferred_host_jobs
        static Condition trusted_deferred_host_cond();

        #! The jobs handed to host threads that have not taken them yet: TID of the host thread -> job (qore#6947)
        static hash<string, hash<auto>> trusted_deferred_host_jobs = {};

        #! The process owning @ref trusted_deferred_host_jobs, as its fork generation (reset after fork())
        /** Not the PID, which is external information that the code calling the module may not read (qore#9153)
        */
        static int trusted_deferred_host_fork_gen = get_fork_generation();

        #! The capability that starts a host thread, which no sandbox governs, for one job of a worker's sandboxed code
        static *code trusted_deferred_host_start = DataProviderActionCatalog::initTrustedDeferredHost();
%ifdef QoreDebug
        #! Test hook overriding @ref trusted_deferred_host_start (DEBUG builds only; qore#6947)
        static *code dbg_trusted_deferred_host_start_override;

        #! Test hook run by a thread that waits for the reservation of an app, with the app, after it released the
        #! catalog lock (DEBUG builds only; qore#6947); see dbgSetPublicationHooks()
        static *code dbg_publication_wait_hook;

        #! Test hook run by a publishing thread after its walk, before it takes the catalog lock again (DEBUG builds
        #! only; qore#6947); see dbgSetPublicationHooks()
        static *code dbg_publication_end_hook;
        #! the test hook of a thread that runs the pending actions of an app (DEBUG builds only); see
        #! dbgSetPendingActionsHook()
        static *code dbg_pending_actions_hook;

        #! Test hook run by a thread that publishes a batch of output types, before it takes the lock of the owner of
        #! a group, with the app and the owner (DEBUG builds only; qore#6947); see dbgSetPublicationOwnerHook()
        static *code dbg_publication_owner_hook;

        #! Test hook run by a catalog worker whose thread a stop ended, after it released the reader of its job (DEBUG
        #! builds only; qore#9682); see dbgSetWorkerStopHook()
        static *code dbg_worker_stop_hook;
        #! the test hook of a catalog worker that starts, before it takes the reservation of its start (DEBUG builds
        #! only; qore#9682); see dbgSetWorkerStartHook()
        static *code dbg_worker_start_hook;
        #! the test hook of a thread that found jobs that no catalog worker can run, before it settles them (DEBUG
        #! builds only); see dbgSetWorkerJobHooks()
        static *code dbg_blocked_jobs_hook;
        #! the test hook of a catalog worker that took a job from the queue, before it claims it (DEBUG builds only);
        #! see dbgSetWorkerJobHooks()
        static *code dbg_job_taken_hook;
        #! the test hook of a reader that is about to queue a job for the catalog workers (DEBUG builds only); see
        #! dbgSetWorkerJobHooks()
        static *code dbg_job_queue_hook;
        #! the test hook of a delivery of catalog changes, after it marked its revision as delivered (DEBUG builds
        #! only; qore#9682); see dbgSetDeliveryMarkHook()
        static *code dbg_delivery_mark_hook;
%endif

        #! Lazy values: ID -> \c value (the @ref Qore::Thread::LazySharedValue "LazySharedValue") and \c owner; see
        #! registerLazyValue()
        /** \c owner is the ID of the Program of the code that registered the value, the only code that getLazyValue()
            gives it to (qore#6843)
        */
        static hash<string, hash<auto>> lazy_values = {};

        #! The lazy values that each thread reads and that were not built when it started to: TID -> value IDs
        /** The innermost read is last; set under @ref init_lck, and removed without a lock.  A thread reading a value
            that is not built waits for the thread building it, which is one of the other threads reading it; the
            cycle check of the waits for the initialization of apps follows these waits too (see waitReaches())
        */
        static hash<string, list<string>> value_reads = {};

%ifdef QoreDebug
        #! The number of jobs queued for the catalog worker since the process started; for tests (debug builds only)
        static int lazy_jobs_submitted = 0;

        #! The number of host threads started since the process started; for tests (debug builds only)
        static int lazy_host_threads_started = 0;

        #! Signalled when a job is queued for the catalog worker; for tests (debug builds only)
        static Condition lazy_queue_cond();

        #! Replaces the clock that retries of output-type callbacks are measured by, in microseconds; for tests (debug
        #! builds only)
        static *code retry_clock;

        #! The number of waits of readers for output types that another job attempts, since the process started; for
        #! tests (debug builds only)
        static int lazy_output_type_waits = 0;

        #! Signalled under @ref init_lck when a thread starts to wait for the initialization of an app; for tests
        #! (debug builds only)
        static Condition init_wait_cond();
%endif


        #! Declared pending identities retained until the exact identity succeeds or is explicitly deregistered
        /** An empty action key represents the app itself. This registry makes a pending initializer that returns
            without registering or throwing remain visible to later discovery generations.  The value is the name of
            the module that made the registration, empty if no module did.
        */
        static hash<string, hash<string, string>> expected_initialization_map = {};

        #! Apps whose deferred initializer returned without registering the app or raising an error
        /** Their pending declaration is kept for discovery (\c expected_initialization_map), but no application
            getter returns them, so getAppNamesNoInit() leaves them out.  An app leaves the map when it is
            registered, registered pending again, or deregistered.
        */
        static hash<string, bool> unregistered_init_map = {};

        #! Retained initialization failures: app -> action (or an empty key for the app) -> failure
        static hash<string, hash<string, hash<DataProviderInitializationFailureInfo>>> initialization_failure_map = {};

        #! Monotonically increasing revision of catalog and qualification state
        static int catalog_revision = 0;

        #! Last allocated discovery generation
        static int discovery_generation = 0;

        #! Open discovery state keyed by generation
        static hash<string, hash<DataProviderDiscoveryStateInfo>> discovery_map = {};

        #! Issued qualified-discovery handle keyed by generation
        static hash<string, DataProviderQualifiedDiscovery> qualified_discovery_map = {};

        #! Lazy expected-inventory providers keyed by a stable technical owner name
        static hash<string, code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()>>
            discovery_inventory_provider_map = {};

        #! The module paths of the modules that registered the inventory providers, keyed by provider name
        /** A provider registered outside a module load has no entry; see getDiscoveryInventoryFailures()
        */
        static hash<string, string> discovery_inventory_provider_module_map = {};

        #! Revision of registered inventory callbacks and their producer-owned identity content
        static int discovery_inventory_revision = 0;

        #! Maps apps to the modules that define them: app -> module path -> module name
        /** The name is the one that the module loader has for the module (see registrationOwner()): the file of a
            module can have another name
        */
        static hash<string, hash<string, string>> appmodmap = {};

        #! The apps with uncontrolled external I/O by the module that registers them: module name -> app -> True
        /** An app is listed if it declares @ref DataProvider::DataProviderAppInfo::external_io "external_io" and not
            @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware", unless its module claims that it
            refuses the app itself (see @ref self_refused_apps); maintained with @ref appmodmap under the catalog
            lock, and read without a lock by checkFactorySandboxAccess()
        */
        static hash<string, hash<string, bool>> external_io_module_apps = {};

        #! The registered apps with uncontrolled external I/O whose module claims that it refuses them itself
        /** App -> the path and the name of the module; see the \c refused_by_module argument of registerApp().  Such an
            app is not in @ref external_io_module_apps.  Used under the catalog lock only
        */
        static hash<string, hash<string, string>> self_refused_apps = {};

        #! The Programs whose code registered the apps of modules: app -> module path -> Program ID
        /** The claim that the module of an app refuses it itself is compared with it (see checkClaimant()): the module
            of a caller is known only while it is loaded or its deferred initialization runs, and the claim is also made
            later.  It stays while the app waits for its next start, whoever removed the app after the failed start; it
            ends with an ordinary removal of the app, and with the load of the module if that fails.  Trusted code that
            names another module in \a module_context of registerPendingApp() becomes the recorded code for that module
            only if none is recorded, and only until the module registers the app itself while it is loaded, also with
            an equal definition.  A registration that runs at once is recorded when it registers the app, not before.  A
            Program ID is never used again, and it keeps no Program.  Maintained under the catalog lock
        */
        static hash<string, hash<string, int>> app_programs = {};

        #! Whether sandboxed callers may use each registered app: app -> isSandboxAllowed()
        /** @ref False for an app that declares @ref DataProvider::DataProviderAppInfo::external_io "external_io" and
            not @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware", @ref True for every other
            registered app, and no entry for an app that is not registered; maintained with @ref appcache under the
            catalog lock, and read without a lock by getDataProviderForAction(), whose common path is this one lookup
        */
        static hash<string, bool> app_sandbox_state = {};

        #! Maps actions to the modules that define them: app -> action -> module path -> module name
        static hash<string, hash<string, hash<string, string>>> actionmodmap = {};

        #! The modules that registered an app, or actions of it, now or for later: app -> module path -> True
        /** An empty path stands for the registrations that belong to no module.  Maintained for the apps that are not
            dynamic, under the catalog lock: the rollback of a failed module load removes what the module contributed,
            and the app with the last of them (see rollbackContributor())
        */
        static hash<string, hash<string, bool>> app_contributors = {};

        #! The actions that a registration belonging to no module made or repeated: app -> action -> True
        /** Such an action stays when a module that registered it as well is rolled back (see rollbackContributor())
        */
        static hash<string, hash<string, bool>> unowned_actions = {};

        #! File API map: app -> file API info
        static hash<string, hash<DataProviderFileApiInfo>> app_fileapimap = {};

        #! Deferred initialization of an app: its pending app registration
        const InitPendingApp = (1 << 0);
        #! Deferred initialization of an app: all of its pending action registrations
        const InitPendingActions = (1 << 1);
        #! Deferred initialization of an app: the pending registration of one action
        const InitPendingAction = (1 << 2);
        #! Deferred initialization of an app: its lazy action registrations
        const InitLazyActions = (1 << 3);
        #! Deferred initialization of an app: everything deferred
        const InitAll = InitPendingApp | InitPendingActions | InitLazyActions;
        #! initPending(): the caller asks for one app or action, and gets the error of a registration that has to wait
        #! for a publication where this thread cannot; a reader of a list gets the list without it
        const InitNamed = (1 << 4);

        #! runGated(): run every deferred registration
        const RunAll = 0;
        #! runGated(): run only the deferred registrations that trusted code made (on the catalog worker)
        const RunTrusted = 1;
        #! runGated(): run only the deferred registrations made under a sandbox (on a sandboxed reader's thread)
        const RunGoverned = 2;

        #! The most catalog workers that run at once: a slow registration does not delay the others
        const MaxLazyWorkers = 4;

        #! The most catalog workers that a queued job can lose before it ran: the last worker ended with the job
        #! queued, and another one was started for it (see endLazyWorker())
        const MaxJobWorkerEnds = 2;

        #! The result of runOnWorker() if another reader has a job for the app, and none was queued
        const OtherAppJob = "other-app-job";

        #! The most catalog workers that run at once: @ref MaxLazyWorkers, or fewer for a test (debug builds only)
        static int max_lazy_workers = MaxLazyWorkers;

        #! What a thread waiting for a catalog worker waits for in @ref init_waits, followed by the job's ID; it is
        #! never the beginning of an application name
        const LazyWorkerKey = "<catalog-worker>";

        #! The errors raised when a thread is stopped: interrupted, cancelled, or over a sandbox limit
        /** They are never replaced by a result: the caller gets them (see isStopFailure())
        */
        const StopFailures = {
            "PROGRAM-INTERRUPTED": True,
            "THREAD-CANCELLED": True,
            "SANDBOX-TIMEOUT": True,
            "SANDBOX-MEMORY-LIMIT": True,
            "SANDBOX-ERROR": True,
            "STACK-LIMIT-EXCEEDED": True,
        };

        #! The errors that belong to the thread that runs a registration, and not to the registration
        /** A lazy registration ended by one of them is run again by the next reader; see isTransientFailure()
        */
        const TransientFailures = StopFailures + {
            # the reader's restrictions refused a registration that it ran: the registration belongs to the next
            # reader (qore#6337)
            "INVALID-FUNCTION-ACCESS": True,
            # a wait for a lazy value (or a LazySharedValue or LazySharedMap) that would close a cycle of waits
            # (qore#7712): which thread gets the error depends on the order of the threads; the next reader runs the
            # registration again.  SHARED-INIT-ERROR (a builder that needs its own value, a value refused before it
            # is published, a LazySharedMap at its maximum size) repeats on every read: it is retained
            "SHARED-INIT-CYCLE": True,
            # a concurrent publication for the same app is in progress and could not wait (qore#6947)
            "SANDBOX-REGISTRATION-BUSY": True,
        };

        #! Valid file API write formats
        /** @see @ref DataProviderFileWriteFormats

            @since %DataProvider 3.6
        */
        const hash<string, bool> ValidWriteFormats = {
            DPFW_FILE: True,
            DPFW_BASE64: True,
            DPFW_RAW: True,
        };

        #! Default description
        const string DefaultDescription = "";
    }

    public {
        #! The most catalog change listener failures retained; see @ref getCatalogChangeListenerFailures()
        /** @since %DataProvider 3.11 */
        const MaxListenerFailures = 100;
    }

    #! Registers an app for deferred initialization / initialization on demand
    /** @param app the application to register
        @param init the initialization code that will register the app
        @param module_context optional module path to associate with the app while running \a init; with an empty path
        the app belongs to no module, also when \a init runs while a module is being loaded; only code that no sandbox
        governs may name a module other than the one that its registration belongs to (since %DataProvider 3.14); the
        app belongs to this module also if another call registers it, as the lookup of its connection scheme does
        (since %DataProvider 3.79)
        @param sandbox_allowed @ref True states that the app's declarations let sandboxed code use it (see
        isSandboxAllowed()), so that a sandboxed caller of another object of the module does not initialize the app
        first; see @ref dataprovider_pending_app_statement.  Only for a module whose connections check their own app in
        \c checkSandboxAccess(), or give it with \c setSandboxAccessApp() (both of
        \c ConnectionProvider::AbstractConnection), and whose providers do so in their constructor: a provider can also
        be created without its factory, and then no check of the module is made.  A connection whose provider is in
        another module checks its app first and loads that module afterwards.  The statement counts only from code that
        no sandbox governs and that has no restrictions, and is ignored from any other code (since %DataProvider 3.79).
        A host that serves sandboxed callers on threads that their sandbox does not govern checks a connection with
        \c ConnectionProvider::AbstractConnection::requireSandboxAccess() (since %ConnectionProvider 3.41), which
        includes the check of the connection's own app; use this argument only where such a host does.

        Code that a sandbox governs (also under a policy barrier) cannot register a pending app, as it registers no
        app (see registerApp()); for a sandboxed reader, the registrations that trusted code made run on a catalog
        worker (see @ref dataprovider_lazy_actions).  When the module has no catalog worker (it was loaded first by
        sandboxed code, or by code that may not create the worker's capability), \a init runs at once for every
        caller.  Code that no sandbox governs, also code that only parse options restrict, and the initialization of a
        module that such code loads first by its path, defer \a init and it runs as trusted code (qore#8245).  Such
        code cannot register an initialization that cannot be checked, which would run as trusted code: it is refused
        at once (see Qore::SandboxManager::checkUnrestrictedOrigin()).  Code of a sandboxed Program that a trusted
        initialization calls is checked as itself when it runs.

        The failure of \a init is retained as an initialization failure of the app (see
        @ref getInitializationFailures()), and \a init is not run again; a stop of the thread that runs it (a
        cancellation, an interrupt, a limit of its sandbox) is not its failure: \a init runs again for the next
        reader, unless it ran at once (for code that a sandbox governs, or without a catalog worker, see above), when
        the stop is raised to the registrant, and \a init is not run again.  A failure that cannot be recorded, as the
        stack of the thread that runs \a init has no room for the record (\c STACK-LIMIT-EXCEEDED, see
        @ref reportInitializationFailure()), is raised to that reader only, and \a init is not run again (qore#9682)

        If \a init has to wait for a publication of the app by another thread and its thread cannot wait, as it loads a
        module, \a init runs again for the next reader, unless it registered the app before; the actions of the app that
        it deferred with registerPendingAppAction() stay pending, and it can defer them again (since
        %DataProvider 3.74; see @ref dataprovider_lazy_actions)

        If the initialization of the module that registers the pending app fails, the pending app is dropped: \a init is
        not run any more, and the name can be registered again.  What \a init registered for the app and the module, if
        it ran before, is removed by the rollback of the module load, or when \a init ends after the failure.  The app
        is not expected any more in a discovery either (see beginDiscovery()).  This does not apply to a module that
        is loaded as a private module, nor to what \a init registers when \a module_context names another module: it
        belongs to that module.

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12); or code that no sandbox governs and that has no
        restrictions registers an initialization that cannot be checked, or restricted code names a module other than
        its own in \a module_context (since %DataProvider 3.14)

        @since DataProvider 3.0
    */
    static registerPendingApp(string app, code init, *string module_context, *bool sandbox_allowed)
            [dom=PROCESS_CONTROL] {
        # an initialization that runs as trusted code records no restrictions (qore#8245); checked first, so that the
        # refusal of one that reaches what restricted code created says so; the check below then walks and marks what
        # the initialization holds (qore#6948)
        DataProviderActionCatalog::checkTrustedInit("application", app, init);
        # an app name taken by restricted code would be denied to the module that owns it; code that a sandbox governs
        # registers only an initialization that records no sandbox (qore#7745)
        DataProviderSandboxState::checkDeferredInitOf("application", app, init);
        # the module that the app is attributed to: the caller's own, unless trusted code names another (qore#8245)
        *hash<string, string> owner = DataProviderActionCatalog::checkModuleContext(app, module_context);
        int pgm_id = DataProviderActionCatalog::getDirectCallerProgramId();
        # without a catalog worker (see initLazyWorker()), and for code that a sandbox governs, the registration runs
        # now, on this thread, so that no code registered under a sandbox runs later on another thread, where it could
        # block other tenants or trusted code; for code that a sandbox governs, detached from it (see runInitNow());
        if (DataProviderActionCatalog::registersNow()) {
            DataProviderActionCatalog::checkNotPending(app);
            DataProviderActionCatalog::runRegistrationNow({
                "init": init,
                "kind": "app",
                "app": app,
                "module_context": owner.firstKey(),
                "module_owner": owner.firstValue(),
            });
            return;
        }
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        DataProviderActionCatalog::waitForPublication(app, needs_lock);
        if (appcache{app}) {
            throw "APP-ERROR", sprintf("Application %y is already registered", app);
        }
        if (DataProviderActionCatalog::isPending(initmap{app})) {
            throw "APP-ERROR", sprintf("Application %y is already pending", app);
        }

        DataProviderActionCatalog::keepUntilUnlocked(initmap{app});
        hash<auto> registration = {
            "init": DataProviderActionCatalog::makeLazyCall(init),
            "kind": "app",
            "app": app,
            "module_context": owner.firstKey(),
            "module_owner": owner.firstValue(),
            "governed": DataProviderActionCatalog::isGoverned(),
            "registrant": DataProviderActionCatalog::addPendingRegistrant(app),
            # for a restore of this registration; see restorePending()
            "sandbox_allowed": sandbox_allowed && DataProviderActionCatalog::mayPublishBuiltValue(),
        };
        # its declarations are not known until it is initialized: a sandboxed caller of an object of the module
        # initializes it first (see DataProviderSandboxCheck), unless trusted code states that they allow it.  Set
        # before the app is pending, so that an exception cannot leave a pending app that the check does not know.  The
        # claim of an earlier removal ends first, also for the module that made it
        DataProviderActionCatalog::endRefusalClaim(app);
        if (owner.firstKey().val()) {
            DataProviderActionCatalog::setAppProgram(app, owner.firstKey(), pgm_id);
            DataProviderSandboxState::setAppPending(owner.firstValue(), app, owner.firstKey(),
                registration.sandbox_allowed);
        }
        initmap{app} = registration;
        string registrant_name = initmap{app}.registrant.firstValue() ?? "";
        expected_initialization_map{app}{""} = registrant_name;
        remove unregistered_init_map{app};
        DataProviderActionCatalog::addOpenDiscoveryExpectedIdentity(app, NOTHING, registrant_name);
        ++catalog_revision;
    }

    #! Registers an app action for deferred initialization / initialization on demand
    /** @param app the application to register
        @param action the action to register
        @param init the initialization code that will register the app

        When the module has no catalog worker, \a init runs at once, on the calling thread (see registerPendingApp());
        code that only parse options restrict (no sandbox) defers it as any code that no sandbox governs (see
        registerPendingApp()); sandboxed code cannot register a pending action (see registerAction()).  Its failure,
        a stop of the thread that runs it and a failure that cannot be recorded are handled as for
        registerPendingApp(), and so is a failure of the initialization of the module that registers it

        A call that defers \a init does not wait while another thread registers the application or an action of it.  If
        that thread registers the same action, its action is the one in the catalog, and \a init is not run after that
        (since %DataProvider 3.74)

        A module that calls this method and reads the application's actions in the same load can get them without this
        action if another thread registers the application or an action of it at that time; the registration stays
        pending, and the action is there when it is read after the load.  \a init then runs again, so it should
        register nothing else before the action: that is not taken back, and is refused as registered already

        The same applies to a module that starts a pending application by such a read: if the application's
        initialization defers its actions with this method, the application can be registered while single actions of it
        stay pending, as each action is registered on its own

        @throw APP-ERROR the action is already registered or pending
        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12); or code that no sandbox governs and that has
        no restrictions registers an initialization that cannot be checked (since %DataProvider 3.14)

        @since DataProvider 3.0
    */
    static registerPendingAppAction(string app, string action, code init) [dom=PROCESS_CONTROL] {
        # an initialization that runs as trusted code records no restrictions (qore#8245); checked first, so that the
        # refusal of one that reaches what restricted code created says so; the check below then walks and marks what
        # the initialization holds (qore#6948)
        DataProviderActionCatalog::checkTrustedInit("action", app + "/" + action, init);
        # code that a sandbox governs registers only an initialization that records no sandbox (qore#7745)
        DataProviderSandboxState::checkDeferredInitOf("action", app + "/" + action, init);
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();
        # without a catalog worker, for code that a sandbox governs, and for code with restrictions and no sandbox,
        # the registration runs now, on this thread (see registerPendingApp())
        if (DataProviderActionCatalog::registersNow()) {
            DataProviderActionCatalog::checkNotPending(app, action);
            DataProviderActionCatalog::runRegistrationNow({
                "init": init,
                "kind": "action",
                "app": app,
                "action": action,
                "module_context": owner.firstKey(),
                "module_owner": owner.firstValue(),
            });
            return;
        }
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        # no wait for a publication of the app in progress: only the pending entry is stored, which the publication
        # does not read.  A registration of the action and a removal of the app remove it when they change the catalog
        # after their own wait, so it counts as made before the publication; the rollback of the module that made it
        # removes it without a wait (see removeRegistrant()).  A module that is being loaded could not wait here (see
        # waitForPublication())
        if (app_actionmap{app}{action}) {
            throw "APP-ERROR", sprintf("Application %y action %y is already registered", app, action);
        }
        # an initialization of the app that had to wait runs again, and replaces what its earlier run made pending
        bool own_app = Priv::_app_init.app === app;
        if (DataProviderActionCatalog::isPending(initactionmap{app}{action})
                && !(own_app && Priv::_app_init.again && initactionmap{app}{action}.by_app_init)) {
            throw "APP-ERROR", sprintf("Application %y action %y is already pending", app, action);
        }

        DataProviderActionCatalog::keepUntilUnlocked(initactionmap{app}{action});
        initactionmap{app}{action} = {
            "init": DataProviderActionCatalog::makeLazyCall(init),
            "kind": "action",
            "app": app,
            "action": action,
            "module_context": owner.firstKey(),
            "module_owner": owner.firstValue(),
            "governed": DataProviderActionCatalog::isGoverned(),
            "registrant": DataProviderActionCatalog::addPendingRegistrant(app),
            "by_app_init": own_app,
        };
        string registrant_name = initactionmap{app}{action}.registrant.firstValue() ?? "";
        expected_initialization_map{app}{action} = registrant_name;
        DataProviderActionCatalog::addContributor(app, owner);
        if (!awaited_apps{app}) {
            DataProviderActionCatalog::addOpenDiscoveryExpectedIdentity(app, action, registrant_name);
        }
        ++catalog_revision;
    }

    #! Registers code that registers actions of an application when its actions are first read
    /** Use this in a module's initialization to defer building action definitions that are expensive to build,
        such as those generated from a REST schema, until the catalog is first asked for them: loading the module
        then costs nothing for them, and a program that never reads the application's actions never builds them.

        The application must be registered already.  \a init is called once, the first time that the application
        or its actions are read from the catalog (see @ref dataprovider_lazy_actions), and registers the actions
        with registerAction(); everything it registers belongs to the module that called this method, as if that
        module had registered it while it was loaded.

        Every catalog getter that uses the application, and the discovery boundaries checkpointDiscoverySnapshot() and
        sealDiscovery(), runs the application's lazy registrations first, so they return the same as if the actions
        had been registered when the module was loaded; getActionsNoInit() and getAllAppsNoInit() do not (see
        @ref dataprovider_lazy_actions).  A thread that uses the application while another thread runs its lazy
        registrations waits for them to finish.  \a init runs on the thread that first uses the application, or, for a
        sandboxed thread, on the catalog worker, so that it never runs in the sandbox of the thread that first uses the
        application; see @ref dataprovider_lazy_actions.  Sandboxed code cannot make a lazy registration: its actions
        would be decided by the declarations of an app that it does not own (see registerAction()); a deferred
        initialization that trusted code registered may make one when it runs on a sandboxed reader's thread.  Code
        that only parse options restrict (no sandbox) defers \a init as any code that no sandbox governs (see
        registerPendingApp()).

        @param app the registered application whose actions \a init registers
        @param init the code that registers the actions; an exception it raises is retained as an initialization
        failure of kind \c "app" (see getInitializationFailures()), and \a init is not called again, unless the
        exception stopped the thread (an interrupt, a cancellation or a sandbox limit), in which case the next
        reader calls \a init again

        @throw APP-ERROR the application is not registered
        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12); or code that no sandbox governs and that has
        no restrictions registers an initialization that cannot be checked (since %DataProvider 3.14)

        @par Example
        @code{.py}
DataProviderActionCatalog::registerApp(<DataProviderAppInfo>{
    "name": AppName,
    # ...
});
DataProviderActionCatalog::registerLazyAppActions(AppName, sub () {
    # the schema is parsed the first time that the app's actions are read
    MySchema::getActionSet().registerActions(AppName);
});
        @endcode

        @since %DataProvider 3.11
    */
    static registerLazyAppActions(string app, code init) [dom=PROCESS_CONTROL] {
        # an initialization that runs as trusted code records no restrictions (qore#8245); checked first, so that the
        # refusal of one that reaches what restricted code created says so; the check below then walks and marks what
        # the initialization holds (qore#6948)
        DataProviderActionCatalog::checkTrustedInit("lazy action registration", app, init);
        # code that a sandbox governs registers only an initialization that records no sandbox (qore#7745)
        DataProviderSandboxState::checkDeferredInitOf("lazy action registration", app, init);
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();
        # without a catalog worker (see initLazyWorker()) and for code that a sandbox governs (a module that sandboxed
        # code loads, also under a policy barrier), the registration runs now, on this thread, as it did when it was
        # not lazy: no code registered under a sandbox runs later on another thread, where it could block other
        # tenants or trusted code, or fail for a reader; it registers through the catalog, so it runs without the
        # catalog lock
        if (DataProviderActionCatalog::registersNow()) {
            if (!appcache{app}) {
                throw "APP-ERROR", sprintf("cannot register lazy actions for application %y, which is not "
                    "registered", app);
            }
            hash<auto> h = {
                "init": init,
                "kind": "app",
                "app": app,
                "module_context": owner.firstKey(),
                "module_owner": owner.firstValue(),
                "module_name": DataProviderActionCatalog::registrationModuleName(),
            };
            # as runRegistrationNow(), but the error of a lazy registration that runs now is raised to the caller in
            # both branches (doInitIntern(), not doInit(), which retains it as an initialization failure)
            DataProviderActionCatalog::runInitNow(sub () {
                DataProviderActionCatalog::doInitIntern(h);
            });
            return;
        }

        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        if (!appcache{app}) {
            throw "APP-ERROR", sprintf("cannot register lazy actions for application %y, which is not registered",
                app);
        }

        hash<auto> registration = {
            "init": DataProviderActionCatalog::makeLazyCall(init),
            "kind": "app",
            "app": app,
            "module_context": owner.firstKey(),
            "module_owner": owner.firstValue(),
            "module_name": DataProviderActionCatalog::registrationModuleName(),
            "serial": app_serials{app},
            "governed": DataProviderActionCatalog::isGoverned(),
            "reg_id": ++lazy_reg_seq,
        };
        if (lazyactionmap{app}) {
            lazyactionmap{app} += registration;
        } else {
            lazyactionmap{app} = (registration,);
        }
        DataProviderActionCatalog::addContributor(app, owner);
        ++catalog_revision;
    }

    #! Registers code that builds a value the first time it is used, in the context of the module registering it
    /** A module that builds something expensive and shared, such as a type built from a vendored API description,
        registers its builder when it is loaded and gets the value with getLazyValue() when it needs it, so that
        loading the module does not build it.

        The value is a @ref Qore::Thread::LazySharedValue "LazySharedValue" of the builder: it is built once, on the
        thread of its first reader, as trusted code, also for a sandboxed reader (whose interrupts do not end the
        build, but whose time and stack budgets count it), so that what the builder creates, which every reader
        shares afterwards, does not keep the reader's sandbox, and the module's own resources are not denied to it;
        other readers wait for it.  A value of a module whose initialization a sandbox governs (one that sandboxed code
        loaded by its path; a module from the module path is initialized with no sandbox provenance) is private: it
        is built as that module's code, with its provenance.  The value is built on its first read in every case, so
        an exception that the builder raises is raised to that reader, not when the module is loaded, and the next
        reader builds the value again (qore#7712).

        A builder that needs its own value, directly or through other values, raises \c SHARED-INIT-ERROR, which
        repeats on every read.  A read of a value whose builder waits, directly or through others, for the
        initialization of an app that the reading thread runs, or for a value that it builds, raises
        \c SHARED-INIT-CYCLE, and so does a builder that needs its own value through the initialization of an app:
        which thread gets it depends on the order of the threads, so a lazy registration that fails with it runs
        again for the next reader, where a registration that fails with \c SHARED-INIT-ERROR is retained (see
        getInitializationFailures()).

        The API is for modules: a value can only be registered while a module is being loaded, and lives until the
        end of the process, as the module's Program does.

        The value belongs to the code that registers it: getLazyValue() gives it only to code of the same %Program
        (the module's code, also when it reads the value for a caller of the module), and the ID is a random number,
        which the module keeps in a \c private:internal static member, so that no other code can name or read the
        value (qore#6843).

        @param builder the code that builds the value; it takes no arguments.  An exception that it raises is raised
        to the reader that built it, and the next reader builds the value again

        @return the ID of the value, for getLazyValue()

        @throw DATA-PROVIDER-LAZY-VALUE-ERROR no module is being loaded, or the %Program of the calling code cannot be
        identified

        @par Example:
        @code{.py}
class MyProvider {
    private:internal {
        static int request_type_id = DataProviderActionCatalog::registerLazyValue(
            \MyProvider::buildRequestType());
        static *MyRequestType request_type;
    }

    static MyRequestType requestType() {
        return request_type ?? (request_type = DataProviderActionCatalog::getLazyValue(request_type_id));
    }

    private static MyRequestType buildRequestType() {
        return new MyRequestType();
    }
}
        @endcode

        @since %DataProvider 3.11
    */
    static int registerLazyValue(code builder) {
        # the API is for modules, whose Programs live until the end of the process, as the values do
        if (!get_module_context_path()) {
            throw "DATA-PROVIDER-LAZY-VALUE-ERROR", "a lazy value can only be registered while a module is being "
                "loaded";
        }
        # the value belongs to the Program of the code that registers it; fails closed if it cannot be identified
        int owner = DataProviderActionCatalog::getDirectCallerProgramId();
        if (!owner) {
            throw "DATA-PROVIDER-LAZY-VALUE-ERROR", "the code that registers a lazy value cannot be identified";
        }
        # built on its first read; private for a module that sandboxed code loaded by its path (see LazySharedValue)
        LazySharedValue value(builder);
        if (value.isProcessShared()) {
            value.setPublicationClasses(DataProvider::PublishedObjectClasses);
        }
        hash<auto> v = {"value": value, "owner": owner};
        int id;
        {
            AutoLock al(lazy_worker_lck);
            # a random ID, which no other code can guess
            do {
                id = get_random_bytes(8).toHex().substr(0, 15).toInt(16);
            } while (!id || lazy_values{id.toString()});
            lazy_values{id.toString()} = v;
        }
        # a module whose load fails removes its values with its other registrations (see ImplicitModuleTransaction)
        string key = id.toString();
        ImplicitModuleTransaction::add(sub () { DataProviderActionCatalog::removeLazyValue(key); });
        return id;
    }

    #! Returns the ID of the Program of the code that called the method of this class that calls this method, or 0 if
    #! it cannot be identified
    /** The frame of the call of that method on the thread's call stack is the frame of the code that called it; its
        Program is the Program of that code (a module's, also when a module's code calls it for a caller of the
        module, and in the initialization of a module loaded at run time; a tenant's for a tenant's code, also in a
        subclass of a module's class and in a closure of the tenant that a module's code calls), as every execution
        mode records it (qore#7289, qore#7394)
    */
    private:internal static int getDirectCallerProgramId() {
        # the innermost frames are the call of get_caller_program_id(), the call of this method and the call of the
        # method, whose Program is that of the code that made the call: only the Program ID of that frame is read,
        # without building a CallStackInfo hash (qore#7564, qore#7581); fails closed if it has none
        return get_caller_program_id(2) ?? 0;
    }

    #! Removes a lazy value of a module whose load failed
    /** A build running for a reader ends into the value removed, which no other reader reaches any more
    */
    private:internal static removeLazyValue(string key) {
        # declared before the lock, so that the value (its builder, and the value built) is released after it
        *hash<auto> removed;
        AutoLock al(lazy_worker_lck);
        removed = remove lazy_values{key};
    }

    # process-wide registry getter (qore#8245)
    #! Returns a value registered with registerLazyValue(), building it the first time
    /** @param id the ID returned by registerLazyValue()

        @return the value

        The exception of a build is raised to a reader that may not publish what it builds (a reader that a sandbox
        governs, or whose code is restricted) as plain data (code and objects replaced by strings that name them)

        @note A reader waits for a value that another thread builds, also when it is loading a module: a builder must
        not load a module that one of its readers can be loading

        @throw DATA-PROVIDER-LAZY-VALUE-ERROR no value is registered with the ID by the code of the %Program of the
        calling code (only the code of the %Program that registered a value can read it), or the %Program of the
        calling code cannot be identified
        @throw SHARED-INIT-ERROR the value is needed by its own builder, directly or through other values; this
        error repeats on every read (see @ref Qore::Thread::LazySharedValue::get() "LazySharedValue::get()" for the
        other errors of the build)
        @throw SHARED-INIT-CYCLE the read would close a cycle of waits of other threads: of builders of values, or
        of initializations of apps, or the value is needed by its own builder through the initialization of an app;
        another order of the same reads can succeed, and a lazy registration that fails with it runs again for the
        next reader

        @note The calling code is the code that makes the call of this method: a call that the code of the registering
        module makes with a callable and arguments that another caller gives it, such as a call reference to this
        method, is the module's call (see @ref dataprovider_lazy_actions)

        @since %DataProvider 3.11
    */
    static auto getLazyValue(int id) {
        string key = id.toString();
        *hash<auto> e = lazy_values{key};
        # only the code of the Program that registered the value can read it; fails closed if the calling code cannot
        # be identified, and gives the same error as for an unknown ID; the Program ID of the frame of the call of this
        # method is read here, as reading it costs much less than the call of a helper (see
        # getDirectCallerProgramId())
        # (the owner of a registered value is never 0: registerLazyValue() refuses code that it cannot identify, and
        # the ID of a frame without a Program is NOTHING, which no owner equals)
        if (!e || e.owner != get_caller_program_id(1)) {
            throw "DATA-PROVIDER-LAZY-VALUE-ERROR", sprintf("no lazy value is registered with ID %d for the calling "
                "code", id);
        }
        LazySharedValue v = e.value;
        if (v.isBuilt()) {
            return v.get();
        }
        if (DataProviderActionCatalog::mayPublishBuiltValue()) {
            return DataProviderActionCatalog::readLazyValue(key, v);
        }
        # the builder runs as trusted code on the thread of the reader that needs the value first, and its exception
        # is raised to that reader (see Qore::Thread::LazySharedValue): a reader that may not publish what it builds,
        # as sandboxed code, gets it as plain data, as it gets the other failures of the catalog's callers (qore#9682)
        auto rv;
        if (*hash<ExceptionInfo> failure = DataProviderActionCatalog::runForFailure(sub () {
                rv = DataProviderActionCatalog::readLazyValue(key, v);
            })) {
            throw failure.err, failure.desc, failure.arg;
        }
        return rv;
    }

    #! Returns @ref True if the application has lazy action registrations that have not run yet
    /** @param app the application

        @return @ref True if registerLazyAppActions() was called for the application and the code it registered has
        not run yet, because the application's actions have not been read from the catalog since

        @note this method does not run the lazy registrations

        @since %DataProvider 3.11
    */
    static bool hasLazyAppActions(string app) {
        return exists lazyactionmap{app};
    }

    #! Returns @ref True if a deferred registration of the application is pending or running
    /** The deferred registrations of an application are the application itself (registerPendingApp()), its actions
        (registerPendingAppAction()) and its lazy actions (registerLazyAppActions()).  While one of them is open,
        @ref getActionsNoInit() can return the actions in part.

        A registration stays open until it has ended, so what it registers is in the catalog before it is no longer
        open.  A caller that gets @ref False and reads the registered actions after that reads everything that the
        deferred registrations that were open before have registered:
        - a registration that has to run again counts: one that has to wait for another thread
          (\c SANDBOX-REGISTRATION-BUSY), or that a stop of its thread ended
        - a registration that failed does not count, as it does not run again; see @ref getInitializationFailures()
        - a pending application or action of a module whose initialization failed does not count, as it never runs

        No registration is run or waited for, and no module is loaded.

        @param app the application

        @return @ref True if a deferred registration of the application is pending or running in any thread;
        @ref False if there is none, also if nothing is known of the application

        @par Example
        @code{.py}
# find an action without initializing its application
hash<DataProviderActionInfo> sub find_action(string app, string action) {
    # asked first: what the registrations have registered is read after that
    bool open = DataProviderActionCatalog::hasOpenRegistrations(app);
    foreach hash<DataProviderActionInfo> info in (DataProviderActionCatalog::getActionsNoInit(app)) {
        if (info.action == action) {
            return info;
        }
    }
    if (open) {
        throw "ACTION-NOT-KNOWN-YET", sprintf("%s/%s can still be registered", app, action);
    }
    throw "UNKNOWN-ACTION", sprintf("%s/%s does not exist", app, action);
}
        @endcode

        @note
        - the result is that of the moment of the call: registrations can be added, run and end in other threads
          at any time
        - only registrations that were deferred in the catalog are known: @ref False does not say that a module that
          registers its application and then its actions itself has registered all of them, nor that the generic API
          action that the catalog adds to an application is there
        - in the child of a fork(), a registration of an application or of a single action that another thread was
          running in the parent does not run again and does not count
        - the call does not wait until a module that another thread is loading is parsed and initialized

        @see
        - @ref getAppNamesNoInit()
        - @ref hasLazyAppActions()

        @since %DataProvider 3.74
    */
    static bool hasOpenRegistrations(string app) {
        DataProviderActionCatalog::checkFork();
        hash<string, bool> failed = {};
        # each round but the last finds a module that has failed since the one before
        while (exists (*hash<string, bool> found = DataProviderActionCatalog::findPendingModules(app, failed))) {
            if (!found) {
                return False;
            }
            # asked without the locks taken there; it takes only the lock of the module manager, which no load holds
            # while the module is parsed and initialized.  The failure of a module is final, so one that has not failed
            # now had not failed when its registration was found
            hash<string, hash<auto>> modules = get_module_hash();
            if (map True, keys found, !modules{$1}.init_failed) {
                return True;
            }
            # another registration can have been made meanwhile
            failed += found;
        }
        return True;
    }

    #! Returns the modules on which the answer of hasOpenRegistrations() depends
    /** @param app the application
        @param failed modules whose initialization is known to have failed

        @return the modules, without those in \a failed, that made the pending registrations of the application;
        empty if there is none, so that no registration is open; @ref nothing if one is open whatever the modules did
    */
    private:internal static *hash<string, bool> findPendingModules(string app, hash<string, bool> failed) {
        # a registration takes what it replaces out of a table and stores it in another in one section of lck
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        # nothing is changed here, so there is nothing to deliver, which would call listeners
        on_exit if (needs_lock) {
            lck.unlock();
        }
        # with init_lck held, no thread begins to run registrations.  One that ends has restored what has to run again
        # before it removes its entry, so the threads are read first and then the tables
        AutoLock al(init_lck);
        if (init_owners{app} || (map True, init_guests.iterator(), $1{app}) || lazyactionmap{app}) {
            return NOTHING;
        }
        list<hash<auto>> pending = ();
        if (initmap{app}) {
            pending += initmap{app};
        }
        if (initactionmap{app}) {
            pending += initactionmap{app}.values();
        }
        hash<string, bool> rv = {};
        foreach hash<auto> h in (pending) {
            hash<string, string> owners = h.registered.owners ?* (h.registrant ?? {});
            if (!owners.firstValue().val()) {
                return NOTHING;
            }
            # an action that several modules registered is open as long as one of them did not fail
            map rv{$1} = True, owners.iterator(), !failed{$1};
        }
        return rv;
    }

    #! Retains a structured application or action initialization failure
    /** Provider integrations that perform eager initialization should call this method before propagating an
        initialization exception. Deferred catalog initialization records failures automatically.

        A later successful registration of the same application or action clears the matching failure. Until then,
        the failure remains available across repeated discovery attempts through @ref getInitializationFailures().  It
        also stays if the load of the module that reported it fails and is rolled back, unless the rollback removes the
        application, or the registered action, that it concerns.

        @param kind initialization unit; must be \c app or \c action
        @param app exact technical application identifier
        @param action exact technical action identifier; required for an action failure and omitted for an app failure
        @param ex original exception information
        @param module_context optional module path associated with the registration

        The error, the description and the argument of the exception are retained as plain data (code and objects are
        replaced by strings that name them), as the catalog gives its failures to every caller of the process, the
        host included.  Should the copy not be made (\c STACK-LIMIT-EXCEEDED when it is called), the failure is
        retained as \c DATA-PROVIDER-FAILURE-COPY-ERROR.

        @throw INVALID-ARGUMENT-ERROR for an invalid identity
        @throw STACK-LIMIT-EXCEEDED the stack has no room for the calls that record the failure; it is not recorded
        @throw PERMISSION-DENIED the caller is the code of a sandboxed Program

        @note The failures are shared by every caller of the process, so the code of a sandboxed Program reports none.
        The code that calls this method decides, not the thread: a module that starts an application on the thread of a
        sandboxed caller reports its failure as on any other thread. If a module calls this method through a closure or
        call reference that was created for sandboxed code, the call has no effect, so that it does not replace the
        exception that is being handled: a module reports failures in its own methods, not in a closure that it
        creates on the thread of its caller.  The code of a %Program with a sandbox manager that restricts nothing is
        trusted and may report, but a sandbox governs it, so it reads failures without their details, as any such
        code does (see getInitializationFailures()).

        @since %DataProvider 3.7
    */
    static reportInitializationFailure(string kind, string app, *string action, hash<ExceptionInfo> ex,
            *string module_context = NOTHING) {
        if (!DataProviderSandboxState::mayRegisterShared()) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            if (!caller || caller.restricted) {
                if (caller.module) {
                    return;
                }
                throw "PERMISSION-DENIED", "the code of a sandboxed Program cannot report the failure of an "
                    "application or action in the process-wide data provider catalog";
            }
        }
        DataProviderActionCatalog::retainInitializationFailure(kind, app, action, ex, module_context);
    }

    #! Retains an initialization failure for the catalog's own code, and for a caller that may report one
    /** See reportInitializationFailure()
    */
    private:internal static retainInitializationFailure(string kind, string app, *string action,
            hash<ExceptionInfo> ex, *string module_context) {
        if ((kind != "app" && kind != "action") || !app.val()
                || (kind == "action" && !action.val()) || (kind == "app" && exists action)) {
            throw "INVALID-ARGUMENT-ERROR", sprintf("invalid data provider initialization failure identity: "
                "kind=%y app=%y action=%y", kind, app, action);
        }

        DataProviderActionCatalog::recordFailure(kind, app, action, ex,
            module_context ?? DataProviderActionCatalog::failureOwnerPath());
    }

    #! Returns the module path for a failure of a registration of the catalog: @ref nothing if it belongs to no module
    /** @param path the path that was kept with the registration, if any: empty if the registration was given to no module
        explicitly (see registrationOwner()); otherwise the module that a registration belongs to now
    */
    private:internal static *string failureOwnerPath(*string path) {
        *string rv = path ?? DataProviderActionCatalog::registrationModulePath();
        return rv.val() ? rv : NOTHING;
    }

    #! Records an initialization failure (see reportInitializationFailure()); the identity is valid
    /** @param kind category of initialization failure
        @param app application whose initialization failed
        @param action affected action, if any
        @param ex exception describing the failure
        @param module_context the module path that the failure gives, if any
        @param plain @ref True if \a ex is a copy as plain data already (see runForFailure()), which is not copied
        again: a stop of the thread that interrupted a second copy would replace the argument by
        \c "<value that cannot be copied>"
        @param stored called just before the failure is stored, with the catalog lock held and the cancellation of the
        thread deferred, before a stop of the thread can be raised: when the release of the catalog lock raises it, the
        caller knows that the failure is recorded

        @throw STACK-LIMIT-EXCEEDED the stack has no room for the calls that record the failure (\a stored is not
        called); a stop of the thread, when the catalog lock is released after the failure was stored
    */
    private:internal static recordFailure(string kind, string app, *string action, hash<ExceptionInfo> ex,
            *string module_context, bool plain = False, *code stored) {
        # the plain-data copies are made before the catalog lock is taken (qore#9682); they can be stopped (see
        # DataProviderSandboxState::toPlainData()); the placeholder is set first, so that a copy that cannot be made
        # at all (STACK-LIMIT-EXCEEDED when it is called) still gives a failure
        hash<ExceptionInfo> copy = FailureCopyError;
        if (plain) {
            copy = ex;
        } else {
            try {
                copy = DataProviderSandboxState::toPlainFailure(ex);
            } catch (hash<ExceptionInfo> err) {
                # the exception holds no value of the failure, so its release raises nothing
                DataProviderActionCatalog::reportDropped(err);
            }
        }
        hash<DataProviderInitializationFailureInfo> failure = <DataProviderInitializationFailureInfo>{
            "kind": kind,
            "app": app,
            "action": action,
            "error": copy.err,
            "description": copy.desc,
            "argument": copy.arg,
            "module_context": module_context,
        };

        # the lock is taken and the failure stored with the cancellation of the thread deferred (one lock, no code of
        # a caller): a pending registration that failed was taken out of its table before it ran (see runGated()),
        # and a stop of the thread that the lock raised would leave it neither pending nor failed; the stop is raised
        # when the lock is released, which delivers the change to the listeners, outside the deferral
        bool needs_lock = !lck.lockOwner();
        # (only if the lock was taken)
        on_exit if (needs_lock && lck.lockOwner()) {
            DataProviderActionCatalog::unlockCatalog();
        }
        defer_thread_cancel(\DataProviderActionCatalog::storeInitializationFailure(), needs_lock, failure, stored);
    }

    #! Stores an initialization failure (see recordFailure()); takes the catalog lock if \a lock, and calls \a stored
    #! after the store
    private:internal static storeInitializationFailure(bool lock, hash<DataProviderInitializationFailureInfo> failure,
            *code stored) {
        if (lock) {
            lck.lock();
        }
        # just before the store, which raises nothing then: a call of the callback after it could raise
        # STACK-LIMIT-EXCEEDED with the failure stored, and the registration would be restored as well
        if (stored) {
            stored();
        }
        DataProviderActionCatalog::keepUntilUnlocked(initialization_failure_map{failure.app}{failure.action ?? ""});
        initialization_failure_map{failure.app}{failure.action ?? ""} = failure;
        ++catalog_revision;
    }

    #! Returns retained application and action initialization failures
    /** A failure keeps the error code, the description and the argument of the exception as plain data, for every
        caller, the host included: code and objects in the argument are replaced by text that names them (see
        @ref reportInitializationFailure()); the location, the call stack and a chained exception are not kept
        (qore#9682)

        @param apps optional application filter; when omitted, failures for all applications are returned

        @return a snapshot of structured failures; reading the failures does not clear them

        @note For a caller that a sandbox governs, only the failures of the applications that it may use are returned
        (see isSandboxAllowed()), with their \c kind, \c app and \c action; the error and its description are general
        ones, and there is no argument and no module path.  An application that failed before it was registered is not
        among them

        @since %DataProvider 3.7
    */
    static list<hash<DataProviderInitializationFailureInfo>> getInitializationFailures(
            *list<string> apps = NOTHING) {
        list<hash<DataProviderInitializationFailureInfo>> rv
            = DataProviderActionCatalog::copyInitializationFailures(apps);
        if (DataProviderActionCatalog::readsFailureDetails()) {
            return rv;
        }
        list<hash<DataProviderInitializationFailureInfo>> reduced = ();
        foreach hash<DataProviderInitializationFailureInfo> failure in (rv) {
            if (DataProviderActionCatalog::isSandboxAllowed(failure.app)) {
                reduced += DataProviderActionCatalog::getGeneralFailure(failure);
            }
        }
        return reduced;
    }

    #! Returns a failure without its details; see readsFailureDetails()
    private:internal static hash<DataProviderInitializationFailureInfo> getGeneralFailure(
            hash<DataProviderInitializationFailureInfo> failure) {
        return <DataProviderInitializationFailureInfo>{
            "kind": failure.kind,
            "app": failure.app,
            "action": failure.action,
            "error": GeneralFailureError,
            "description": DataProviderActionCatalog::getGeneralFailureText(failure.kind, failure.app,
                failure.action),
        };
    }

    #! Returns True if the calling code may read the errors of the applications and actions of others
    /** The failures are those of every caller of the process: their texts, arguments and module paths are for code
        that no sandbox governs
    */
    private:internal static bool readsFailureDetails() {
        return !DataProviderActionCatalog::isGoverned() && !DataProviderSandboxState::isSandboxRestricted();
    }

    #! Returns the description of a failure for code that may not read its details; see readsFailureDetails()
    private:internal static string getGeneralFailureText(string kind, *string app, *string action) {
        return action
            ? sprintf("action %y of application %y could not be initialized", action, app)
            : (app ? sprintf("application %y could not be initialized", app)
                : sprintf("a %s could not be initialized", kind));
    }

    #! Returns a discovery failure as the calling code may read it; see readsFailureDetails()
    private:internal static hash<DataProviderDiscoveryFailureInfo> readerDiscoveryFailure(
            hash<DataProviderDiscoveryFailureInfo> failure, bool details) {
        if (details) {
            return failure;
        }
        return <DataProviderDiscoveryFailureInfo>{
            "generation": failure.generation,
            "kind": failure.kind,
            "phase": failure.phase,
            "identity": failure.identity,
            "app": failure.app,
            "action": failure.action,
            "error": GeneralFailureError,
            "description": DataProviderActionCatalog::getGeneralFailureText(failure.kind, failure.app,
                failure.action),
        };
    }

    #! Returns the retained failures of the given applications, or of all
    private:internal static list<hash<DataProviderInitializationFailureInfo>> copyInitializationFailures(
            *list<string> apps) {
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        hash<string, bool> filter = apps ? map {$1: True}, apps.iterator() : {};
        list<hash<DataProviderInitializationFailureInfo>> rv = ();
        foreach string app in (sort(keys initialization_failure_map)) {
            if (apps && !filter{app}) {
                continue;
            }
            foreach string failure_key in (sort(keys
                    initialization_failure_map{app})) {
                rv += initialization_failure_map{app}{failure_key};
            }
        }
        return rv;
    }

    #! Returns the current catalog/qualification revision
    /** Reading the revision is O(1). Ordinary action execution does not read or update it; only discovery and
        registration lifecycle operations use it.

        @return the current monotonically increasing catalog revision

        @since %DataProvider 3.8
    */
    static int getCatalogRevision() {
        # in the child of a fork(), a change that was running in the parent counts first
        DataProviderActionCatalog::checkFork();
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        return catalog_revision;
    }

    #! Registers a listener called after each change of the catalog revision
    /** @param listener the listener; the catalog keeps a weak reference to it, so it is called only while its owner
        keeps it, and is dropped once it has been released

        @return the listener's handle, for @ref removeCatalogChangeListener()

        The listener is called for every catalog revision after the one current when it was added (see
        @ref getCatalogRevision()); a revision that does not change does not call it.  Calls run on the thread that
        changed the catalog after it released the catalog lock; see
        @ref DataProviderCatalogChangeListener::catalogChanged() for what a listener may do.  An exception raised by a
        listener does not fail the change, nor stop the other listeners: it is retained, see
        @ref getCatalogChangeListenerFailures().

        @par Example
        @code{.py}
ReferenceRearm rearm();
int id = DataProviderActionCatalog::addCatalogChangeListener(rearm);
on_exit DataProviderActionCatalog::removeCatalogChangeListener(id);
        @endcode

        @throw DATA-PROVIDER-LISTENER-ERROR the caller is restricted or acts for restricted code, or a sandbox governs
        it and the listener records the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached()) (see @ref sandbox_process_wide_registries)

        @since %DataProvider 3.11
    */
    static int addCatalogChangeListener(DataProviderCatalogChangeListener listener) [dom=PROCESS_CONTROL] {
        # a listener runs on the threads that change the catalog, of other tenants and of trusted code; decided as
        # for every process-wide registry (see Qore::SandboxManager::checkProcessWideRegistrationOf(); qore#7745)
        # a listener of code that is not restricted, governed or not, is checked and marked (qore#6948)
        if (DataProviderSandboxState::marksSharedValue(listener)) {
            DataProviderSandboxState::markSharedValue("DATA-PROVIDER-LISTENER-ERROR", "add a catalog change listener",
                listener);
        } else if (!SandboxManager::isProcessWideRegistrationAllowedFor(listener)) {
            throw "DATA-PROVIDER-LISTENER-ERROR", "code that is restricted or acts for restricted code cannot add a "
                "catalog change listener, nor code that a sandbox governs one that records the provenance of a "
                "sandbox: it would run on the threads of other code that changes the catalog";
        }
        # taken before the listener lock, which is never held while the catalog lock is taken
        int since = getCatalogRevision();
        AutoLock al(listener_lck);
        string id = (++listener_seq).toString();
        hash<auto!> entry = {"since": since, "active": 0, "tids": {}, "removed": False, "listener": NOTHING};
        listeners{id} = entry;
        listeners{id}.listener := listener;
        return listener_seq;
    }

    #! Removes a catalog change listener
    /** @param id the handle returned by @ref addCatalogChangeListener()

        @return @ref True if the listener was registered, @ref False if not (also when it was removed already, or
        dropped because its owner released it)

        Once this returns, no call of the listener runs, except one running on this thread (a listener that removes
        itself): calls running on other threads are waited for.  A notification running meanwhile does not call it.

        @since %DataProvider 3.11
    */
    static bool removeCatalogChangeListener(int id) [dom=PROCESS_CONTROL] {
        # sandboxed code cannot add a listener, so it removes none: the listeners are trusted code's (qore#6747)
        DataProviderSandboxState::checkRegistrationOf("catalog change listener", id.toString(), NOTHING, True);
        string key = id.toString();
        int tid = gettid();
        AutoLock al(listener_lck);
        *hash<auto> entry = listeners{key};
        if (!entry || entry.removed) {
            return False;
        }
        listeners{key}.removed = True;
        while (listeners{key}.active > (listeners{key}.tids{tid} ?? 0)) {
            listener_cond.wait(listener_lck);
        }
        if (!listeners{key}.active) {
            remove listeners{key};
        }
        # otherwise this thread is in a call of the listener: the entry is removed when the call ends
        return True;
    }

    #! Returns the retained failures of catalog change listeners, oldest first
    /** A failure retains the error, the description and the argument of the exception that the listener raised as
        plain data, for all that get them, the host included (code and objects are replaced by strings that name them),
        with its location and call stack, and without a chained exception

        @param listener_id the handle of one listener; all listeners' failures when omitted

        @return at most @ref MaxListenerFailures failures; reading them does not clear them; code that a sandbox
        governs gets a general exception instead of the listener's (since %DataProvider 3.74)

        @since %DataProvider 3.11
    */
    static list<hash<DataProviderCatalogChangeListenerFailureInfo>> getCatalogChangeListenerFailures(
            *int listener_id) {
        list<hash<DataProviderCatalogChangeListenerFailureInfo>> failures;
        {
            AutoLock al(listener_lck);
            failures = exists listener_id
                ? (select listener_failures, $1.listener_id == listener_id)
                : listener_failures;
        }
        if (DataProviderActionCatalog::readsFailureDetails()) {
            return failures;
        }
        return map cast<hash<DataProviderCatalogChangeListenerFailureInfo>>($1 + {
            "error": <ExceptionInfo>{
                "err": GeneralFailureError,
                "desc": "a catalog change listener raised an exception",
            },
        }), failures;
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Runs code while this thread holds the catalog lock (debug builds only)
    /** For tests: catalog code that the catalog runs under its lock can register (see checkNotPending())

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL, or is code that a
        sandbox governs
    */
    static auto runWithCatalogLock(code c) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot hold the catalog lock from a context with restricted process control";
        }
        DataProviderActionCatalog::checkTestHookCaller();
        lck.lock();
        on_exit DataProviderActionCatalog::unlockCatalog();
        return c();
    }

    #! Refuses code that a sandbox governs: the catalog's test hooks are for trusted test code only (debug builds only)
    /** A hook that a test sets runs on the threads of every caller of the process, and runWithCatalogLock() holds the
        lock that every caller needs

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    private:internal static checkTestHookCaller() {
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
    }
    #! @endcond
%endif

    #! Throws \c APP-ERROR if an app, or an action of it, is registered or pending already
    /** Takes the catalog lock unless this thread holds it already: a registration that runs at once can be made by
        code that the catalog runs under its lock
    */
    private:internal static checkNotPending(string app, *string action) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        if (exists action) {
            if (app_actionmap{app}{action}) {
                throw "APP-ERROR", sprintf("Application %y action %y is already registered", app, action);
            }
            if (DataProviderActionCatalog::isPending(initactionmap{app}{action})) {
                throw "APP-ERROR", sprintf("Application %y action %y is already pending", app, action);
            }
            return;
        }
        if (appcache{app}) {
            throw "APP-ERROR", sprintf("Application %y is already registered", app);
        }
        if (DataProviderActionCatalog::isPending(initmap{app})) {
            throw "APP-ERROR", sprintf("Application %y is already pending", app);
        }
    }

    #! Releases the catalog lock and delivers the changes made while it was held to the catalog change listeners
    private:internal static unlockCatalog() {
        lck.unlock();
        # the values kept while the lock was held are released after it (see keepUntilUnlocked()), also if the
        # delivery raised an exception
        on_exit remove Priv::_catalog_released;
        DataProviderActionCatalog::deliverCatalogChanges();
    }

    #! Keeps a value that the catalog removes or replaces while this thread holds lck until the section releases it
    /** The catalog can hold the last reference to a value that code of a caller created (a pending registration's
        closure, a retained failure's exception argument, an action and its types and callbacks), and a destructor of
        an object that the value holds would run the code of its class while lck is held, in the middle of a change:
        there it could not use the catalog (lck is not recursive), and an exception that it raised would stop the
        change halfway.  The section that releases lck (a DataProviderCatalogLock, or unlockCatalog()) releases the
        kept values after it has released lck and delivered its changes; the section of a group of a publication
        batch leaves them, and the delivery, to runOutsideOwnerLock(), which runs them after the owner's lock too.

        Only a thread that holds lck keeps values: a value kept without it would stay until the thread's next section
        ends.  A section that releases lck in its middle and takes it again (waitForPublication() and
        publishAppsForCatalog(), around a wait and a publication walk) keeps its values in the list while lck is
        released; a section that the same thread starts and ends meanwhile releases them, early, without lck and in
        the middle of the outer change.  No code of a caller runs there, except the debug builds' test hooks (see
        dbgSetPublicationHooks()).
    */
    private:internal static keepUntilUnlocked(auto v) {
        @assert(lck.lockOwner());
        if (!exists v) {
            return;
        }
        # a list of any values: a list built from the first value would take its type
        # (taken from the thread-local variable, so that it is not copied)
        list<auto> kept = (remove Priv::_catalog_released) ?? ();
        push kept, v;
        Priv::_catalog_released = kept;
    }

    #! Calls the catalog change listeners if the revision advanced since the last delivery
    /** Does nothing while this thread holds the catalog lock: the section that releases it delivers.

        Raises only a stop of the thread (a cancellation, an interrupt or a limit of its sandbox), at a cancellation
        point after the listener call that it interrupted is recorded as ended (see endListenerCall()); the listeners
        that this delivery did not call then are called for its revision by the next delivery, at the end of the next
        section of the catalog in any thread (see reopenDelivery()), not only at the next change; a listener is called
        once for a revision.  An exception that a destructor raises when a value of a call is released is reported,
        not raised (see releaseQuietly()).

        The listeners belong to code that no sandbox governs (see addCatalogChangeListener()), and never run on a
        thread that a sandbox governs, where they would run under its policy, and could be interrupted with it: the
        changes made on such a thread are delivered by a catalog worker (see queueDelivery()).  A worker delivers the
        changes that it makes itself, so that they are delivered also when the reader that it runs a job for stops
        waiting; while it cannot be determined whether a sandbox governs the worker, it queues the delivery, and the
        reader can go on before it.
    */
    private:internal static deliverCatalogChanges() {
        bool own_job = DataProviderActionCatalog::takeOwnJob("deliver");
        if (lck.lockOwner()) {
            return;
        }
        # nothing changed since the last delivery, as after most sections: the revision only advances, and a thread
        # that advances it delivers when it releases the lock
        if (catalog_revision == notified_revision) {
            return;
        }
        # a thread that may not publish what it builds, as a thread that a sandbox governs or restricted code, leaves
        # the delivery to a worker, and takes no lock to request it, as a sandboxed thread cannot take one when its
        # sandbox is interrupted; a worker delivers its own changes; without a worker (see initLazyWorker()), there is
        # no listener that code a sandbox does not govern added, as no such code loaded the module
        if (lazy_worker_start && !own_job && !DataProviderActionCatalog::mayPublishBuiltValue()) {
            # read without the lock: a listener added meanwhile is not told of the changes made before it was added
            if (listeners && catalog_revision != notified_revision) {
                DataProviderActionCatalog::queueDelivery();
            }
            return;
        }
        int revision;
        list<hash<auto>> targets = ();
        # a stop of the thread that ends the delivery once it marked the revision as delivered (at a cancellation
        # point of a loop, or at the lock of a call) leaves the listeners that it did not call to the next delivery, at
        # the end of the next section of the catalog in any thread, which calls each listener that was not called for
        # this revision (see endListenerCall())
        bool taken;
        on_error if (taken) {
            defer_thread_cancel(\DataProviderActionCatalog::reopenDelivery(), revision);
        }
        {
            AutoLock al(listener_lck);
            # the revision only advances, so a delivery never reports an older one than an earlier delivery
            revision = catalog_revision;
            if (revision == notified_revision) {
                return;
            }
            if (!listeners) {
                notified_revision = revision;
                return;
            }
            taken = True;
            notified_revision = revision;
%ifdef QoreDebug
            DataProviderActionCatalog::runDeliveryMarkHook();
%endif
            foreach hash<auto> i in (listeners.pairIterator()) {
                # a listener that a delivery of this revision, or of a later one, called already is not called again
                if (i.value.removed || revision <= i.value.since || revision <= (i.value.notified ?? 0)) {
                    continue;
                }
                if (!(i.value.listener instanceof DataProviderCatalogChangeListener)) {
                    # its owner released it
                    if (!i.value.active) {
                        remove listeners{i.key};
                    }
                    continue;
                }
                # a strong reference for the call only
                hash<auto!> target = {"id": i.key, "listener": i.value.listener};
                targets += target;
            }
        }
        int tid = gettid();
        for (int i = 0, int e = targets.size(); i < e; ++i) {
            # the list's reference to the listener is dropped, so that it is released with the target's below
            hash<auto> target = targets[i];
            targets[i] = {};
            if (!DataProviderActionCatalog::beginListenerCall(target.id, tid)) {
                # removed while this notification ran
                DataProviderActionCatalog::releaseQuietly(\target);
                continue;
            }
            # the failure is copied as plain data (a stop of the thread that interrupts the copy stays pending), and the
            # end of the call is recorded with the cancellation of the thread deferred, so that the stop is raised after
            # it (see endListenerCall()); the original is released when callListener() returns: an exception that a
            # destructor raises then neither replaces the failure nor skips the other listeners (see runForFailure(),
            # which is not used here, as the failure keeps the listener's call stack) (qore#9682)
            *hash<ExceptionInfo> failure;
            # an exception that the release of the original raised, released below in a frame of its own
            auto dropped;
            try {
                DataProviderActionCatalog::callListener(target.listener, revision, \failure);
            } catch (hash<ExceptionInfo> ex) {
                dropped = ex;
                DataProviderActionCatalog::reportDropped(ex);
            }
            DataProviderActionCatalog::releaseQuietly(\dropped);
            string id = target.id;
            DataProviderActionCatalog::endListenerCall(id, tid, revision, failure);
            # released after the end of the call is recorded: a destructor of the listener can wait for a thread that
            # removes it, which waits for the call to end
            DataProviderActionCatalog::releaseQuietly(\target);
        }
    }

    #! Marks a revision whose delivery a stop ended as not delivered (see deliverCatalogChanges()); the cancellation of
    #! the thread is deferred
    private:internal static reopenDelivery(int revision) {
        AutoLock al(listener_lck);
        if (notified_revision == revision) {
            notified_revision = revision - 1;
        }
    }

    #! Queues a delivery of the catalog changes for a catalog worker, unless one is queued already; never throws
    /** For a thread that may not publish what it builds (see deliverCatalogChanges()); it does not wait for the
        delivery.

        Nothing here can be interrupted: a thread whose sandbox is interrupted cannot take a lock (a lock is a
        cancellation point), and the delivery would be lost until the next change.  The request is counted and the job
        queued with atomic operations and a queue push, which are no cancellation points, and a worker is started if
        none runs or is starting, with the start reserved in the same way; a start reserved past the pool's maximum
        ends at once (see lazyWorkerMain()).  At the end of the process, when no worker runs or can start, the changes
        are not delivered.
    */
    private:internal static queueDelivery() {
%ifdef QoreDebug
        if (*code hook = delivery_test_hook) {
            try {
                hook();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
%endif
        # Coalesce requests until a worker takes the delivery or its start fails.
        if (++lazy_delivery_requests != 1) {
            return;
        }
        if (lazy_worker_fork_gen != get_fork_generation()) {
            # the child of a fork(): the worker state of the parent is reset under the lock (see startLazyWorker())
            try {
                AutoLock al(lazy_worker_lck);
                DataProviderActionCatalog::startLazyWorker();
            } catch (hash<ExceptionInfo> ex) {
            }
            if (lazy_worker_fork_gen != get_fork_generation()) {
                # interrupted: the next request queues the delivery
                lazy_delivery_requests = 0;
                return;
            }
        }
        lazy_jobs.push({"deliver": True});
        if (lazy_workers || lazy_workers_starting || lazy_worker_shutdown) {
            return;
        }
        try {
            DataProviderActionCatalog::launchLazyWorker();
        } catch (hash<ExceptionInfo> ex) {
            # The delivery stays queued for the next worker.
        }
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets code that runs when a thread that a sandbox governs requests a delivery, before it is queued
    /** For tests (debug builds only): the code can interrupt the thread's sandbox at that point

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static setDeliveryTestHook(*code hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the delivery test hook of DataProviderActionCatalog", hook);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set a catalog test hook from a context with restricted process control";
        }
        delivery_test_hook = hook;
    }
    #! @endcond
%endif

    #! Records the start of a listener call unless the listener was removed
    /** Raises only a stop of the thread, which its lock raises before anything is recorded
    */
    private:internal static bool beginListenerCall(string id, int tid) {
        AutoLock al(listener_lck);
        if (!listeners{id} || listeners{id}.removed) {
            return False;
        }
        ++listeners{id}.active;
        listeners{id}.tids{tid} = (listeners{id}.tids{tid} ?? 0) + 1;
        return True;
    }

    #! Returns the failure of a listener as it is retained (qore#9682)
    /** Every caller of the process reads the retained failures, also restricted code: the error, the description and
        the argument of the exception, which the listener chooses, are retained as plain data, as the catalog's other
        failure records are; the location and the call stack, which the runtime records as plain data, are kept, and a
        chained exception is not
    */
    private:internal static hash<ExceptionInfo> copyListenerFailure(hash<ExceptionInfo> failure) {
        # one bound for the error, the description and the argument, and the copy made again if a stop ended it (see
        # DataProviderSandboxState::toPlainFailure())
        hash<ExceptionInfo> plain = DataProviderSandboxState::toPlainFailure(failure);
        return <ExceptionInfo>{
            "type": failure.type,
            "file": failure.file,
            "line": failure.line,
            "endline": failure.endline,
            "source": failure.source,
            "offset": failure.offset,
            "lang": failure.lang,
            "callstack": failure.callstack,
            "err": plain.err,
            "desc": plain.desc,
            "arg": plain.arg,
        };
    }

    #! Records the end of a listener call, and its failure (see copyListenerFailure()); never throws
    /** The end is recorded with the cancellation of the thread deferred (defer_thread_cancel()): a cancellation that
        is pending, as one that interrupted the listener stays, would otherwise be raised again by the lock, the call
        would stay active, and removeCatalogChangeListener() would wait for it forever; the next cancellation point
        raises it
    */
    private:internal static endListenerCall(string id, int tid, int revision,
            *hash<ExceptionInfo> plain_failure) {
        # released after the lock: the failure dropped from the retained ones (plain data)
        *hash<DataProviderCatalogChangeListenerFailureInfo> dropped;
        # takes no other lock and calls no code of the listener, so the deferral is bounded
        dropped = defer_thread_cancel(*hash<DataProviderCatalogChangeListenerFailureInfo> sub () {
            *hash<DataProviderCatalogChangeListenerFailureInfo> rv;
            AutoLock al(listener_lck);
            if (plain_failure) {
                listener_failures += <DataProviderCatalogChangeListenerFailureInfo>{
                    "listener_id": id.toInt(),
                    "revision": revision,
                    "failed": now_us(),
                    "error": plain_failure,
                };
                if (listener_failures.size() > MaxListenerFailures) {
                    rv = shift listener_failures;
                }
            }
            if (!--listeners{id}.tids{tid}) {
                remove listeners{id}.tids{tid};
            }
            # called for this revision: a later delivery of it does not call the listener again
            if (listeners{id} && revision > (listeners{id}.notified ?? 0)) {
                listeners{id}.notified = revision;
            }
            if (!--listeners{id}.active && listeners{id}.removed) {
                remove listeners{id};
            }
            listener_cond.broadcast();
            return rv;
        });
    }

    #! Runs a registry mutation in the same critical section as discovery sealing and publication
    /** Registry owners outside this class use this boundary when their state contributes to an authoritative
        provider index. For trusted code, the mutation and the revision increment are one linearizable operation, so a
        collector cannot observe the new registry state with the old catalog revision (or vice versa).

        This API is for registry implementations whose state is serialized with the data-provider catalog. Ordinary
        action execution does not use it; application code should use the typed registration APIs instead.

        The lock is not held while the code of a sandboxed Program runs: a mutation that such code gives, or that runs
        for a restricted or sandboxed caller, runs without it, and the revision advances after it.  Another thread can
        then observe the new registry state with the old revision, but it publishes nothing from it: from the beginning
        of such a mutation to its end, also if it raises an exception, publishQualifiedDiscovery() refuses every token
        with \c DATA-PROVIDER-DISCOVERY-STALE.

        No provider index can be published while a mutation runs, so it must be short and must not run code of the
        caller.

        @param mutation mutation callback returning whether registry state changed; the revision advances only after
            a successful callback returning @ref True

        @return the callback result

        @throw PERMISSION-DENIED the calling code is the code of a sandboxed Program, or a module makes the call through
            a closure or call reference that was created for such code; the mutation is not run then (since
            %DataProvider 3.74)

        @note A module that changes its registry for a sandboxed caller calls this method in its own methods, not in a
        closure that it creates on the thread of its caller.

        @since %DataProvider 3.8
    */
    static bool commitDiscoveryCatalogMutation(
            code<bool()> mutation) {
        if (!DataProviderSandboxState::mayRegisterShared()
                && DataProviderActionCatalog::moduleCalls(SandboxManager::getImmediateCaller(),
                    "change the revision")) {
            # unlike a mark, the call cannot be ignored: its caller would take the mutation as done
            DataProviderActionCatalog::refuseChange("change the revision");
        }
        if (!lck.lockOwner() && DataProviderActionCatalog::runUnlocked(mutation)) {
            # a nested change of the same thread ends before the outer one
            string tkey = gettid().toString();
            bool nested = unlocked_mutations{tkey} ?? False;
            on_exit if (!nested) {
                remove unlocked_mutations{tkey};
            }
            if (!nested) {
                DataProviderActionCatalog::beginUnlockedMutation(tkey);
            }
            bool changed = mutation();
            if (changed) {
                bool counted;
                # a stopped thread gets no lock, but the registry has changed, and the listeners are told
                on_exit if (!counted) {
                    ++catalog_revision;
                    try {
                        DataProviderActionCatalog::deliverCatalogChanges();
                    } catch (hash<ExceptionInfo> ex) {
                        # only a thread that no sandbox governs takes a lock for the delivery: it is stopped by the
                        # error that is being raised, and the next section of the catalog delivers the change
                    }
                }
                DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
                ++catalog_revision;
                counted = True;
            }
            return changed;
        }
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        bool changed = mutation();
        if (changed) {
            ++catalog_revision;
        }
        return changed;
    }

    #! Records that the current thread changes a registry without the catalog lock; see @ref unlocked_mutations
    /** Waits for a publication that holds the lock

        @param tkey the TID of the current thread
    */
    private:internal static beginUnlockedMutation(string tkey) {
        # the entries of the parent's threads are removed in the child of a fork() only after this was called once
        DataProviderActionCatalog::checkFork();
        # nothing has changed yet, so there is nothing to deliver
        lck.lock();
        on_exit lck.unlock();
        unlocked_mutations{tkey} = True;
    }

    #! Returns @ref True if a callback must run without the catalog lock
    /** It must when the caller is restricted from process control or governed by a sandbox, and when the code of the
        callback is of a Program that a restricting sandbox governs, also when trusted code relays it: the catalog's
        other callers would wait for it (as in ConnectionSchemeCache::publishStableRegistrySnapshot(), qore#9320)
    */
    private:internal static bool runUnlocked(code callback) {
        return SandboxManager::isSandboxed() || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)
            || SandboxManager::isCodeFromRestrictedProgram(callback);
    }

    #! Returns @ref True if a module makes a call that is attributed to a sandboxed Program, @ref False if not
    /** The code that a sandbox governs calls modules that change the catalog: a call of the code of a module is not
        attributed to the sandboxed Program, unless it is made in a closure or with a reference that was created on the
        thread of its code.

        @param caller the immediate caller of the catalog's public method
        @param action what the method does, for the exception

        @throw PERMISSION-DENIED the calling code is the code of a sandboxed Program
    */
    private:internal static bool moduleCalls(*hash<ImmediateCallerInfo> caller, string action) {
        if (caller && !caller.restricted) {
            return False;
        }
        if (caller.module) {
            return True;
        }
        DataProviderActionCatalog::refuseChange(action);
    }

    #! Raises the exception for a change of the catalog that the code of a sandboxed Program makes
    private:internal static nothing refuseChange(string action) {
        throw "PERMISSION-DENIED", sprintf("the code of a sandboxed Program cannot %s of the process-wide data provider "
            "catalog", action);
    }

    #! Registers a lazy expected-inventory provider for discovery qualification
    /** The callback must return the exact application and action identities owned by the producer without
        materializing action schemas. Callbacks are invoked without the catalog lock held.

        Registering or replacing a provider invalidates previously issued qualification tokens.

        @param name stable technical name for the inventory source
        @param provider typed callback returning the source's expected inventory

        @throw INVALID-ARGUMENT-ERROR if \a name is empty

        @since %DataProvider 3.8
    */
    static registerDiscoveryInventoryProvider(string name,
            code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()> provider) [dom=PROCESS_CONTROL] {
        # it would run in every index build, and could take a provider name from trusted code
        DataProviderSandboxState::checkRegistrationOf("discovery inventory provider", name, provider);
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () {
                DataProviderActionCatalog::registerDiscoveryInventoryProvider(name, provider);
            });
            return;
        }
        if (!name.val()) {
            throw "INVALID-ARGUMENT-ERROR",
                "a discovery inventory provider name cannot be empty";
        }
        *code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()> previous_provider;
        *string previous_module_path;
        # the module that registers the provider, if any, to which its failures belong
        *string module_path = DataProviderActionCatalog::registrationModulePath();
        {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            previous_provider = discovery_inventory_provider_map{name};
            previous_module_path = discovery_inventory_provider_module_map{name};
            discovery_inventory_provider_map{name} = provider;
            DataProviderActionCatalog::setInventoryProviderModule(name, module_path);
            ++discovery_inventory_revision;
            ++catalog_revision;
        }

        # A provider registered from module init must not survive a failed
        # module load. Restore the exact previous callback (if any) through
        # the same transaction used by apps, types, schemes, and factories.
        ImplicitModuleTransaction::add(sub () {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            if (discovery_inventory_provider_map{name} !== provider) {
                return;
            }
            if (previous_provider) {
                discovery_inventory_provider_map{name} = previous_provider;
                DataProviderActionCatalog::setInventoryProviderModule(name, previous_module_path);
            } else {
                remove discovery_inventory_provider_map{name};
                remove discovery_inventory_provider_module_map{name};
            }
            ++discovery_inventory_revision;
            ++catalog_revision;
        });
    }

    #! Marks one registered producer's lightweight identity inventory as changed
    /** Producers call this only when an exact app/action identity is added or removed. It invalidates inventory
        snapshots and qualified publication tokens without adding work to provider action execution.

        A call that a module makes with a reference or a closure that the code of a sandboxed Program created is a call
        of this code.  A call in a closure that a module created on the thread of such code changes nothing.

        @param name stable technical name passed to @ref registerDiscoveryInventoryProvider()

        @throw INVALID-ARGUMENT-ERROR if the inventory provider is not registered
        @throw PERMISSION-DENIED the calling code is the code of a sandboxed Program (since %DataProvider 3.74)

        @since %DataProvider 3.8
    */
    static markDiscoveryInventoryChanged(string name) {
        if (!DataProviderSandboxState::mayRegisterShared()
                && DataProviderActionCatalog::moduleCalls(SandboxManager::getImmediateCaller(),
                    "change the revision")) {
            return;
        }
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        if (!exists discovery_inventory_provider_map{name}) {
            throw "INVALID-ARGUMENT-ERROR", sprintf(
                "data provider discovery inventory source %y is not registered",
                name);
        }
        ++discovery_inventory_revision;
        ++catalog_revision;
    }

    #! Deregisters a producer inventory callback
    /** Existing discovery snapshots and qualified publication tokens are invalidated only when the named callback
        existed.

        @param name stable technical inventory-source name

        @since %DataProvider 3.8
    */
    static deregisterDiscoveryInventoryProvider(string name) [dom=PROCESS_CONTROL] {
        DataProviderSandboxState::checkRegistrationOf("discovery inventory provider", name, NOTHING, True);
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        if (!exists discovery_inventory_provider_map{name}) {
            return;
        }
        remove discovery_inventory_provider_map{name};
        remove discovery_inventory_provider_module_map{name};
        ++discovery_inventory_revision;
        ++catalog_revision;
    }

    #! Records the module that registered an inventory provider; must be called with the catalog lock held
    private:internal static setInventoryProviderModule(string name, *string module_path) {
        if (module_path.val()) {
            discovery_inventory_provider_module_map{name} = module_path;
        } else {
            remove discovery_inventory_provider_module_map{name};
        }
    }

    #! Adds expected identities to an open discovery generation
    /** Duplicate identities are coalesced by their exact technical app/action key.

        @param session open discovery generation
        @param expected exact app/action identities to add

        @throw INVALID-ARGUMENT-ERROR if an identity is empty or malformed
        @throw DATA-PROVIDER-DISCOVERY-SESSION-ERROR if the session is not open

        @since %DataProvider 3.8
    */
    static addDiscoveryExpectedInventory(DataProviderDiscoverySession session,
            list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected) {
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> normalized
            = DataProviderActionCatalog::normalizeDiscoveryExpectedInventory(
                expected);
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = session.getGeneration().toString();
        *hash<DataProviderDiscoveryStateInfo> state
            = discovery_map{generation_key};
        if (!state || state.session !== session) {
            throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                "data provider discovery generation %d is not open",
                session.getGeneration());
        }
        foreach hash<DataProviderDiscoveryExpectedIdentityInfo> identity in (
                normalized) {
            string key = identity.app + "/" + (identity.action ?? "");
            # the caller expects it, whatever happens to a pending registration
            remove state.declared_keys{key};
            if (!state.base_expected_keys{key}) {
                state.base_expected_keys{key} = True;
                state.base_expected += identity;
                if (!state.expected_keys{key}) {
                    state.expected_keys{key} = True;
                    state.expected += identity;
                }
            }
        }
        discovery_map{generation_key} = state;
    }

    #! Collects all registered producer inventories into an open discovery generation
    /** A provider exception becomes a structured source/inventory failure in the generation; remaining providers
        are still collected.

        @param session open discovery generation; its scope filters unselected producer identities

        @throw DATA-PROVIDER-DISCOVERY-SESSION-ERROR if the session is not open

        @since %DataProvider 3.8
    */
    static collectDiscoveryExpectedInventory(
            DataProviderDiscoverySession session) {
        hash<string, code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()>>
            providers;
        int inventory_revision;
        *hash<string, bool> app_scope;
        int generation = session.getGeneration();
        {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            *hash<DataProviderDiscoveryStateInfo> state
                = discovery_map{generation.toString()};
            if (!state || state.session !== session) {
                throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                    "data provider discovery generation %d is not open",
                    generation);
            }
            providers = discovery_inventory_provider_map;
            inventory_revision = discovery_inventory_revision;
            app_scope = state.app_scope;
        }
        list<hash<DataProviderDiscoveryFailureInfo>> failures;
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> collected
            = DataProviderActionCatalog::runDiscoveryInventoryProviders(providers, generation, app_scope,
                \failures);
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = generation.toString();
        *hash<DataProviderDiscoveryStateInfo> state
            = discovery_map{generation_key};
        if (!state || state.session !== session) {
            throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                "data provider discovery generation %d is not open",
                generation);
        }
        # Do not certify a callback snapshot that changed while callbacks ran.
        # The caller can start a new generation and collect the new exact state.
        # Preserve callback failures even for a stale snapshot: staleness is an
        # additional qualification failure, not a reason to discard the
        # machine-readable producer error that occurred in the same attempt.
        state.inventory_failures = failures;
        if (inventory_revision != discovery_inventory_revision) {
            state.inventory_revision = NOTHING;
        } else {
            state.producer_expected = collected;
            state.expected = DataProviderActionCatalog::normalizeDiscoveryExpectedInventory(
                state.base_expected + state.producer_expected);
            state.expected_keys = map {
                $1.app + "/" + ($1.action ?? ""): True
            }, state.expected.iterator();
            state.inventory_revision = inventory_revision;
        }
        discovery_map{generation_key} = state;
    }

    #! Returns the failures of the registered discovery inventory providers
    /** Calls each provider registered with @ref registerDiscoveryInventoryProvider(), without the catalog lock held,
        as @ref collectDiscoveryExpectedInventory() does, and returns a failure for each one that raises an exception;
        the inventories that the providers return are discarded.  A producer that could not register its applications
        reports it this way, for example a module whose provider source could not be loaded when the module was
        initialized: it can log the error and load without registering anything, and its inventory provider raises
        the error then.

        No discovery session is needed: a consumer that needs the complete catalog of the loaded modules, such as the
        \c qore-data-provider-i18n tool, checks with it and with @ref getInitializationFailures() that no registration
        failed, instead of taking a partial catalog for the complete one.

        @return one failure for each provider that raised an exception, in the order of the provider names; each has
        \c generation 0, \c kind \c "source", \c phase \c "inventory", the provider name in \c identity, and in
        \c module_context the path of the module that registered the provider while it was loaded, or @ref nothing
        if it was registered outside a module load; the exception's error, description and argument are kept as
        plain data, for all that get them, the host included (code and objects are replaced by strings that name them);
        code that a sandbox governs gets a general error and description instead, and no \c module_context (since
        %DataProvider 3.74)

        @par Example
        @code{.py}
foreach hash<DataProviderDiscoveryFailureInfo> failure in (DataProviderActionCatalog::getDiscoveryInventoryFailures()) {
    stderr.printf("inventory source %y failed: %s: %s\n", failure.identity, failure.error, failure.description);
}
        @endcode

        @since %DataProvider 3.13
    */
    static list<hash<DataProviderDiscoveryFailureInfo>> getDiscoveryInventoryFailures() {
        hash<string, code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()>> providers;
        hash<string, string> module_paths;
        {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            providers = discovery_inventory_provider_map;
            module_paths = discovery_inventory_provider_module_map;
        }
        list<hash<DataProviderDiscoveryFailureInfo>> failures;
        # a failure belongs to the module that registered its provider
        DataProviderActionCatalog::runDiscoveryInventoryProviders(providers, 0, NOTHING, \failures, module_paths);
        bool details = DataProviderActionCatalog::readsFailureDetails();
        return map DataProviderActionCatalog::readerDiscoveryFailure($1, details), failures;
    }

    #! Calls the given discovery inventory providers; must be called without the catalog lock held
    /** @param providers the providers to call
        @param generation the discovery generation of the failures
        @param app_scope the applications whose identities are returned; all when missing
        @param failures returns one failure for each provider that raised an exception
        @param module_paths if given, the \c module_context of a failure is the module path of its provider here, and
        missing if it has none; otherwise it is the provider name

        @return the normalized identities that the providers returned
    */
    private:internal static list<hash<DataProviderDiscoveryExpectedIdentityInfo>> runDiscoveryInventoryProviders(
            hash<string, code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()>> providers, int generation,
            *hash<string, bool> app_scope, reference<list<hash<DataProviderDiscoveryFailureInfo>>> failures,
            *hash<string, string> module_paths) {
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> collected
            = new list<hash<DataProviderDiscoveryExpectedIdentityInfo>>();
        failures = new list<hash<DataProviderDiscoveryFailureInfo>>();
        foreach string name in (sort(keys providers)) {
            # the failure is kept as plain data, and the original released, as for a callback (see runForFailure())
            if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
                    code<list<hash<DataProviderDiscoveryExpectedIdentityInfo>>()>
                        provider = providers{name};
                    list<hash<DataProviderDiscoveryExpectedIdentityInfo>> inventory
                        = DataProviderActionCatalog::normalizeDiscoveryExpectedInventory(
                            provider());
                    if (app_scope) {
                        inventory = map $1, inventory, app_scope{$1.app};
                    }
                    collected += inventory;
                })) {
                hash<DataProviderDiscoveryFailureInfo> failure = <DataProviderDiscoveryFailureInfo>{
                    "generation": generation,
                    "kind": "source",
                    "phase": "inventory",
                    "identity": name,
                    "error": ex.err,
                    "description": ex.desc,
                    "argument": ex.arg,
                };
                if (!exists module_paths) {
                    failure.module_context = name;
                } else if (exists module_paths{name}) {
                    failure.module_context = module_paths{name};
                }
                failures += failure;
            }
        }
        return collected;
    }

    #! Starts one generation-scoped discovery qualification session
    /** @param expected optional exact app/action inventory fragments
        @param apps optional exact application scope for pending identities registered while the session is open
        @return an opaque open-session handle

        The pending registrations (see registerPendingApp() and registerPendingAppAction()) are expected as well, also
        those made while the session is open, unless the initialization of the module that made them fails.  What
        \a expected, addDiscoveryExpectedInventory() or a producer inventory gives stays expected in any case.  The
        catalog does not report the failure of the load of a module; the code that loads the module does that with
        reportDiscoveryFailure().

        @throw INVALID-ARGUMENT-ERROR if an expected identity is empty or malformed

        @since %DataProvider 3.8
    */
    static DataProviderDiscoverySession beginDiscovery(
            list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected
                = (), *list<string> apps = NOTHING) {
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> normalized
            = DataProviderActionCatalog::normalizeDiscoveryExpectedInventory(
                expected);
        if (exists apps && !apps) {
            throw "INVALID-ARGUMENT-ERROR",
                "a discovery application scope cannot be empty";
        }
        foreach string app in (apps) {
            if (!app.val()) {
                throw "INVALID-ARGUMENT-ERROR",
                    "a discovery application scope cannot contain an empty identity";
            }
        }
        hash<string, bool> expected_keys = map {
            $1.app + "/" + ($1.action ?? ""): True
        }, normalized.iterator();
        *hash<string, bool> app_scope = apps
            ? map {$1: True}, apps.iterator() : NOTHING;
        hash<string, string> declared_keys = {};
        # in the child of a fork(), a change that was running in the parent counts before the generation starts
        DataProviderActionCatalog::checkFork();
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        hash<string, hash<auto>> modules = expected_initialization_map ? get_module_hash() : {};
        foreach string declared_app in (sort(keys
                expected_initialization_map)) {
            if (app_scope && !app_scope{declared_app}) {
                continue;
            }
            foreach string declared_action in (sort(keys
                    expected_initialization_map{declared_app})) {
                string key = declared_app + "/" + declared_action;
                string registrant_name = expected_initialization_map{declared_app}{declared_action};
                # an action whose app waits for its next start is not expected before the app is there
                if (!expected_keys{key} && !modules{registrant_name}.init_failed
                        && !(declared_action.val() && awaited_apps{declared_app})) {
                    expected_keys{key} = True;
                    declared_keys{key} = registrant_name;
                    hash<DataProviderDiscoveryExpectedIdentityInfo> identity
                        = <DataProviderDiscoveryExpectedIdentityInfo>{
                            "app": declared_app,
                        };
                    if (declared_action.val()) {
                        identity.action = declared_action;
                    }
                    normalized += identity;
                }
            }
        }
        int generation = ++discovery_generation;
        DataProviderDiscoverySession session
            = new DataProviderDiscoverySession(generation);
        discovery_map{generation.toString()}
            = <DataProviderDiscoveryStateInfo>{
            "start_revision": catalog_revision,
            "snapshot_revision": NOTHING,
            "expected": normalized,
            "base_expected": normalized,
            "producer_expected": new list<hash<DataProviderDiscoveryExpectedIdentityInfo>>(),
            "failures": new list<hash<DataProviderDiscoveryFailureInfo>>(),
            "inventory_failures": new list<hash<DataProviderDiscoveryFailureInfo>>(),
            "session": session,
            "inventory_revision": discovery_inventory_provider_map
                ? NOTHING : discovery_inventory_revision,
            "base_expected_keys": expected_keys,
            "expected_keys": expected_keys,
            "declared_keys": declared_keys,
            "app_scope": app_scope,
        };
        return session;
    }

    #! Records the revision at which an authoritative consumer starts copying registry state
    /** Source loading, deferred initialization, and producer-inventory collection must finish before this call.
        The consumer then copies its candidate output and calls @ref sealDiscovery(). Any catalog or participating
        registry mutation between this checkpoint and sealing is reported as a structured stale-snapshot failure.

        The lazy action registrations of the applications in the generation's scope (see registerLazyAppActions())
        are run before the revision is recorded.

        @param session open discovery generation

        @throw DATA-PROVIDER-DISCOVERY-SESSION-ERROR if the session is not open

        @since %DataProvider 3.8
    */
    static checkpointDiscoverySnapshot(DataProviderDiscoverySession session) {
        # lazy action registrations are part of the registered state that the snapshot describes
        DataProviderActionCatalog::initDiscoveryLazyActions(session);
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = session.getGeneration().toString();
        *hash<DataProviderDiscoveryStateInfo> state
            = discovery_map{generation_key};
        if (!state || state.session !== session) {
            throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                "data provider discovery generation %d is not open",
                session.getGeneration());
        }
        state.snapshot_revision = catalog_revision;
        discovery_map{generation_key} = state;
    }

    #! Adds one pending registration identity to every applicable open discovery session
    /** @param app the name of the app
        @param action the name of the action, if any
        @param registrant_name the name of the module that makes the registration, empty if no module does
    */
    private:internal static addOpenDiscoveryExpectedIdentity(string app,
            *string action, string registrant_name) {
        string identity_key = app + "/" + (action ?? "");
        foreach hash<auto> entry in (discovery_map.pairIterator()) {
            hash<DataProviderDiscoveryStateInfo> state = entry.value;
            if (state.app_scope && !state.app_scope{app}) {
                continue;
            }
            if (state.base_expected_keys{identity_key}) {
                # registered for later again; what the caller expects is not in declared_keys
                if (exists state.declared_keys{identity_key}) {
                    discovery_map{entry.key}.declared_keys{identity_key} = registrant_name;
                }
                continue;
            }
            state.base_expected_keys{identity_key} = True;
            state.declared_keys{identity_key} = registrant_name;
            hash<DataProviderDiscoveryExpectedIdentityInfo> identity
                = <DataProviderDiscoveryExpectedIdentityInfo>{
                    "app": app,
                };
            if (action) {
                identity.action = action;
            }
            state.base_expected += identity;
            if (!state.expected_keys{identity_key}) {
                state.expected_keys{identity_key} = True;
                state.expected += identity;
            }
            discovery_map{entry.key} = state;
        }
    }

    #! Returns the identities that are expected when a discovery is sealed
    /** An identity that only a pending registration gave is not expected if the initialization of the module that made
        the registration failed, unless it is registered.  What the caller or a producer inventory expects stays
        expected.  The catalog lock is held

        @param state the state of the discovery

        @return the identities
    */
    private:internal static list<hash<DataProviderDiscoveryExpectedIdentityInfo>> getExpectedIdentities(
            hash<DataProviderDiscoveryStateInfo> state) {
        if (!state.declared_keys) {
            return state.expected;
        }
        hash<string, hash<auto>> modules = get_module_hash();
        hash<string, bool> dropped = map {$1.key: True}, state.declared_keys.pairIterator(),
            modules{$1.value}.init_failed;
        dropped -= map $1.app + "/" + ($1.action ?? ""), state.producer_expected;
        return map $1, state.expected, !dropped{$1.app + "/" + ($1.action ?? "")}
            || ($1.action ? exists app_actionmap{$1.app}{$1.action} : exists appcache{$1.app});
    }

    #! Validates and coalesces exact discovery identities
    private:internal static list<hash<DataProviderDiscoveryExpectedIdentityInfo>>
            normalizeDiscoveryExpectedInventory(
                list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected) {
        hash<string, bool> seen;
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> normalized
            = new list<hash<DataProviderDiscoveryExpectedIdentityInfo>>();
        foreach hash<DataProviderDiscoveryExpectedIdentityInfo> identity in (
                expected) {
            if (!identity.app.val() || (exists identity.action
                    && !identity.action.val())) {
                throw "INVALID-ARGUMENT-ERROR", sprintf(
                    "invalid expected data provider identity: %y", identity);
            }
            string key = identity.app + "/" + (identity.action ?? "");
            if (!seen{key}) {
                seen{key} = True;
                normalized += identity;
            }
        }
        return normalized;
    }

    #! Adds a structured failure to an open discovery generation
    /** This API is for discovery-source and publication-boundary failures that do not originate in a deferred
        app/action initializer. Such initializer failures are retained by @ref reportInitializationFailure() and
        merged automatically when the session is sealed.

        @param session open discovery generation
        @param kind failing boundary: source, factory, app, action, or scheme
        @param phase qualification phase
        @param identity exact technical failure identity
        @param error original error code
        @param description original error description
        @param argument original exception argument
        @param app exact technical application identifier, when applicable
        @param action exact technical action identifier, when applicable
        @param module_context owner module path, when known

        The argument is retained as plain data (code and objects are replaced by strings that name them; no code of
        the argument is called), as the catalog gives its failures to every caller of the process, the host
        included.

        @throw INVALID-ARGUMENT-ERROR if a required failure field is empty
        @throw DATA-PROVIDER-DISCOVERY-SESSION-ERROR if the session is not open

        @since %DataProvider 3.8
    */
    static reportDiscoveryFailure(DataProviderDiscoverySession session,
            string kind, string phase, string identity, string error,
            string description, auto argument = NOTHING,
            *string app = NOTHING, *string action = NOTHING,
            *string module_context = NOTHING) {
        if (!kind.val() || !phase.val() || !identity.val()
                || !error.val()) {
            throw "INVALID-ARGUMENT-ERROR", sprintf(
                "invalid data provider discovery failure: kind=%y phase=%y identity=%y error=%y",
                kind, phase, identity, error);
        }
        # the plain-data copy is made before the catalog lock is taken, and calls no code of the argument (qore#9682)
        auto plain_argument = DataProviderSandboxState::toPlainData(argument);
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = session.getGeneration().toString();
        *hash<DataProviderDiscoveryStateInfo> state
            = discovery_map{generation_key};
        if (!state || state.session !== session) {
            throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                "data provider discovery generation %d is not open",
                session.getGeneration());
        }
        state.failures += <DataProviderDiscoveryFailureInfo>{
            "generation": session.getGeneration(),
            "kind": kind,
            "phase": phase,
            "identity": identity,
            "app": app,
            "action": action,
            "error": error,
            "description": description,
            "argument": plain_argument,
            "module_context": module_context,
        };
        discovery_map{generation_key} = state;
    }

    #! Aborts an open discovery generation
    /** Safe to call after sealing or after an earlier abort.

        @param session discovery generation to abort

        @since %DataProvider 3.8
    */
    static abortDiscovery(DataProviderDiscoverySession session) {
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = session.getGeneration().toString();
        if (discovery_map{generation_key}.session === session) {
            remove discovery_map{generation_key};
        }
    }

    #! Returns @ref True if the given discovery failure belongs to one application or action only
    /** Such a failure makes its application or action unavailable without affecting any other: an application or
        action whose initialization failed (phase \c registration), an expected application or action that is not
        registered (phase \c expected-inventory), an application that cannot be published because it has no module
        path or its connection scheme is not registered (phase \c publication), and an action whose metadata is not
        plain data (phase \c serialize-action-metadata).  Failures of discovery sources, factories, and the catalog
        itself, such as a stale snapshot, affect more than one application and are not application failures.

        @param failure the discovery failure

        @return @ref True if the failure identifies an application and is one of the failures above

        @par Example
        @code{.py}
list<hash<DataProviderDiscoveryFailureInfo>> blocking = map $1, report.failures,
    !DataProviderActionCatalog::isAppDiscoveryFailure($1);
        @endcode

        @see sealDiscovery()

        @since %DataProvider 3.9
    */
    static bool isAppDiscoveryFailure(hash<DataProviderDiscoveryFailureInfo> failure) {
        if (!failure.app.val()) {
            return False;
        }
        switch (failure.phase) {
            case "registration":
            case "expected-inventory":
                return failure.kind == "app" || failure.kind == "action";
            case "publication":
                return failure.kind == "app" || failure.kind == "scheme";
            case "serialize-action-metadata":
                return failure.kind == "action";
        }
        return False;
    }

    #! Seals and qualifies one discovery generation
    /** @param session open discovery generation
        @param record_app_failures if @ref True, the failures of individual applications and actions (see
            @ref isAppDiscoveryFailure()) do not block the generation; they are returned in the \c unavailable member
            of the report, which is then not \c complete, so that the consumer can record them; only the other
            failures block the generation

        @return an opaque qualification token bound to the current catalog revision

        The lazy action registrations of the applications in the generation's scope (see registerLazyAppActions())
        are run first; after checkpointDiscoverySnapshot(), only those made since then remain, and they change the
        catalog revision, which is reported as a stale snapshot.

        @throw DATA-PROVIDER-DISCOVERY-ERROR if an expected identity is missing or any applicable structured failure
            remains (with \a record_app_failures, only a failure that is not an application failure); the exception
            argument is a @ref DataProviderDiscoveryReportInfo record
        @throw DATA-PROVIDER-DISCOVERY-SESSION-ERROR if the session is not open

        @note For code that a sandbox governs, the report names every application, action and source in the
        generation's scope that failed, also those that the code may not use, as an identity that is left out would make
        the catalog look complete.  Their errors, descriptions and arguments are replaced by general ones (since
        %DataProvider 3.74).

        @par Example
        @code{.py}
# an index is published with the failed apps and actions recorded as unavailable
DataProviderQualifiedDiscovery qualification = DataProviderActionCatalog::sealDiscovery(session, True);
map log("unavailable: %s: %s", $1.identity, $1.error), qualification.getReport().unavailable;
        @endcode

        @since %DataProvider 3.8; \a record_app_failures since %DataProvider 3.9
    */
    static DataProviderQualifiedDiscovery sealDiscovery(
            DataProviderDiscoverySession session, bool record_app_failures = False) {
        # lazy action registrations are part of the registered state that is qualified
        DataProviderActionCatalog::initDiscoveryLazyActions(session);
        # code that a sandbox governs gets the failures of others without their details
        bool details = DataProviderActionCatalog::readsFailureDetails();
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        int generation = session.getGeneration();
        string generation_key = generation.toString();
        *hash<DataProviderDiscoveryStateInfo> state
            = discovery_map{generation_key};
        if (!state || state.session !== session) {
            throw "DATA-PROVIDER-DISCOVERY-SESSION-ERROR", sprintf(
                "data provider discovery generation %d is not open",
                generation);
        }
        remove discovery_map{generation_key};

        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected
            = DataProviderActionCatalog::getExpectedIdentities(state);
        list<hash<DataProviderDiscoveryFailureInfo>> failures
            = state.failures + (map DataProviderActionCatalog::readerDiscoveryFailure($1, details),
                state.inventory_failures);
        if (exists state.snapshot_revision
                && state.snapshot_revision != catalog_revision) {
            failures += <DataProviderDiscoveryFailureInfo>{
                "generation": generation,
                "kind": "source",
                "phase": "catalog-snapshot-stale",
                "identity": "data-provider-catalog",
                "error": "DATA-PROVIDER-DISCOVERY-SNAPSHOT-STALE",
                "description": sprintf(
                    "data provider catalog changed from revision %d to %d while the authoritative snapshot was "
                        "copied", state.snapshot_revision, catalog_revision),
            };
        }
        if (state.inventory_revision != discovery_inventory_revision) {
            failures += <DataProviderDiscoveryFailureInfo>{
                "generation": generation,
                "kind": "source",
                "phase": "inventory-stale",
                "identity": "discovery-inventory",
                "error": "DATA-PROVIDER-DISCOVERY-INVENTORY-STALE",
                "description": "data provider discovery inventory changed after its stable snapshot was collected",
            };
        }
        foreach string app in (sort(keys initialization_failure_map)) {
            # Expected-inventory fragments do not imply a selection scope:
            # a full discovery can combine inventories from several producers.
            # Only the caller's explicit app scope may exclude another app's
            # retained failure.
            if (state.app_scope && !state.app_scope{app}) {
                continue;
            }
            foreach string failure_key in (sort(keys
                    initialization_failure_map{app})) {
                hash<DataProviderInitializationFailureInfo> failure
                    = initialization_failure_map{app}{failure_key};
                failures += DataProviderActionCatalog::readerDiscoveryFailure(<DataProviderDiscoveryFailureInfo>{
                    "generation": generation,
                    "kind": failure.kind,
                    "phase": "registration",
                    "identity": failure.action
                        ? failure.app + "/" + failure.action
                        : failure.app,
                    "app": failure.app,
                    "action": failure.action,
                    "error": failure.error,
                    "description": failure.description,
                    "argument": failure.argument,
                    "module_context": failure.module_context,
                }, details);
            }
        }
        foreach hash<DataProviderDiscoveryExpectedIdentityInfo> identity in (
                expected) {
            bool present = identity.action
                ? exists app_actionmap{identity.app}{identity.action}
                : exists appcache{identity.app};
            if (!present) {
                string technical_identity = identity.action
                    ? identity.app + "/" + identity.action : identity.app;
                failures += <DataProviderDiscoveryFailureInfo>{
                    "generation": generation,
                    "kind": identity.action ? "action" : "app",
                    "phase": "expected-inventory",
                    "identity": technical_identity,
                    "app": identity.app,
                    "action": identity.action,
                    "error": "DATA-PROVIDER-EXPECTED-IDENTITY-MISSING",
                    "description": sprintf(
                        "expected data provider identity %y is not registered",
                        technical_identity),
                };
            }
        }
        list<hash<DataProviderDiscoveryFailureInfo>> unavailable = ();
        if (record_app_failures) {
            unavailable = map $1, failures, DataProviderActionCatalog::isAppDiscoveryFailure($1);
            failures = map $1, failures, !DataProviderActionCatalog::isAppDiscoveryFailure($1);
        }
        hash<DataProviderDiscoveryReportInfo> report
            = <DataProviderDiscoveryReportInfo>{
                "generation": generation,
                "start_revision": state.start_revision,
                "sealed_revision": catalog_revision,
                "complete": !failures && !unavailable,
                "expected": expected,
                "apps": sort(keys appcache),
                "actions": sort(keys top_actionmap),
                "failures": failures,
                "unavailable": unavailable,
            };
        if (failures) {
            throw "DATA-PROVIDER-DISCOVERY-ERROR", sprintf(
                "data provider discovery generation %d has %d failure(s)",
                generation, failures.size()), report;
        }
        DataProviderQualifiedDiscovery qualification
            = new DataProviderQualifiedDiscovery(generation,
                catalog_revision, report);
        qualified_discovery_map{generation_key} = qualification;
        return qualification;
    }

    #! Verifies that a qualification token still describes the current catalog
    /** @param qualification token returned by @ref sealDiscovery()

        @throw DATA-PROVIDER-DISCOVERY-TOKEN-ERROR if the token is forged, discarded, or already used
        @throw DATA-PROVIDER-DISCOVERY-STALE if registration or qualification state changed after sealing

        @since %DataProvider 3.8
    */
    static assertQualifiedDiscovery(
            DataProviderQualifiedDiscovery qualification) {
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = qualification.getGeneration().toString();
        if (qualified_discovery_map{generation_key} !== qualification) {
            throw "DATA-PROVIDER-DISCOVERY-TOKEN-ERROR", sprintf(
                "data provider discovery generation %d has no active qualification token",
                qualification.getGeneration());
        }
        if (qualification.getRevision() != catalog_revision) {
            remove qualified_discovery_map{generation_key};
            throw "DATA-PROVIDER-DISCOVERY-STALE", sprintf(
                "qualified data provider discovery generation %d describes revision %d, but the catalog is now at "
                    "revision %d", qualification.getGeneration(),
                qualification.getRevision(), catalog_revision),
                qualification.getReport();
        }
    }

    #! Discards an unused qualification token
    /** The operation is idempotent and does not change the catalog revision.

        @param qualification token returned by @ref sealDiscovery()

        @since %DataProvider 3.8
    */
    static discardQualifiedDiscovery(
            DataProviderQualifiedDiscovery qualification) {
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        string generation_key = qualification.getGeneration().toString();
        if (qualified_discovery_map{generation_key} === qualification) {
            remove qualified_discovery_map{generation_key};
        }
    }

    #! Publishes a result while its qualified catalog revision remains stable
    /** The qualification token is single-use. The publisher runs while registration is excluded, closing the
        revision-check/publication race without adding work to ordinary provider execution.

        For restricted or sandboxed code, and for a publisher whose code is of a sandboxed Program, the publisher runs
        without the catalog lock, so that it does not stop the other users of the catalog: the revision is checked
        before the publisher runs and again after it returns.  If the catalog changed in the meantime,
        \c DATA-PROVIDER-DISCOVERY-STALE is raised and the publisher's result is discarded; what the publisher did is
        not undone, so such a publisher must be safe to run again with a new token.

        @param qualification token returned by @ref sealDiscovery()
        @param publisher zero-argument publication callback

        @return the publisher's result

        @note A \a publisher that runs with the catalog lock does not wait for the static initializers that modules
        registered with DataProvider::registerStaticInitializer(), as they can register objects in the catalog.  If
        they have not run before, a data provider that the publisher creates runs them first, except while another
        thread runs them, or if code that a sandbox governs creates it: the provider is then made without them, no
        error is raised for that, and they run in the other thread or at the next check of static initialization.
        Call DataProvider::checkStaticInit() before the discovery is started if the publisher always needs them

        @throw DATA-PROVIDER-DISCOVERY-TOKEN-ERROR if the token is forged, discarded, or already used
        @throw DATA-PROVIDER-DISCOVERY-STALE if catalog or inventory state changed after sealing, or is being changed
        for restricted or sandboxed code (see commitDiscoveryCatalogMutation()), or, for a publisher of such code, while
        the publisher ran

        @since %DataProvider 3.8
    */
    static auto publishQualifiedDiscovery(
            DataProviderQualifiedDiscovery qualification,
            code<auto()> publisher) {
        if (!lck.lockOwner() && DataProviderActionCatalog::runUnlocked(publisher)) {
            {
                DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
                DataProviderActionCatalog::useQualification(qualification);
            }
            auto rv = publisher();
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            DataProviderActionCatalog::checkQualifiedRevision(qualification);
            return rv;
        }
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        DataProviderActionCatalog::useQualification(qualification);
        return publisher();
    }

    #! Takes a qualification token out of the catalog for its one publication; the catalog lock must be held
    /** @throw DATA-PROVIDER-DISCOVERY-TOKEN-ERROR if the token is forged, discarded, or already used
        @throw DATA-PROVIDER-DISCOVERY-STALE if catalog or inventory state changed after sealing
    */
    private:internal static useQualification(DataProviderQualifiedDiscovery qualification) {
        @assert(lck.lockOwner());
        string generation_key = qualification.getGeneration().toString();
        if (qualified_discovery_map{generation_key} !== qualification) {
            throw "DATA-PROVIDER-DISCOVERY-TOKEN-ERROR", sprintf(
                "data provider discovery generation %d has no active qualification token",
                qualification.getGeneration());
        }
        remove qualified_discovery_map{generation_key};
        DataProviderActionCatalog::checkQualifiedRevision(qualification);
    }

    #! Raises an exception if the catalog is not at the revision of a qualification token; the lock must be held
    /** @throw DATA-PROVIDER-DISCOVERY-STALE the catalog has another revision, or a registry is being changed without
        the lock
    */
    private:internal static checkQualifiedRevision(DataProviderQualifiedDiscovery qualification) {
        @assert(lck.lockOwner());
        DataProviderActionCatalog::checkFork();
        if (unlocked_mutations) {
            throw "DATA-PROVIDER-DISCOVERY-STALE", sprintf(
                "qualified data provider discovery generation %d describes revision %d, but a registry of the catalog "
                    "is being changed", qualification.getGeneration(), qualification.getRevision()),
                qualification.getReport();
        }
        if (qualification.getRevision() != catalog_revision) {
            throw "DATA-PROVIDER-DISCOVERY-STALE", sprintf(
                "qualified data provider discovery generation %d describes revision %d, but the catalog is now at "
                    "revision %d", qualification.getGeneration(),
                qualification.getRevision(), catalog_revision),
                qualification.getReport();
        }
    }

    #! Registers a data provider application
    /** Sandboxed code registers no app: an app name that it took would be denied to the module that owns it, and it
        would decide the declarations of a name that it does not own; modules register their apps in their
        initialization, which no sandbox governs (see @ref dataprovider_external_io)

        Several modules can register the same application with the same definition, and actions for it.  If the load of
        one of them fails and is rolled back (see @ref DataProvider::ImplicitModuleTransaction::rollback()
        "ImplicitModuleTransaction::rollback()"), the application stays registered as long as another module, or code
        that belongs to no module, has registered it or an action of it; the actions and the deferred initializations
        that only the failed module registered are removed.  A
        @ref DataProvider::DataProviderAppInfo::disable_generic_api_call "disable_generic_api_call" option that the
        failed module added stays in effect, and the application keeps the definition that it was registered with (its
        description, logo and connection scheme), also if the failed module gave it.  Dynamic applications are not
        rolled back.

        @anchor dataprovider_refused_by_module
        An application that declares @ref DataProvider::DataProviderAppInfo::external_io "external_io" without
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware" closes its whole module for sandboxed
        code: the connections, factories and other objects of the module are refused, also those that belong to
        another application of the module (see @ref dataprovider_external_io).  A module whose own code refuses
        sandboxed code the application can state this with \a refused_by_module: such an application closes only
        itself.  The catalog then still refuses the application and its actions by name, as without the claim, but
        not the other objects of the module, nor those that belong to this application: they rest on the module's own
        check alone, which the catalog cannot verify.  Use the claim only if every connection, factory and data
        provider of the module checks its own application before it does anything for sandboxed code.

        The claim does not end a use that has begun: with or without it, a client that a connection has handed out, an
        event source or a poll operation that runs, and the code that a search has returned to read its records are not
        refused later because the application is registered.

        The claim belongs to this registration.  It ends when the application is removed, when the load of the module
        fails, and when the application is registered a second time, by whichever code: the application then closes its
        modules as without the claim.  The load of a module that fails does not end the claim if the application
        belongs to this module only because other code named the module as \c module_context in registerPendingApp()
        while it was being loaded.  If the claim is not accepted, nothing is registered, and the caller can make the
        call without it.  For an application that sandboxed code may use, the claim has no effect.

        @param app the application to register
        @param refused_by_module if @ref True, the caller claims that the module of the application refuses sandboxed
        code this application itself (since %DataProvider 3.79).
        A host that serves sandboxed callers on threads that their sandbox does not govern checks a connection with
        \c ConnectionProvider::AbstractConnection::requireSandboxAccess() (since %ConnectionProvider 3.41), which
        includes the check of the connection's own app; use this argument only where such a host does.

        @throw APP-ERROR missing or invalid attributes, app already registered
        @throw APP-REFUSAL-NOT-ACCEPTED \a refused_by_module is @ref True, and the caller is code whose statement in
        registerPendingApp() would not count either (a sandbox governs it or it has restrictions), or the application
        does not belong to exactly one module, or the application belongs to a module only from an earlier registration,
        or from the \a module_context of a pending one, and the caller is other code than that of the %Program that
        registered it for the module, or the initialization of this module failed, or the application is registered
        already (since %DataProvider 3.79)
        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12)
    */
    static registerApp(hash<DataProviderAppInfo> app, bool refused_by_module = False) [dom=PROCESS_CONTROL] {
        # an app name taken by restricted code would be denied to the module that owns it
        DataProviderSandboxState::checkRegistrationAdmission("application", app.name ?? "", app, NOTHING, True);
        int pgm_id = DataProviderActionCatalog::getDirectCallerProgramId();
        # as for the statement in registerPendingApp(); before the registration is detached from a sandbox, as the
        # caller would not be known then
        if (refused_by_module && !DataProviderActionCatalog::mayPublishBuiltValue()) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is not registered: code that a sandbox governs or that "
                "has restrictions cannot claim that its module refuses the app to sandboxed code", app.name);
        }
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            # a sandbox governs the caller: there is no claim
            DataProviderSandboxState::runRegistration(sub () { DataProviderActionCatalog::registerApp(app); });
            return;
        }
        # check for required keys
        if (*hash<auto> missing = RequiredAppKeys - keys app) {
            throw "APP-ERROR", sprintf("Application is missing the following required keys: %y (app: %y)",
                keys missing, app);
        }
        list<string> missing_keys = ();
        foreach hash<auto> elem in (app{keys RequiredAppKeys}.pairIterator()) {
            if (!elem.value.val()) {
                missing_keys += elem.key;
            }
        }
        if (missing_keys) {
            throw "APP-ERROR", sprintf("Application is missing the following required keys: %y (app: %y)",
                missing_keys, app);
        }
        if (DataProviderActionCatalog::checkName(app.name)) {
            throw "APP-ERROR", sprintf("Application name %y is illegal; only A-Za-z0-9_- are accepted", app.name);
        }
        DataProviderActionCatalog::checkProcessingAndBilling("APP-ERROR", sprintf("application %y", app.name),
            app.processing, app.billing);
        DataProvider::checkPublication(app);
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();

        # a registration of this app that was stopped before its end is finished first
        DataProviderActionCatalog::resumeGenericApiCallAction(app);

        bool should_auto_register_generic_call = False;
        bool should_load_generic_api_call_builder = False;
        bool app_is_rest_scheme = !app.disable_generic_api_call
            && DataProviderActionCatalog::isRestScheme(app.scheme);
        # the thread can also be stopped after the app is published and before the registration of its action begins,
        # for example where the lock is released and the change is delivered: the app is marked then too, so that its
        # next registration registers the action.  It is not marked before, as another thread that registers the app
        # meanwhile would register the action as well
        bool action_open;
        on_exit if (action_open) {
            DataProviderActionCatalog::markStoppedGenericApiCallApp(app.name);
        }
        {
            bool needs_lock = !lck.lockOwner();
            if (needs_lock) {
                lck.lock();
            }
            on_exit if (needs_lock) {
                DataProviderActionCatalog::unlockCatalog();
            }
            DataProviderActionCatalog::waitForPublication(app.name, needs_lock);
            if (*hash<DataProviderAppInfo> existing_app = appcache{app.name}) {
                # ignore if the application has the same definition; framework-managed fields
                # (auto-set capability flags and the disable_generic_api_call opt-out, which one
                # caller may set and a duplicate-registration caller may omit) are excluded from
                # the equality check so duplicate registrations from related modules (e.g.
                # FtpClientDataProvider + FtpPoller) keep working
                hash<auto> existing_cmp = existing_app - AppActionFlags - ("disable_generic_api_call",);
                hash<auto> incoming_cmp = app - AppActionFlags - ("disable_generic_api_call",);
                if (existing_cmp == incoming_cmp) {
                    if (refused_by_module) {
                        throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is registered already, and a claim that its "
                            "module refuses it to sandboxed code belongs to its first registration", app.name);
                    }
                    # the claim was made for one registration
                    DataProviderActionCatalog::endSelfRefusal(app.name);
                    if (owner.firstKey().val()) {
                        bool new_owner = !appmodmap{app.name}{owner.firstKey()};
                        # first, as below
                        DataProviderActionCatalog::addExternalIoModuleApp(existing_app, owner.firstValue());
                        appmodmap{app.name}{owner.firstKey()} = owner.firstValue();
                        DataProviderActionCatalog::setAppProgram(app.name, owner.firstKey(), pgm_id);
                        string mac_name = AbstractDataProvider::GenericApiCallActionName;
                        if (app_actionmap{app.name}{mac_name}) {
                            actionmodmap{app.name}{mac_name}{owner.firstKey()} = owner.firstValue();
                        }
                        if (new_owner) {
                            ++catalog_revision;
                        }
                        DataProviderActionCatalog::addClaimRollback(app, owner);
                    }
                    DataProviderActionCatalog::addContributor(app.name, owner);
                    # OR-merge the disable_generic_api_call opt-out: if EITHER caller sets the
                    # flag, the cached app stays opted out (the more-restrictive wins). This
                    # makes the dedupe path order-independent — without it, a duplicate
                    # registration that adds the opt-out flag would be silently lost if a
                    # previous registration didn't have it, and the framework-injected
                    # make-api-call action would remain registered against the caller's intent.
                    # The opt-out stays if the load of the module that adds it fails later.
                    bool incoming_disable = app.disable_generic_api_call ?? False;
                    bool existing_disable = existing_app.disable_generic_api_call ?? False;
                    if (incoming_disable && !existing_disable) {
                        ++catalog_revision;
                        appcache{app.name}.disable_generic_api_call = True;
                        remove pending_generic_api_call_apps{app.name};
                        remove stopped_generic_api_call_apps{app.name};
                        # if the make-api-call action was already auto-registered against the
                        # cached app (because the original registration didn't carry the opt-out),
                        # undo that registration now that the caller has signalled the opt-out
                        string mac_name = AbstractDataProvider::GenericApiCallActionName;
                        if (app_actionmap{app.name}{mac_name}) {
                            DataProviderActionCatalog::removeAction(app.name, mac_name);
                        }
                    }
                    DataProviderActionCatalog::clearSuccessfulInitializationState(
                        app.name, NOTHING);
                    return;
                }
                throw "APP-ERROR", sprintf("Application %y already registered: %y", app.name, existing_app);
            }
            DataProviderActionCatalog::publishForCatalog(app.name, app, needs_lock);
            # the other modules that registered the app as pending: they own it, also if another call registers it than
            # the one that the catalog makes for the pending registration: that of the lookup of its connection scheme,
            # for example, or one after a failed initialization, which have no module, or that of another module
            hash<string, string> pending_owners = DataProviderActionCatalog::getPendingOwners(app.name)
                - (owner.firstKey() ?? "");
            hash<string, string> app_owners = pending_owners;
            if (owner.firstKey().val()) {
                app_owners += owner;
            }
            if (refused_by_module) {
                DataProviderActionCatalog::checkSelfRefusal(app.name, app_owners);
                # a registration that the module makes while it is loaded is its own; another one can only be made for a
                # module that has the app already, and by the code that is recorded for it, if any
                if (!owner.firstKey().val() || (!DataProviderActionCatalog::isOwnLoad(owner.firstKey())
                        && exists app_programs{app.name}{owner.firstKey()})) {
                    DataProviderActionCatalog::checkClaimant(app.name, app_owners.firstKey(), pgm_id,
                        "is not registered");
                }
            }
            if (owner.firstKey().val()) {
                DataProviderActionCatalog::setAppProgram(app.name, owner.firstKey(), pgm_id);
            }
            # before the claim is stored, so that no claim stays without its rollback
            DataProviderActionCatalog::addClaimRollback(app, app_owners);
            # its declarations are recorded for its modules before the app is stored: a stop of the thread meanwhile
            # leaves no app whose modules are not checked, and no claim that counts for another registration
            if (refused_by_module && !DataProviderActionCatalog::isSandboxAllowed(app)) {
                self_refused_apps{app.name} = app_owners;
            } else {
                remove self_refused_apps{app.name};
                map DataProviderActionCatalog::addExternalIoModuleApp(app, $1), app_owners.iterator();
            }

            # initmap is keyed by app name (string), not by the DataProviderAppInfo hash —
            # the previous `remove initmap{app}` was a silent no-op (Qore even warns about it
            # at parse time: "cannot be converted to a string, will always evaluate to an empty
            # string at runtime"), leaking pending init entries.
            DataProviderActionCatalog::keepUntilUnlocked(remove initmap{app.name});

            # add to cache
            action_open = app_is_rest_scheme;
            appcache{app.name} = app;
            app_sandbox_state{app.name} = DataProviderActionCatalog::isSandboxAllowed(app);
            app_serials{app.name} = ++app_serial;
            DataProviderActionCatalog::endWaitForApp(app.name);
            ++catalog_revision;
            DataProviderActionCatalog::clearSuccessfulInitializationState(
                app.name, NOTHING);
            if (app_owners) {
                appmodmap{app.name} += app_owners;
            }
            # after its declarations are recorded, so that no check sees the module neither pending nor decided
            DataProviderSandboxState::clearAppPending(app.name);

            DataProviderActionCatalog::addContributor(app.name, owner);
            map DataProviderActionCatalog::addContributor(app.name, {$1.key: $1.value}), pending_owners.pairIterator();

            # decide whether to auto-register the framework-injected "Make an API call" action for
            # this app. Positive REST detection: inject iff the connection scheme's `cls` inherits
            # RestClient::RestConnection (see isRestScheme()). The opt-out flag remains as a semantic
            # escape hatch for REST apps that intentionally exclude themselves (today only
            # GenericRest, whose own /call action would otherwise be duplicated). The actual action
            # registration is deferred to after the lock is released because registerAction()
            # acquires the same mutex non-reentrantly. The REST predicate is evaluated before taking
            # this lock because scheme lookup may load indexed modules, whose module init can register
            # data provider apps/actions and re-enter this catalog. The same REST predicate is
            # re-applied inside registerGenericApiCallActionForApp() so the backlog drain doesn't
            # re-register against a scheme that has since been seen to be non-REST.
            if (app_is_rest_scheme) {
                if (cb_build_generic_api_call_action) {
                    should_auto_register_generic_call = True;
                } else {
                    # builder is not yet set — queue the app for retroactive registration when
                    # setGenericApiCallActionBuilder() is eventually called, and arrange (after the
                    # lock is released) to load the module that provides the builder, so the backlog is
                    # drained promptly instead of waiting for an external trigger that may never come
                    pending_generic_api_call_apps{app.name} = True;
                    should_load_generic_api_call_builder = True;
                }
            }
        }

        # register the framework-injected "Make an API call" action outside the lock; registerAction()
        # (and the builder-provider module load below) re-acquire the lock cleanly, so this must run
        # unlocked. Errors are swallowed by the helpers to avoid breaking app registration, except those that stop
        # the thread: the next registration of the app then registers the action.
        if (should_auto_register_generic_call) {
            # the builder was already available when this app was registered
            action_open = False;
            DataProviderActionCatalog::registerGenericApiCallActionForApp(app);
        } else if (should_load_generic_api_call_builder) {
            # the app qualifies for the make-api-call action but the builder has not been registered,
            # which means the module that provides it (GenericApiCallBuilderModule) is not loaded in
            # this process. This is the normal case when the embedding application loaded the
            # data-provider index from disk and therefore skipped DataProvider::registerKnownFactories()
            # at startup: the persisted index still advertises make-api-call, but the live catalog would
            # never receive it and action lookups would 404. Load the builder-provider module
            # (idempotent); its init registers the builder and drains the pending backlog. Then register
            # this app explicitly: it is a no-op if the drain already covered it, and it closes the race
            # where a concurrent registration drained the backlog before this app was queued.
            DataProviderActionCatalog::loadGenericApiCallBuilder(app);
            action_open = False;
            DataProviderActionCatalog::registerGenericApiCallActionForApp(app);
        }
    }

    #! Returns @ref True iff @a scheme's connection class inherits @c RestClient::RestConnection
    /** Implements the positive REST signal used by @ref registerApp() to decide whether to auto-inject
        the framework's @c make-api-call action.  The predicate walks the connection class hierarchy by
        name, so this module does not need to import @c RestClient.

        The @ref ConnectionProvider::ConnectionSchemeCache "ConnectionSchemeCache" lookup is late-bound via @c call_static_method_args() to avoid
        a hard dependency on @c ConnectionProvider — which already declares
        @c "%requires(reexport) DataProvider", so a hard import here would form a cycle.

        @par Failure mode
        Returns @ref False on any error (scheme not registered, @c ConnectionProvider not loaded, @c cls
        absent, etc.).  This is the conservative default: if we cannot prove the scheme is REST, we do
        not inject.  In normal init order, both real registration paths (qlib <tt>*RestClient.qm</tt> and
        module-v8 @c TypeScriptActionInterface) register the scheme @em before the app, so this
        unknown-state path is not expected.

        @param scheme connection scheme name (the @c scheme field on @ref DataProviderAppInfo)

        @return @ref True if @a scheme's connection class is or inherits @c RestClient::RestConnection;
        @ref False otherwise (including for non-REST connections like @c DatasourceConnection,
        @c WebSocketConnectionObject, etc.)

        @throw an error of @ref StopFailures if the thread is stopped during the lookup

        @since DataProvider 3.5
    */
    private:internal static bool isRestScheme(*string scheme) {
        if (!scheme.val() || !cb_lookup_scheme) {
            return False;
        }
        bool rv = False;
        # the scheme lookup callback threw (scheme not registered, etc.) — be conservative and skip injection rather
        # than ship a broken action that would fail at click-time; its exception is released as by runForFailure(),
        # so that one that its release raises does not fail the registration (qore#9682)
        if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
            *hash<auto> scheme_info = call_function_args(cb_lookup_scheme, (scheme,));
            if (!scheme_info) {
                return;
            }
            *Class cls = scheme_info.cls;
            if (!cls) {
                return;
            }
            foreach Class c in (cls.getClassHierarchy()) {
                # AbstractRestConnection: the base class of RestConnection and of REST connections whose client is not
                # a RestClient (issue #5838)
                if (c.getPathName() == "RestClient::AbstractRestConnection") {
                    rv = True;
                    return;
                }
            }
        })) {
            # a stop of the thread is no answer about the scheme
            if (DataProviderActionCatalog::isStopFailure(ex)) {
                throw ex.err, ex.desc, ex.arg;
            }
        }
        return rv;
    }

    #! Registers the framework-injected <tt>make-api-call</tt> action for the given REST-capable app
    /** Internal helper; called from @ref registerApp() and from @ref setGenericApiCallActionBuilder() to
        drain the pending app backlog. Swallows any error to avoid breaking the surrounding app
        registration when the builder produces invalid action info; an error that stops the thread is raised, and
        the next registration of the app registers the action.

        @note Gating uses @ref isRestScheme(), a positive predicate over the connection class
        hierarchy (does the scheme's @c cls inherit @c RestClient::RestConnection?). This was chosen
        over the original opt-out denylist because it is provably complete for today's REST apps and
        cannot be silently bypassed by a future non-REST app author forgetting an opt-out flag.

        Belt-and-suspenders: the runtime side (@ref AbstractDataProvider::getRestClientForGenericCallImpl())
        also reflectively discovers a @c rest or @c conn member on the produced provider class and
        logs @c INVALID-CHILD-PROVIDER if none is found.

        @since DataProvider 3.5
    */
    private:internal static registerGenericApiCallActionForApp(hash<DataProviderAppInfo> app) {
        if (!cb_build_generic_api_call_action) {
            return;
        }
        # marked again if this does not run to its end, also when the thread ends without an exception
        remove stopped_generic_api_call_apps{app.name};
        bool settled;
        on_exit if (!settled) {
            DataProviderActionCatalog::markStoppedGenericApiCallApp(app.name);
        }
        # do not re-register if the action already exists for this app
        if (app_actionmap{app.name}{AbstractDataProvider::GenericApiCallActionName}) {
            DataProviderActionCatalog::setGenericApiCallActionOwners(app.name);
            settled = True;
            return;
        }
        # positive REST check: skip non-REST schemes here as well (the same predicate is also applied
        # in registerApp() before queueing, but the backlog drain at setGenericApiCallActionBuilder()
        # calls us with apps that were queued before the builder was registered, so re-checking is
        # cheap and keeps the gating logic in exactly one place)
        if (!DataProviderActionCatalog::isRestScheme(app.scheme)) {
            settled = True;
            return;
        }
        # the failure is retained as plain data, and the original released, as for a callback (see runForFailure())
        if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
                hash<DataProviderActionInfo> action = call_function_args(cb_build_generic_api_call_action, (app,));
                DataProviderActionCatalog::registerAction(action);
                DataProviderActionCatalog::setGenericApiCallActionOwners(app.name);
            })) {
            if (DataProviderActionCatalog::isStopFailure(ex)) {
                throw ex.err, ex.desc, ex.arg;
            }
            # another error of this thread only is reported; the next registration of the app tries again
            settled = !DataProviderActionCatalog::isTransientFailure(ex);
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionRegistrationFailed,
                DataProviderActionCatalog::registrationModuleName(), app.name,
                AbstractDataProvider::GenericApiCallActionName);
            DataProviderActionCatalog::retainInitializationFailure("action", app.name,
                AbstractDataProvider::GenericApiCallActionName, ex);
            # log but do not fail the surrounding registration
            if (SandboxManager::isTerminalIoAllowed()) {
                stderr.printf("DataProviderActionCatalog: failed to auto-register generic API call action for "
                    "app %y: %s\n", app.name, log_get_masked_exception_summary(ex));
            }
        } else {
            settled = True;
        }
    }

    #! Records that the registration of an app's <tt>make-api-call</tt> action did not run to its end
    /** Takes no lock and raises no exception (see restoreLazy())
    */
    private:internal static markStoppedGenericApiCallApp(string name) {
        if (appcache{name}) {
            stopped_generic_api_call_apps{name} = True;
        }
    }

    #! Registers the <tt>make-api-call</tt> action of an app whose registration was stopped before its end
    /** Called without the catalog lock when the app is registered again.  Does nothing for any other app, for another
        definition of the app, and when the app or the caller has opted out of the action.

        @throw an error of @ref StopFailures if the thread is stopped; the next registration tries again
    */
    private:internal static resumeGenericApiCallAction(hash<DataProviderAppInfo> app) {
        if (!stopped_generic_api_call_apps{app.name} || app.disable_generic_api_call) {
            return;
        }
        *hash<DataProviderAppInfo> existing_app = appcache{app.name};
        if (!existing_app || existing_app.disable_generic_api_call
            || (existing_app - AppActionFlags - "disable_generic_api_call")
                != (app - AppActionFlags - "disable_generic_api_call")) {
            return;
        }
        # one thread only takes it
        if (!remove stopped_generic_api_call_apps{app.name}) {
            return;
        }
        # marked again if the thread is stopped before the registration of the action begins
        bool action_open = True;
        on_exit if (action_open) {
            DataProviderActionCatalog::markStoppedGenericApiCallApp(app.name);
        }
        if (!cb_build_generic_api_call_action) {
            DataProviderActionCatalog::loadGenericApiCallBuilder(existing_app);
        }
        action_open = False;
        DataProviderActionCatalog::registerGenericApiCallActionForApp(existing_app);
    }

    #! Loads the module that provides the generic @c make-api-call action builder, on demand
    /** Called from @ref registerApp() when a REST-capable app is registered before the builder has been
        set — e.g. the embedding application loaded the provider index from disk and skipped
        @ref DataProvider::registerKnownFactories(), so @ref GenericApiCallBuilderModule was never
        loaded. Loading it runs its init block, which calls @ref setGenericApiCallActionBuilder() and
        drains the pending-app backlog, so the live catalog gains the @c make-api-call action for the
        queued REST apps and stops diverging from the persisted index.

        The load is idempotent (so it runs effectively once per process — only apps registered before
        the first load reach this path) and is bracketed in a module-init savepoint so a failed or
        partial load rolls back cleanly, mirroring @ref DataProvider::tryLoad(). Must be called with no
        catalog lock held, because draining the backlog re-acquires the lock through registerAction().

        @param app the REST-capable app whose registration triggered the load (used for diagnostics)

        @since DataProvider 3.5
    */
    private:internal static loadGenericApiCallBuilder(hash<DataProviderAppInfo> app) {
        # also when the thread ends without an exception
        bool settled;
        on_exit if (!settled) {
            DataProviderActionCatalog::markStoppedGenericApiCallApp(app.name);
        }
        # any partial registrations from a failed load are rolled back; the failure is retained as plain data, and the
        # original released, as for a callback (see runForFailure())
        if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
                DataProviderModuleLoader::loadModule(GenericApiCallBuilderModule);
            })) {
            if (DataProviderActionCatalog::isStopFailure(ex)) {
                throw ex.err, ex.desc, ex.arg;
            }
            settled = !DataProviderActionCatalog::isTransientFailure(ex);
            # warn loudly: a REST app will silently lack its make-api-call action otherwise
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionRegistrationFailed,
                DataProviderActionCatalog::registrationModuleName(), app.name,
                AbstractDataProvider::GenericApiCallActionName);
            DataProviderActionCatalog::retainInitializationFailure("action", app.name,
                AbstractDataProvider::GenericApiCallActionName, ex);
            if (SandboxManager::isTerminalIoAllowed()) {
                stderr.printf("DataProviderActionCatalog: REST app %y qualifies for the framework-injected "
                    "%y action, but the builder-provider module %y could not be loaded; the action will be "
                    "missing from this app: %s\n", app.name, AbstractDataProvider::GenericApiCallActionName,
                    GenericApiCallBuilderModule, log_get_masked_exception_summary(ex));
            }
        } else {
            settled = True;
        }
    }

    #! Sets the static builder used to construct the framework-injected <tt>make-api-call</tt> action info hash
    /** This setter is normally called once at module initialization time by the @c RestClientDataProvider
        module. Subsequent calls with the same builder return @ref True; calls with a different builder when
        a builder is already registered return @ref False without changing the registered builder.

        When the builder is set for the first time, any apps registered earlier that qualified for the
        generic API call action (REST-capable, not opted out) are processed retroactively.

        @param builder a closure with signature
        <tt>hash<DataProviderActionInfo> sub (hash<DataProviderAppInfo> app)</tt> that constructs the
        action info hash for the framework-injected <tt>make-api-call</tt> action

        @return @ref True if the builder was successfully set (first call) or if the same builder is being
        re-registered; @ref False if a different builder is already registered

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or @p builder records
        the provenance of a sandbox, runs code of a sandboxed %Program or cannot be checked (see
        @ref dataprovider_lazy_actions): the callback would run on the threads of other tenants and of trusted code

        @note If the thread is stopped while the earlier apps are processed, the builder stays set and no error is
        raised here; the apps that are left get their action when they are registered again

        @since DataProvider 3.5
    */
    static bool setGenericApiCallActionBuilder(
            code<hash<DataProviderActionInfo>(hash<DataProviderAppInfo>)> builder) [dom=PROCESS_CONTROL] {
        # a process-wide callback runs on the threads of every caller, of other tenants and of trusted code
        DataProviderActionCatalog::checkProcessWideCallback("set the generic API call action builder", builder);
        list<hash<DataProviderAppInfo>> to_register;
        {
            bool needs_lock = !lck.lockOwner();
            if (needs_lock) {
                lck.lock();
            }
            on_exit if (needs_lock) {
                DataProviderActionCatalog::unlockCatalog();
            }

            if (cb_build_generic_api_call_action) {
                return cb_build_generic_api_call_action == builder;
            }
            cb_build_generic_api_call_action = builder;

            # snapshot the pending backlog while under the lock; defer the actual registerAction() calls
            # until after the lock is released, because registerAction() acquires the same mutex
            foreach string appname in (keys pending_generic_api_call_apps) {
                if (*hash<DataProviderAppInfo> app = appcache{appname}) {
                    to_register += app;
                }
            }
            remove pending_generic_api_call_apps;
        }

        # drain the snapshot outside the lock.  An error of the builder that stops the thread is not raised here: it
        # would end the initialization of the module that sets its builder here, and such a module cannot be loaded
        # again (a cancellation is held back meanwhile).  The app is marked instead, and the stop is not lost: it stays
        # requested, and registerApp() registers the app that caused the load again when the module is initialized
        int done = 0;
        on_exit if (done < to_register.size()) {
            map DataProviderActionCatalog::markStoppedGenericApiCallApp($1.name), to_register[done..];
        }
        foreach hash<DataProviderAppInfo> app in (to_register) {
            try {
                DataProviderActionCatalog::registerGenericApiCallActionForApp(app);
            } catch (hash<ExceptionInfo> ex) {
                # only a stop of the thread leaves that method, which has marked the app: whether the stop is still
                # pending here (see stopPending()) does not matter
            }
            ++done;
        }
        return True;
    }

    #! Clears the registered generic API call action builder
    /** This method is primarily for testing purposes.

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code (see
        @ref dataprovider_lazy_actions)

        @since DataProvider 3.5
    */
    static clearGenericApiCallActionBuilder() [dom=PROCESS_CONTROL] {
        # a process-wide callback runs on the threads of every caller, of other tenants and of trusted code
        DataProviderActionCatalog::checkProcessWideCallback("clear the generic API call action builder", NOTHING);
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        delete cb_build_generic_api_call_action;
        remove pending_generic_api_call_apps;
        remove stopped_generic_api_call_apps;
    }

    #! Returns @ref True if a generic API call action builder is currently registered
    /** @since DataProvider 3.5
    */
    static bool hasGenericApiCallActionBuilder() {
        return exists cb_build_generic_api_call_action;
    }

    #! Registers the late-bound scheme-lookup callback used by @ref isRestScheme()
    /** This setter is normally called once at module initialization time by the
        @c ConnectionProvider module. Subsequent calls with the same callback return @ref True;
        calls with a different callback when one is already registered return @ref False without
        changing the registered callback.

        When the callback is set for the first time, any apps that were registered earlier and are
        currently queued in the pending make-api-call backlog are re-evaluated against the now-
        available scheme lookup; non-REST apps drop out of the queue silently.

        @param cb a closure with signature <tt>*hash&lt;auto&gt; sub (string scheme)</tt> that returns
        the @c ConnectionSchemeInfo hash for the given scheme name. @c cls on the returned hash
        must be the @c Class object for the scheme's connection class (used by
        @ref isRestScheme() to walk the inheritance chain).

        @return @ref True if the callback was successfully set (first call) or if the same callback
        is being re-registered; @ref False if a different callback is already registered

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or @p callback records
        the provenance of a sandbox, runs code of a sandboxed %Program or cannot be checked (see
        @ref dataprovider_lazy_actions): the callback would run on the threads of other tenants and of trusted code

        @since DataProvider 3.5
    */
    static bool setSchemeLookupCallback(code<*hash<auto>(string)> cb) [dom=PROCESS_CONTROL] {
        # a process-wide callback runs on the threads of every caller, of other tenants and of trusted code
        DataProviderActionCatalog::checkProcessWideCallback("set the scheme lookup callback", cb);
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        if (cb_lookup_scheme) {
            return cb_lookup_scheme == cb;
        }
        cb_lookup_scheme = cb;
        return True;
    }

    #! Clears the registered scheme-lookup callback
    /** This method is primarily for testing purposes.

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code (see
        @ref dataprovider_lazy_actions)

        @since DataProvider 3.5
    */
    static clearSchemeLookupCallback() [dom=PROCESS_CONTROL] {
        # a process-wide callback runs on the threads of every caller, of other tenants and of trusted code
        DataProviderActionCatalog::checkProcessWideCallback("clear the scheme lookup callback", NOTHING);
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        delete cb_lookup_scheme;
    }

    #! Throws \c DATA-PROVIDER-CALLBACK-ERROR if the caller cannot change a process-wide callback with the given value
    /** Such a callback runs on the threads of every caller of the catalog, of other tenants and of trusted code: code
        that is restricted or acts for restricted code cannot change it, also under a policy barrier, and code that a
        trusted (governed) sandbox governs cannot set a callback that records the provenance of a sandbox or runs the
        code of a sandboxed Program (Qore::SandboxManager::isProcessWideRegistrationAllowedFor(); qore#7939,
        qore#8245), so a module that sandboxed code loads by path cannot set it (a module from the module path is
        initialized with no sandbox provenance, and can).  Fails closed.

        @param what what the caller tried to do, for the error
        @param value the callback set; @ref nothing for a removal
    */
    private:internal static checkProcessWideCallback(string what, auto value) {
        # the callback of code that is not restricted is checked and marked: code that a sandbox governs that the host
        # lends an object of it cannot change it unchecked (qore#6948)
        if (DataProviderSandboxState::marksSharedValue(value)) {
            DataProviderSandboxState::markSharedValue("DATA-PROVIDER-CALLBACK-ERROR", what, value);
            return;
        }
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(value)) {
            throw "DATA-PROVIDER-CALLBACK-ERROR", sprintf("code that is restricted or acts for restricted code cannot "
                "%s, nor code that a sandbox governs with a callback that records the provenance of a sandbox or runs "
                "the code of a sandboxed Program: it would run on the threads of other tenants and of trusted code",
                what);
        }
    }

    #! Returns @ref True if a scheme-lookup callback is currently registered
    /** @since DataProvider 3.5
    */
    static bool hasSchemeLookupCallback() {
        return exists cb_lookup_scheme;
    }

    #! Returns zero or more module paths for the given application
    /** @param app the application name

        @return zero or more module paths for the given application
    */
    static *list<string> getModulePathsForApp(string app) {
        return keys appmodmap{app};
    }

    # process-wide registry getter (qore#8245)
    #! Returns the source-owned presentation contributions registered by a module
    /** The module match is based only on the technical module identity in the registration context. Ambient modules
        and transitive dependencies do not contribute entries unless they registered the app or action themselves.

        Each returned entry contains the app metadata, an \c include_app flag indicating whether the module owns the
        app-level presentation, and the actions owned by the module. An action-only contributor to a shared app
        therefore emits only its own action messages into the shared catalog domain.

        @param module_name exact technical module name
        @return presentation contributions owned by the module

        @throw MODULE-ERROR if a module_name is empty

        @par Example
        Extract only the presentation metadata registered by the c json module:
        @code{.qore}
        load_module("json");
        list<hash<auto>> contributions =
            DataProviderActionCatalog::getPresentationContributionsForModule("json");
        @endcode

        @since %DataProvider 3.7
    */
    static list<hash<auto>> getPresentationContributionsForModule(string module_name) {
        if (!module_name.val()) {
            throw "MODULE-ERROR", "module name cannot be empty";
        }

        # Complete deferred registrations before taking the ownership snapshot.
        DataProviderActionCatalog::getAllApps();

        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        list<hash<auto>> rv = ();
        foreach hash<DataProviderAppInfo> app in (appcache.values()) {
            bool include_app = inlist(module_name, appmodmap{app.name}.values() ?? ());
            list<hash<DataProviderActionInfo>> actions = map $1,
                app_actionmap{app.name}.values(),
                inlist(module_name, actionmodmap{app.name}{$1.action}.values() ?? ());
            if (include_app || actions) {
                rv += {
                    "app": app,
                    "include_app": include_app,
                    # a reader that may not publish what it builds gets the actions' callbacks as the other getters
                    # give them (qore#8882)
                    "actions": DataProviderActionCatalog::readerActions(actions) ?? actions,
                };
            }
        }
        return rv;
    }

    #! Removes a dynamic data provider application
    /** @param name the name of the dynamic application to remove

        @return the app, if it was deregistered

        The caller must not be restricted with @ref Qore::PO_NO_PROCESS_CONTROL

        @throw PERMISSION-DENIED if the app is not dynamic or the caller is restricted with
            @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static *hash<DataProviderAppInfo> deregisterDynamicApp(string name) [dom=PROCESS_CONTROL] {
        # sandboxed code would remove an app that it does not own from every caller
        DataProviderSandboxState::checkRegistrationOf("application", name, NOTHING, True);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", sprintf("Cannot remove app %y from a context with restricted process control",
                name);
        }

        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        DataProviderActionCatalog::checkDynamicAppRemoval(name, needs_lock);
        return DataProviderActionCatalog::removeDynamicApp(name);
    }

    #! Removes a dynamic application whose start failed, and keeps what other modules registered for it
    /** For a module that starts an application, has to remove it because the start failed, and will start it again,
        such as one that registers an application in several steps.  Unlike deregisterDynamicApp(), which removes the
        application for good with everything that is registered for it, this call keeps the actions of other modules,
        which register them only once, when they are loaded:
        - an action is removed if it is in \a actions and belongs to a module of the application or to no module; every
          other action stays, also one in \a actions that belongs to another module
        - an action that stays and is registered already, directly or by its deferred initialization, is taken out of
          the catalog and waits, as a pending action, for the application
        - a pending action that stays goes on waiting
        - the lazy action registrations (see registerLazyAppActions()) of other modules stay; those of the modules of
          the application and those that belong to no module are removed

        If the start is the deferred initialization of the application (see registerPendingApp()), it has to make this
        call before it ends: the pending actions run after it, and fail without the application.  This is so as well
        for a start that fails before it registers the application: the call then returns @ref nothing, and the
        pending actions wait for the next start.

        The next registration of the application, with registerApp(), makes the actions available again.  Until then,
        no reader runs their initializations, which would fail without the application, and the application and its
        actions are not found, as after deregisterDynamicApp().  The provider index can still describe the application,
        for sandboxed code, too, but checkSandboxAccess() by name refuses it to sandboxed code, and isSandboxAllowed()
        by name returns @ref False for it, whatever the index says.  Whether and when the application is started again
        is up to its module: if it cannot start it again in the same process, the application stays refused until the
        process ends.  hasOpenRegistrations() returns @ref True while an action waits.  If the application never comes
        back, the actions wait without an error until deregisterDynamicApp() removes them.  What a module registered is
        removed as well if its load fails, but an action that several modules registered stays for the others.

        A deferred registration that runs during the removal waits as well if it ends before the application is
        registered again.  If it ends later, the actions that it had registered before the removal are missing, and an
        error that it got because the application was missing is recorded as its failure, or dropped if the registration
        is a lazy one.

        The modules of the application stay recorded: they own it when it is registered again, whichever call does it.
        Until then, sandboxed code is refused every object of these modules that is checked with
        @ref DataProvider::DataProviderSandboxCheck, such as their connections and factories, also one that belongs to
        another application of the module, as for a deferred application whose declarations are not known.  It is not
        refused if trusted code stated that the declarations of the application let sandboxed code use it (see
        @ref dataprovider_pending_app_statement), or if the start that failed registered the application and its
        declarations do.

        A module whose own code refuses sandboxed code the application can state this with \a refused_by_module: the
        other objects of the module are then not refused because of this application.  This is a claim of the caller,
        which the catalog cannot check: the catalog refuses only what it finds by the name of the application (its
        actions, their data providers, and checkSandboxAccess() by name).  Use it only if every connection, factory and
        data provider of the module checks itself that its application is started; the check of an object does not
        know its application.  The claim counts for this removal only: the next registration of the application,
        deferred or not, decides anew, and so does the next call of this method; registerApp() has a claim of its own
        for an application that is started (see @ref dataprovider_refused_by_module).  It also ends if the load of the
        module fails; a module that is loaded stays loaded until the process ends.  If the claim is not accepted,
        nothing is changed, and the caller can make the call without it, with the strict rule above.

        @par Example
        @code{.py}
DataProviderActionCatalog::registerApp(app);
on_error DataProviderActionCatalog::deregisterFailedApp(app.name, (map $1.action, actions));
DataProviderActionCatalog::registerActions(actions);
connectToServer();
        @endcode

        @param name the name of the dynamic application to remove
        @param actions the names of the actions that the caller registers again at the next start
        @param refused_by_module if @ref True, the caller claims that its module refuses sandboxed code this
        application until it is registered again.
        A host that serves sandboxed callers on threads that their sandbox does not govern checks a connection with
        \c ConnectionProvider::AbstractConnection::requireSandboxAccess() (since %ConnectionProvider 3.41), which
        includes the check of the connection's own app; use this argument only where such a host does.

        @return the app, if it was registered

        The caller must not be restricted with @ref Qore::PO_NO_PROCESS_CONTROL

        @throw PERMISSION-DENIED if the app is not dynamic or the caller is restricted with
            @ref Qore::PO_NO_PROCESS_CONTROL
        @throw APP-REFUSAL-NOT-ACCEPTED \a refused_by_module is @ref True, and the caller is code whose statement in
        registerPendingApp() would not count either (a sandbox governs it or it has restrictions), or other code than
        that of the %Program that registered the app for its module, or the app belongs to no module, or more than one
        module registered it, so that the claim of one would decide for the objects of another; the app is not removed

        @since %DataProvider 3.79
    */
    static *hash<DataProviderAppInfo> deregisterFailedApp(string name, *softlist<string> actions,
            bool refused_by_module = False) [dom=PROCESS_CONTROL] {
        # sandboxed code would remove an app that it does not own from every caller
        DataProviderSandboxState::checkRegistrationOf("application", name, NOTHING, True);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", sprintf("Cannot remove app %y from a context with restricted process control",
                name);
        }
        int pgm_id = DataProviderActionCatalog::getDirectCallerProgramId();

        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        DataProviderActionCatalog::checkDynamicAppRemoval(name, needs_lock);
        return DataProviderActionCatalog::removeFailedApp(name, (map {$1: True}, actions), refused_by_module, pgm_id);
    }

    #! Waits for a publication of an app that is to be removed, and refuses one that is not dynamic; lck is held
    /** @param name the name of the app
        @param needs_lock if the caller took lck itself (see waitForPublication())
    */
    private:internal static checkDynamicAppRemoval(string name, bool needs_lock) {
        DataProviderActionCatalog::waitForPublication(name, needs_lock);
        *hash<DataProviderAppInfo> app = appcache{name};
        if (app && !app.dynamic) {
            throw "PERMISSION-DENIED", sprintf(
                "Cannot remove non-dynamic app %y", name);
        }
    }

    #! Returns @ref True if a registration made for an app stays when a failed start of the app is undone
    /** The one rule for it; see deregisterFailedApp()

        @param own if the code that starts the app registers it again
        @param app_modules the modules of the app: path -> name
        @param owners the modules of the registration: path -> name; empty if it belongs to no module
    */
    private:internal static bool staysForNextStart(bool own, hash<string, string> app_modules,
            *hash<string, string> owners) {
        # another module registers it only once, when it is loaded: it stays whatever the caller says
        return !own || (map True, keys owners, $1.val() && !app_modules{$1}).val();
    }

    #! Returns the modules of a deferred registration: path -> name; nothing if it belongs to no module
    /** Only an action that was registered already can have several; see makePendingAgain()
    */
    private:internal static *hash<string, string> ownersOf(hash<auto> h) {
        if (h.registered.owners) {
            return h.registered.owners;
        }
        if (*string path = h.module_context) {
            return {path: h.module_owner ?? ""};
        }
    }

    #! Returns @ref True if a registration that ran while its app was removed after a failed start waits for the next
    /** @param h the registration, which is not in the tables, as it was taken out to run
    */
    private:internal static bool waitsAfterRun(hash<auto> h) {
        *hash<DataProviderAwaitedAppInfo> awaited = awaited_apps{h.app};
        if (!awaited || !DataProviderActionCatalog::isHeld(h)) {
            return False;
        }
        bool lazy = exists h.reg_id;
        if (lazy && h.serial !== awaited.serial) {
            return False;
        }
        return DataProviderActionCatalog::staysForNextStart(lazy || awaited.actions{h.action}, awaited.modules,
            DataProviderActionCatalog::ownersOf(h));
    }

    #! Removes an app whose start failed, and keeps what other modules registered for it; lck is held
    /** @param name the name of the app
        @param own_actions the actions that the caller registers again
        @param refused_by_module the claim of the caller; see deregisterFailedApp()
        @param pgm_id the Program of the caller's code
    */
    private:internal static *hash<DataProviderAppInfo> removeFailedApp(string name,
            *hash<string, bool> own_actions, bool refused_by_module, int pgm_id) {
        hash<string, string> app_modules = DataProviderActionCatalog::getPendingOwners(name) + appmodmap{name};
        # as for the statement in registerPendingApp()
        if (refused_by_module && !DataProviderActionCatalog::mayPublishBuiltValue()) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is not removed: code that a sandbox governs or that has "
                "restrictions cannot claim that its module refuses the app to sandboxed code", name);
        }
        if (refused_by_module && app_modules.size() > 1) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is not removed: modules %y registered it, and one of "
                "them cannot claim for the others that the app is refused to sandboxed code", name,
                sort(app_modules.values()));
        }
        if (refused_by_module) {
            DataProviderActionCatalog::checkClaimant(name, app_modules.firstKey(), pgm_id, "is not removed");
        }
        hash<string, hash<auto>> pending = {};
        foreach hash<auto> i in (initactionmap{name}.pairIterator()) {
            if (DataProviderActionCatalog::staysForNextStart(own_actions{i.key} ?? False, app_modules,
                    DataProviderActionCatalog::ownersOf(i.value))) {
                pending{i.key} = i.value;
            }
        }
        foreach hash<auto> i in (app_actionmap{name}.pairIterator()) {
            # the framework adds its action again, and a lazy registration that is running is kept as a whole
            if (i.key == AbstractDataProvider::GenericApiCallActionName || exists lazy_action_regs{name}{i.key}) {
                continue;
            }
            hash<string, string> owners = actionmodmap{name}{i.key} ?? {};
            if (DataProviderActionCatalog::staysForNextStart(own_actions{i.key} ?? False, app_modules, owners)) {
                pending{i.key} = DataProviderActionCatalog::makePendingAgain(i.value,
                    (owners - keys app_modules) ?* owners);
            }
        }
        *list<hash<auto>> lazy = select lazyactionmap{name}, DataProviderActionCatalog::staysForNextStart(True,
            app_modules, DataProviderActionCatalog::ownersOf($1));
        *int serial = app_serials{name} ?? awaited_apps{name}.serial;
        # the statement that counts without a claim, if it is not the one recorded: the declarations of an app that is
        # registered are known, and a claim made for an earlier start has ended
        *bool statement = appcache{name} ? app_sandbox_state{name} : awaited_apps{name}.statement;
        *bool recorded = statement;
        if (refused_by_module) {
            statement = statement ?? (map DataProviderSandboxState::getAppStatement($1, name),
                app_modules.iterator())[0] ?? False;
            recorded = True;
        }

        # what is recorded for a module that is being loaded goes with it if its load fails, also if the module
        # registered the app without a pending registration
        *string load_path = get_module_context_path();
        if (load_path.val() && app_modules{load_path}) {
            ImplicitModuleTransaction::add(sub () {
                DataProviderActionCatalog::removeRegistrant(name, load_path);
            });
        }

        *hash<DataProviderAppInfo> rv;
        # only stores from here on, with no code of a caller: a stop of the thread is raised after them
        defer_thread_cancel(sub () {
            # before the app is removed, so that no check sees its modules neither pending nor decided
            if (exists recorded) {
                map DataProviderSandboxState::setAppPending($1.value, name, $1.key, recorded),
                    app_modules.pairIterator();
            }
            # before the app is removed, too: a check by name that does not find the app finds this
            # (see findAppForCheck())
            hash<DataProviderAwaitedAppInfo> awaited = <DataProviderAwaitedAppInfo>{
                "serial": serial,
                "modules": app_modules,
                "actions": own_actions,
            };
            if (refused_by_module) {
                awaited.statement = statement;
            }
            awaited_apps{name} = awaited;
            rv = DataProviderActionCatalog::removeDynamicApp(name, True);
            if (pending) {
                initactionmap{name} = pending;
                expected_initialization_map{name} = map {$1.key: $1.value.registrant.firstValue() ?? ""},
                    pending.pairIterator();
            }
            if (lazy) {
                lazyactionmap{name} = lazy;
            }
            ++catalog_revision;
        });
        return rv;
    }

    #! Returns the pending registration that registers an action again that is taken out of the catalog
    /** The action is registered as it is now: no callback that ran already runs again.  The entry has no code of its
        own, which would record the caller

        @param action the registered action
        @param owners the modules that registered it: path -> name
    */
    private:internal static hash<auto> makePendingAgain(hash<DataProviderActionInfo> action,
            hash<string, string> owners) {
        return DataProviderActionCatalog::setKeptOwners({
            "kind": "action",
            "app": action.app,
            "action": action.action,
            "governed": False,
            "by_app_init": False,
            # a hashdecl, as in prepareAction()
            "registered": <DataProviderKeptActionInfo>{
                "action": action,
                "completed": completed_registrations{action.app}{action.action},
                "output_type_callback": resolved_output_type_callbacks{action.app}{action.action},
                "options_callback": resolved_options_callbacks{action.app}{action.action},
            },
        }, owners);
    }

    #! Returns the pending registration of an action that is registered again with the modules that it belongs to
    /** @param h the pending registration; see makePendingAgain()
        @param owners the modules: path -> name; the registration runs in the context of the first one
    */
    private:internal static hash<auto> setKeptOwners(hash<auto> h, hash<string, string> owners) {
        h += {
            "module_context": owners.firstKey(),
            "module_owner": owners.firstValue(),
            "registrant": owners ? {owners.firstKey(): owners.firstValue()} : NOTHING,
        };
        h.registered.owners = owners;
        return h;
    }

    #! Registers an action again that was taken out of the catalog; see makePendingAgain()
    /** Called by doInitIntern(), which restores the registration context
    */
    private:internal static registerAgain(hash<DataProviderKeptActionInfo> registered) {
        # not for a module whose load failed meanwhile
        if (*hash<string, string> owners = DataProviderActionCatalog::withoutFailed(registered.owners)) {
            registered.owners = owners;
            _mod_init_ctx = owners.firstKey();
            _mod_init_owner = owners.firstValue();
        }
        DataProviderActionCatalog::registerActionIntern(registered.action, True, registered);
    }

    #! Restores what the catalog knew of an action that has been registered again; lck is held
    /** In the section of lck that stores the action, so that nothing can come between

        @param kept what was kept of the action; see makePendingAgain()
        @param is_new if the action was stored now; @ref False if an equal one is registered, whose records stay
    */
    private:internal static restoreKept(hash<DataProviderKeptActionInfo> kept, bool is_new) {
        string app = kept.action.app;
        string action = kept.action.action;
        # what the action came from: registering it once more is a duplicate registration
        if (is_new || !completed_registrations{app}{action}) {
            DataProviderActionCatalog::setCompletedRegistration(app, action, kept.completed);
        }
        if (kept.output_type_callback && (is_new || !resolved_output_type_callbacks{app}{action})) {
            DataProviderActionCatalog::keepUntilUnlocked(resolved_output_type_callbacks{app}{action});
            resolved_output_type_callbacks{app}{action} = kept.output_type_callback;
        }
        if (kept.options_callback && (is_new || !resolved_options_callbacks{app}{action})) {
            DataProviderActionCatalog::keepUntilUnlocked(resolved_options_callbacks{app}{action});
            resolved_options_callbacks{app}{action} = kept.options_callback;
        }
        # it belongs to each of the modules that registered it
        foreach hash<auto> i in (kept.owners.pairIterator()) {
            if (!actionmodmap{app}{action}{i.key}) {
                actionmodmap{app}{action}{i.key} = i.value;
                ++catalog_revision;
            }
        }
    }

    #! Ends the claim that a module refuses an app itself (see deregisterFailedApp()); lck is held
    /** The app is still pending in the module, now with the statement that counts without the claim
    */
    private:internal static endRefusalClaim(string app) {
        if (!exists awaited_apps{app}.statement) {
            return;
        }
        # a stop of the thread before the claim is removed leaves the stricter state, and the next call ends the claim
        map DataProviderSandboxState::setAppPending($1.value, app, $1.key, awaited_apps{app}.statement),
            awaited_apps{app}.modules.pairIterator();
        remove awaited_apps{app}.statement;
    }

    #! Ends the wait of an app for its next start: it is registered; lck is held
    private:internal static endWaitForApp(string app) {
        if (!awaited_apps{app}) {
            return;
        }
        # the lazy registrations that were kept belong to this registration of the app now
        if (lazyactionmap{app}) {
            hash<auto> modules = get_module_hash();
            DataProviderActionCatalog::keepUntilUnlocked(lazyactionmap{app});
            *list<hash<auto>> lazy = map $1 + {"serial": app_serials{app}}, lazyactionmap{app},
                !modules{$1.module_owner ?? ""}.init_failed;
            if (lazy) {
                lazyactionmap{app} = lazy;
            } else {
                remove lazyactionmap{app};
            }
        }
        # last, so that no thread runs a registration before
        remove awaited_apps{app};
    }

    #! Returns @ref True if a deferred registration must not run now, as its app waits for its next start
    /** The one check for every reader; see deregisterFailedApp().  The registration of the app itself runs

        @param h the registration
    */
    private:internal static bool isHeld(hash<auto> h) {
        return exists awaited_apps{h.app} && (h.kind == "action" || exists h.reg_id);
    }

    #! Removes a dynamic app with everything that is registered for it; lck is held
    /** @param name the name of the app
        @param awaited if the app waits for its next start: the record of it, and the modules in which the app is
        pending, stay

        @return the app, if it was registered
    */
    private:internal static *hash<DataProviderAppInfo> removeDynamicApp(string name, bool awaited = False) {
        *hash<DataProviderAppInfo> app = appcache{name};
        bool had_unmaterialized_state = exists initmap{name}
            || exists initialization_failure_map{name}
            || exists app_actionmap{name} || exists initactionmap{name}
            || exists lazyactionmap{name} || exists awaited_apps{name}
            || exists expected_initialization_map{name}
            || exists resolve_output_types{name} || exists appmodmap{name}
            || exists actionmodmap{name}
            || exists pending_generic_api_call_apps{name};
        # the app is removed as a whole: a stop of the thread is raised after it
        defer_thread_cancel(\DataProviderActionCatalog::removeDynamicAppIntern(), name, exists app,
            had_unmaterialized_state, awaited);
        return app;
    }

    #! Removes a dynamic app with its actions and its pending registrations; see removeDynamicApp()
    /** Runs with the cancellation of the thread deferred, with lck held since no publication of the app is in
        progress: it does not wait and runs no code of a caller

        @param name the name of the app
        @param registered @ref True if the app is registered
        @param had_unmaterialized_state @ref True if the catalog has other state of the app
        @param awaited if the app waits for its next start: the record of it, and the modules in which the app is
        pending, stay
    */
    private:internal static removeDynamicAppIntern(string name, bool registered, bool had_unmaterialized_state,
            bool awaited) {
        # what is removed is released when lck is released (see keepUntilUnlocked())
        DataProviderActionCatalog::keepUntilUnlocked(remove initmap{name});
        if (!awaited) {
            DataProviderSandboxState::clearAppPending(name);
            remove awaited_apps{name};
            remove app_programs{name};
        }
        DataProviderActionCatalog::keepUntilUnlocked(remove initialization_failure_map{name});
        remove output_type_retry{name};
        remove expected_initialization_map{name};
        remove unregistered_init_map{name};
        # remove the app's actions from both maps together; removing app_actionmap{name} on its
        # own here (and leaving the top_actionmap cleanup to deregisterAppIntern below) left the
        # top_actionmap entries - and their option/data-type graphs - leaked in the static map
        *hash<string, hash<DataProviderActionInfo>> dactions = remove app_actionmap{name};
        DataProviderActionCatalog::keepUntilUnlocked(dactions);
        foreach hash<DataProviderActionInfo> daction in (dactions.values()) {
            DataProviderActionCatalog::keepUntilUnlocked(remove top_actionmap{name + "/" + daction.action});
        }
        DataProviderActionCatalog::keepUntilUnlocked(remove initactionmap{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove lazyactionmap{name});
        remove lazy_action_regs{name};
        remove app_serials{name};
        remove resolve_output_types{name};
        # what is removed is released when lck is released (see keepUntilUnlocked())
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_output_type_callbacks{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_options_callbacks{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove completed_registrations{name});
        DataProviderActionCatalog::removeOptionsGenerations(name);
        DataProviderActionCatalog::removeExternalIoModuleApp(name);
        remove self_refused_apps{name};
        remove app_sandbox_state{name};
        remove appmodmap{name};
        remove actionmodmap{name};
        remove app_contributors{name};
        remove unowned_actions{name};
        remove pending_generic_api_call_apps{name};
        remove stopped_generic_api_call_apps{name};
        if (!registered) {
            if (had_unmaterialized_state) {
                ++catalog_revision;
            }
            return;
        }
        deregisterAppIntern(name);
    }

    #! Returns whether executing an action can change provider or external state
    /** An explicit @ref DataProviderActionBaseInfo::mutates_state "mutates_state" value is authoritative.  When
        it is unset, event and record-read actions are read-only and every other action type is treated as
        mutating.  The conservative default is intentional: an unknown or generic API action must not become
        executable in a read-only context merely because its identifier or translated description resembles a
        read operation.

        @param action action definition to classify
        @return False only when structural producer metadata or the exact action type establishes that the
        action is read-only

        @throw no exceptions are expected

        @par Example
        A schema-generated HTTP \c GET action carries \c mutates_state = \c False and is classified as read-only.
        An unannotated generic @ref DPAT_API "DPAT_API" action is classified as mutating.

        @note Producers must derive an explicit read-only value from implementation or protocol semantics; action
        identifiers, descriptions, and translated presentation text are never evidence that an action is read-only.

        @since %DataProvider 3.7
    */
    static bool actionMutatesState(hash<DataProviderActionInfo> action) {
        if (action.mutates_state.typeCode() == NT_BOOLEAN) {
            return action.mutates_state;
        }
        switch (action.action_code) {
            case DPAT_EVENT:
            case DPAT_FIND:
            case DPAT_FIND_SINGLE:
                return False;
        }
        return True;
    }

    #! Returns whether the action can change state with the given effective, resolved option values
    /** Pass an empty hash for the action's defaults.  When option values are unknown, call the one-argument
        variant.  Actions without conditions retain their static classification.

        Each declared path must either be omitted when allowed or have one of its exact read-only values.
        A non-hash along a path cannot establish read-only operation.  Consumers with unresolved expressions
        must use the one-argument variant until all relevant option values are known.

        @since %DataProvider 3.12
    */
    static bool actionMutatesState(hash<DataProviderActionInfo> action, hash<auto> options) {
        if (!action.read_only_options) {
            return actionMutatesState(action);
        }
        foreach hash<DataProviderReadOnlyOption> condition in (action.read_only_options) {
            if (!condition.path || !matchesReadOnlyOption(condition, options)) {
                return True;
            }
        }
        return False;
    }

    private static bool matchesReadOnlyOption(hash<DataProviderReadOnlyOption> condition, hash<auto> options) {
        auto value = options;
        int depth = 0;
        foreach string key in (condition.path) {
            ++depth;
            if (value.typeCode() != NT_HASH) {
                return False;
            }
            if (!value.hasKey(key)) {
                return condition.allow_missing || (condition.allow_missing_parent && depth < condition.path.size());
            }
            value = value{key};
        }
        foreach auto allowed in (condition.values) {
            if (value === allowed) {
                return True;
            }
        }
        return False;
    }

    #! Registers a data provider action
    /** Sandboxed code registers no action: an action's provider is decided by the declarations of the app it belongs
        to (see @ref dataprovider_external_io), so an action that sandboxed code added to an app that it does not own
        would be decided by that app's declarations

        A registration equal to the action already registered is ignored, also after the action's
        \c get_output_type or \c get_dynamic_options callback completed it: it is compared with the registration that
        the completed action came from; when the callbacks of a registration run at once (without a catalog worker),
        they also run for a registration that is then ignored, and what they build is published into the action
        registered if it still has the callbacks, which failed when it was registered, as when a reader has them
        called, so that a failure retained for them is gone; what they build for code that a sandbox governs, whose
        callbacks run at once as well, is not published, as for a reader that may not publish what it builds, and the
        failure retained for the action stays

        @param action the action to register

        @throw ACTION-ERROR missing or invalid attributes, another action already registered with the same name
        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12)

        The \c app and \c action attributes must be unique for every action registered

        The values that the action replaces or removes from the catalog (the action that a stopped run of the same
        deferred initialization registered, the pending registration of the action with its closure, and the
        initialization failure retained for it) are released after the action has been registered and the catalog
        lock released: an exception that a destructor of one of them raises is raised then, with the action
        registered.

        The action is published with the lock of the owner that it names in the registration scope of the thread, if
        it names one (see @ref dataprovider_registration_owner; since %DataProvider 3.31).
    */
    static registerAction(hash<DataProviderActionInfo> action) [dom=PROCESS_CONTROL] {
        # the record of the thread's registration scope is taken and cleared on every exit (see
        # DataProvider::runRegistrationScope())
        *hash<string, hash<string, PublishedSchemaObject>> owners = remove _dp_reg_owners;
        on_exit remove _dp_reg_owners;
        *PublishedSchemaObject owner = DataProviderActionCatalog::getRegistrationOwner((action,), owners);
        if (!exists owner) {
            DataProviderActionCatalog::registerActionIntern(action, True);
            return;
        }
        DataProviderActionCatalog::runWithRegistrationOwner((action,), owner, sub () {
            DataProviderActionCatalog::registerActionIntern(action, False);
        });
    }

    #! Registers an action; see registerAction()
    /** @param action the action definition
        @param deliver if @ref True, the catalog section delivers its changes and releases its kept values when it
        ends; @ref False when the caller holds the lock of the action's owner, and runOutsideOwnerLock() does it after
        the owner's lock is released
        @param kept for an action that is registered again: what was kept of it (see registerAgain())
    */
    private:internal static registerActionIntern(hash<DataProviderActionInfo> action, bool deliver,
            *hash<DataProviderKeptActionInfo> kept) {
        # an action registered by restricted code would be decided by the declarations of an app it does not own
        DataProviderSandboxState::checkRegistrationAdmission("action", sprintf("%s/%s", action.app ?? "", action.action ?? ""),
            action, NOTHING, True);
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () {
                DataProviderActionCatalog::registerActionIntern(action, deliver, kept);
            });
            return;
        }
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();

        # check for required keys and normalize action fields; the callbacks of the action run now for code that a
        # sandbox governs and without a catalog worker
        hash<DataProviderPreparedActionInfo> entry = DataProviderActionCatalog::prepareAction(\action, True);

        # a pending app is initialized before the catalog lock is taken: its initialization registers through the
        # catalog, and can read other apps, whose deferred initializations are not run under the lock
        DataProviderActionCatalog::initPendingForRegistration(action.app);

        DataProviderCatalogLock al = deliver
            ? new DataProviderCatalogLock(lck, \DataProviderActionCatalog::deliverCatalogChanges())
            : new DataProviderCatalogLock(lck);
        DataProviderActionCatalog::waitForPublication(action.app);
        *hash<DataProviderAppInfo> app = appcache{action.app};
        if (!app) {
            throw "ACTION-ERROR", sprintf("Application %y not registered (action %y)", action.app, action);
        }
        entry = DataProviderActionCatalog::checkActionDestination(app, entry);
        # all checks passed; what the registration stores is published first, with the app reserved, so that a
        # refusal leaves nothing of it stored, and the stores include the output type and options produced by eager
        # callbacks
        if (*hash<DataProviderActionInfo> pub = DataProviderActionCatalog::getActionPublication(entry)) {
            DataProviderActionCatalog::publishForCatalog(action.app, pub);
        }
        # the stores are made as a whole, as for a list of actions: a stop of the thread is raised after them
        defer_thread_cancel(sub () {
            DataProviderActionCatalog::storeAction(app, entry, owner);
            if (kept) {
                DataProviderActionCatalog::restoreKept(kept, entry.kind == "new");
            }
        });
    }

    #! Registers a list of data provider actions in one publication walk
    /** Publishes all actions of the list together, so that a shared schema or type graph is walked once per list
        rather than once per action (qore#6947).

        The whole list is checked for publication before any action of it is validated or registered, also in a
        deferred initialization (see @ref registerLazyAppActions()): a value that cannot be published refuses the
        list, and no callback of the list is called first; the admission rules are those of @ref registerAction().

        The list is registered all or nothing, also when its actions belong to several applications: the checks of
        every application (a missing application, a conflict with a registered action) are made before anything of
        the list is published, and its actions are stored only after all of it has been published, so that an
        exception raised by any of these steps leaves nothing of the list registered.  The values that the list
        replaces or removes from the catalog (the actions that a stopped run of the same deferred initialization
        registered, the pending registrations of its actions with their closures, and the initialization failures
        retained for them) are released after the list has been registered and the catalog lock released: an
        exception that a destructor of one of them raises is raised then, with the list registered.

        @param actions the list of action definitions to register

        @throw ACTION-ERROR an action definition is invalid, duplicates another entry in \a actions, or conflicts
        with an already registered action
        @throw APP-ERROR an action name is illegal
        @throw DATA-PROVIDER-REGISTRATION-DENIED the caller or a value in \a actions cannot be published
        @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock needed by the publication walk; nothing of the list
        is registered, and the call can be repeated

        @note The list is published with the lock of the owner that its actions name in the registration scope of the
        thread, if they name one (see @ref dataprovider_registration_owner)

        @since DataProvider 3.31
    */
    static registerActions(list<hash<DataProviderActionInfo>> actions) [dom=PROCESS_CONTROL] {
        # the record of the thread's registration scope is taken and cleared on every exit (see
        # DataProvider::runRegistrationScope())
        *hash<string, hash<string, PublishedSchemaObject>> owners = remove _dp_reg_owners;
        on_exit remove _dp_reg_owners;
        if (!actions) {
            return;
        }
        *PublishedSchemaObject owner = DataProviderActionCatalog::getRegistrationOwner(actions, owners);
        if (!exists owner) {
            DataProviderActionCatalog::registerActionsIntern(actions, True);
            return;
        }
        DataProviderActionCatalog::runWithRegistrationOwner(actions, owner, sub () {
            DataProviderActionCatalog::registerActionsIntern(actions, False);
        });
    }

    #! Returns the owner whose lock a registration takes, or @ref nothing for a registration without one
    /** The owner is the one that the registration scope's record names for the actions of the list (see
        @ref dataprovider_registration_owner): an action is matched by its application and name only, and an action
        without a matching record names no owner.  A list none of whose actions names an owner, and a list whose
        actions name more than one, take no owner lock, as do a registration of a sandboxed caller and one in a
        thread that holds the catalog lock or the lock of a schema object, which taking the owner's lock could
        close a cycle with.

        @param actions the action definitions of the registration
        @param owners the record of the registration scope, taken from the thread

        @return the owner, or @ref nothing
    */
    private:internal static *PublishedSchemaObject getRegistrationOwner(list<hash<DataProviderActionInfo>> actions,
            *hash<string, hash<string, PublishedSchemaObject>> owners) {
        if (!owners || lck.lockOwner() || DataProvider::holdsSchemaLock() || SandboxManager::isSandboxed()) {
            return;
        }
        *PublishedSchemaObject rv;
        foreach hash<DataProviderActionInfo> action in (actions) {
            if (!exists action.app || !exists action.action) {
                continue;
            }
            # an owner is tested with exists and compared by identity, as the boolean value of an object is read
            # with its member lock, which a writer of the owner can hold
            *PublishedSchemaObject owner = owners{action.app}{action.action};
            if (!exists owner) {
                continue;
            }
            if (!exists rv) {
                rv = owner;
            } else if (rv != owner) {
                # more than one owner: the list is published as without a record (one lock at a time)
                return;
            }
        }
        return rv;
    }

    #! Runs a registration with the lock of its owner held, then delivers its changes and releases its values
    /** The pending applications of the actions are initialized first, once for each application, without the
        owner's lock: an initializer can run any code, such as a type build of another schema, whose lock would then
        be taken with the owner's held.
        The registration takes the catalog lock after the owner's lock (see
        @ref dataprovider_deferred_output_type_publication)
    */
    private:internal static runWithRegistrationOwner(list<hash<DataProviderActionInfo>> actions,
            PublishedSchemaObject owner, code registration) {
        # once for each application: a list has the actions of one application as a rule
        hash<string, bool> apps = {};
        foreach hash<DataProviderActionInfo> action in (actions) {
            if (action.app.typeCode() == NT_STRING && !apps{action.app}) {
                apps{action.app} = True;
                DataProviderActionCatalog::initPendingForRegistration(action.app);
            }
        }
%ifdef QoreDebug
        DataProviderActionCatalog::callOwnerHook(actions[0].app ?? "", owner);
%endif
        bool ran = False;
        DataProviderActionCatalog::runOutsideOwnerLock(owner, sub () {
            ran = True;
            registration();
        });
        if (!ran) {
            throw "DATA-PROVIDER-REGISTRATION-ERROR", sprintf("the owner of the registration (class %y) did not run "
                "the registration in its publication", owner.className());
        }
    }

    #! Registers a list of actions; see registerActions()
    /** @param actions the action definitions
        @param deliver if @ref True, the catalog section delivers its changes and releases its kept values when it
        ends; @ref False when the caller holds the lock of the actions' owner, and runOutsideOwnerLock() does it after
        the owner's lock is released
    */
    private:internal static registerActionsIntern(list<hash<DataProviderActionInfo>> actions, bool deliver) {
        if (!actions) {
            return;
        }
        # Admission check and single preflight walk for the entire batch
        string first_app = actions[0].app ?? "";
        DataProviderSandboxState::checkRegistrationAdmission("actions", first_app, actions, NOTHING, True);
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () {
                DataProviderActionCatalog::registerActionsIntern(actions, deliver);
            });
            return;
        }
        # checkRegistrationAdmission() ran checkPublication(actions) unless in a deferred initialization that trusted
        # code registered or in an already-checked registration, where it returns at once: the list is checked here,
        # before prepareAction() calls its callbacks (get_output_type and get_dynamic_options, which it runs at once
        # for code that a sandbox governs and without a catalog worker), and before anything of it is published
        # (qore#6947, qore#7745)
        if (DataProviderSandboxState::inTrustedDeferredInit() || DataProviderSandboxState::inCheckedRegistration()) {
            DataProvider::checkPublication(actions);
        }
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();

        # Validate and normalize every action, grouping by app in declaration order
        hash<string, list<hash<DataProviderPreparedActionInfo>>> by_app = {};
        list<string> app_order = ();
        hash<string, bool> batch_keys = {};
        foreach hash<DataProviderActionInfo> action in (actions) {
            hash<DataProviderPreparedActionInfo> entry = DataProviderActionCatalog::prepareAction(\action, False);
            string key = entry.key;
            if (batch_keys{key}) {
                throw "ACTION-ERROR", sprintf("Action with application %y, action %y is duplicated in registerActions()",
                    action.app, action.action);
            }
            batch_keys{key} = True;
            if (!by_app{action.app}) {
                by_app{action.app} = ();
                app_order += action.app;
            }
            by_app{action.app} += entry;
        }

        # Initialize any pending apps outside lck
        foreach string app_name in (app_order) {
            DataProviderActionCatalog::initPendingForRegistration(app_name);
        }

        # The list is registered in three steps, so that a refusal anywhere leaves nothing of it registered for any
        # of its apps (qore#6947): (1) the destination checks of every app under lck, which no writer of the apps can
        # change until (3), as the apps stay reserved; (2) one publication of everything that the list adds, with
        # lck released; (3) the stores, under lck, which run no code of a caller and cannot be interrupted
        DataProviderCatalogLock al = deliver
            ? new DataProviderCatalogLock(lck, \DataProviderActionCatalog::deliverCatalogChanges())
            : new DataProviderCatalogLock(lck);
        DataProviderActionCatalog::waitForPublications(app_order);

        # (1) destination checks: nothing is changed before all of them have passed
        hash<string, hash<DataProviderAppInfo>> apps = {};
        hash<string, list<hash<DataProviderPreparedActionInfo>>> to_publish = {};
        hash<string, list<hash<DataProviderPreparedActionInfo>>> duplicates = {};
        list<hash<DataProviderActionInfo>> pub_list = ();
        foreach string app_name in (app_order) {
            *hash<DataProviderAppInfo> app = appcache{app_name};
            if (!app) {
                throw "ACTION-ERROR", sprintf("Application %y not registered (action %y)", app_name,
                    by_app{app_name}[0].action);
            }

            apps{app_name} = app;
            to_publish{app_name} = ();
            duplicates{app_name} = ();
            foreach hash<DataProviderPreparedActionInfo> entry in (by_app{app_name}) {
                entry = DataProviderActionCatalog::checkActionDestination(app, entry);
                if (entry.kind == "duplicate") {
                    duplicates{app_name} += entry;
                } else {
                    to_publish{app_name} += entry;
                }
                # a duplicate registration whose callbacks completed the action registered publishes what they built
                if (*hash<DataProviderActionInfo> pub = DataProviderActionCatalog::getActionPublication(entry)) {
                    pub_list += pub;
                }
            }
        }

        # (2) everything that the list adds is published at once: the walk checks all of it before it marks any of
        # it, so a value of any app that cannot be published refuses the list before anything is marked
        if (pub_list) {
            DataProviderActionCatalog::publishAppsForCatalog(app_order, pub_list);
        }

        # (3) the stores: hash and list assignments under lck, with no callback or other code of a caller and no
        # publication walk (everything was published in (2)), so that they cannot fail; a cancellation or interrupt
        # of the thread is deferred until all of them are made.  A value that a store replaces or removes (a replaced
        # action, the pending registration of an action, a retained failure) is kept until al releases lck (see
        # keepUntilUnlocked()), so that no destructor of a value that it holds runs during the stores
        defer_thread_cancel(sub () {
            foreach string app_name in (app_order) {
                foreach hash<DataProviderPreparedActionInfo> entry in (duplicates{app_name}) {
                    DataProviderActionCatalog::storeAction(apps{app_name}, entry, owner);
                }
                foreach hash<DataProviderPreparedActionInfo> entry in (to_publish{app_name}) {
                    DataProviderActionCatalog::storeAction(apps{app_name}, entry, owner);
                }
            }
        });
        # al releases lck, delivers the changes and then releases the values that the stores replaced or removed: an
        # exception that a destructor of one of them raises is raised to the caller then, with the list registered,
        # and a destructor that uses the catalog can take lck
    }

    #! Validates and normalizes one action definition before destination checks and publication
    /** Runs the callbacks of the action now for code that a sandbox governs and without a catalog worker (see
        registerAction())

        @param action the action definition, normalized and, if its callbacks ran now, completed by them
        @param check_pub if @ref True, the action is checked for publication before any of its callbacks is called

        @return the prepared action, with the fields that the preparation sets (see
        Priv::DataProviderPreparedActionInfo)
    */
    private:internal static hash<DataProviderPreparedActionInfo> prepareAction(
            reference<hash<DataProviderActionInfo>> action, bool check_pub) {
        if (*hash<auto> missing = RequiredActionKeys - keys action) {
            throw "ACTION-ERROR", sprintf("action is missing the following required keys: %y (action: %y)",
                keys missing, action);
        }
        list<string> missing_keys = ();
        foreach hash<auto> elem in (action{keys RequiredActionKeys}.pairIterator()) {
            if (!elem.value.val()) {
                missing_keys += elem.key;
            }
        }
        if (missing_keys) {
            throw "ACTION-ERROR", sprintf("action is missing the following required keys: %y (action: %y)",
                missing_keys, action);
        }
        if (!ActionCodeFlagMap.hasKey(action.action_code)) {
            throw "ACTION-ERROR", sprintf("invalid action code %y in action: %y", action.action_code, action);
        }
        if (action.action_code == DPAT_PIPELINE_PROCESSOR && !action.processor_capabilities) {
            throw "ACTION-ERROR", sprintf("pipeline processor action %y/%y must have processor_capabilities set",
                action.app, action.action);
        }
        if (DataProviderActionCatalog::checkName(action.action)) {
            throw "APP-ERROR", sprintf("Action name %y is illegal; only A-Za-z0-9_- are accepted", action.action);
        }
        DataProviderActionCatalog::checkProcessingAndBilling("ACTION-ERROR", sprintf("action %s/%s", action.app,
            action.action), action.processing, action.billing);
        if (check_pub) {
            DataProvider::checkPublication(action);
        }
        if (exists action.message_formats) {
            DataProviderMessageFormat::validate(action);
        }
        action.path = DataProviderActionCatalog::normalizePath(action.path);

        if (action.path_vars) {
            softlist<string> vars = (action.path =~ x/\{([^\}]*)}/g);
            if (*hash<string, hash<DataProviderPathVarInfo>> pvc = (action.path_vars - vars)) {
                throw "ACTION-ERROR", sprintf("action has definitions for nonexistent path variables: %y", keys pvc);
            }
            if (vars) {
                hash<string, bool> vmap = map {$1: True}, vars;
                if (*hash<string, bool> ev = vmap - keys action.path_vars) {
                    throw "ACTION-ERROR", sprintf("action is missing definitions for path variables: %y", keys ev);
                }
            }
        } else {
            if (*string var = (action.path =~ x/\{([^\}]*)}/[0])) {
                throw "ACTION-ERROR", sprintf("action has path variables without definitions; path: %y", action.path);
            }
        }

        bool has_get_output_type = action.hasKey("get_output_type");
        if (action.output_type && has_get_output_type) {
            throw "ACTION-ERROR", sprintf("action has both \"output_type\" and \"get_output_type\"; path: %y",
                action.path);
        }
        if (exists action.get_options) {
            foreach string key in (("options", "message_formats", "get_dynamic_options")) {
                if (exists action{key}) {
                    throw "ACTION-ERROR", sprintf("action %s/%s has both \"get_options\" and %y", action.app,
                        action.action, key);
                }
            }
        }
        if (action.output_data_type == DPAD_CREATE_OUTPUT) {
            if (action.action_code != DPAT_CREATE) {
                throw "ACTION-ERROR", sprintf("action %s/%s has output data type %y, which is only valid for create "
                    "actions", action.app, action.action, DPAD_CREATE_OUTPUT);
            }
            if (AbstractDataProviderType::isNothingType(action.output_type) && !has_get_output_type) {
                throw "ACTION-ERROR", sprintf("action %s/%s has output data type %y but no output type describing the "
                    "generated output", action.app, action.action, DPAD_CREATE_OUTPUT);
            }
        }

        if (action.hasKey("get_dynamic_options") && !action.has_dynamic_options) {
            action.has_dynamic_options = True;
        }

        # auto-detect the module providing the class so callers can load it before Class::forName()
        if (action.cls && !action.cls_mod) {
            action.cls_mod = DataProviderActionCatalog::registrationModuleName();
        }

        if (!action.input_data_types) {
            switch (action.action_code) {
                case DPAT_CREATE:
                case DPAT_UPSERT:
                    action.input_data_types = {
                        DPAD_NORMAL: True,
                        DPAD_RECORD_SET: True,
                        DPAD_RECORD_STREAM: True,
                    };
                    break;

                case DPAT_PIPELINE_PROCESSOR:
                    action.input_data_types = {
                        DPAD_NORMAL: True,
                        DPAD_RECORD_SET: True,
                    };
                    break;

                default:
                    action.input_data_types = {
                        DPAD_NORMAL: True,
                    };
                    break;
            }
        }

        if (!action.output_data_type) {
            switch (action.action_code) {
                case DPAT_FIND:
                    action.output_data_type = DPAD_RECORD_STREAM;
                    break;

                case DPAT_CREATE:
                    action.output_data_type = DPAD_RECORD_SET;
                    break;

                case DPAT_PIPELINE_PROCESSOR:
                    action.output_data_type = DPAD_NORMAL;
                    break;

                default:
                    action.output_data_type = DPAD_NORMAL;
                    break;
            }
        }

        # code that a sandbox governs: the action's callbacks run now, on this thread, so that none runs later on the
        # thread of another reader, where it could block other tenants or trusted code, and their failure fails the
        # registration; without a catalog worker (see initLazyWorker()) they run now as well, as a reader that may not
        # build them (see mayPublishBuiltValue()) could not have them built later, but a callback that fails is kept,
        # and its failure is retained when the action is registered (see retainRegistrationFailures()): it is reported
        # when a reader needs what it builds, as for a deferred callback, also to a reader that may not build it; they
        # run on the action with its defaults set, as they do later
        bool governed = DataProviderActionCatalog::isGoverned();
        *hash<ExceptionInfo> output_type_failure;
        *hash<ExceptionInfo> options_failure;
        # the registration as given, if a callback completed it now: registering it again is a duplicate registration
        *hash<DataProviderActionInfo> completed_registration;
        # whether the options callback added an output-type callback, which ran as well
        bool output_type_added = False;
        # whether the callbacks run now, on this thread
        bool callbacks_ran = !lazy_worker_start || governed;
        if (callbacks_ran) {
            hash<DataProviderActionInfo> given = action;
            # the options are always built before the output type (see resolve_output_types): the output type is not
            # built if they cannot be, and the failure is that of the options
            if (*code get_options = action.get_options) {
                output_type_failure = DataProviderActionCatalog::runForFailure(sub () {
                    *hash<string, hash<ActionOptionInfo>> options = get_options();
                    if (exists options) {
                        action.options = options;
                    }
                });
                if (!output_type_failure) {
                    remove action.get_options;
                } else if (governed) {
                    throw output_type_failure.err, output_type_failure.desc, output_type_failure.arg;
                }
            }
            if (has_get_output_type && !output_type_failure) {
                if (*code get_output_type = action.get_output_type) {
                    # retained under the catalog lock: copied as plain data here, without it, and the original
                    # released (see runForFailure()); code that a sandbox governs gets it as plain data too, as every
                    # caller of the catalog does (qore#9682)
                    output_type_failure = DataProviderActionCatalog::runForFailure(sub () {
                        action.output_type = get_output_type();
                    });
                    if (!output_type_failure) {
                        remove action.get_output_type;
                        has_get_output_type = False;
                    } else if (governed) {
                        throw output_type_failure.err, output_type_failure.desc, output_type_failure.arg;
                    }
                } else {
                    remove action.get_output_type;
                    has_get_output_type = False;
                }
            }
            if (*code get_dynamic_options = action.get_dynamic_options) {
                hash<DataProviderActionInfo> built = action;
                remove built.get_dynamic_options;
                # as for the output type above
                options_failure = DataProviderActionCatalog::runForFailure(sub () {
                    get_dynamic_options(\built);
                    DataProviderActionCatalog::checkNoDeferredOptions(built);
                });
                if (!options_failure) {
                    # an output-type callback that the options callback added runs now as well (qore#9018)
                    if (DataProviderActionCatalog::checkAddedOutputType(action, \built)) {
                        output_type_added = True;
                        # a failure of the callback that it replaces does not matter any more
                        output_type_failure = DataProviderActionCatalog::runForFailure(sub () {
                            code added = built.get_output_type;
                            built.output_type = added();
                        });
                        if (!output_type_failure) {
                            remove built.get_output_type;
                        } else if (governed) {
                            throw output_type_failure.err, output_type_failure.desc, output_type_failure.arg;
                        }
                    }
                    action = built;
                    has_get_output_type = exists action.get_output_type;
                } else {
                    # what the callback built before it failed is not used
                    DataProviderActionCatalog::releaseQuietly(\built);
                    if (governed) {
                        throw options_failure.err, options_failure.desc, options_failure.arg;
                    }
                }
            }
            if (action != given) {
                completed_registration = given;
            }
        }

        # a hashdecl: a hash literal would take the type of its values, which can all be bool or nothing
        return <DataProviderPreparedActionInfo>{
            "action": action,
            "key": sprintf("%s/%s", action.app, action.action),
            "has_get_output_type": has_get_output_type,
            "callbacks_ran": callbacks_ran,
            "output_type_failure": output_type_failure,
            "options_failure": options_failure,
            "completed_registration": completed_registration,
            "output_type_added": output_type_added,
        };
    }

    #! Checks that a \c get_dynamic_options callback added no \c get_options callback to the action
    /** The callback completes the options: no reader would build those that such a callback defers

        @throw ACTION-ERROR the action has a \c get_options callback
    */
    private:internal static checkNoDeferredOptions(hash<DataProviderActionInfo> action) {
        if (action.get_options) {
            throw "ACTION-ERROR", sprintf("the \"get_dynamic_options\" callback of action %y of application %y added a "
                "\"get_options\" callback; it must set \"options\"", action.action, action.app);
        }
    }

    #! Checks if a \c get_dynamic_options callback added an output-type callback to the action that it completed
    /** The callback added gives the output type of the action: an output type that the action has already is removed, as
        an action has either an output type or a callback that gives it (qore#9018)

        @param before the action that the callback was called with
        @param info the action that the callback completed

        @return @ref True if the callback added \c get_output_type
    */
    private:internal static bool checkAddedOutputType(hash<DataProviderActionInfo> before,
            reference<hash<DataProviderActionInfo>> info) {
        if (!info.get_output_type || info.get_output_type == before.get_output_type) {
            return False;
        }
        remove info.output_type;
        return True;
    }

    #! Checks where a prepared action goes in the catalog, and what its registration publishes; lck is held
    /** Nothing is changed: storeAction() stores the action after what getActionPublication() returns for it has been
        published, so that a refusal of the publication leaves nothing of the registration stored (qore#6947)

        @param app the application of the action
        @param entry the prepared action that prepareAction() returns

        @return \a entry with \c kind: \c "new", \c "replace" (a lazy registration that runs again replaces what its
        stopped run registered) or \c "duplicate" (a registration equal to the action registered, which is ignored);
        for a duplicate also \c act (the action registered), \c trusted_run, \c publish_output_type and
        \c publish_options

        @throw ACTION-ERROR the action has a class and the application a scheme, or another action is registered with
        the same name
    */
    private:internal static hash<DataProviderPreparedActionInfo> checkActionDestination(hash<DataProviderAppInfo> app,
            hash<DataProviderPreparedActionInfo> entry) {
        hash<DataProviderActionInfo> action = entry.action;
        if (app.scheme && exists action.cls) {
            throw "ACTION-ERROR", sprintf("Application %y has scheme %y and action has cls %y; it is not allowed to "
                "provide an action class when the application has a scheme", action.app, app.scheme, action.cls);
        }
        *hash<DataProviderActionInfo> act = app_actionmap{action.app}{action.action};
        if (!act) {
            entry.kind = "new";
            return entry;
        }
        # a lazy registration that runs again replaces what its stopped run registered
        if (exists _lazy_reg_id && lazy_action_regs{action.app}{action.action} == _lazy_reg_id) {
            entry.kind = "replace";
            return entry;
        }
        # the definition of an action that a callback completed is compared with the registration that the
        # completed action came from; a registration that its callbacks completed now is compared as it was given,
        # as what they built again need not be equal to what they built before (ex: a new type object)
        hash<DataProviderActionInfo> registered = action;
        hash<DataProviderActionInfo> current = act;
        *hash<DataProviderActionInfo> completed = completed_registrations{action.app}{action.action};
        if (entry.completed_registration) {
            # without a record, the action registered is one that its callbacks failed to complete, and is
            # compared with the registration as given as well
            registered = entry.completed_registration;
            if (completed) {
                current = completed;
            }
        } else if (completed) {
            if ((exists action.get_dynamic_options && !exists act.get_dynamic_options)
                    || (entry.has_get_output_type && !exists act.get_output_type)
                    || (exists action.get_options && !exists act.get_options)) {
                current = completed;
            }
        }
        # the same for deferred options as for a deferred output type below
        if (registered.get_options && act.get_options != registered.get_options
                && registered.get_options == resolved_options_callbacks{action.app}{action.action}) {
            remove registered.get_options;
            if (current.get_options == resolved_options_callbacks{action.app}{action.action}) {
                remove current.get_options;
                current.options = act.options;
            }
            registered.options = current.options;
        }
        # the definition of an action whose deferred output type was resolved carries the callback that
        # resolved it, and is the same action
        # (the action can have another callback, which its options callback added; see checkAddedOutputType())
        if (registered.get_output_type && act.get_output_type != registered.get_output_type
                && registered.get_output_type == resolved_output_type_callbacks{action.app}{action.action}) {
            remove registered.get_output_type;
            if (current.get_output_type == resolved_output_type_callbacks{action.app}{action.action}) {
                remove current.get_output_type;
                current.output_type = act.output_type;
            }
            # the output type that the callback resolved, not one that a dynamic-options callback set later
            registered.output_type = current.output_type;
        }
        # ignore duplicates to cover injection scenarios
        if (!DataProviderActionCatalog::compareActions(registered, current)) {
            entry.kind = "duplicate";
            entry.act = act;
            # callbacks that ran now for code that may not publish what they build (a sandbox governs it, or its code
            # is restricted, also only with parse options, see mayPublishBuiltValue()) are no evidence for the action
            # that every caller reads: what they built is not published, and a failure retained for the action stays,
            # as does its state for the readers, whether the callbacks completed the action or failed (qore#8999)
            bool trusted_run = !entry.callbacks_ran || DataProviderActionCatalog::mayPublishBuiltValue();
            entry.trusted_run = trusted_run;
            # a callback that the registered action still carries completed this registration: what it built is
            # published, as when a reader has it built, which drops the failure retained for it; not what code
            # that may not publish a value it built built: the action keeps its callbacks, which run for a reader
            # as they do for the action as registered
            bool publish = entry.completed_registration && trusted_run;
            entry.publish_output_type = publish && !entry.output_type_failure && act.get_output_type
                && !action.get_output_type;
            # also if the output type could not be built after them
            entry.publish_deferred_options = publish && act.get_options && !action.get_options;
            entry.publish_options = publish && !entry.options_failure && act.get_dynamic_options
                && !action.get_dynamic_options;
            return entry;
        }
        list<string> diff = ();
        foreach hash<auto> elem in (current.pairIterator()) {
            if (elem.value != registered{elem.key}) {
                diff += elem.key;
            }
        }
        throw "ACTION-ERROR", sprintf("Action with application %y, action %y already registered; diff: %y",
            act.app, act.action, diff);
    }

    #! Returns what the registration of an action that checkActionDestination() checked publishes, if anything
    /** A new or replacing action is published whole, and so is a duplicate registration whose callbacks completed
        it, if what they built is stored into the action registered (see storeAction()): the output type and the
        options that its callbacks built (qore#6947)
    */
    private:internal static *hash<DataProviderActionInfo> getActionPublication(
            hash<DataProviderPreparedActionInfo> entry) {
        if (entry.kind != "duplicate" || entry.publish_output_type || entry.publish_options
                || entry.publish_deferred_options) {
            return entry.action;
        }
    }

    #! Stores an action that checkActionDestination() checked; lck is held
    /** What getActionPublication() returns for the action has been published, with the application reserved since
        the check, so the check still holds.  Runs no code of a caller: a value that a store replaces or removes is
        kept until lck is released (see keepUntilUnlocked())

        @param app the application of the action
        @param entry the result of checkActionDestination()
        @param owner the registering module, if any; see registrationOwner()
    */
    private:internal static storeAction(hash<DataProviderAppInfo> app, hash<DataProviderPreparedActionInfo> entry,
            *hash<string, string> owner) {
        hash<DataProviderActionInfo> action = entry.action;
        DataProviderActionCatalog::recordActionRegistration(action);
        if (entry.kind == "replace") {
            DataProviderActionCatalog::replaceAction(app, entry.key, action,
                entry.has_get_output_type || exists action.get_options);
            DataProviderActionCatalog::setCompletedRegistration(action.app, action.action,
                entry.completed_registration);
            DataProviderActionCatalog::retainRegistrationFailures(action, entry.output_type_failure,
                entry.options_failure, exists action.get_options);
            return;
        }
        if (entry.kind == "duplicate") {
            DataProviderActionCatalog::storeDuplicateAction(entry, owner);
            return;
        }
        # before the action: a reader that finds the action without lck also finds that its output type or its options
        # are to be built.  The code that builds them takes lck, so it sees both
        if (entry.has_get_output_type || exists action.get_options) {
            resolve_output_types{action.app}{action.action} = True;
        }
        top_actionmap{entry.key} = action;
        app_actionmap{action.app}{action.action} = action;
        DataProviderActionCatalog::setOptionsGeneration(action.app, action.action, exists action.get_dynamic_options);
        DataProviderActionCatalog::setCompletedRegistration(action.app, action.action, entry.completed_registration);
        ++catalog_revision;
        if (exists _lazy_reg_id) {
            lazy_action_regs{action.app}{action.action} = _lazy_reg_id;
        }
        if (owner.firstKey().val()) {
            actionmodmap{action.app}{action.action}{owner.firstKey()} = owner.firstValue();
        }
        DataProviderActionCatalog::addActionContributor(action, owner);
        # add to scheme map
        if (app.scheme) {
            if (!smap{app.scheme}) {
                smap{app.scheme} = ();
            }
            smap{app.scheme} += action;
        }
        DataProviderActionCatalog::clearSuccessfulInitializationState(action.app, action.action);
        DataProviderActionCatalog::retainRegistrationFailures(action, entry.output_type_failure,
            entry.options_failure, exists action.get_options);
    }

    #! Stores a registration equal to the action registered (see checkActionDestination()); lck is held
    /** What its callbacks built has been published if it is stored (see getActionPublication())
    */
    private:internal static storeDuplicateAction(hash<DataProviderPreparedActionInfo> entry,
            *hash<string, string> owner) {
        hash<DataProviderActionInfo> action = entry.action;
        # set for a duplicate (see checkActionDestination())
        hash<DataProviderActionInfo> act = entry.act;
        if (owner.firstKey().val()) {
            bool new_owner = !actionmodmap{action.app}{action.action}{owner.firstKey()};
            actionmodmap{action.app}{action.action}{owner.firstKey()} = owner.firstValue();
            if (new_owner) {
                ++catalog_revision;
            }
        }
        DataProviderActionCatalog::addActionContributor(action, owner);
        # before a failure of the output type is retained, as the state of the action is that of its options until then
        if (entry.publish_deferred_options) {
            DataProviderActionCatalog::publishDeferredValue(action.app, action.action, "options", act.get_options,
                action.options, True);
            act = app_actionmap{action.app}{action.action};
        }
        # the failure of a callback of the registered action that ran again now is retained as for its first
        # registration, replacing the failure retained before, without a new catalog revision if it failed the
        # same way; if it did not fail now, its retained failure is gone, and it is resolved again when a
        # reader needs it, so that no reader gets the action without its output type and without an error
        if (entry.trusted_run) {
            DataProviderActionCatalog::clearSuccessfulInitializationState(action.app, action.action,
                entry.output_type_failure && (act.get_output_type || act.get_options));
            if (entry.output_type_failure || entry.options_failure) {
                # the failure is the one of the callback that ran for this registration, not of the one that the
                # registered action still has
                DataProviderActionCatalog::retainRegistrationFailures(act, entry.output_type_failure,
                    entry.options_failure, exists action.get_options);
            }
        }
        # what the callbacks of this registration built was published with it (see getActionPublication())
        if (entry.publish_output_type) {
            DataProviderActionCatalog::publishDeferredValue(action.app, action.action, "output_type",
                act.get_output_type, action.output_type, True);
        }
        if (entry.publish_options) {
            hash<DataProviderActionInfo> current_action = app_actionmap{action.app}{action.action};
            hash<DataProviderActionInfo> info = action;
            # the output type in the catalog, also one that a reader resolved before, unless the options callback added
            # a callback that gives it
            if (!current_action.get_output_type && !entry.output_type_added) {
                remove info.get_output_type;
                info.output_type = current_action.output_type;
            }
            DataProviderActionCatalog::publishDynamicOptions(action.app, action.action, current_action, info, True);
        }
        if (entry.trusted_run && !entry.output_type_failure
                && DataProviderActionCatalog::hasDeferredValue(action.app, action.action, False)
                && resolve_output_types{action.app}{action.action} === False) {
            resolve_output_types{action.app}{action.action} = True;
        }
    }

    #! Records the registration that callbacks completed when it was registered; lck is held
    /** The record replaced is released when lck is released (see keepUntilUnlocked())
    */
    private:internal static setCompletedRegistration(string app, string action,
            *hash<DataProviderActionInfo> completed_registration) {
        if (!completed_registration) {
            return;
        }
        DataProviderActionCatalog::keepUntilUnlocked(completed_registrations{app}{action});
        completed_registrations{app}{action} = completed_registration;
    }

    #! Retains the failures of the callbacks that ran when an action was registered without a catalog worker; lck is held
    /** The action is registered with the callbacks that failed, which a reader that may publish what it builds calls
        again when it needs what they build, as a deferred callback that failed; a reader that may not (see
        mayPublishBuiltValue()) gets the failure instead, as there is no catalog worker to call them for it, rather
        than a \c DATA-PROVIDER-LAZY-INIT-ERROR that hides it

        @param get_options_failed if \a output_type_failure is the failure of the \c get_options callback, which runs
        first; nothing is retained for it if the action registered has its options
    */
    private:internal static retainRegistrationFailures(hash<DataProviderActionInfo> action,
            *hash<ExceptionInfo> output_type_failure, *hash<ExceptionInfo> options_failure,
            bool get_options_failed) {
        # the failures were copied as plain data when the callbacks failed, before the catalog lock was taken
        string member = get_options_failed ? "options" : "output_type";
        if (output_type_failure && action{"get_" + member}) {
            DataProviderActionCatalog::recordDeferredFailure(action.app, action.action, member,
                action{"get_" + member}, output_type_failure, True);
        }
        if (options_failure && action.get_dynamic_options) {
            DataProviderActionCatalog::retainOptionsFailure(action.app, action.action,
                DataProviderActionCatalog::getOptionsGeneration(action.app, action.action), options_failure, True);
        }
    }

    #! Removes the actions of an app that a module registered for later; lck is held
    private:internal static removePendingActionsOf(string app, string path) {
        foreach string action in (keys initactionmap{app}) {
            hash<auto> h = initactionmap{app}{action};
            # an action that other modules registered as well stays for them
            if (h.registered.owners{path} && (*hash<string, string> others = h.registered.owners - path)) {
                initactionmap{app}{action} = DataProviderActionCatalog::setKeptOwners(h, others);
                expected_initialization_map{app}{action} = others.firstValue();
                ++catalog_revision;
                continue;
            }
            if ((h.module_context ?? "") == path) {
                DataProviderActionCatalog::removePendingAction(app, action);
                # a failure that is kept for the action stays (see reportInitializationFailure())
                DataProviderActionCatalog::clearSuccessfulInitializationState(app, action, True);
            }
        }
    }

    #! Takes a pending action out of initactionmap to run it; returns nothing if it is not there or not selected
    /** In one section of lck: another thread can take the action to run it, too, or remove it and register it for later
        again
    */
    private:internal static *hash<auto> takePendingAction(string app, string action, int filter) {
%ifdef QoreDebug
        DataProviderActionCatalog::runPendingActionsHook(app, action);
%endif
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            lck.unlock();
        }
        *hash<auto> h = initactionmap{app}{action};
        if (h && DataProviderActionCatalog::selects(filter, h)) {
            remove initactionmap{app}{action};
            return h;
        }
    }

    #! Removes the entry of an app from initactionmap after its actions ran, if no other is pending
    private:internal static removeEmptyPendingActions(string app) {
        if (initactionmap{app} || !exists initactionmap{app}) {
            return;
        }
%ifdef QoreDebug
        DataProviderActionCatalog::runPendingActionsHook(app);
%endif
        # a stop of the thread is not raised here: the registrations are complete
        defer_thread_cancel(\DataProviderActionCatalog::removeEmptyPendingActionsIntern(), app);
    }

    #! Removes the entry of an app from initactionmap if no action is pending; see removeEmptyPendingActions()
    private:internal static removeEmptyPendingActionsIntern(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            lck.unlock();
        }
        # tested again with lck held: another thread can have registered an action for later since
        if (!initactionmap{app}) {
            remove initactionmap{app};
        }
    }

    #! Removes a pending action entry from initactionmap and drops the app entry if empty; lck is held
    /** The pending registration removed is released when lck is released (see keepUntilUnlocked())
    */
    private:internal static removePendingAction(string app, string action) {
        if (exists initactionmap{app}{action}) {
            DataProviderActionCatalog::keepUntilUnlocked(remove initactionmap{app}{action});
            if (!initactionmap{app}) {
                remove initactionmap{app};
            }
        }
    }

    #! Waits for the writer that reserved this application. The catalog mutex is held on entry and return.
    private:internal static waitForPublication(string app, bool can_unlock = True) {
        while (*hash<auto> pending = publishing{app}) {
            if (pending.fork_gen != get_fork_generation()) {
                remove publishing{app};
                return;
            }
            if (!can_unlock || Priv::_publishing_catalog_entry || get_module_context_path()) {
                throw "SANDBOX-REGISTRATION-BUSY", sprintf("publication for application %y is in progress", app);
            }
            # Release lck while waiting. The counter also covers completion just before the waiter starts.
            {
%ifdef QoreDebug
                # read with lck held, as it is set
                *code wait_hook = dbg_publication_wait_hook;
%endif
                lck.unlock();
                on_exit defer_thread_cancel(sub () { lck.lock(); });
%ifdef QoreDebug
                if (wait_hook) {
                    # a section that the hook starts and ends releases the values that the section waiting here kept
                    # (see keepUntilUnlocked()); a test hook's exception cannot stop the wait
                    try {
                        call_function(wait_hook, app);
                    } catch (hash<ExceptionInfo> ex) {
                    }
                }
%endif
                pending.done.waitForZero();
            }
        }
    }

    #! The destination has passed validation under lck. Other writers wait for it until the final walk ends.
    private:internal static publishForCatalog(string app, auto value, bool can_unlock = True) {
        if (!can_unlock) {
            # An explicitly enclosing operation (e.g. publishQualifiedDiscovery) owns the critical section.
            # It already excludes other writers and its caller controls when it ends.
            DataProvider::freezePublishedObjects(value);
            return;
        }
        DataProviderActionCatalog::publishAppsForCatalog((app,), value);
    }

    #! Publishes a value for several applications in one walk; lck is held, and none of the applications is reserved
    /** The applications stay reserved, so that other writers of them wait, until the walk has ended and lck is held
        again: the destination checks that the caller made under lck before the call still hold after it
    */
    private:internal static publishAppsForCatalog(list<string> apps, auto value) {
        Counter done(1);
        *bool prior = Priv::_publishing_catalog_entry;
        bool unlocked = False;
%ifdef QoreDebug
        # read with lck held, as it is set
        *code end_hook = dbg_publication_end_hook;
%endif
        on_exit defer_thread_cancel(sub () {
            if (unlocked) {
%ifdef QoreDebug
                if (end_hook) {
                    # a section that the hook starts and ends releases the values that the section publishing here
                    # kept (see keepUntilUnlocked()); a test hook's exception cannot leave the catalog unlocked or the
                    # apps reserved
                    try {
                        call_function(end_hook, apps, select apps, exists publishing{$1});
                    } catch (hash<ExceptionInfo> ex) {
                    }
                }
%endif
                lck.lock();
            }
            # the reservations end only with lck held: a writer that waited for them finds what this registration
            # stores after the walk, which it stores before it releases lck
            Priv::_publishing_catalog_entry = prior;
            map remove publishing{$1}, apps;
            done.dec();
        });
        hash<auto> reservation = {"fork_gen": get_fork_generation(), "done": done};
        map publishing{$1} = reservation, apps;
        Priv::_publishing_catalog_entry = True;
        lck.unlock();
        unlocked = True;
        DataProvider::freezePublishedObjects(value);
    }

    #! Waits until no publication reserves any of the given applications; lck is held
    /** waitForPublication() releases lck while it waits, and another application of the list can be reserved
        meanwhile: the list is checked again from its start after each wait, so that the call returns with lck held
        and none of the applications reserved
    */
    private:internal static waitForPublications(list<string> apps) {
        while (True) {
            *string reserved;
            foreach string app in (apps) {
                if (publishing{app}) {
                    reserved = app;
                    break;
                }
            }
            if (!exists reserved) {
                return;
            }
            DataProviderActionCatalog::waitForPublication(reserved);
        }
    }

    #! Records capability and pending state once the destination has accepted the action
    private:internal static recordActionRegistration(hash<DataProviderActionInfo> action) {
        DataProviderActionCatalog::removePendingAction(action.app, action.action);
        appcache{action.app}{ActionCodeFlagMap{action.action_code}} = True;
    }

    #! Replaces an action that a stopped run of the lazy registration running now registered; lck is held
    private:internal static replaceAction(hash<DataProviderAppInfo> app, string key, hash<DataProviderActionInfo> action,
            bool has_deferred) {
        DataProviderActionCatalog::keepUntilUnlocked(top_actionmap{key});
        DataProviderActionCatalog::keepUntilUnlocked(app_actionmap{action.app}{action.action});
        top_actionmap{key} = action;
        app_actionmap{action.app}{action.action} = action;
        DataProviderActionCatalog::setOptionsGeneration(action.app, action.action, exists action.get_dynamic_options);
        if (app.scheme && smap{app.scheme}) {
            DataProviderActionCatalog::keepUntilUnlocked(smap{app.scheme});
            smap{app.scheme} = map ($1.app == action.app && $1.action == action.action) ? action : $1,
                smap{app.scheme};
        }
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_output_type_callbacks{action.app}{action.action});
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_options_callbacks{action.app}{action.action});
        DataProviderActionCatalog::keepUntilUnlocked(remove completed_registrations{action.app}{action.action});
        if (has_deferred) {
            resolve_output_types{action.app}{action.action} = True;
        } else {
            remove resolve_output_types{action.app}{action.action};
        }
        ++catalog_revision;
        DataProviderActionCatalog::clearSuccessfulInitializationState(action.app, action.action);
    }

    #! Checks for a valid name
    /** @return -1 if the name is invalid, meaning empty or containing invalid characters
    */
    static *int checkName(string name) {
        return name.val() && name =~ /^[-a-z0-9_]+$/i ? 0 : -1;
    }

    #! Compares two actions for equality
    /** @return 0 for equal, -1 for not equal
    */
    static int compareActions(hash<DataProviderActionInfo> act0, hash<DataProviderActionInfo> act1) {
        *hash<string, hash<ActionOptionInfo>> co0 = remove act0.options;
        *hash<string, hash<ActionOptionInfo>> co1 = remove act1.options;

        return act0 != act1 || DataProviderActionCatalog::compareOptions(co0, co1) ? -1 : 0;
    }

    #! Compares two option hashes for equality
    /** @return 0 for equal, -1 for not equal
    */
    static int compareOptions(*hash<string, hash<ActionOptionInfo>> opt0,
            *hash<string, hash<ActionOptionInfo>> opt1) {
        if (opt0.size() != opt1.size()) {
            return -1;
        }
        if (!opt0 && !opt1) {
            return 0;
        }
        foreach hash<auto> i in (opt0.pairIterator()) {
            *hash<ActionOptionInfo> opt = opt1{i.key};
            if (!opt) {
                return -1;
            }
            *Type t0 = (remove i.value.type).getValueType();
            *Type t1 = (remove opt.type).getValueType();
            if (DataProviderActionCatalog::compareBaseTypes(t0, t1)) {
                return -1;
            }
            if (i.value != opt) {
                return -1;
            }
        }
        return 0;
    }

    #! Compares two types for equality
    static int compareBaseTypes(*Type t0, *Type t1) {
        if (!t0) {
            return !t1 ? 0 : -1;
        }
        if (!t1) {
            return -1;
        }
        # variables that always have a type; see Priv::assign_type_value()
        Type type0 = t0;
        Type type1 = t1;
        return type0.isEqual(type1) ? 0 : -1;
    }

    # process-wide registry getter (qore#8245)
    #! Returns all applications in the cache without initializing actions
    /**
        @return all applications in the cache without initializing actions

        @note no deferred registration is run or waited for: an application whose lazy registrations have not run
        (see hasLazyAppActions()) has the capability flags of the actions registered so far; see
        @ref dataprovider_lazy_actions
    */
    static *list<hash<DataProviderAppInfo>> getAllAppsNoInit() {
        return appcache.values();
    }

    #! Returns the names of all registered applications, including pending ones, without initializing any
    /** An application registered with @ref registerPendingApp() is initialized when it is first used, so
        @ref getAllAppsNoInit() leaves it out until then, and @ref getAllApps() initializes every pending application
        to list it.  This returns the names of both kinds without initializing anything:
        - the applications registered with @ref registerApp()
        - the applications pending initialization
        - the applications whose deferred initialization is running
        - the applications with lazy action registrations, without running those registrations: such an
          application is registered, so it is listed with the others

        An application whose deferred initialization failed, or ended without registering the application or
        raising an error, is left out, as no application getter returns it; so is a deregistered application, also
        one deregistered while its initialization runs.

        The names are read from one consistent state of the catalog, so an application that another thread is
        initializing meanwhile is included, whether it is still pending, initializing, or registered.

        @return the application names, each once, in their original case, sorted; empty if no application is
        registered

        @par Example
        @code{.py}
# initialize only the applications that the provider index does not describe
foreach string app in (DataProviderActionCatalog::getAppNamesNoInit()) {
    if (!ProviderIndexUtil::tryGetAppInfo(app)) {
        *hash<DataProviderAppInfo> info = DataProviderActionCatalog::getApp(app);
    }
}
        @endcode

        @note @ref getApp() initializes a pending application and returns it

        @since %DataProvider 3.11
    */
    static list<string> getAppNamesNoInit() {
        hash<string, bool> names = {};
        {
            bool needs_lock = !lck.lockOwner();
            if (needs_lock) {
                lck.lock();
            }
            on_exit if (needs_lock) {
                DataProviderActionCatalog::unlockCatalog();
            }
            map names{$1} = True, keys appcache;
            hash<string, bool> dropped = {};
            if (initmap) {
                hash<string, hash<auto>> modules = get_module_hash();
                map dropped{$1.key} = True, initmap.pairIterator(),
                    modules{$1.value.registrant.firstValue() ?? ""}.init_failed;
            }
            map names{$1} = True, keys initmap, !dropped{$1};
            # an app whose deferred initialization is running is in neither map: its initializer is removed from
            # initmap before it is called, and the app enters appcache when the initializer registers it; its
            # pending declaration is kept until then, a failure is retained if the initializer fails, and an
            # initializer that registers nothing is recorded when it returns
            foreach hash<auto> i in (expected_initialization_map.pairIterator()) {
                if (exists i.value{""} && !exists initialization_failure_map{i.key}{""}
                        && !unregistered_init_map{i.key} && !dropped{i.key}) {
                    names{i.key} = True;
                }
            }
        }
        return sort(keys names);
    }

    # process-wide registry getter (qore#8245)
    #! Returns all applications in the cache
    /**
        @return all applications in the cache
        @note application getters do not resolve the deferred output types of actions; see
        @ref dataprovider_deferred_output_types
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderAppInfo>> getAllApps() {
        DataProviderActionCatalog::initAllPending();
        return appcache.values();
    }

    #! Completes the deferred initialization of apps whose modules are loaded, as getApp() does
    /** Unlike getApp(), the provider index is not consulted and no module is loaded: an app whose module is not
        loaded, or that is not registered, is ignored.  An initialization that fails is recorded as getApp() records
        it, and does not raise an exception here, unless the thread is stopped (interrupted, cancelled or over a
        sandbox limit).

        @param apps the names of the apps

        @see DataProviderSandboxCheck, which initializes the deferred apps of a module before deciding whether a
        sandboxed caller may use its objects

        @since %DataProvider 3.12
    */
    static initLoadedApps(list<string> apps) {
        foreach string app in (apps) {
            try {
                DataProviderActionCatalog::initPending(app, InitAll | InitNamed);
            } catch (hash<ExceptionInfo> ex) {
                # a stopped thread stops here too, and so does a reader whose catalog worker ended before it ran the
                # job: its failure is not recorded with the app
                if (DataProviderActionCatalog::isTransientFailure(ex)
                        || ex.err === "DATA-PROVIDER-LAZY-WORKER-STOPPED") {
                    rethrow;
                }
                # otherwise the failure is recorded with the app, whose initialization is not run again
            }
        }
    }

    #! Returns the effective processing information of an action: each field of the action's, or else of its app's
    /** @param app the application name
        @param action the action name

        @return the effective processing information, or @ref nothing if neither the action nor its app gives any

        @throw APP-ERROR unknown app
        @throw ACTION-ERROR unknown action

        @since %DataProvider 3.12
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the action,
        or a lazy one of the application, has to wait for another thread; it stays pending: read again after the load
        (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *hash<DataProviderProcessingInfo> getActionProcessing(string app, string action) {
        hash<DataProviderAppInfo> app_info = DataProviderActionCatalog::getAppEx(app);
        if (!DataProviderActionCatalog::isAppKnownLocally(app) && exists ProviderIndexUtil::tryGetAppInfo(app)) {
            if (*hash<auto> indexed = ProviderIndexUtil::tryGetActionSummary(app, action)
                    ?? ProviderIndexUtil::tryGetActionMetadata(app, action)) {
                return DataProviderActionCatalog::mergeProcessing(app_info.processing, indexed.processing);
            }
            throw "ACTION-ERROR", DataProviderActionCatalog::missingAction(app, action,
                (map $1.action, ProviderIndexUtil::tryGetActionSummariesForApp(app) ?? ()));
        }
        hash<DataProviderActionInfo> action_info = DataProviderActionCatalog::getAppActionIntern(app, action, False,
            False);
        return DataProviderActionCatalog::mergeProcessing(app_info.processing, action_info.processing);
    }

    #! Returns the effective billing information of an action: each field of the action's, or else of its app's
    /** @param app the application name
        @param action the action name

        @return the effective billing information, or @ref nothing if neither the action nor its app gives any

        @throw APP-ERROR unknown app
        @throw ACTION-ERROR unknown action

        @since %DataProvider 3.12
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the action,
        or a lazy one of the application, has to wait for another thread; it stays pending: read again after the load
        (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *hash<DataProviderBillingInfo> getActionBilling(string app, string action) {
        hash<DataProviderAppInfo> app_info = DataProviderActionCatalog::getAppEx(app);
        if (!DataProviderActionCatalog::isAppKnownLocally(app) && exists ProviderIndexUtil::tryGetAppInfo(app)) {
            if (*hash<auto> indexed = ProviderIndexUtil::tryGetActionSummary(app, action)
                    ?? ProviderIndexUtil::tryGetActionMetadata(app, action)) {
                return DataProviderActionCatalog::mergeBilling(app_info.billing, indexed.billing);
            }
            throw "ACTION-ERROR", DataProviderActionCatalog::missingAction(app, action,
                (map $1.action, ProviderIndexUtil::tryGetActionSummariesForApp(app) ?? ()));
        }
        hash<DataProviderActionInfo> action_info = DataProviderActionCatalog::getAppActionIntern(app, action, False,
            False);
        return DataProviderActionCatalog::mergeBilling(app_info.billing, action_info.billing);
    }

    #! Returns the processing information of an action over that of its app, field by field
    /** An app's \c external_recipient is not inherited by an action whose effective \c locality is \c "local"

        @param app the app's processing information
        @param action the action's processing information

        @return the merged information, or @ref nothing if neither gives any field

        @since %DataProvider 3.12
    */
    static *hash<DataProviderProcessingInfo> mergeProcessing(*hash<DataProviderProcessingInfo> app,
            *hash<DataProviderProcessingInfo> action) {
        hash<DataProviderProcessingInfo> rv();
        foreach string key in (("locality", "external_recipient")) {
            auto v = action{key} ?? app{key};
            if (exists v) {
                rv{key} = v;
            }
        }
        # an action that processes the data locally has no recipient, also when its app names one
        if (rv.locality == "local") {
            remove rv.external_recipient;
        }
        return (rv.locality || rv.external_recipient) ? rv : NOTHING;
    }

    #! Returns the billing information of an action over that of its app, field by field
    /** @param app the app's billing information
        @param action the action's billing information

        @return the merged information, or @ref nothing if neither gives any field

        @since %DataProvider 3.12
    */
    static *hash<DataProviderBillingInfo> mergeBilling(*hash<DataProviderBillingInfo> app,
            *hash<DataProviderBillingInfo> action) {
        hash<DataProviderBillingInfo> rv();
        foreach string key in (("model", "unit", "source", "effective_date")) {
            auto v = action{key} ?? app{key};
            if (exists v) {
                rv{key} = v;
            }
        }
        return (rv.model || rv.unit || rv.source || rv.effective_date) ? rv : NOTHING;
    }

    #! Checks the processing and billing information of an app or action against the allowed values
    private static checkProcessingAndBilling(string err, string what, *hash<DataProviderProcessingInfo> processing,
            *hash<DataProviderBillingInfo> billing) {
        if (exists processing.locality) {
            DataProviderActionCatalog::checkAllowedValue(err, what, "processing.locality", processing.locality,
                DataProviderProcessingLocalityValues);
            if (processing.locality == "local" && processing.external_recipient) {
                throw err, sprintf("%s: processing.external_recipient %y is given for local processing", what,
                    processing.external_recipient);
            }
        }
        if (exists billing.model) {
            DataProviderActionCatalog::checkAllowedValue(err, what, "billing.model", billing.model,
                DataProviderBillingModelValues);
        }
        if (exists billing.unit) {
            DataProviderActionCatalog::checkAllowedValue(err, what, "billing.unit", billing.unit,
                DataProviderBillingUnitValues);
        }
    }

    #! Throws an exception if a value is not one of the allowed values
    private static checkAllowedValue(string err, string what, string field, string value,
            list<hash<AllowedValueInfo>> allowed) {
        foreach hash<AllowedValueInfo> av in (allowed) {
            if (av.value == value) {
                return;
            }
        }
        throw err, sprintf("%s: %s %y is not an allowed value; expecting one of: %y", what, field, value,
            map $1.value, allowed);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the application definition for the given application name
    /** @param app the app name

        @return the application definition for the given application name or @ref nothing if not present

        @see getAppEx()
        @note When the application is not already registered or pending in the current process and the provider index
        records its metadata, the indexed @ref DataProviderAppInfo is returned without loading any module (qore#9062).
        Application getters do not resolve the deferred output types of actions; see
        @ref dataprovider_deferred_output_types
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static *hash<DataProviderAppInfo> getApp(string app) {
        if (!DataProviderActionCatalog::isAppKnownLocally(app)) {
            if (*hash<auto> indexed = ProviderIndexUtil::tryGetAppInfo(app)) {
                return cast<hash<DataProviderAppInfo>>(indexed);
            }
            # load app on demand for non-sandboxed callers when index metadata does not answer
            if (!SandboxManager::isSandboxed()) {
                ProviderIndexUtil::checkAppModule(app);
            }
        }

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initNamedApp(app);
        return appcache{app};
    }

    # process-wide registry getter (qore#8245)
    #! Returns the application definition for the given application name
    /** @param app the app name

        @return the application definition for the given application name; throws an exception if the app is not
        registered

        @throw APP-ERROR the given application is not registered

        @see getApp()
        @note When the application is not already registered or pending in the current process and the provider index
        records its metadata, the indexed @ref DataProviderAppInfo is returned without loading any module (qore#9062).
        Application getters do not resolve the deferred output types of actions; see
        @ref dataprovider_deferred_output_types
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static hash<DataProviderAppInfo> getAppEx(string app) {
        if (*hash<DataProviderAppInfo> rv = DataProviderActionCatalog::getApp(app)) {
            return rv;
        }
        throw "APP-ERROR", sprintf("application %y is not registered", app);
    }

    #! Returns @ref True if the application is already registered or has pending/running deferred initialization
    /** This includes an application that is not registered itself while the pending registration of a single action of
        it runs
    */
    private:internal static bool isAppKnownLocally(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        return exists appcache{app} || DataProviderActionCatalog::isInitPending(app, InitAll);
    }

    #! Returns @ref True if a lookup of the given app's actions is answered from the provider index (qore#9062)
    /** Sandboxed code cannot load app modules (@ref ProviderIndexUtil::ProviderIndexUtil::checkAppModule()
        "ProviderIndexUtil::checkAppModule()" loads nothing for it), so the action getters answer its lookups of an
        app that is not registered or pending in the process, and that the provider index records, from the index
    */
    private:internal static bool answerFromIndex(string app) {
        return SandboxManager::isSandboxed() && !DataProviderActionCatalog::isAppKnownLocally(app)
            && exists ProviderIndexUtil::tryGetAppInfo(app);
    }

    #! Returns the indexed actions of the given app whose summaries match, restored; no module is loaded
    /** @param app the app name
        @param filter returns @ref True for the action summaries whose actions are returned; all if not given

        @return the restored actions in index order; an action whose metadata cannot be restored is omitted, and the
        error is reported to the module's diagnostic sink

        @see restoreIndexedAction()
    */
    private:internal static list<hash<DataProviderActionInfo>> getIndexedActions(string app,
            *code<bool(hash<auto>)> filter) {
        list<hash<DataProviderActionInfo>> rv = ();
        foreach hash<auto> summary in (ProviderIndexUtil::tryGetActionSummariesForApp(app)) {
            if (filter && !filter(summary)) {
                continue;
            }
            if (*hash<DataProviderActionInfo> action = DataProviderActionCatalog::getIndexedAction(app,
                    summary.action)) {
                rv += action;
            }
        }
        return rv;
    }

    #! Gives a migration hint for a removed action without registering a callable action
    private:internal static string missingAction(string app, string action, *list<string> known) {
        auto info = (appcache{app} ?? ProviderIndexUtil::tryGetAppInfo(app)).info;
        if (info.removed_actions.typeCode() == NT_HASH && info.removed_actions{action}.typeCode() == NT_STRING) {
            return sprintf("Action %y of application %y was removed. %s", action, app, info.removed_actions{action});
        }
        return sprintf("application %y has no action %y (known actions: %y)", app, action, known);
    }

    #! Returns the given indexed action, restored, or @ref nothing if it is not indexed or cannot be restored
    private:internal static *hash<DataProviderActionInfo> getIndexedAction(string app, string action) {
        *hash<auto> indexed = ProviderIndexUtil::tryGetActionMetadata(app, action);
        if (!indexed) {
            return;
        }
        try {
            return DataProviderActionCatalog::restoreIndexedAction(indexed);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::CatalogMetadataFailed,
                NOTHING, app, action);
            DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError,
                "[app %y] Cannot restore indexed action %y: %s: %s", app, action, ex.err, ex.desc);
        }
    }

    #! Returns an action from its indexed metadata
    /** The types of the options and of the data provider info are restored from their descriptions (see
        @ref AbstractDataProviderType::get(hash<DataTypeInfo>) "AbstractDataProviderType::get()" and
        @ref DataProvider::restoreIndexedInfo()), which loads no module; output types are not indexed
    */
    private:internal static hash<DataProviderActionInfo> restoreIndexedAction(hash<auto> indexed) {
        # the indexed action is a typed hash whose options and data provider info hold type descriptions
        hash<auto> rv = (map {$1.key: $1.value}, indexed.pairIterator(),
            $1.key != "options" && $1.key != "data_provider_info") ?? {};
        if (indexed.options) {
            rv.options = map {$1.key: cast<hash<ActionOptionInfo>>(($1.value - "type_info") + {
                "type": AbstractDataProviderType::get($1.value.type_info),
            })}, indexed.options.pairIterator();
        }
        if (indexed.data_provider_info) {
            rv.data_provider_info = DataProvider::restoreIndexedInfo(indexed.data_provider_info);
        }
        return cast<hash<DataProviderActionInfo>>(rv);
    }

    #! Returns a filter for indexed action summaries whose descriptions contain the substring, as searchAppActionSubstr()
    private:internal static code<bool(hash<auto>)> getSubstrFilter(string substr, bool ignore_case) {
        if (ignore_case) {
            string usubstr = substr.upr();
            return bool sub (hash<auto> a) {
                return ((a.short_desc ?? "").upr().find(usubstr) >= 0) || ((a.desc ?? "").upr().find(usubstr) >= 0);
            };
        }
        return bool sub (hash<auto> a) {
            return ((a.short_desc ?? "").find(substr) >= 0) || ((a.desc ?? "").find(substr) >= 0);
        };
    }

    #! Returns @ref True if sandboxed callers may use the given app
    /** An app that declares @ref DataProvider::DataProviderAppInfo::external_io "external_io" (network or filesystem
        I/O that the %Qore sandbox does not see) may be used by sandboxed callers only if it also declares
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware" (it checks that I/O against the
        caller's policy itself); every other app may be used by them.  This is the rule of
        @ref dataprovider_external_io, without deciding whether the caller is sandboxed.

        @param app the app's registered info

        @return @ref True if sandboxed callers may use the app, @ref False if they must be refused

        @note Consumers decide from the registered info: use isSandboxAllowed(string), which reads it, rather than
        info that a caller supplied

        @see checkSandboxAccess()

        @since %DataProvider 3.12
    */
    static bool isSandboxAllowed(hash<DataProviderAppInfo> app) {
        return !app.external_io || app.sandbox_aware;
    }

    #! Returns @ref True if sandboxed callers may use the registered app with the given name
    /** The decision is made from the app's registered info: the catalog's, or the provider index's if the app is
        not loaded; nothing is initialized or loaded.  An app that is registered nowhere cannot be decided on, and is
        not allowed; neither is an app whose last start failed (see deregisterFailedApp()), whatever the index says,
        until it is registered again or removed with deregisterDynamicApp() (since %DataProvider 3.79).

        @param app the app's name

        @return @ref True if sandboxed callers may use the app, @ref False if they must be refused, if the app is not
        registered, or if its last start failed

        @since %DataProvider 3.12
    */
    static bool isSandboxAllowed(string app) {
        *hash<DataProviderAppInfo> info = DataProviderActionCatalog::findAppForCheck(app).info;
        return info ? DataProviderActionCatalog::isSandboxAllowed(info) : False;
    }

    #! Refuses a sandboxed caller the use of an app whose external I/O the sandbox cannot control
    /** A sandboxed caller is refused an app that declares
        @ref DataProvider::DataProviderAppInfo::external_io "external_io" without
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware"; trusted callers are never refused;
        see @ref dataprovider_external_io.

        The catalog applies it itself (with no \a sandboxed argument) where an app's I/O can be reached:
        getDataProviderForAction(), and every AbstractDataProviderFactory method that creates a provider, for the
        factories of a module that registers such an app.  Data provider consumers apply it, with
        checkSandboxAccess(string, *bool), before they use an app on behalf of a caller on a thread that the caller's
        sandbox does not govern.

        @param app the app's registered info; its \c name and \c display_name name it in the error
        @param sandboxed whether the caller is sandboxed; if not given, the caller is sandboxed if a sandbox that
        refuses uncontrolled APIs governs the current thread's code (Qore::SandboxManager::isRestricted()), also
        through a policy barrier or a
        system-policy capability, so that the check fails closed: trusted code that uses the app on purpose in a
        capability called by sandboxed code passes @ref False.  Consumers that serve a sandboxed caller from a
        thread that no sandbox governs (for example a server thread that runs a request for a tenant) pass
        @ref True.  A consumer decides this value from what it knows about the caller, and never forwards a value
        that the caller supplied.  Qore::SandboxManager::isRestricted() is used because it is not itself restricted to
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", so the
        module can be loaded first by a Program restricted with
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS"

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the app does I/O that the sandbox does not
        control and is not declared sandbox-aware

        @note A Program that is only restricted with parse options (ex:
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", @ref Qore::PO_NO_NETWORK "PO_NO_NETWORK" or
        @ref Qore::PO_NO_FILESYSTEM "PO_NO_FILESYSTEM") and has no @ref Qore::SandboxManager "SandboxManager" is not
        sandboxed for this rule; such a Program cannot use the \c jni module's Java classes itself

        @see isSandboxAllowed()

        @since %DataProvider 3.12
    */
    static checkSandboxAccess(hash<DataProviderAppInfo> app, *bool sandboxed) {
        if (DataProviderActionCatalog::isSandboxAllowed(app)) {
            return;
        }
        if (!(sandboxed ?? SandboxManager::isRestricted())) {
            return;
        }
        throw "APP-SANDBOX-ACCESS-DENIED", sprintf("application %y (%s) does network or filesystem I/O that the "
            "sandbox does not control and is not declared sandbox-aware, so sandboxed code cannot use it",
            app.name, app.display_name ?? app.name);
    }

    #! Refuses a sandboxed caller the use of the registered app with the given name, as checkSandboxAccess() does
    /** The decision is made from the app's registered info: the catalog's, or the provider index's if the app is
        not loaded; nothing is initialized or loaded.  A sandboxed caller is refused an app that is registered
        nowhere, as whether it may use it cannot be decided, and an app whose last start failed (see
        deregisterFailedApp()), whatever the index says, until it is registered again or removed with
        deregisterDynamicApp() (since %DataProvider 3.79).

        @param app the app's name
        @param sandboxed whether the caller is sandboxed; see checkSandboxAccess(hash<DataProviderAppInfo>, *bool)

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the app does I/O that the sandbox does not
        control and is not declared sandbox-aware, or it is not registered, or its last start failed

        @par Example:
        @code{.py}
# a tenant's request: its caller is sandboxed, whatever thread serves it
DataProviderActionCatalog::checkSandboxAccess(app_name, True);
        @endcode

        @since %DataProvider 3.12
    */
    static checkSandboxAccess(string app, *bool sandboxed) {
        hash<auto> found = DataProviderActionCatalog::findAppForCheck(app);
        if (*hash<DataProviderAppInfo> info = found.info) {
            DataProviderActionCatalog::checkSandboxAccess(info, sandboxed);
            return;
        }
        if (!(sandboxed ?? SandboxManager::isRestricted())) {
            return;
        }
        if (found.start_failed) {
            throw "APP-SANDBOX-ACCESS-DENIED", sprintf("the last start of application %y failed, so sandboxed code "
                "cannot use it until a later start succeeds", app);
        }
        DataProviderActionCatalog::refuseUnknownApp(app);
    }

    #! Refuses the use of an app for a sandboxed caller, after the app's deferred initialization
    /** For an object that belongs to one app, before it does anything for a sandboxed caller; the caller of this method
        has found that its own caller is sandboxed.  Makes the check of checkSandboxAccess(string, *bool), but a
        deferred app that is not registered yet is initialized first, as initLoadedApps() does it, and is refused if
        it is not registered then, also if the provider index describes it: its declarations are not known.  An app
        that is registered is decided at once, also while its deferred initialization goes on.  An app that only the
        provider index describes is decided by the index; no module is loaded for it.

        The error tells sandboxed code no more than checkSandboxAccess(string, *bool) does: an app whose deferred
        initialization failed gives the same error as one that is registered nowhere.

        @param app the app's name, exactly as it is registered

        @throw APP-SANDBOX-ACCESS-DENIED the app does I/O that the sandbox does not control and is not declared
        sandbox-aware, or it is not registered, or its last start failed

        @par Example:
        @code{.py}
if (SandboxManager::isRestricted()) {
    DataProviderActionCatalog::checkDeferredSandboxAccess(AppName);
}
        @endcode

        @see
        - checkSandboxAccess(string, *bool)
        - initLoadedApps()

        @since %DataProvider 3.79
    */
    static checkDeferredSandboxAccess(string app) {
        # an app that is registered does not wait for its start: a listener of the catalog, or the start itself, can
        # wait for the thread that uses the app's object
        if (!appcache{app}) {
            DataProviderActionCatalog::initLoadedApps((app,));
            if (DataProviderActionCatalog::isStartMissing(app)) {
                DataProviderActionCatalog::refuseUnknownApp(app);
            }
        }
        DataProviderActionCatalog::checkSandboxAccess(app, True);
    }

    #! Returns @ref True if a deferred app is not registered: it is still pending, or its initialization failed
    /** @ref False for an app that is registered, and for one that this process has never registered as pending, as one
        that only the provider index describes
    */
    private:internal static bool isStartMissing(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        return !appcache{app} && (DataProviderActionCatalog::isInitPending(app, InitPendingApp)
            || exists initialization_failure_map{app}{""} || exists unregistered_init_map{app});
    }

    #! Refuses a sandboxed caller an app that is not registered
    private:internal static refuseUnknownApp(string app) {
        throw "APP-SANDBOX-ACCESS-DENIED", sprintf("application %y is not registered, so whether sandboxed code may "
            "use it cannot be decided", app);
    }

    #! Refuses a sandboxed caller the factory of a module that registers an app with uncontrolled external I/O
    /** The factory belongs to the module that defines its class; if that module registers an app with
        @ref DataProvider::DataProviderAppInfo::external_io "external_io" and without
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware", the factory reaches the same I/O, so
        a sandboxed caller is refused it.  The declarations are made per app: a factory of a module that registers no
        app, or only apps without uncontrolled external I/O, is not refused.

        @param factory_name the name of the factory, for the error
        @param module_name the name of the module that defines the factory's class, if known
        @param sandboxed whether the caller is sandboxed; see checkSandboxAccess(hash<DataProviderAppInfo>, *bool)

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the factory's module registers an app with
        external I/O that is not sandbox-aware

        @since %DataProvider 3.12
    */
    static checkFactorySandboxAccess(string factory_name, *string module_name, *bool sandboxed) {
        DataProviderActionCatalog::checkModuleSandboxAccess("data provider factory", factory_name, module_name,
            sandboxed);
    }

    #! Refuses a sandboxed caller an object of a module that registers an app with uncontrolled external I/O
    /** An object of a module that registers an app with
        @ref DataProvider::DataProviderAppInfo::external_io "external_io" and without
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware", such as its connections and factories,
        reaches the same I/O, so a sandboxed caller is refused it.  DataProviderSandboxCheck makes this check for
        the modules of an object's class hierarchy.

        @param what what the object is, for the error (ex: \c "connection")
        @param name the name of the object, for the error
        @param module_name the name of the module that defines the object's class, if known
        @param sandboxed whether the caller is sandboxed; see checkSandboxAccess(hash<DataProviderAppInfo>, *bool)

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the module registers an app with external I/O
        that is not sandbox-aware

        @since %DataProvider 3.12
    */
    static checkModuleSandboxAccess(string what, string name, *string module_name, *bool sandboxed) {
        # the common path: one lookup, no lock
        if (!module_name || !exists external_io_module_apps{module_name}) {
            return;
        }
        if (!(sandboxed ?? SandboxManager::isRestricted())) {
            return;
        }
        throw "APP-SANDBOX-ACCESS-DENIED", sprintf("%s %y belongs to module %y, which registers application(s) %y "
            "that do network or filesystem I/O that the sandbox does not control and are not declared sandbox-aware, "
            "so sandboxed code cannot use it", what, name, module_name,
            sort(keys external_io_module_apps{module_name}));
    }

    #! Refuses a sandboxed caller the provider of an action, as getDataProviderForAction() describes
    /** The caller passes the action, so its app does not decide alone: the class that is created must be the one
        that the catalog registered for the action, or its own class hierarchy decides (see DataProviderSandboxCheck),
        so that an action hash naming an allowed app with the class of another app is refused like that app.

        @throw APP-SANDBOX-ACCESS-DENIED the app or the class reaches I/O that the sandbox does not control
    */
    private:internal static checkActionSandboxAccess(hash<DataProviderActionInfo> action) {
        # what the app declares and the class of its action must be read from one registration of the app: no lock is
        # taken, and the app can be removed and registered again between the two reads.  Each registration has a serial
        # number of its own, which is stored after what the app declares and before the app has an action
        *hash<DataProviderActionInfo> registered;
        bool known_class;
        int rounds = 0;
        while (True) {
            *int serial = app_serials{action.app};
            if (!app_sandbox_state{action.app}) {
                DataProviderActionCatalog::checkSandboxAccess(action.app, True);
            }
%ifdef QoreDebug
            if (DataProviderSandboxState::dbg_read_hook) {
                DataProviderSandboxState::dbg_read_hook(action.app, "app");
            }
%endif
            registered = app_actionmap{action.app}{action.action};
            # getDataProviderForAction() asked this before, possibly of another registration of the app
            known_class = !action.cls || !SandboxManager::isSandboxed()
                || DataProviderActionCatalog::isClassRegisteredForApp(action);
            if (app_serials{action.app} === serial) {
                break;
            }
            if (++rounds == DataProviderSandboxState::MaxCheckRounds) {
                throw "APP-SANDBOX-ACCESS-DENIED", sprintf("application %y changes each time that it is checked, so "
                    "whether sandboxed code may use it cannot be decided", action.app);
            }
        }
        if (!known_class) {
            DataProviderActionCatalog::refuseActionClass(action);
        }
        if (!exists action.cls) {
            return;
        }
        if (registered && registered.cls == action.cls && registered.cls_mod == action.cls_mod) {
            return;
        }
        # a class that the catalog did not register for the action
        DataProviderSandboxCheck check();
        check.check("data provider class", action.cls, (Class::forName(action.cls),), True);
    }

    #! Refuses sandboxed code the class that an action names, which the catalog did not register for the app
    private:internal static refuseActionClass(hash<DataProviderActionInfo> action) {
        throw "APP-SANDBOX-ACCESS-DENIED", sprintf("data provider action %y of application %y names class %y of "
            "module %y, which the catalog did not register for that application, so sandboxed code cannot "
            "construct it", action.action, action.app, action.cls, action.cls_mod);
    }

    #! Returns True if the catalog registered the action's class (and module) for any action of the action's app
    private:internal static bool isClassRegisteredForApp(hash<DataProviderActionInfo> action) {
        foreach hash<DataProviderActionInfo> registered in (app_actionmap{action.app}.values()) {
            if (registered.cls == action.cls && registered.cls_mod == action.cls_mod) {
                return True;
            }
        }
        return False;
    }

    #! Records an app with uncontrolled external I/O under the module that registers it; the catalog lock is held
    /** @param app the app
        @param module_name the name that the module loader has for the module, as the classes of the module give it
    */
    private:internal static addExternalIoModuleApp(hash<DataProviderAppInfo> app, string module_name) {
        if (!DataProviderActionCatalog::isSandboxAllowed(app)) {
            external_io_module_apps{module_name}{app.name} = True;
            DataProviderSandboxState::setModuleUncontrolled(module_name, True);
        }
    }

    #! Raises an exception if a module cannot claim that it refuses an app itself; the catalog lock is held
    /** @param app the app that is about to be registered
        @param owners the modules of the app: path -> name

        @throw APP-REFUSAL-NOT-ACCEPTED see registerApp()
    */
    private:internal static checkSelfRefusal(string app, hash<string, string> owners) {
        if (owners.size() != 1) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is not registered: it belongs to modules %y, and only "
                "for an app of one module can it be claimed that the module refuses it to sandboxed code", app,
                sort(owners.values()));
        }
        if (get_module_hash(){owners.firstValue()}.init_failed) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y is not registered: the initialization of its module %y "
                "failed, so it cannot be claimed that the module refuses the app to sandboxed code", app,
                owners.firstValue());
        }
    }

    #! Raises an exception if other code than that of the app's module claims that the module refuses the app itself
    /** The catalog lock is held

        @param app the app
        @param module_path the path of its only module; nothing if it belongs to no module
        @param pgm_id the Program of the caller's code; 0 if it is not known
        @param result what does not happen to the app, for the error text

        @throw APP-REFUSAL-NOT-ACCEPTED the code is not the code that registered the app for this module
    */
    private:internal static checkClaimant(string app, *string module_path, int pgm_id, string result) {
        if (!pgm_id || !module_path.val() || app_programs{app}{module_path} !== pgm_id) {
            throw "APP-REFUSAL-NOT-ACCEPTED", sprintf("app %y %s: only the code that registered the app for its module "
                "can claim that the module refuses the app to sandboxed code", app, result);
        }
    }

    #! Records the Program whose code registers an app for a module; see @ref app_programs; the catalog lock is held
    /** What is recorded already is replaced only by a registration that is made while the module itself is loaded: in
        any other one, including a deferred initialization, the caller can be other code that named the module
    */
    private:internal static setAppProgram(string app, string module_path, int pgm_id) {
        if (exists app_programs{app}{module_path} && !DataProviderActionCatalog::isOwnLoad(module_path)) {
            return;
        }
        # the catalog itself makes a registration that is detached from a sandbox (see registerApp()): the code that
        # registers the app is not known here, so it is not recorded; what is recorded for the module already stays
        if (pgm_id && pgm_id != get_caller_program_id(0)) {
            app_programs{app}{module_path} = pgm_id;
        }
    }

    #! Returns @ref True if the registration in progress is made while the given module itself is loaded
    /** As in registrationOwner(), a deferred initialization that runs during a load is no load of its own module; one
        that runs at once is, if its registration was made in the load (see runRegistrationNow())
    */
    private:internal static bool isOwnLoad(*string module_path) {
        *string load_ctx = get_module_context_path();
        return exists load_ctx && load_ctx === module_path
            && (_mod_init_own_load || !exists _mod_init_ctx || load_ctx != _mod_init_load_ctx);
    }

    #! Forgets which code registered an app for a module; the catalog lock is held
    private:internal static removeAppProgram(string app, string module_path) {
        if (exists app_programs{app}{module_path}) {
            remove app_programs{app}{module_path};
            if (!app_programs{app}) {
                remove app_programs{app};
            }
        }
    }

    #! Adds the rollback of a claim for a dynamic app and a module that is being loaded; the catalog lock is held
    /** A dynamic app stays registered if the load of its module fails, but a claim that the module refuses the app
        itself ends then: that of registerApp() and that of deregisterFailedApp().  Every registration of the app needs
        this, also one without a claim, as another thread can remove the app, and register it again, with a claim
        before the load ends.  An app that is not dynamic has the rollback of addContributor(), and a pending one that
        of addPendingRegistrant()

        @param app the app
        @param owners the modules of the app: path -> name
    */
    private:internal static addClaimRollback(hash<DataProviderAppInfo> app, hash<string, string> owners) {
        *string path = get_module_context_path();
        if (app.dynamic && path.val() && owners{path}) {
            string name = app.name;
            ImplicitModuleTransaction::add(sub () {
                DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
                DataProviderActionCatalog::endSelfRefusal(name, path);
                DataProviderActionCatalog::removeAppProgram(name, path);
                # the claim of deregisterFailedApp(), if the app waits for its next start: it still waits
                if (awaited_apps{name}.modules{path}) {
                    DataProviderActionCatalog::endRefusalClaim(name);
                }
            });
        }
    }

    #! Ends the claim that a module refuses an app itself: the app closes its module; the catalog lock is held
    /** @param app the app
        @param path if given, only a claim of this module ends
    */
    private:internal static endSelfRefusal(string app, *string path) {
        *hash<string, string> owner = self_refused_apps{app};
        if (!owner || (exists path && !owner{path})) {
            return;
        }
        # first: a stop of the thread leaves the stricter state, and the next call ends the claim
        if (*hash<DataProviderAppInfo> info = appcache{app}) {
            DataProviderActionCatalog::addExternalIoModuleApp(info, owner.firstValue());
        }
        remove self_refused_apps{app};
    }

    #! Removes an app from @ref external_io_module_apps, whichever modules it is recorded under
    /** The catalog lock is held.  No cancellation point: a stop of the thread is raised when the app is removed from
        all of its modules, and not between them, while the caller has not removed the app itself yet
    */
    private:internal static removeExternalIoModuleApp(string app) {
        defer_thread_cancel(sub () {
            foreach string module_name in (keys external_io_module_apps) {
                DataProviderActionCatalog::removeExternalIoModuleAppFor(app, module_name);
            }
        });
    }

    #! Removes an app from @ref external_io_module_apps for one module; the catalog lock is held
    /** The module's mark is removed first: a check takes no lock, and never finds a mark without an app, for which it
        would decide again until its limit.  There is no cancellation point between the two changes (see
        DataProviderSandboxState::setModuleUncontrolled())
    */
    private:internal static removeExternalIoModuleAppFor(string app, string module_name) {
        if (!exists external_io_module_apps{module_name}{app}) {
            return;
        }
        if (external_io_module_apps{module_name}.size() > 1) {
            remove external_io_module_apps{module_name}{app};
            return;
        }
        DataProviderSandboxState::setModuleUncontrolled(module_name, False);
        remove external_io_module_apps{module_name};
    }

    #! Returns the name of the module of a module path that trusted code gives
    /** The module loader knows the names of the modules that it loaded; only for another path does the name of the file
        decide

        @param path the module path; not empty
    */
    private:internal static string getModuleNameForPath(string path) {
        foreach hash<auto> i in (get_module_hash().pairIterator()) {
            if (i.value.filename === path) {
                return i.key;
            }
        }
        string name = basename(path);
        foreach string suffix in ((".qmod", ".qm")) {
            if (name.length() > suffix.length() && name.substr(-suffix.length()) == suffix) {
                return name.substr(0, name.length() - suffix.length());
            }
        }
        return name ?* path;
    }

    #! Finds what decides whether sandboxed code may use an app, without initializing anything
    /** The catalog's info, else, unless the app waits for its next start (see deregisterFailedApp()), the index's.

        No lock is taken.  The app is recorded as waiting before it is removed, and is registered, with a new serial
        number, before the record goes: as long as no registration comes between the two reads, a reader that does not
        find the app finds the record.  If one does, both are read again; an app that is registered and gone again
        each time is handled as one that waits

        @return \c info: the info of the app, if any; \c start_failed: @ref True if the app waits for its next start
    */
    private:internal static hash<auto> findAppForCheck(string app) {
        for (int i = 0; i < DataProviderSandboxState::MaxCheckRounds; ++i) {
            int serial = app_serial;
            if (*hash<DataProviderAppInfo> info = appcache{app}) {
                return {"info": info};
            }
%ifdef QoreDebug
            if (DataProviderSandboxState::dbg_read_hook) {
                DataProviderSandboxState::dbg_read_hook(app, "name");
            }
%endif
            if (awaited_apps{app}) {
                break;
            }
            if (app_serial == serial) {
                *hash<auto> indexed = ProviderIndexUtil::tryGetAppInfo(app);
                return indexed ? {"info": cast<hash<DataProviderAppInfo>>(indexed)} : {};
            }
        }
        return {"start_failed": True};
    }

    # process-wide registry getter (qore#8245)
    #! Searches for applications whose names or descriptions match a regular expression pattern
    /** @param regex_pattern A regular expression pattern to match in the \c name and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All applications that match the regular expression pattern in the \c name or \c desc fields
        @note application getters do not resolve the deferred output types of actions; see
        @ref dataprovider_deferred_output_types
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderAppInfo>> searchAppRegex(string regex_pattern, int regex_options = RE_Caseless) {
        # initialize matching pending apps, and the pending and lazy actions of matching apps to ensure that their
        # supports_* flags are set
        DataProviderActionCatalog::initMatchingApps(bool sub (string name, *string desc) {
            return regex(name, regex_pattern, regex_options) || (exists desc && regex(desc, regex_pattern,
                regex_options));
        });
        return map $1, appcache.values(),
            regex($1.name, regex_pattern, regex_options) || regex($1.desc, regex_pattern, regex_options);
    }

    # process-wide registry getter (qore#8245)
    #! Searches for applications whose names or descriptions match a substring
    /** @param substr A substring to match in the \c name and \c desc fields; pending apps only are matched with the
        name
        @param ignore_case Ignore case when searching

        @return All applications that match the substring argument in the \c name or \c desc fields
        @note application getters do not resolve the deferred output types of actions; see
        @ref dataprovider_deferred_output_types
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderAppInfo>> searchAppSubstr(string substr, bool ignore_case = True) {
        if (ignore_case) {
            substr = substr.upr();

            # initialize matching pending apps, and the pending and lazy actions of matching apps to ensure that
            # their supports_* flags are set
            DataProviderActionCatalog::initMatchingApps(bool sub (string name, *string desc) {
                return (name.upr().find(substr) >= 0) || (exists desc && desc.upr().find(substr) >= 0);
            });

            return map $1, appcache.values(),
                ($1.name.upr().find(substr) >= 0) || ($1.desc.upr().find(substr) >= 0);
        }

        # case-sensitive path: initialize matching pending apps, and the pending and lazy actions of matching apps
        DataProviderActionCatalog::initMatchingApps(bool sub (string name, *string desc) {
            return (name.find(substr) >= 0) || (exists desc && desc.find(substr) >= 0);
        });

        return map $1, appcache.values(), ($1.name.find(substr) >= 0) || ($1.desc.find(substr) >= 0);
    }

    # process-wide registry getter (qore#8245)
    #! Returns all actions for a particular connection scheme
    /** @param scheme the connection scheme

        @return a list of actions associated with the given scheme
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> getActionsForScheme(string scheme) {
        # the lazy actions of the applications with this scheme are part of their registered actions
        foreach string app in (DataProviderActionCatalog::getInitApps(lazyactionmap)) {
            if (appcache{app}.scheme == scheme) {
                DataProviderActionCatalog::initPending(app, InitLazyActions);
            }
        }
        # the actions returned are those of the applications with this scheme
        if (*list<string> apps = (map $1.name, appcache.values(), $1.scheme == scheme
                && exists resolve_output_types{$1.name})) {
            DataProviderActionCatalog::resolveOutputTypes(apps, NOTHING, True);
        }
        return DataProviderActionCatalog::readerActions(smap{scheme});
    }

    # process-wide registry getter (qore#8245)
    #! Returns a hash of all actions for the given application
    /** @param app the data provider application

        @return a hash of actions keyed by action name for the given application

        @see getActionHashEx()
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *hash<string, hash<DataProviderActionInfo>> getActionHash(string app) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            if (list<hash<DataProviderActionInfo>> actions = DataProviderActionCatalog::getIndexedActions(app)) {
                return map {$1.action: $1}, actions;
            }
            return;
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        return DataProviderActionCatalog::readerActionHash(app_actionmap{app});
    }

    # process-wide registry getter (qore#8245)
    #! Returns a hash of all actions for the given application
    /** @param app the data provider application

        @return a hash of actions keyed by action name for the given application

        @throw APP-ERROR the given application is not registered

        @see getActionHash()
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static *hash<string, hash<DataProviderActionInfo>> getActionHashEx(string app) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            if (list<hash<DataProviderActionInfo>> actions = DataProviderActionCatalog::getIndexedActions(app)) {
                return map {$1.action: $1}, actions;
            }
            throw "APP-ERROR", sprintf("application %y is not registered", app);
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initNamedApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        if (*hash<string, hash<DataProviderActionInfo>> rv = app_actionmap{app}) {
            return DataProviderActionCatalog::readerActionHash(rv);
        }
        throw "APP-ERROR", sprintf("application %y is not registered", app);
    }

    #! Populates the provider index app cache from all currently-registered applications
    /** This makes all registered apps and their actions visible through the \c ProviderIndexUtil cache APIs
        without reading the data provider index from the filesystem

        Use this to recover a complete app catalog when the data provider index cannot be read (ex: a permissions
        problem or a corrupt index file); note that all provider modules must be loaded first (ex: with
        @ref DataProvider::registerKnownFactories()), otherwise only apps registered by already-loaded modules are
        cached

        @return the number of applications added to the cache; 0 for code that may not change the cache of the data
        provider index (sandboxed code and code restricted from external information, see
        @ref providerindexutil_published_index), for which the refusal of each app is logged
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static int cacheAllRegisteredApps() [dom=PROCESS_CONTROL] {
        int count = 0;
        foreach hash<DataProviderAppInfo> app in (DataProviderActionCatalog::getAllApps()) {
            try {
                ProviderIndexUtil::addAppToCache(app);
                ++count;
            } catch (hash<ExceptionInfo> ex) {
                DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::CatalogMetadataFailed,
                    NOTHING, app.name);
                DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError,
                    "[app %y] Cannot cache data provider app: %s: %s", app.name, ex.err, ex.desc);
                continue;
            }
            *list<hash<DataProviderActionInfo>> actions;
            try {
                actions = DataProviderActionCatalog::getActions(app.name, False);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "ACTION-OUTPUT-TYPE-ERROR") {
                    rethrow;
                }
                # the index cache holds no output types, so an action whose output type cannot be built is
                # cached all the same; the failure is retained by the catalog
                DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError,
                    "[app %y] Cannot resolve action output types: %s: %s", app.name, ex.err, ex.desc);
                actions = DataProviderActionCatalog::getActionsNoInit(app.name);
            }
            foreach hash<DataProviderActionInfo> action in (actions) {
                try {
                    ProviderIndexUtil::addActionToCache(action);
                } catch (hash<ExceptionInfo> ex) {
                    DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::CatalogMetadataFailed,
                        NOTHING, app.name, action.action);
                    DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError,
                        "[app %y] Cannot cache action %y: %s: %s", app.name, action.action, ex.err, ex.desc);
                }
            }
        }
        return count;
    }

    # process-wide registry getter (qore#8245)
    #! Returns all actions for the given application
    /** @param app the data provider application
        @param check_index if \c True, check the provider index for an on-demand module before reading registered
            actions
        @param resolve_output_type pass @ref False to finish registering actions without calling their
            \c get_output_type callbacks. Already resolved actions keep their output types. See getAppAction().
            (since %DataProvider 3.77)

        @return a list of actions for the given application

        @see getActionsEx()
        @throw ACTION-OUTPUT-TYPE-ERROR output resolution was requested and failed, see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> getActions(string app, bool check_index = True,
            bool resolve_output_type = True) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            return DataProviderActionCatalog::getIndexedActions(app) ?: NOTHING;
        }

        # load app on demand
        if (check_index) {
            ProviderIndexUtil::checkAppModule(app);
        }

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initApp(app);
        if (exists resolve_output_types{app} && (resolve_output_type
                || DataProviderActionCatalog::hasDeferredOptions(app))) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True, NOTHING, NOTHING, !resolve_output_type);
        }
        return DataProviderActionCatalog::readerActions(app_actionmap{app}.values());
    }

    # process-wide registry getter (qore#8245)
    #! Returns the currently registered actions for one application without loading or initializing provider modules
    /** This accessor exposes only actions already present in the in-process catalog. Pending lazy registrations
        (see registerPendingApp() and registerPendingAppAction()) are intentionally omitted so callers can overlay
        current authoritative metadata on an approximate provider index without paying the cost of loading modules,
        resolving output types, or retaining provider schemas.

        <b>The options of an action can be not known yet:</b> an action with \c get_options has no \c options, which does
        not mean that it takes none.  A reader of the options gives the action to resolveActionOptions() first, or reads
        the actions with getActions(), which builds only the options with \a resolve_output_type @ref False (since
        %DataProvider 3.80; see @ref dataprovider_deferred_options).

        @param app the exact data-provider application identifier
        @return currently registered actions, or @ref nothing when none are registered

        @note no deferred registration is run or waited for: for an application whose lazy registrations have not run
        (see hasLazyAppActions()), only the actions registered so far are returned; readers that need all of its
        actions without using it read them from the provider index; see @ref dataprovider_lazy_actions

        @since %DataProvider 3.7
    */
    static *list<hash<DataProviderActionInfo>> getActionsNoInit(string app) {
        return DataProviderActionCatalog::readerActions(app_actionmap{app}.values());
    }

    # process-wide registry getter (qore#8245)
    #! Returns all actions for the given application; throws an exception if the app is not registered
    /** @param app the data provider application
        @param resolve_output_type pass @ref False to finish registering actions without calling their
            \c get_output_type callbacks. Already resolved actions keep their output types. See getAppAction().
            (since %DataProvider 3.77)

        @return a list of actions for the given application

        @throw APP-ERROR the given application is not registered

        @see getActions()
        @throw ACTION-OUTPUT-TYPE-ERROR output resolution was requested and failed, see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static list<hash<DataProviderActionInfo>> getActionsEx(string app, bool resolve_output_type = True) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            if (list<hash<DataProviderActionInfo>> rv = DataProviderActionCatalog::getIndexedActions(app)) {
                return rv;
            }
            throw "APP-ERROR", sprintf("application %y is not registered", app);
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initNamedApp(app);
        if (exists resolve_output_types{app} && (resolve_output_type
                || DataProviderActionCatalog::hasDeferredOptions(app))) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True, NOTHING, NOTHING, !resolve_output_type);
        }
        if (*list<hash<DataProviderActionInfo>> rv = app_actionmap{app}.values()) {
            return DataProviderActionCatalog::readerActions(rv);
        }
        throw "APP-ERROR", sprintf("application %y is not registered", app);
    }

    # process-wide registry getter (qore#8245)
    #! Returns all actions in the cache
    /** @return all actions in the cache
        @note an output type whose callback failed is not attempted again, and its action is returned with
        \c get_output_type and no \c output_type; see @ref dataprovider_deferred_output_types; the failure is
        retained (@ref getInitializationFailures()) with its argument as plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> getAllActions() {
        # initialize all pending apps, all pending actions and all lazy actions
        DataProviderActionCatalog::initAllPending();
        if (resolve_output_types) {
            DataProviderActionCatalog::resolveOutputTypes();
        }
        return DataProviderActionCatalog::readerActions(top_actionmap.values());
    }

    # process-wide registry getter (qore#8245)
    #! Returns the action definition for the given application and action
    /** @param app the app name
        @param action the action name
        @param resolve_output_type pass @ref False to complete registration without calling \c get_output_type
        (since %DataProvider 3.17)

        @return the action definition for the given application name and action or @ref nothing if not present

        @see getAppActionEx()
        @throw ACTION-OUTPUT-TYPE-ERROR output resolution was requested and failed, see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the action,
        or a lazy one of the application, has to wait for another thread; it stays pending: read again after the load
        (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *hash<DataProviderActionInfo> getAppAction(string app, string action,
            bool resolve_output_type = True) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            return DataProviderActionCatalog::getIndexedAction(app, action);
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the deferred initialization of the action: a pending app, the pending action and the app's lazy
        # actions
        DataProviderActionCatalog::initAppAction(app, action);
        return DataProviderActionCatalog::readerAction(DataProviderActionCatalog::resolveAction(app, action,
            resolve_output_type, True));
    }

    # process-wide registry getter (qore#8245)
    #! Returns an action as it is registered, with its deferred values built for a reader of this action
    /** An action that is registered again while its options are built is built again: a reader never gets an action
        whose options are not known (with its \c get_options callback) in place of one that has none.

        @param resolve_options @ref False for a caller that reads neither the options nor the output type

        @return the action, or @ref nothing if it is not registered

        @throw ACTION-OUTPUT-TYPE-ERROR the options or the output type cannot be built, or the action was registered
        again each of the @ref MaxOptionsRounds times that its options were built
    */
    private:internal static *hash<DataProviderActionInfo> resolveAction(string app, string action,
            bool resolve_output_type, bool resolve_options) {
        for (int i = 0; i < MaxOptionsRounds; ++i) {
            if (exists resolve_output_types{app}{action} && (resolve_output_type
                    || (resolve_options && DataProviderActionCatalog::hasDeferredOptions(app, action)))) {
                DataProviderActionCatalog::resolveOutputTypes(app, action, True, NOTHING, NOTHING,
                    !resolve_output_type);
            }
            # read once: the action that is checked is the one returned
            *hash<DataProviderActionInfo> rv = app_actionmap{app}{action};
            if (!resolve_options || !rv.get_options) {
                return rv;
            }
        }
        throw "ACTION-OUTPUT-TYPE-ERROR", sprintf("the options of action %y of application %y cannot be built: the "
            "action was registered again each of the %d times that they were built", action, app, MaxOptionsRounds);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the application definition for the given application name
    /** @param app the app name
        @param action the action name
        @param resolve_output_type pass @ref False to complete registration without calling \c get_output_type
        (since %DataProvider 3.17)

        @return the action definition for the given application name and action; throws an exception if the app is not
        registered

        @throw APP-ACTION-ERROR the given application is not registered
        @throw ACTION-ERROR the given action is not registered

        @see getAppAction()
        @throw ACTION-OUTPUT-TYPE-ERROR output resolution was requested and failed, see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the action,
        or a lazy one of the application, has to wait for another thread; it stays pending: read again after the load
        (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static hash<DataProviderActionInfo> getAppActionEx(string app, string action,
            bool resolve_output_type = True) {
        return DataProviderActionCatalog::getAppActionIntern(app, action, resolve_output_type, True);
    }

    # process-wide registry getter (qore#8245)
    #! Returns a registered action as getAppActionEx(), also without building its deferred options
    /** @param resolve_options @ref False for a caller that reads neither the options nor the output type
    */
    private:internal static hash<DataProviderActionInfo> getAppActionIntern(string app, string action,
            bool resolve_output_type, bool resolve_options) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            if (*hash<DataProviderActionInfo> rv = DataProviderActionCatalog::getIndexedAction(app, action)) {
                return rv;
            }
            throw "ACTION-ERROR", DataProviderActionCatalog::missingAction(app, action,
                (map $1.action, ProviderIndexUtil::tryGetActionSummariesForApp(app)) ?? ());
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the deferred initialization of the action: a pending app, the pending action and the app's lazy
        # actions
        DataProviderActionCatalog::initAppAction(app, action);
        if (*hash<DataProviderActionInfo> rv = DataProviderActionCatalog::resolveAction(app, action,
                resolve_output_type, resolve_options)) {
            return DataProviderActionCatalog::readerAction(rv);
        }
        *hash<string, hash<DataProviderActionInfo>> actionmap = app_actionmap{app};
        if (!actionmap) {
            throw "APP-ACTION-ERROR", sprintf("application %y is not registered", app);
        }
        throw "ACTION-ERROR", DataProviderActionCatalog::missingAction(app, action,
            keys actionmap);
    }

    #! Registers the single-file read/write mapping for an application
    /** @param app the application name; the application does not have to be registered yet
        @param info the mapping from this application's actions onto file read and write operations

        Lets generic consumers read and write a file through the application without knowing its action and
        option names; see @ref DataProviderFileApiInfo.

        The registration is undone automatically if the module registering it fails to load.

        @throw FILE-API-ERROR a file API has already been registered for the application; \c read_mode or
        \c write_data_format is invalid; \c write_action is set without \c write_path_option or
        \c write_data_option

        @since %DataProvider 3.6

        @see getAppFileApi()
    */
    static registerAppFileApi(string app, hash<DataProviderFileApiInfo> info) [dom=PROCESS_CONTROL] {
        # restricted code would attach a file API to an app that it does not own
        DataProviderSandboxState::checkRegistrationAdmission("file API", app, info, NOTHING, True);
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () {
                DataProviderActionCatalog::registerAppFileApi(app, info);
            });
            return;
        }
        if (info.read_mode != DPFR_DATA && info.read_mode != DPFR_URL) {
            throw "FILE-API-ERROR", sprintf("application %y: read_mode %y is invalid; expecting %y or %y", app,
                info.read_mode, DPFR_DATA, DPFR_URL);
        }
        if (info.read_data_encoding != "base64" && info.read_data_encoding != "raw") {
            throw "FILE-API-ERROR", sprintf("application %y: read_data_encoding %y is invalid; expecting \"base64\" "
                "or \"raw\"", app, info.read_data_encoding);
        }
        if (info.write_action.val()) {
            if (!info.write_path_option.val()) {
                throw "FILE-API-ERROR", sprintf("application %y: write_action %y is set without a "
                    "write_path_option", app, info.write_action);
            }
            if (!info.write_data_option.val()) {
                throw "FILE-API-ERROR", sprintf("application %y: write_action %y is set without a "
                    "write_data_option", app, info.write_action);
            }
            if (!DataProviderActionCatalog::ValidWriteFormats{info.write_data_format}) {
                throw "FILE-API-ERROR", sprintf("application %y: write_data_format %y is invalid; expecting one "
                    "of: %y", app, info.write_data_format, keys DataProviderActionCatalog::ValidWriteFormats);
            }
            if (info.write_path_is_parent && info.write_data_format != DPFW_FILE) {
                throw "FILE-API-ERROR", sprintf("application %y: write_path_is_parent requires write_data_format "
                    "%y, as no other format carries a filename; got %y", app, DPFW_FILE, info.write_data_format);
            }
        }

        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        DataProviderActionCatalog::waitForPublication(app, needs_lock);
        if (app_fileapimap{app}) {
            throw "FILE-API-ERROR", sprintf("a file API has already been registered for application %y", app);
        }
        DataProviderActionCatalog::publishForCatalog(app, info, needs_lock);
        app_fileapimap{app} = info;
        # the rollback of a failed module load that a lookup made for code restricted from the domain of
        # deregisterAppFileApi() removes the registration too (qore#6337)
        ImplicitModuleTransaction::add(sub () { DataProviderActionCatalog::removeAppFileApi(app); });
    }

    # process-wide registry getter (qore#8245)
    #! Returns the single-file read/write mapping for an application, if any
    /** @param app the application name

        @return the mapping for the application, or @ref nothing if the application has not registered one

        @since %DataProvider 3.6

        @see registerAppFileApi()
    */
    static *hash<DataProviderFileApiInfo> getAppFileApi(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        return app_fileapimap{app};
    }

    #! Removes the file API registration for an application
    /** @param app the application name

        @return the mapping that was removed, if any

        @since %DataProvider 3.6
    */
    static *hash<DataProviderFileApiInfo> deregisterAppFileApi(string app) [dom=PROCESS_CONTROL] {
        DataProviderSandboxState::checkRegistrationOf("file API", app, NOTHING, True);
        return DataProviderActionCatalog::removeAppFileApi(app);
    }

    #! Removes the file API registration for an application; the rollback of its registration (qore#6337)
    private:internal static *hash<DataProviderFileApiInfo> removeAppFileApi(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        DataProviderActionCatalog::waitForPublication(app, needs_lock);
        return remove app_fileapimap{app};
    }

    #! Returns the names of all applications that have registered a file API
    /** @return the names of all applications that have registered a file API

        @since %DataProvider 3.6
    */
    static *list<string> getAppFileApiNames() {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }

        return keys app_fileapimap;
    }

    #! Returns @ref True if the given module name or filename is already loaded in the current process
    private:internal static bool isModuleLoaded(string mod) {
        hash<string, hash<auto>> mhash = get_module_hash();
        if (mhash.hasKey(mod)) {
            return True;
        }
        foreach hash<auto> info in (mhash.iterator()) {
            if (info.filename == mod) {
                return True;
            }
        }
        return False;
    }

    #! Returns a data provider option for the given action and options
    /** @param action the action to use to return the data provider
        @param options a reference to options where constructor options will be taken from

        @return a data provider option for the given action and options

        @throw APP-SANDBOX-ACCESS-DENIED a sandboxed caller (also one whose sandbox allows uncontrolled APIs) names a
        class that the catalog did not register for the app of the action, or the app's external I/O is not
        controlled by the caller's sandbox, or the app is not registered, or (a restricted sandbox) the class that
        is registered for the app under another action name reaches uncontrolled I/O by its class hierarchy, or (a
        restricted sandbox) the app or the state of the class's modules changed each of the 100 times that it was read
        @throw UNKNOWN-CLASS the class does not exist (raised only for a caller that is not sandboxed; a sandboxed
        caller is refused before the class is looked up)
        @throw PROVIDER-ERROR the action's module is not loaded and a sandboxed caller cannot load it, the app is not
        loaded and a sandboxed caller cannot load it, or the class is not a data provider class (it does not inherit
        @ref DataProvider::AbstractDataProvider "AbstractDataProvider" publicly); nothing is constructed then
    */
    static AbstractDataProvider getDataProviderForAction(hash<DataProviderActionInfo> action,
            *reference<hash<auto>> options) {
        # load the module into this program's context so Class::forName() can resolve the class;
        # load_module() in ProviderIndexUtil loads into ProviderIndexUtil's program context,
        # but Class::forName() resolves in the calling program's context
        if (action.cls_mod) {
            if (SandboxManager::isSandboxed() && !DataProviderActionCatalog::isModuleLoaded(action.cls_mod)) {
                throw "PROVIDER-ERROR", sprintf("data provider action module %y is not loaded and cannot be loaded "
                    "from a sandbox", action.cls_mod);
            }
            load_module(action.cls_mod);
        }
        # an action of an app that is not loaded comes from the provider index; its app's module, which sandboxed code
        # cannot load, did not initialize the app (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(action.app)) {
            throw "PROVIDER-ERROR", sprintf("application %y is not loaded and cannot be loaded from a sandbox",
                action.app);
        }
        # sandboxed code (also one whose sandbox allows uncontrolled APIs) is given only the classes that the catalog
        # registered for the app: the action hash is the caller's, and the class it names is constructed here, with the
        # caller's options, whether or not the caller can see it; refused before the class is looked up, so the refusal
        # does not tell which classes exist (qore#9526)
        if (action.cls && SandboxManager::isSandboxed() && !DataProviderActionCatalog::isClassRegisteredForApp(action)) {
            DataProviderActionCatalog::refuseActionClass(action);
        }
        # the provider reaches the app's I/O: a sandboxed caller is refused an app whose external I/O its sandbox does
        # not control (see @ref dataprovider_external_io); checked after the module is loaded, which can register the
        # app; an app that is not registered is refused to sandboxed callers too
        if (SandboxManager::isRestricted()) {
            DataProviderActionCatalog::checkActionSandboxAccess(action);
        }
        # the class is resolved and checked before anything is constructed: an action hash that names the class of a
        # loaded module that is not a data provider class must not run that class's constructor, with the options of
        # this caller, before a type check of the result could refuse it (qore#9526)
        Class cls = Class::forName(action.cls);
        if (!DataProviderActionCatalog::classInheritsPublicly(cls,
                Class::forName("DataProvider::AbstractDataProvider"))) {
            throw "PROVIDER-ERROR", sprintf("data provider action %y of application %y names class %y, which is not "
                "a data provider class", action.action, action.app, action.cls);
        }
        hash<auto> constructor_opts;
        # an action whose options have not been built (ex: one of getActionsNoInit()) names its constructor options too
        action = DataProviderActionCatalog::resolveActionOptions(action);
        map constructor_opts{$1.key} = remove options{$1.key}, action.options.pairIterator(),
            $1.value.loc == "constructor" && options.hasKey($1.key);
        return cls.newObject(constructor_opts);
    }

    #! Returns True if the class is the base class or inherits it publicly, directly or through public parent classes
    private:internal static bool classInheritsPublicly(AbstractClass cls, AbstractClass base) {
        if (cls.isEqual(base)) {
            return True;
        }
        foreach hash<ClassAccessInfo> parent in (cls.getParentClasses()) {
            # a class that inherits the base privately is not a data provider: its object cannot be used as one
            if (parent.access == AC_PUBLIC && DataProviderActionCatalog::classInheritsPublicly(parent.cls, base)) {
                return True;
            }
        }
        return False;
    }

    # process-wide registry getter (qore#8245)
    #! Searches for application actions whose descriptions match a regular expression pattern
    /** @param app The application to search for actions in
        @param regex_pattern A regular expression pattern to match in the \c short_desc and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All actions that match the regular expression pattern in the \c short_desc or \c desc fields

        @note If the application does not exist, no results are returned
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchAppActionRegex(string app, string regex_pattern,
            int regex_options = RE_Caseless) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            return DataProviderActionCatalog::getIndexedActions(app, bool sub (hash<auto> a) { return regex(a.short_desc ?? "", regex_pattern, regex_options)
                || regex(a.desc ?? "", regex_pattern, regex_options); }) ?: NOTHING;
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        return DataProviderActionCatalog::readerActions(map $1, app_actionmap{app}.values(),
            regex($1.short_desc, regex_pattern, regex_options) || regex($1.desc, regex_pattern, regex_options));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for application actions whose descriptions match a substring
    /** @param app The application to search for actions in
        @param substr A substring to match in the \c short_desc and \c desc fields
        @param ignore_case Ignore case when searching

        @return All actions that match the substring argument in the \c short_desc or \c desc fields

        @note If the application does not exist, no results are returned
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchAppActionSubstr(string app, string substr,
            bool ignore_case = True) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            return DataProviderActionCatalog::getIndexedActions(app, DataProviderActionCatalog::getSubstrFilter(substr, ignore_case)) ?: NOTHING;
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        if (ignore_case) {
            substr = substr.upr();
            return DataProviderActionCatalog::readerActions(map $1, app_actionmap{app}.values(),
                ($1.short_desc.upr().find(substr) >= 0) || ($1.desc.upr().find(substr) >= 0));
        }
        return DataProviderActionCatalog::readerActions(map $1, app_actionmap{app}.values(),
            ($1.short_desc.find(substr) >= 0) || ($1.desc.find(substr) >= 0));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for application actions whose descriptions match a regular expression pattern
    /** @param app The application to search for actions in
        @param regex_pattern A regular expression pattern to match in the \c short_desc and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All actions that match the regular expression pattern in the \c short_desc or \c desc fields

        @throw APP-ERROR the given application is not registered

        @note If the application does not exist, an exception is thrown
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchAppActionRegexEx(string app, string regex_pattern,
            int regex_options = RE_Caseless) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            # the app is indexed, so it is registered
            return DataProviderActionCatalog::getIndexedActions(app, bool sub (hash<auto> a) { return regex(a.short_desc ?? "", regex_pattern, regex_options)
                || regex(a.desc ?? "", regex_pattern, regex_options); }) ?: NOTHING;
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initNamedApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        *hash<string, hash<DataProviderActionInfo>> appmap = app_actionmap{app};
        if (!appmap) {
            throw "APP-ERROR", sprintf("application %y is not registered", app);
        }
        return DataProviderActionCatalog::readerActions(map $1, appmap.values(),
            regex($1.short_desc, regex_pattern, regex_options) || regex($1.desc, regex_pattern, regex_options));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for application actions whose descriptions match a substring
    /** @param app The application to search for actions in
        @param substr A substring to match in the \c short_desc and \c desc fields
        @param ignore_case Ignore case when searching

        @return All actions that match the substring argument in the \c short_desc or \c desc fields

        @throw APP-ERROR the given application is not registered

        @note If the application does not exist, an exception is thrown
        @throw ACTION-OUTPUT-TYPE-ERROR the output type of an action returned cannot be built; see
        @ref dataprovider_deferred_output_types; the argument is the list of the retained failure records
        (@ref DataProviderInitializationFailureInfo), whose arguments are plain data for all that get them, the host
        included: code and objects are replaced by text that names them
        @note A sandboxed caller's lookup of an app that is not loaded is answered from the provider index without
        loading any module: the actions are restored from their indexed metadata, without output types (qore#9062)
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
        @throw SANDBOX-REGISTRATION-BUSY the calling thread is loading a module, and the registration of the application
        has to wait for another thread; it stays pending: read again after the load (since %DataProvider 3.74; see
        @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchAppActionSubstrEx(string app, string substr,
            bool ignore_case = True) {
        # a sandboxed caller's lookup of an app that is not loaded is answered from the provider index (qore#9062)
        if (DataProviderActionCatalog::answerFromIndex(app)) {
            # the app is indexed, so it is registered
            return DataProviderActionCatalog::getIndexedActions(app, DataProviderActionCatalog::getSubstrFilter(substr, ignore_case)) ?: NOTHING;
        }

        # load app on demand
        ProviderIndexUtil::checkAppModule(app);

        # complete the app's deferred initialization: a pending app, its pending actions and its lazy actions
        DataProviderActionCatalog::initNamedApp(app);
        if (exists resolve_output_types{app}) {
            DataProviderActionCatalog::resolveOutputTypes(app, NOTHING, True);
        }
        *hash<string, hash<DataProviderActionInfo>> appmap = app_actionmap{app};
        if (!appmap) {
            throw "APP-ERROR", sprintf("application %y is not registered", app);
        }
        if (ignore_case) {
            substr = substr.upr();
            return DataProviderActionCatalog::readerActions(map $1, appmap.values(),
                ($1.short_desc.upr().find(substr) >= 0) || ($1.desc.upr().find(substr) >= 0));
        }
        return DataProviderActionCatalog::readerActions(map $1, appmap.values(),
            ($1.short_desc.find(substr) >= 0) || ($1.desc.find(substr) >= 0));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for actions whose descriptions match a regular expression pattern
    /** @param regex_pattern A regular expression pattern to match in the \c short_desc and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All actions that match the regular expression pattern in the \c short_desc or \c desc fields
        @note an output type whose callback failed is not attempted again, and its action is returned with
        \c get_output_type and no \c output_type; see @ref dataprovider_deferred_output_types
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchActionRegex(string regex_pattern,
            int regex_options = RE_Caseless) {
        # lazy actions are part of the registered actions searched
        DataProviderActionCatalog::initAllLazyActions();
        if (resolve_output_types) {
            DataProviderActionCatalog::resolveOutputTypes();
        }
        return DataProviderActionCatalog::readerActions(map $1, top_actionmap.values(),
            regex($1.short_desc, regex_pattern, regex_options) || regex($1.desc, regex_pattern, regex_options));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for actions whose descriptions match a substring
    /** @param substr A substring to match in the \c short_desc and \c desc fields
        @param ignore_case Ignore case when searching

        @return All actions that match the substring argument in the \c short_desc or \c desc fields
        @note an output type whose callback failed is not attempted again, and its action is returned with
        \c get_output_type and no \c output_type; see @ref dataprovider_deferred_output_types
        @note a list read while a module is loading can lack actions whose initialization has to wait; read again after
        the load (since %DataProvider 3.74; see @ref dataprovider_lazy_actions)
    */
    static *list<hash<DataProviderActionInfo>> searchActionSubstr(string substr, bool ignore_case = True) {
        # lazy actions are part of the registered actions searched
        DataProviderActionCatalog::initAllLazyActions();
        if (resolve_output_types) {
            DataProviderActionCatalog::resolveOutputTypes();
        }
        if (ignore_case) {
            substr = substr.upr();
            return DataProviderActionCatalog::readerActions(map $1, top_actionmap.values(),
                ($1.short_desc.upr().find(substr) >= 0) || ($1.desc.upr().find(substr) >= 0));
        }
        return DataProviderActionCatalog::readerActions(map $1, top_actionmap.values(),
            ($1.short_desc.find(substr) >= 0) || ($1.desc.find(substr) >= 0));
    }

    #! Returns the options of an event action from the declaration of the event's data provider
    /** The options are the constructor options in the \c ProviderInfo constant of the class without the options of the
        application's connection, so that the action offers what the provider accepts and the application repeats
        nothing.  The values that are set on the action reach the provider when its parent creates it with
        @ref createEventProvider().

        @param cls the class of the event's data provider
        @param excluded the names of the constructor options that are not options of the event: the options of the
        application's connection, and any other option that the event ignores

        @return the options of the action with \c loc set to \c "constructor"; an empty hash if the provider declares
        no option of its own

        @see @ref dataprovider_event_action_options

        @since %DataProvider 3.67
    */
    static hash<string, hash<ActionOptionInfo>> getEventActionOptions(Class cls, softlist<string> excluded = ()) {
        return DataProviderActionCatalog::getActionOptionFromFields(
            DataProviderActionCatalog::getEventOptionFields(cls, excluded), {"loc": "constructor"});
    }

    #! Creates the data provider of an event with the options that are set on its action
    /** To be called by the parent data provider when it creates the child for an event.  An event that is started
        through the path of its action has the values of the action's options in the data context of the thread (see
        @ref DataProviderDataContextHelper); only the values of options that the provider declares are taken from there,
        and never the value of an excluded option.  No value is kept for another event.

        @param cls the class of the event's data provider; its constructor takes the client, and a hash of options as
        the second argument if it declares any
        @param client the client of the application's connection
        @param excluded the names of the constructor options that are not options of the event; the same as in the call
        to @ref getEventActionOptions()
        @param defaults option values of the connection for options that have no value in the data context

        @return the new data provider; an option that is required to start the event is not checked here, as the
        provider is also created to list the events and to describe them

        @see @ref dataprovider_event_action_options

        @since %DataProvider 3.67
    */
    static AbstractDataProvider createEventProvider(Class cls, *object client, softlist<string> excluded = (),
            *hash<auto> defaults) {
        hash<auto> fields = DataProviderActionCatalog::getEventOptionFields(cls, excluded);
        # a provider without options of its own can have a constructor that takes only the client
        if (!fields && !defaults) {
            return cast<AbstractDataProvider>(cls.newObject(client));
        }
        return cast<AbstractDataProvider>(cls.newObject(client,
            DataProviderActionCatalog::getEventOptionValues(cls, excluded, defaults)));
    }

    #! Returns the values that are set on the action of an event for the options that its data provider declares
    /** For a parent data provider that cannot create the child for an event with @ref createEventProvider(), because
        the constructor of the child takes other arguments, too.

        @param cls the class of the event's data provider
        @param excluded the names of the constructor options that are not options of the event; the same as in the call
        to @ref getEventActionOptions()
        @param defaults option values of the connection for options that have no value in the data context

        @return the values for the constructor of the event's data provider, each one converted to the type that is
        declared for its option; a value that this type does not accept is given as it is; an empty text for an option
        of another type than text is no value; the value of an excluded option in the data context is not among them

        @see @ref dataprovider_event_action_options

        @since %DataProvider 3.68
    */
    static *hash<auto> getEventOptionValues(Class cls, softlist<string> excluded = (), *hash<auto> defaults) {
        hash<auto> fields = DataProviderActionCatalog::getEventOptionFields(cls, excluded);
        *hash<auto> ctx = DataProviderDataContextHelper::getHash(){keys fields};
        *hash<auto> values = map {$1.key: DataProviderActionCatalog::getEventOptionValue(fields{$1.key}, $1.value)},
            ctx.pairIterator(), exists $1.value;
        # merged into a new hash: the defaults can have a value type that does not accept the values of the action.  An
        # empty text is a value only as text: a soft type makes 0 of it, or 1970 for a date
        return defaults + (map {$1.key: $1.value}, values.pairIterator(),
            exists $1.value && (ctx{$1.key} !== "" || $1.value === ""));
    }

    #! Returns the value of an option as the first of its declared types that accepts it gives it
    /** The constructors of the events read the values without a conversion; a value that no type accepts is returned as
        it is, for the constructor to refuse, except an empty text, which is no value then
    */
    private static auto getEventOptionValue(hash<auto> field, auto value) {
        foreach AbstractDataProviderType type in (field.type) {
            try {
                return type.acceptsValue(value);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "TYPE-VALUE-ERROR" && ex.err != "RUNTIME-TYPE-ERROR") {
                    rethrow;
                }
            }
        }
        return value === "" ? NOTHING : value;
    }

    #! Returns the declared constructor options of the given event provider class without the excluded ones
    private static hash<auto> getEventOptionFields(Class cls, softlist<string> excluded) {
        *hash<auto> fields = cls.getConstant("ProviderInfo").getValue().constructor_options;
        return (fields - excluded) ?? {};
    }

    #! Converts field definitions into option descriptions
    static hash<string, hash<ActionOptionInfo>> getActionOptionFromFields(hash<auto> fields,
            *hash<auto> additional_fields) {
        hash<string, hash<ActionOptionInfo>> rv = {};
        hash plain_fields = hash(fields);
        foreach hash<auto> i in (plain_fields.pairIterator()) {
            on_error rethrow $1.err, sprintf("%s (while processing field %y)", $1.desc, i.key);
            *hash<auto> raw_info;
            if (!(i.value instanceof AbstractDataField) && i.value.typeCode() == NT_HASH
                    && i.value.type.typeCode() != NT_LIST) {
                raw_info = i.value;
                if (!exists i.value.name) {
                    i.value.name = i.key;
                }
                i.value = new QoreDataField(i.value);
            }
            if (i.value instanceof AbstractDataField) {
                hash<DataFieldInfo> info = i.value.getLocalInfo();
                i.value = info{"display_name", "short_desc", "desc", "default_value", "example_value",
                    "remote_default_value", "allowed_values", "allowed_values_creatable", "element_allowed_values",
                    "element_allowed_values_creatable"} + {
                    "type": i.value.getType(),
                };
                # Raw field definitions only expose explicitly configured example values. QoreDataField
                # synthesizes examples from the field type, and temporal types use the current time; retaining
                # those generated values makes otherwise identical action definitions compare unequal when they
                # are registered more than once.
                if (raw_info && !exists raw_info.example_value) {
                    remove i.value.example_value;
                }
                # remove missing attributes
                map remove i.value{$1.key}, i.value.pairIterator(), !exists $1.value;
                if (info.attr.ref_data.val()) {
                    i.value.ref_data = info.attr.ref_data;
                }
                if (info.attr.element_ref_data.val()) {
                    i.value.element_ref_data = info.attr.element_ref_data;
                }
                if (info.attr.default_ref_data.val()) {
                    i.value.default_ref_data = info.attr.default_ref_data;
                }
                if (info.attr.required) {
                    i.value.required = True;
                }
                if (info.attr.preselected) {
                    i.value.preselected = True;
                }
                if (info.attr.sensitive) {
                    i.value.sensitive = True;
                }
                if (info.attr.sensitive_entries) {
                    i.value.sensitive_entries = info.attr.sensitive_entries;
                }
                if (info.attr.disabled) {
                    i.value.disabled = True;
                }
                if (info.attr.readonly) {
                    i.value.readonly = True;
                }
                if (info.attr.required_groups) {
                    i.value.required_groups = info.attr.required_groups;
                }
                if (info.attr.exclusive_with) {
                    i.value.exclusive_with = info.attr.exclusive_with;
                }
                if (info.attr.validation_regex.val()) {
                    i.value.validation_regex = info.attr.validation_regex;
                }
                if (info.attr.validation_regex_desc.val()) {
                    i.value.validation_regex_desc = info.attr.validation_regex_desc;
                }
                if (info.attr.ui_type.val()) {
                    i.value.ui_type = info.attr.ui_type;
                }
                if (info.attr.depends_on) {
                    i.value.depends_on = info.attr.depends_on;
                }
                if (exists info.attr.on_change) {
                    i.value.on_change = info.attr.on_change;
                }
                if (info.attr.has_dependents) {
                    i.value.has_dependents = info.attr.has_dependents;
                }
                if (info.attr.metadata) {
                    i.value.metadata = info.attr.metadata;
                }
                if (info.attr.messages) {
                    i.value.messages = info.attr.messages;
                }
                if (info.attr.icon) {
                    i.value.icon = info.attr.icon;
                }
                if (info.attr.image) {
                    i.value.image = info.attr.image;
                }
                if (info.attr.hasKey("supports_custom_values")) {
                    i.value.supports_custom_values = info.attr.supports_custom_values;
                }
                if (info.attr.hasKey("supports_templates")) {
                    i.value.supports_templates = info.attr.supports_templates;
                }
                if (info.attr.hasKey("supports_expressions")) {
                    i.value.supports_expressions = info.attr.supports_expressions;
                }
                if (info.attr.hasKey("server_expression_handling")) {
                    i.value.server_expression_handling = info.attr.server_expression_handling;
                }
                if (info.attr.option_type_name) {
                    i.value.option_type_name = info.attr.option_type_name;
                }
                if (info.attr.input_field_names) {
                    i.value.input_field_names = True;
                }
                if (raw_info) {
                    i.value += raw_info{"required", "sensitive", "sensitive_entries", "ref_data",
                        "element_ref_data",
                        "default_ref_data", "preselected", "required_groups", "exclusive_with",
                        "validation_regex", "validation_regex_desc", "depends_on", "on_change", "metadata",
                        "messages",
                        "icon", "image", "disabled", "readonly", "has_dependents", "supports_custom_values",
                        "supports_templates", "supports_expressions", "server_expression_handling",
                        "option_type_name", "ui_type", "input_field_names"};
                }
            }
            on_error rethrow $1.err, sprintf("%s (field: %y)", $1.desc, i.value);
            hash<ActionOptionInfo> info = <ActionOptionInfo>{
                "display_name": i.value.display_name ?? AbstractDataField::getDisplayName(i.key),
                "short_desc": i.value.short_desc ??
                    AbstractDataField::getShortDescription(i.value.desc ?? DefaultDescription),
                "desc": i.value.desc ?? DefaultDescription,
            };
            if (i.value.sensitive_entries) {
                # the declaration lost its type with that of the fields
                info.sensitive_entries = SensitiveOptionEntries::getDeclaration(i.value.sensitive_entries);
            }
            auto type = i.value.type;
            if (type.typeCode() == NT_LIST) {
                type = type[0];
            }
            switch (type.typeCode()) {
                case NT_OBJECT:
                    if (type instanceof AbstractDataProviderType) {
                        info.type = type;
                    } else {
                        info.type = Priv::get_data_type(type, NOTHING, i.value.option_type_name ? {
                            "qore.external_name": i.value.option_type_name,
                        } : NOTHING);
                    }
                    break;

                case NT_STRING:
                    *AbstractDataProviderType datatype = AbstractDataProviderTypeMap{type};
                    if (!datatype) {
                        throw "OPTION-ERROR", sprintf("Cannot set option type from unknown type %y", type);
                    }
                    info.type = datatype;
                    break;

                default:
                    throw "OPTION-ERROR", sprintf("Cannot set option type for option %y from \"type\" option with "
                        "type %y", i.key, type);
            }
            if (!exists i.value.required && info.type.isMandatory()) {
                i.value.required = True;
            }
            if (i.value.messages) {
                # the declaration lost its type with that of the fields
                info.messages = map cast<hash<UiMessageInfo>>($1), i.value.messages;
            }
            # one list for every form of a declaration: the fields are plain hashes here, also those that were declared
            # as DataProviderOptionInfo
            info += i.value{"default_value", "required", "sensitive", "example_value", "remote_default_value",
                "ref_data", "element_ref_data", "default_ref_data", "preselected", "required_groups",
                "exclusive_with", "validation_regex", "validation_regex_desc", "depends_on", "has_dependents",
                "on_change", "metadata", "icon", "image", "readonly", "disabled", "supports_templates",
                "supports_custom_values", "server_expression_handling", "ui_type", "input_field_names"}
                + additional_fields;
            if (i.value.option_type_name
                && info.type.getTag("qore.external_name") != i.value.option_type_name) {
                info.type = info.type.copyWithTags(info.type.getTags() + {
                    "qore.external_name": i.value.option_type_name,
                });
            }
            # an option without a value for supports_expressions keeps the default (True)
            if (exists i.value.supports_expressions && !additional_fields.hasKey("supports_expressions")) {
                info.supports_expressions = i.value.supports_expressions;
            }
            if (info.required && !exists info.preselected) {
                info.preselected = True;
            }
            if (i.value.allowed_values) {
                if (i.value.allowed_values instanceof list<hash<AllowedValueInfo>>
                    || i.value.allowed_values instanceof hash<AllowedValueInfo>) {
                    info.allowed_values = i.value.allowed_values;
                } else if (i.value.allowed_values.typeCode() == NT_LIST
                    && i.value.allowed_values.size()
                    && i.value.allowed_values[0].typeCode() == NT_HASH
                    && i.value.allowed_values[0].hasKey("value")) {
                    info.allowed_values =
                        map cast<hash<AllowedValueInfo>>($1), i.value.allowed_values;
                } else {
                    info.allowed_values = map <AllowedValueInfo>{
                        "value": $1,
                        "desc": DefaultDescription,
                    }, i.value.allowed_values;
                }
            }
            if (i.value.allowed_values_creatable) {
                info.allowed_values_creatable = True;
            }
            if (i.value.element_allowed_values) {
                if (i.value.element_allowed_values instanceof list<hash<AllowedValueInfo>>
                    || i.value.element_allowed_values instanceof hash<AllowedValueInfo>) {
                    info.element_allowed_values = i.value.element_allowed_values;
                } else if (i.value.element_allowed_values.typeCode() == NT_LIST
                    && i.value.element_allowed_values.size()
                    && i.value.element_allowed_values[0].typeCode() == NT_HASH
                    && i.value.element_allowed_values[0].hasKey("value")) {
                    info.element_allowed_values =
                        map cast<hash<AllowedValueInfo>>($1), i.value.element_allowed_values;
                } else {
                    info.element_allowed_values = map <AllowedValueInfo>{
                        "value": $1,
                        "desc": DefaultDescription,
                    }, i.value.element_allowed_values;
                }
            }
            if (i.value.element_allowed_values_creatable) {
                info.element_allowed_values_creatable = True;
            }
            rv{i.key} = info;
        }
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the action with its dynamic options built
    /** If the action was registered with a \c get_dynamic_options callback, the callback is called with the action,
        without the catalog lock held, and the action that it completes is returned.  For a caller that may publish
        what it builds (see below), the completed action is also published in the catalog, which changes the catalog
        revision (see addCatalogChangeListener()), so the callback runs once: two threads asking for the same action
        can both call it, and the first result is published.  Nothing is published into an action that was removed,
        changed or registered again while the callback ran.

        A failure of the callback is retained for the registration of the action whose callback failed: a caller
        that may not publish what it builds gets the retained failure (code that a sandbox governs gets the general
        error \c DATA-PROVIDER-INITIALIZATION-FAILED for a failure that another call got, without the text and the
        argument of that error).  A caller that may publish calls the callback again at every call; for a caller that
        may not, the catalog worker calls it again only when its retry is due, as for a deferred output type (see
        @ref dataprovider_deferred_output_types): the first retry is due one second after the failure, and each
        failure doubles the time, up to one minute.  Such a caller gets the retained failure also when the retry is due
        and no catalog worker can call the callback, when the caller cannot wait for it, as the job waits for the
        caller's thread, or when the caller is loading a module.  Replacing the action, removing it, or registering it
        again after it was removed drops the failure, as does publishing the completed action; a failure of a callback
        whose action was replaced, removed, registered again or completed while it ran is not retained.

        A callback that takes long to fail uses a catalog worker for that time at each retry.

        A caller that may not publish what it builds (a caller that a sandbox governs, also a trusted (governed)
        sandbox, that may not change a process-wide registry, also when its sandbox cannot be determined, or whose
        creations record restrictions, also as code that a restricted Program calls, or whose code is restricted, also
        only with parse options, see mayPublishBuiltValue()) calls
        no callback: the callback was registered by code that no sandbox governs (code that a sandbox governs builds
        the options of an action when it registers it, see registerAction()), and what it would create on the
        caller's thread would record the caller's sandbox or restrictions (qore#7745, qore#8804); a callback that
        code restricted only with parse options registered runs in that code's own Program, wherever it runs, so what
        it builds records those restrictions, as the action that the code registered does (qore#8853).  The catalog worker
        builds and publishes the options for it, and the caller waits for it, as for a deferred output type (see
        @ref dataprovider_deferred_output_types); a caller whose options another job of the worker builds already
        waits for that job, so that the callback of an action runs in at most one job at a time.  A caller that is
        loading a module, or that holds the catalog lock, cannot wait for the worker, and is refused.

        @param app the application name
        @param action the action name

        @return the action with its dynamic options built, without resolving its deferred output type

        @throw APP-ACTION-ERROR the application is not registered
        @throw ACTION-ERROR the application has no such action
        @throw DATA-PROVIDER-INITIALIZATION-FAILED the caller is code that a sandbox governs, and the callback failed in
        an earlier call or in the call of another thread
        @throw DATA-PROVIDER-LAZY-INIT-ERROR a caller that may not publish what it builds needs the options built, no
        failure is retained, and it is loading a module or there is no catalog worker; or it holds the catalog lock
        @throw other the exception of the callback, also when it is retained (see above): the host's own call of the
        callback raises it as it was raised; a retained failure, which every later caller that may read it gets, the
        host included, has its error, description and argument as plain data (code and objects replaced by text that
        names them)
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it built the options, and no failure is
        retained
        @throw SHARED-INIT-CYCLE the job that builds the options, or an earlier job of this caller that still runs,
        waits, directly or through others, for this thread, and no failure is retained
    */
    static hash<DataProviderActionInfo> checkAppActionOptions(string app, string action) {
        bool own_job = DataProviderActionCatalog::takeOwnJob("dynamic_options");
        hash<DataProviderActionInfo> registered = DataProviderActionCatalog::getActionForOptions(app, action, own_job,
            False);
        if (!registered.get_dynamic_options) {
            return registered;
        }
        # the generation is read before the action, so that a registration that replaces the action after the
        # generation is read gives a generation of its own, and the failure of this callback is not retained for it
        *int generation = DataProviderActionCatalog::getOptionsGeneration(app, action);
        registered = DataProviderActionCatalog::getActionForOptions(app, action, own_job);
        if (!registered.get_dynamic_options) {
            return registered;
        }
        # a caller that may not publish what it builds runs no callback that trusted code registered: the catalog
        # worker builds and publishes the options (qore#8804)
        if (!own_job && !DataProviderActionCatalog::mayPublishBuiltValue()) {
            # the worker could need the module that this thread is loading (see initPending()), or the catalog lock
            if (get_module_context_path() || lck.lockOwner()) {
                # a retained failure needs no wait, whether its retry is due or not
                if (!lck.lockOwner()) {
                    DataProviderActionCatalog::throwOptionsFailure(app, action);
                }
                throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("the dynamic options of action %s/%s have not been "
                    "built, and a thread that may not build them cannot wait for them while it is %s", app, action,
                    lck.lockOwner() ? "holding the catalog lock" : "loading a module");
            }
            list<string> job_keys = (DataProviderActionCatalog::optionsJobKey(app, action),);
            while (True) {
                # a callback that failed is called again for such a caller only when its retry is due, so that it
                # cannot keep the worker busy
                if (!DataProviderActionCatalog::isOptionsAttemptDue(app, action)) {
                    DataProviderActionCatalog::throwOptionsFailure(app, action);
                }
                DataProviderActionCatalog::checkFork();
                # a hash of any values: a literal would be narrowed to the type of its values
                hash<auto> job;
                job.app = app;
                job.action = action;
                job.dynamic_options = True;
                job.output_keys = job_keys;
                # queues a job unless another job builds the options already (see runOnWorker())
                auto rv;
                try {
                    rv = DataProviderActionCatalog::runOnWorker(job);
                } catch (hash<ExceptionInfo> ex) {
                    # no catalog worker can call a callback that failed again (there is none, the workers were stopped,
                    # also while the retry was queued, or one could not start): the caller gets the retained failure,
                    # as before the retry was due; the same if this thread cannot wait for a job, as an earlier job of
                    # this caller waits for it (see checkHostJobCycle()).  An error of the callback with such a name is
                    # the caller's own: its failure was retained and moved the time of the next retry
                    if ((ex.err === "DATA-PROVIDER-LAZY-INIT-ERROR" || ex.err === "DATA-PROVIDER-LAZY-WORKER-STOPPED"
                            || ex.err === "SHARED-INIT-CYCLE")
                            && DataProviderActionCatalog::isOptionsAttemptDue(app, action)) {
                        DataProviderActionCatalog::throwOptionsFailure(app, action);
                    }
                    rethrow;
                }
                if (rv.typeCode() == NT_HASH) {
                    # the worker's action, as the getters give it to this caller
                    return DataProviderActionCatalog::readerAction(rv);
                }
                # another job builds them, or ended after this caller found the retry due: this caller waits for a job
                # that is still there, and reads the action and its failure again
                try {
                    DataProviderActionCatalog::waitForKeyJobs(job_keys, job);
                } catch (hash<ExceptionInfo> ex) {
                    # that job waits for this thread, as when the callback itself needs the options: no error of a
                    # callback is raised here, so the caller gets the retained failure, if there is one
                    if (ex.err === "SHARED-INIT-CYCLE") {
                        DataProviderActionCatalog::throwOptionsFailure(app, action);
                    }
                    rethrow;
                }
                registered = getAppActionEx(app, action);
                if (!registered.get_dynamic_options) {
                    return registered;
                }
            }
        }
        hash<DataProviderActionInfo> info = registered;
        code get_dynamic_options = remove info.get_dynamic_options;
        # the caller gets its own exception (the catalog worker copies it for its reader, see lazyWorkerMain()): its
        # own error wins, and an error that a destructor raises when it releases the exception is its own
        try {
            get_dynamic_options(\info);
            DataProviderActionCatalog::checkNoDeferredOptions(info);
        } catch (hash<ExceptionInfo> ex) {
            # retainOptionsFailure() raises nothing; the call itself can raise STACK-LIMIT-EXCEEDED, which does not
            # replace the caller's error (the exception holds no value of the caller, so its release raises nothing)
            try {
                DataProviderActionCatalog::retainOptionsFailure(app, action, generation, ex);
            } catch (hash<ExceptionInfo> ex1) {
            }
            rethrow;
        }
        # an output-type callback that it added is resolved on demand, as one that the action was registered with
        # (qore#9018)
        DataProviderActionCatalog::checkAddedOutputType(registered, \info);
        DataProviderActionCatalog::clearOptionsFailure(app, action, generation);
        # the catalog is shared by every caller of the process: it gets no value built for code that may not publish
        # it; on this path, only the catalog worker and callers that may publish call the callback
        if (DataProviderActionCatalog::mayPublishBuiltValue()) {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            DataProviderActionCatalog::publishDynamicOptions(app, action, registered, info);
        }
        return info;
    }

    #! Returns an action for checkAppActionOptions()
    /** @param app registered application name
        @param action registered action name
        @param resolve_output_type whether the lookup should resolve the action's output type
        @param own_job if the caller is the job that builds the options: it gets the action as it is registered, also
        when it cannot be determined whether a sandbox governs the thread (see takeOwnJob()); the getters would give it
        a callback that acts for a reader (see readerAction()), which would ask for the options that the job builds
    */
    private:internal static hash<DataProviderActionInfo> getActionForOptions(string app, string action, bool own_job,
            bool resolve_output_type = True) {
        hash<DataProviderActionInfo> rv = getAppActionEx(app, action, resolve_output_type);
        return own_job ? (app_actionmap{app}{action} ?? rv) : rv;
    }

    #! Returns the key of a job of the catalog worker that builds the dynamic options of an action
    /** Names have no \c ":" (see checkName()), so it is distinct from the \c "app/action" key of an output type
        (see @ref lazy_output_types)
    */
    private:internal static string optionsJobKey(string app, string action) {
        return "options:" + app + "/" + action;
    }

    #! Throws the retained failure of the \c get_dynamic_options callback of an action, if any
    /** A failure holds only for the registration whose callback failed; see @ref options_failures

        It is the failure of the call of another reader: code that may not read the details of such failures (see
        readsFailureDetails()) gets the general error, as it does for the failure of a deferred output type.  The
        reader whose own call failed gets the error of the callback from its job (see runJob())
    */
    private:internal static throwOptionsFailure(string app, string action) {
        *hash<ExceptionInfo> error;
        {
            AutoLock al(options_failure_lck);
            error = options_failures{app}{action};
        }
        if (error) {
            if (!DataProviderActionCatalog::readsFailureDetails()) {
                throw GeneralFailureError, DataProviderActionCatalog::getGeneralFailureText("action", app, action);
            }
            throw error.err, error.desc, error.arg;
        }
    }

    #! Returns @ref True if the catalog worker may call the \c get_dynamic_options callback of an action for a caller
    #! that may not publish what it builds
    /** @return @ref True if no failure is retained for the action, or if the retry of the callback is due: the time
        since the last failure doubles with each failure, from @ref OutputTypeRetryBaseUs to
        @ref OutputTypeRetryMaxUs, as for an output type (see isOutputTypeRetryDue())
    */
    private:internal static bool isOptionsAttemptDue(string app, string action) {
        *int due_us;
        {
            AutoLock al(options_failure_lck);
            due_us = options_retry{app}{action}.due_us;
        }
        # the clock is read without the lock: a test can replace it with a call
        return !exists due_us || DataProviderActionCatalog::getRetryClockUs() >= due_us;
    }

    #! Removes the retained failure of an action and its retry state; @ref options_failure_lck is held
    /** @return the failure, for the caller to release after the lock
    */
    private:internal static *hash<ExceptionInfo> takeOptionsFailure(string app, string action) {
        if (!exists options_failures{app}{action}) {
            return;
        }
        hash<ExceptionInfo> rv = remove options_failures{app}{action};
        if (!options_failures{app}) {
            remove options_failures{app};
        }
        remove options_retry{app}{action};
        if (!options_retry{app}) {
            remove options_retry{app};
        }
        return rv;
    }

    #! Returns the generation of the registration of an action with a \c get_dynamic_options callback, if any
    private:internal static *int getOptionsGeneration(string app, string action) {
        AutoLock al(options_failure_lck);
        return options_generations{app}{action};
    }

    #! Starts a registration of an action: the failure retained for the one it replaces is dropped
    /** Called when an action is registered, replaced, removed or completed by its \c get_dynamic_options callback
        (see publishDynamicOptions()); the catalog lock is held

        @param app the application name
        @param action the action name
        @param has_dynamic_options if the action registered has a \c get_dynamic_options callback; for an action
        removed or completed, \c False
    */
    private:internal static setOptionsGeneration(string app, string action, bool has_dynamic_options) {
        # released after the lock: the exception can hold the last reference to an object, whose destructor runs
        *hash<ExceptionInfo> dropped;
        {
            AutoLock al(options_failure_lck);
            dropped = DataProviderActionCatalog::takeOptionsFailure(app, action);
            if (has_dynamic_options) {
                options_generations{app}{action} = ++options_generation;
            } else if (exists options_generations{app}{action}) {
                remove options_generations{app}{action};
                if (!options_generations{app}) {
                    remove options_generations{app};
                }
            }
        }
        # released after lck too, when it is held (see keepUntilUnlocked())
        if (exists dropped && lck.lockOwner()) {
            DataProviderActionCatalog::keepUntilUnlocked(dropped);
        }
    }

    #! Drops the registrations and retained failures of the actions of an app that is removed; the catalog lock is
    #! held
    private:internal static removeOptionsGenerations(string app) {
        # released after the lock (see setOptionsGeneration())
        *hash<string, hash<ExceptionInfo>> dropped;
        {
            AutoLock al(options_failure_lck);
            dropped = remove options_failures{app};
            remove options_retry{app};
            remove options_generations{app};
        }
        # released after lck too, when it is held (see keepUntilUnlocked())
        if (exists dropped && lck.lockOwner()) {
            DataProviderActionCatalog::keepUntilUnlocked(dropped);
        }
    }

    #! Retains the failure of the \c get_dynamic_options callback of an action for the registration whose callback
    #! was called
    /** Nothing is retained when the action was registered again, replaced, removed or completed after
        \a generation was read, nor for a stop of the thread, which belongs to the call that it ended: the next reader
        calls the callback again, as a lazy registration that a stop ended runs again.  The name of an error proves no
        stop (a callback can raise any error code), so the rule depends on the caller: a failure with the name of a
        stop (see isTransientFailure()) that a caller other than the catalog worker got is not retained, as such a
        caller may call the callback again anyway, and its own stop (a limit of its sandbox, its stack limit) is not
        given to the other readers; on the catalog worker, which calls the callback for the readers that may not, it
        is retained unless a stop of the thread is pending (see stopPending()), so that no error code of the callback
        can have it called again for them; never throws

        The failure is copied first (see runForFailure()), and the record is made with the cancellation of the thread
        deferred (it takes one lock and calls no code), so that a stop of the thread that interrupts the copy is raised
        at the next cancellation point, after the failure is retained, and the caller gets its own error.  A failure
        that the copy or the record raises (\c STACK-LIMIT-EXCEEDED) is reported, not raised over the caller's error
    */
    private:internal static retainOptionsFailure(string app, string action, *int generation, hash<ExceptionInfo> ex,
            bool plain = False) {
        try {
            if (DataProviderActionCatalog::isTransientFailure(ex)
                    && (!DataProviderActionCatalog::isLazyWorker() || DataProviderActionCatalog::stopPending())) {
                return;
            }
            # the failure is raised again to every later reader of the action that no sandbox governs, also to code
            # that only parse options restrict (see throwOptionsFailure()): only its error, description and argument
            # are retained, as plain data, as the catalog's other failure records are; a failure that a registration
            # retains under the catalog lock was copied before it was taken (plain) (qore#9682)
            hash<ExceptionInfo> retained = FailureCopyError;
            retained = plain ? ex : DataProviderSandboxState::toPlainFailure(ex);
            # released after the lock (see setOptionsGeneration())
            *hash<ExceptionInfo> dropped = defer_thread_cancel(\DataProviderActionCatalog::storeOptionsFailure(),
                app, action, generation, retained);
            # released after lck too, when it is held (see keepUntilUnlocked())
            if (exists dropped && lck.lockOwner()) {
                DataProviderActionCatalog::keepUntilUnlocked(dropped);
            }
        } catch (hash<ExceptionInfo> err) {
            # the exception holds no value of the caller's failure, so its release raises nothing
            DataProviderActionCatalog::reportDropped(err);
        }
    }

    #! Stores a retained options failure (see retainOptionsFailure()); returns the one that it replaces
    private:internal static *hash<ExceptionInfo> storeOptionsFailure(string app, string action, *int generation,
            hash<ExceptionInfo> retained) {
        # read without the lock: a test can replace the clock with a call
        int now_us = DataProviderActionCatalog::getRetryClockUs();
        AutoLock al(options_failure_lck);
        if (!exists generation || options_generations{app}{action} != generation) {
            return;
        }
        *hash<ExceptionInfo> rv = options_failures{app}{action};
        options_failures{app}{action} = retained;
        # when the catalog worker calls the callback again, as for an output type (see recordDeferredFailure())
        int attempts = (options_retry{app}{action}.attempts ?? 0) + 1;
        options_retry{app}{action} = {
            "attempts": attempts,
            "due_us": now_us + min(OutputTypeRetryBaseUs << min(attempts - 1, 16), OutputTypeRetryMaxUs),
        };
        return rv;
    }

    #! Drops the retained failure of the \c get_dynamic_options callback of an action, if it was retained for the
    #! registration whose callback succeeded
    private:internal static clearOptionsFailure(string app, string action, *int generation) {
        # released after the lock (see setOptionsGeneration())
        *hash<ExceptionInfo> dropped;
        {
            AutoLock al(options_failure_lck);
            if (!exists generation || options_generations{app}{action} != generation) {
                return;
            }
            dropped = DataProviderActionCatalog::takeOptionsFailure(app, action);
        }
        # released after lck too, when it is held (see keepUntilUnlocked())
        if (exists dropped && lck.lockOwner()) {
            DataProviderActionCatalog::keepUntilUnlocked(dropped);
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given action with its options, building them if they are deferred
    /** An action with a \c get_options callback has no \c options yet, which does not mean that it has none: code
        that is given an action and reads its options calls this method first.  The options are those of the action
        registered with the same name, as the getters give them to the caller; the callback in \a action is called only
        if no such action is registered and the caller may publish what it builds.

        @param action the action; one without a \c get_options callback is returned as it is

        @return the action with its options and without the callback

        @throw ACTION-ERROR the options are deferred, no such action is registered, and the caller is not trusted code
        @throw ACTION-OUTPUT-TYPE-ERROR the options cannot be built

        @since %DataProvider 3.80
    */
    static hash<DataProviderActionInfo> resolveActionOptions(hash<DataProviderActionInfo> action) {
        *code get_options = action.get_options;
        if (!get_options) {
            return action;
        }
        *hash<string, hash<ActionOptionInfo>> options;
        if (*hash<DataProviderActionInfo> registered = DataProviderActionCatalog::getAppAction(action.app,
                action.action, False)) {
            options = registered.options;
        } else if (DataProviderActionCatalog::mayPublishBuiltValue()) {
            options = get_options();
        } else {
            throw "ACTION-ERROR", sprintf("the options of action %y of application %y have not been built, and no such "
                "action is registered", action.action, action.app);
        }
        if (exists options) {
            action.options = options;
        }
        remove action.get_options;
        return action;
    }

    #! Returns a data type for the action options
    static *AbstractDataProviderType getTypeForActionOptions(hash<auto> action) {
        return getTypeForActionOptions(getAppActionEx(action.app, action.action, False));
    }

    #! Returns a data type for the action options
    /** @param action the action

        @return a hash type with a field for each option of the action, with the option's type, which is mandatory
        if the option is required, and its description, default value and allowed values; other keys are accepted
        as they are; no value is returned if the action has no options

        @since DataProvider 3.11 the type has a field for each option; it had no fields
    */
    static *AbstractDataProviderType getTypeForActionOptions(hash<DataProviderActionInfo> action) {
        action = DataProviderActionCatalog::resolveActionOptions(action);
        if (!action.options) {
            return;
        }
        hash<string, AbstractDataField> fields;
        bool mand;
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (!mand && i.value.type.isMandatory()) {
                mand = True;
            }
            hash<auto> fh = i.value{"display_name", "short_desc", "desc", "allowed_values",
                "allowed_values_creatable", "element_allowed_values", "element_allowed_values_creatable",
                "default_value", "example_value", "remote_default_value"} + {
                "name": i.key,
                "type": i.value.required ? i.value.type.getMandatoryType() : i.value.type.getOrNothingType(),
            };
            # set option attributes not directly supported in fields as free-form field attributes
            if (i.value.preselected) {
                fh.attr.preselected = True;
            }
            if (i.value.sensitive) {
                fh.attr.sensitive = True;
            }
            if (i.value.sensitive_entries) {
                fh.attr.sensitive_entries = i.value.sensitive_entries;
            }
            if (i.value.readonly) {
                fh.attr.readonly = True;
            }
            if (i.value.disabled) {
                fh.attr.disabled = True;
            }
            if ((*string str = i.value.ref_data).val()) {
                fh.attr.ref_data = str;
            }
            if ((*string str = i.value.element_ref_data).val()) {
                fh.attr.element_ref_data = str;
            }
            if ((*string str = i.value.default_ref_data).val()) {
                fh.attr.default_ref_data = str;
            }
            if ((*string str = i.value.dynamic_type).val()) {
                fh.attr.dynamic_type = str;
            }
            if (*list<string> l = i.value.required_groups) {
                fh.attr.required_groups = l;
            }
            if (*list<string> l = i.value.exclusive_with) {
                fh.attr.exclusive_with = l;
            }
            if (*list<string> l = i.value.depends_on) {
                fh.attr.depends_on = l;
            }
            if ((*string str = i.value.validation_regex).val()) {
                fh.attr.validation_regex = str;
            }
            if ((*string str = i.value.validation_regex_desc).val()) {
                fh.attr.validation_regex_desc = str;
            }
            if (*list<string> l = i.value.on_change) {
                fh.attr.on_change = l;
            }
            fields{i.key} = new QoreDataField(fh);
        }
        HashDataType rv(mand ? AutoHashType : AutoHashOrNothingType, action.action);
        # the type stays open: keys that are not options are accepted as they are, as by the type without fields;
        # this is set before the fields are added, as adding a field otherwise refuses other keys
        rv.setDefaultOtherFieldType(Priv::get_data_type(AbstractDataProviderType::anyType));
        map rv.addField($1), fields.iterator();
        return rv;
    }

    #! Returns a normalized path to ensure that comparisons always work
    private:internal static string normalizePath(string path) {
        # ensure that "/" characters are never duplicated
        if (path =~ /\/\//) {
            throw "ACTION-ERROR", sprintf("%y: illegal consecutive \"/\" characters", path);
        }
        # remove any leading or trailing "/" chars
        path =~ s/^\/?(.*[^\/])\/?/$1/;
        if (!path.val()) {
            throw "ACTION-ERROR", sprintf("empty action path provided", path);
        }
        # ensure path starts with a leading "/"
        return path == "/" ? path : "/" + path;
    }

    #! Resolves the deferred output types of the actions in scope
    /** @param scope_apps the applications whose actions are resolved; every application when omitted
        @param scope_action the one action of the application in @p scope_apps that is resolved; every action of
        the applications when omitted
        @param scoped @ref True if the caller returns exactly the actions in scope: an output type whose callback
        failed before is attempted again, and a failure throws an \c ACTION-OUTPUT-TYPE-ERROR exception once every
        action in scope has been attempted; @ref False for a getter returning every action, which runs only
        callbacks that have not run yet and records their failures without throwing

        A failure is retained like a failed deferred action initialization: it is returned by
        @ref getInitializationFailures() and reported by a discovery generation, until the output type is resolved
        or the action is registered again.  A failure that repeats the retained one does not change the catalog
        revision, so retrying it does not invalidate a discovery snapshot.

        A reader that may not publish what it builds (mayPublishBuiltValue(): a reader that a sandbox governs, also a
        trusted (governed) sandbox, that may not change a process-wide registry, whose creations record the
        provenance of a sandbox, also as code that a sandboxed Program calls, or whose own code is restricted, also only
        with parse options, unlike the host's code that such a reader calls; see mayResolveOutputTypes()) calls no
        callback:
        every deferred output type was registered by code that no sandbox governs (code that a sandbox governs builds
        the output type of an action when it registers it, see registerAction()), and the type that a callback builds
        on the reader's thread would record the reader's sandbox (qore#7745), and be published for
        every reader of the catalog (qore#8804).
        The catalog worker resolves and publishes the output types for it, as it runs deferred registrations (see
        initPending()), and the reader waits for it.  The worker attempts the callbacks that have not been attempted
        yet, and, if @p scoped, a callback that failed only when its retry is due (see isOutputTypeRetryDue(): the
        first retry is due @ref OutputTypeRetryBaseUs microseconds after the failure, and each failure doubles the
        time, up to @ref OutputTypeRetryMaxUs): such a reader gets the retained failure of a callback that failed
        before then, or when no catalog worker can attempt it again (there is none, the workers were stopped, also
        while its retry was queued, or one could not start; qore#9692), and a callback that a job attempts already is
        waited for, not attempted again, so that no sandboxed reader can keep the shared worker busy with a callback.
        A reader that is loading a module cannot wait for the worker: if @p scoped, it gets the retained failures when
        all the callbacks that it would have the worker attempt are retries of callbacks that failed, which need no
        wait (qore#9692), and is refused when one has never been attempted; otherwise the actions are returned without
        their output types; one that holds the catalog lock is refused.  The worker publishes the output types of each
        application in one publication walk (see @ref dataprovider_deferred_output_type_publication).

        @param retry_failed @ref True if a callback that failed before is attempted again; by default when
        @p scoped is @ref True
        @param only_keys the \c "app/action" keys of the only actions attempted (a job of the catalog worker)
        @param options_only @ref True to build only deferred options (\c get_options), for a caller that needs no output
        types; otherwise both are built, the options of each action first, and its output type only if they could be

        @throw ACTION-OUTPUT-TYPE-ERROR (only if @p scoped is @ref True) the output type of an action in scope cannot
        be built; the exception argument is the list of the failures (hash<DataProviderInitializationFailureInfo>)
        @throw DATA-PROVIDER-LAZY-INIT-ERROR a reader that may not publish what it builds needs an output type that
        has never been attempted resolved and is loading a module (only if @p scoped is @ref True), holds the
        catalog lock or the lock of a schema object (see runOnWorker()), or there is no catalog worker
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it resolved the output types
        @throw SHARED-INIT-CYCLE a job that the reader would wait for waits, directly or through others, for this thread
    */
    private:internal static resolveOutputTypes(*softlist<string> scope_apps, *string scope_action, bool scoped = False,
            *bool retry_failed, *list<string> only_keys, bool options_only = False) {
        bool own_job = DataProviderActionCatalog::takeOwnJob("output_types");
        bool retry = retry_failed ?? scoped;
        # a reader that may not publish what it builds runs no callback that trusted code registered: the catalog
        # worker does
        if (!own_job && !DataProviderActionCatalog::mayResolveOutputTypes()) {
            # the worker takes the catalog lock: a thread that holds it cannot wait for it (qore#6947)
            if (lck.lockOwner()) {
                throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("the deferred output types of %s cannot be built for "
                    "a thread that may not build them while it holds the catalog lock",
                    DataProviderActionCatalog::describeOutputTypeScope(scope_apps, scope_action));
            }
            # each round has the worker attempt the callbacks not attempted yet, or waits for the jobs attempting them;
            # each action is attempted once for this call, as by a reader that no sandbox governs
            hash<string, bool> attempted_keys = {};
            hash<string, bool> retries;
            # the error of a reader that no catalog worker serves now, which gets the retained failures instead
            *hash<ExceptionInfo> no_worker;
            while (*list<string> unattempted = (map $1, DataProviderActionCatalog::getUnattemptedOutputTypes(
                    scope_apps, scope_action, scoped, \retries, options_only), !attempted_keys{$1})) {
                DataProviderActionCatalog::checkFork();
                # the worker could need the module that this thread is loading (see initPending())
                if (get_module_context_path()) {
                    # a getter of every action returns them without the output types, like after a failure
                    if (!scoped) {
                        return;
                    }
                    # only retries of callbacks whose failures are retained need no wait: the reader gets the retained
                    # failures below, as before the retry was due (qore#9692)
                    no_worker = <ExceptionInfo>{
                        "err": "DATA-PROVIDER-LAZY-INIT-ERROR",
                        "desc": sprintf("the deferred output types of %s have not been built, and a thread that may "
                            "not build them (a thread that a sandbox governs, or whose creations record restrictions) "
                            "cannot wait for them while it is loading a module",
                            DataProviderActionCatalog::describeOutputTypeScope(scope_apps, scope_action)),
                    };
                    if (!(map $1, unattempted, !retries{$1})) {
                        break;
                    }
                    throw no_worker.err, no_worker.desc;
                }
                # only the keys that this reader's job attempted count: a job that it waited for can end without
                # attempting its keys (its worker ended), and they are attempted again in the next round
                try {
                    map attempted_keys{$1} = True, DataProviderActionCatalog::resolveOutputTypesOnWorker(unattempted,
                        options_only);
                } catch (hash<ExceptionInfo> ex) {
                    # only retries of callbacks whose failures are retained, which no catalog worker can attempt
                    # (there is none, the workers were stopped, also while the retry was queued, or one could not
                    # start): the reader gets the retained failures below, as before the retry was due (qore#9692)
                    if ((ex.err !== "DATA-PROVIDER-LAZY-INIT-ERROR" && ex.err !== "DATA-PROVIDER-LAZY-WORKER-STOPPED")
                            || (map $1, unattempted, !retries{$1})) {
                        rethrow;
                    }
                    no_worker = <ExceptionInfo>{"err": ex.err, "desc": ex.desc};
                    break;
                }
            }
            # an action can be registered again after its key was read as a retry (qore#9692): a key that is pending
            # again, with no retained failure, is not passed over, as a key that was never attempted is not
            if (no_worker && scoped) {
                hash<string, bool> now_retries;
                if (map $1, DataProviderActionCatalog::getUnattemptedOutputTypes(scope_apps, scope_action, scoped,
                        \now_retries, options_only), !now_retries{$1}) {
                    throw no_worker.err, no_worker.desc;
                }
            }
            # a callback that failed is not attempted again for it before its retry is due: it gets the retained
            # failure, also of a callback that failed for another reader while it waited
            if (scoped) {
                if (list<hash<DataProviderInitializationFailureInfo>> failures
                        = DataProviderActionCatalog::getOutputTypeFailures(scope_apps, scope_action, options_only)) {
                    DataProviderActionCatalog::throwOutputTypeFailures(failures);
                }
            }
            return;
        }
        *hash<string, bool> key_filter = only_keys ? map {$1: True}, only_keys : NOTHING;
        hash<string, bool> app_filter = scope_apps ? map {$1: True}, scope_apps.iterator() : {};
        # identities attempted by this call, so a callback that registers further actions is attempted once
        hash<string, bool> attempted = {};
        list<hash<DataProviderInitializationFailureInfo>> failures = ();
        while (True) {
            list<hash<auto>> pending = ();
            {
                DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
                foreach hash<auto> i in (resolve_output_types.pairIterator()) {
                    if (scope_apps && !app_filter{i.key}) {
                        continue;
                    }
                    foreach hash<auto> j in (i.value.pairIterator()) {
                        if (scope_action && j.key != scope_action) {
                            continue;
                        }
                        # a callback that failed is called again only for a caller that asked for its action
                        if (!j.value && !retry) {
                            continue;
                        }
                        # the worker attempts one that failed for a reader only when its retry is due, however many
                        # readers ask: the attempt of another job moved the time of the next one
                        if (!j.value && key_filter && !DataProviderActionCatalog::isOutputTypeRetryDue(i.key, j.key)) {
                            continue;
                        }
                        string key = i.key + "/" + j.key;
                        if (key_filter && !key_filter{key}) {
                            continue;
                        }
                        if (attempted{key}) {
                            continue;
                        }
                        attempted{key} = True;
                        if (!top_actionmap{key}) {
                            continue;
                        }
                        # one item for each callback, the options first
                        foreach string member in (options_only ? ("options",) : ("options", "output_type")) {
                            if (*code callback = app_actionmap{i.key}{j.key}{"get_" + member}) {
                                pending += {
                                    "app": i.key,
                                    "action": j.key,
                                    "member": member,
                                    "callback": callback,
                                };
                            }
                        }
                    }
                }
            }
            if (!pending) {
                break;
            }

            # Only host registrations retain callbacks.  A reader that may not publish what it builds, also one on the
            # catalog worker's thread, had them resolved for it above, and none gets here (fail closed) (qore#6947)
            if (!own_job && !DataProviderActionCatalog::mayResolveOutputTypes()) {
                throw "DATA-PROVIDER-LAZY-INIT-ERROR", "cannot wait for output types from this catalog context";
            }

            # Output-type callbacks can lazily load provider modules whose initializers register apps or actions.
            # Never hold the catalog mutex while invoking them.  Two threads asking for the same action both call
            # its callback; the first result is published and the second finds the action resolved.
            # Each callback's values that a shared schema object defers with DataProvider::deferPublishedObject() are
            # collected and published with the output types of their app, also with one callback to call: the output
            # type of a REST schema action reaches its schema, which the walk of the batch reads with the schema's
            # lock held (see publishAppBatch()), and a walk without the lock would fail as busy beside a type build of
            # the schema in another thread (qore#6947).  A sandboxed resolution collects nothing (a deferral in it is
            # refused, and its caller publishes the value itself), nor does one in a thread that holds the lock of a
            # schema object (in a type build of a REST schema): the batch takes the locks of the objects that own its
            # deferred values
            bool use_pub_batch = !SandboxManager::isSandboxed() && !DataProvider::holdsSchemaLock();
            list<hash<auto>> results = ();
            # a stop of the thread (raised at a cancellation point of the round, as at its loops and at the catalog lock
            # below) or another exception ends the round: the failures of the callbacks that ended are recorded all the
            # same, as they would be without it; the output types that were built and not stored are not published,
            # and their callbacks stay pending (qore#9682)
            on_error DataProviderActionCatalog::storeRoundFailures(results);
            {
                *list<hash<auto>> prev_pub_batch = _dp_pub_batch;
                *int prev_pub_batch_id = _dp_pub_batch_id;
                *list<code> prev_pub_cleanups = _dp_pub_batch_cleanups;
                on_exit {
                    try {
                        DataProviderActionCatalog::runPublicationBatchCleanups();
                    } catch (hash<ExceptionInfo> ex) {
                        # STACK-LIMIT-EXCEEDED, should the stack have no room for the cleanups (see
                        # runPublicationBatchCleanups()): the state of an outer batch is restored all the same
                    }
                    # the values that the last callback deferred, if it failed, are released after the restore, as a
                    # value of a callback is (see releaseQuietly())
                    *list<hash<auto>> dropped_batch = remove _dp_pub_batch;
                    _dp_pub_batch = prev_pub_batch;
                    _dp_pub_batch_id = prev_pub_batch_id;
                    _dp_pub_batch_cleanups = prev_pub_cleanups;
                    DataProviderActionCatalog::releaseQuietly(\dropped_batch);
                }
                remove _dp_pub_batch;
                remove _dp_pub_batch_cleanups;
                _dp_pub_batch_id = use_pub_batch ? (_dp_pub_batch_seq = (_dp_pub_batch_seq ?? 0) + 1) : 0;
                *string batch_app;
                # the key of the last action whose options could not be built: its output type is not built either
                *string failed_options;
                foreach hash<auto> item in (pending) {
                    if (item.member == "output_type" && exists failed_options
                            && failed_options == item.app + "/" + item.action) {
                        continue;
                    }
                    if (use_pub_batch) {
                        if (exists batch_app && batch_app != item.app) {
                            DataProviderActionCatalog::runPublicationBatchCleanups();
                            _dp_pub_batch_id = (_dp_pub_batch_seq = (_dp_pub_batch_seq ?? 0) + 1);
                        }
                        batch_app = item.app;
                        # the values that the callback before deferred, if it failed (see releaseQuietly())
                        *list<hash<auto>> dropped_batch = remove _dp_pub_batch;
                        _dp_pub_batch = ();
                        DataProviderActionCatalog::releaseQuietly(\dropped_batch);
                    }
                    # recorded under the catalog lock: copied as plain data here, without it, and the original
                    # released (see runForFailure()) (qore#9682)
                    if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
                            # a value of another type is a failure of this callback
                            code callback = item.callback;
                            if (item.member == "options") {
                                *hash<string, hash<ActionOptionInfo>> options = callback();
                                item.value = options;
                            } else {
                                *AbstractDataProviderType output_type = callback();
                                item.value = output_type;
                            }
                            if (use_pub_batch && _dp_pub_batch) {
                                item.deferred_pub = _dp_pub_batch;
                            }
                        })) {
                        item.ex = ex;
                        item.ex_plain = True;
                        if (item.member == "options") {
                            failed_options = item.app + "/" + item.action;
                        }
                        # in the results before the cleanups, which run code
                        results += item;
                        if (use_pub_batch) {
                            DataProviderActionCatalog::runPublicationBatchCleanups();
                            _dp_pub_batch_id = (_dp_pub_batch_seq = (_dp_pub_batch_seq ?? 0) + 1);
                        }
                        continue;
                    }
                    results += item;
                }
            }

            # Group successful output-type results by app so shared schema graphs are published once per app rather than
            # re-walked once per action (qore#6947); see publishAppBatch()
            hash<string, list<int>> app_indices;
            for (int i = 0; i < results.size(); ++i) {
                if (!results[i].ex) {
                    app_indices{results[i].app} += (i,);
                }
            }
            foreach hash<auto> ai in (app_indices.pairIterator()) {
                list<int> idxs = ai.value;
                # one output type with no deferred values is published by publishDeferredValue() below
                if (idxs.size() == 1 && !results[idxs[0]].deferred_pub) {
                    continue;
                }
                failures += DataProviderActionCatalog::publishAppBatch(ai.key, \results, idxs);
            }
            {
                DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
                for (int i = 0; i < results.size(); ++i) {
                    if (results[i].stored) {
                        continue;
                    }
                    failures += DataProviderActionCatalog::storeOutputType(\results[i], False);
                }
            }
        }

        # Report each retained failure once outside the catalog lock, before a scoped read throws.
        foreach hash<DataProviderInitializationFailureInfo> f in (failures) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOutputFailed,
                f.module_context, f.app, f.action);
        }
        if (scoped && failures) {
            DataProviderActionCatalog::throwOutputTypeFailures(failures);
        }
    }

    #! Records the failures of a round of output-type callbacks that an exception ended (see resolveOutputTypes());
    #! never throws
    /** The catalog lock is taken and the failures stored with the cancellation of the thread deferred (one lock, a
        record for each failure, no code of a caller), as the exception is often a stop of the thread, which the lock
        would raise again; the changes are delivered when the lock is released, outside the deferral, where the stop is
        raised and dropped here (the exception that ended the round is raised to the caller)
    */
    private:internal static storeRoundFailures(list<hash<auto>> results) {
        try {
            bool needs_lock = !lck.lockOwner();
            # (only if the lock was taken)
            on_exit if (needs_lock && lck.lockOwner()) {
                DataProviderActionCatalog::unlockCatalog();
            }
            defer_thread_cancel(\DataProviderActionCatalog::storeRoundFailuresIntern(), needs_lock, results);
        } catch (hash<ExceptionInfo> ex) {
            # a stop of the thread, raised again by the delivery, or a stack limit: the exception holds no value of a
            # caller, so its release raises nothing
        }
    }

    #! Stores the failures of a round; see storeRoundFailures()
    private:internal static storeRoundFailuresIntern(bool lock, list<hash<auto>> results) {
        if (lock) {
            lck.lock();
        }
        foreach hash<auto> item in (results) {
            # a callback of the round that the stop itself ended (its failure is the stop) stays pending, as a lazy
            # registration that a stop ended (see isTransientFailure()); this holds for the failures of the round, not
            # for a stop that the publication of an output type raises after its callback built it (storeOutputType()
            # records that as the failure of the callback)
            if (item.ex && !item.stored && !DataProviderActionCatalog::isTransientFailure(item.ex)) {
                DataProviderActionCatalog::storeOutputType(\item, False);
            }
        }
    }

    #! Has the catalog worker attempt output-type callbacks for a reader that may not publish what it builds, and
    #! waits for it;
    #! see resolveOutputTypes()
    /** A callback that another job attempts already is not attempted again: the reader waits for that job (an
        interrupt or limit of the reader ends only its wait)

        @param pending_keys the \c "app/action" keys of the actions whose callbacks have not been attempted
        @param options_only @ref True if only the options are built

        @throw DATA-PROVIDER-LAZY-INIT-ERROR there is no catalog worker
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it attempted the callbacks
        @throw SHARED-INIT-CYCLE a catalog worker waits, directly or through others, for this thread

        @return the keys that the job of this reader attempted; not those that it waited for
    */
    private:internal static list<string> resolveOutputTypesOnWorker(list<string> pending_keys, bool options_only) {
        # a hash of any values: a literal of only bool values would be narrowed to hash<string, bool>
        hash<auto> job;
        job.output_types = True;
        job.options_only = options_only;
        job.output_keys = pending_keys;
        # queues a job only for the keys that no other job attempts (see runOnWorker())
        list<string> own = DataProviderActionCatalog::runOnWorker(job) ?? ();
        DataProviderActionCatalog::waitForKeyJobs(pending_keys, job);
        return own;
    }

    #! Waits for the jobs of the catalog worker that attempt the given keys, one at a time
    /** Their worker releases them however the job ends (see finishJob()); an interrupt or limit of the reader ends
        only its wait

        @param job_keys the keys that the jobs attempt (see @ref lazy_output_types)
        @param job the job of the reader, for an error message

        @throw SHARED-INIT-CYCLE a catalog worker waits, directly or through others, for this thread
    */
    private:internal static waitForKeyJobs(list<string> job_keys, hash<auto> job) {
        string tkey = gettid().toString();
        # removing the wait takes no lock and cannot fail, however it ends (see runOnWorker())
        on_exit {
            remove init_waits{tkey};
        }
        while (True) {
            *string id;
            {
                AutoLock al(lazy_worker_lck);
                DataProviderActionCatalog::resetLazyWorkerAfterFork();
                foreach string key in (job_keys) {
                    if (id = lazy_output_types{key}) {
                        break;
                    }
                }
            }
            if (!id) {
                break;
            }
            # the wait is registered for the cycle check of the waits, as for a job of this thread (see runOnWorker())
            {
                AutoLock al(init_lck);
                if (DataProviderActionCatalog::jobWaitsFor(id, gettid(), exists lazy_output_type_jobs{id})) {
                    throw "SHARED-INIT-CYCLE", sprintf("%s cannot be built: a catalog worker waits, directly or "
                        "through others, for this thread", DataProviderActionCatalog::describeJob(job));
                }
                init_waits{tkey} = LazyWorkerKey + id;
            }
            AutoLock al(lazy_worker_lck);
            DataProviderActionCatalog::resetLazyWorkerAfterFork();
%ifdef QoreDebug
            if (lazy_output_type_jobs{id}) {
                ++lazy_output_type_waits;
                lazy_queue_cond.broadcast();
            }
%endif
            # an interrupt or limit of the reader ends its wait; the worker runs the job to its end
            while (lazy_output_type_jobs{id}) {
                lazy_job_cond.wait(lazy_worker_lck);
            }
        }
    }

    #! Returns @ref True if this thread must not wait for a job of another reader, as the wait would not end; init_lck
    #! is held
    /** Only the thread that runs the job counts: a worker or a host thread, which is this thread for a callback that
        needs its own result.  A host thread is found only by its job: it is no worker, and the thread that it was
        started for can have ended its wait.  For a job that no worker has taken yet, every worker could be the one that
        has to take it, this thread as well

        @param id the job
        @param tid the current thread
        @param active if the job has not ended
    */
    private:internal static bool jobWaitsFor(string id, int tid, bool active) {
        if (exists (*int runner = lazy_job_running{id})) {
            return DataProviderActionCatalog::waitReaches((runner,), tid);
        }
        # a job that ended releases its keys before its thread is removed (see endJob())
        return DataProviderActionCatalog::isLazyWorker() ? active : DataProviderActionCatalog::lazyWorkerWaitsFor(tid);
    }

    #! Drops the catalog worker's state in the child of a fork(); @ref lazy_worker_lck must be held
    /** The child has none of the parent's threads: the jobs queued for them are dropped, and the output types that
        they attempted are no longer attempted by any job (see resolveOutputTypesOnWorker())

        The job queue and the conditions are replaced, not reused: threads of the parent may have been waiting on
        them when the process was copied, and a condition variable whose waiters do not exist in the child can lose
        its wakeups (with musl's, a signal goes to a waiter of the parent, and the child's worker or reader waits
        forever)
    */
    private:internal static resetLazyWorkerAfterFork() {
        int fork_gen = get_fork_generation();
        if (lazy_worker_fork_gen == fork_gen) {
            return;
        }
        lazy_workers = {};
        lazy_workers_starting = 0;
        lazy_confirmed_starts = {};
        lazy_pending = 0;
        lazy_jobs = new Queue();
        lazy_job_cond = new Condition();
%ifdef QoreDebug
        lazy_queue_cond = new Condition();
%endif
        lazy_delivery_requests = 0;
        lazy_output_types = {};
        lazy_output_type_jobs = {};
        lazy_job_worker_ends = {};
        lazy_jobs_withdrawn = {};
        lazy_app_jobs = {};
        lazy_job_joined = {};
        lazy_host_jobs = {};
        lazy_worker_fork_gen = fork_gen;
    }

    #! Releases the output types and the app of a job of the catalog worker that has ended; @ref lazy_worker_lck must be
    #! held
    /** Runs with the cancellation of the thread deferred, as all that ends a job
    */
    private:internal static releaseJobKeys(string id) {
        if (*string app = (map $1.key, lazy_app_jobs.pairIterator(), $1.value == id)[0]) {
            remove lazy_app_jobs{app};
            lazy_job_cond.broadcast();
        }
        if (*list<string> released = remove lazy_output_type_jobs{id}) {
            foreach string key in (released) {
                if (lazy_output_types{key} == id) {
                    remove lazy_output_types{key};
                }
            }
            lazy_job_cond.broadcast();
        }
    }

    #! Ends a job that was withdrawn from the workers and that no thread runs, as its reader ends
    /** In the same order as endJob()
    */
    private:internal static endWithdrawnJob(string id) {
        on_exit remove lazy_job_running{id};
        AutoLock al(lazy_worker_lck);
        DataProviderActionCatalog::releaseJobKeys(id);
    }

    #! Throws the \c ACTION-OUTPUT-TYPE-ERROR exception for the failures of output-type callbacks
    /** The callbacks belong to trusted code, and a failure can be one that another reader got: code that a sandbox
        governs gets the failures as getInitializationFailures() returns them to it
    */
    private:internal static throwOutputTypeFailures(list<hash<DataProviderInitializationFailureInfo>> failures) {
        if (!DataProviderActionCatalog::readsFailureDetails()) {
            failures = map DataProviderActionCatalog::getGeneralFailure($1), failures;
        }
        hash<DataProviderInitializationFailureInfo> failure = failures[0];
        # while the action has the callback of its options, the failure is that of the options
        throw "ACTION-OUTPUT-TYPE-ERROR", sprintf("the %s of action %y of application %y cannot be "
            "built: %s: %s%s", app_actionmap{failure.app}{failure.action}.get_options ? "options" : "output type",
            failure.action, failure.app, failure.error, failure.description,
            failures.size() > 1
                ? sprintf(" (the options or output types of %d other action(s) cannot be built either: %y)",
                    failures.size() - 1, (map $1.app + "/" + $1.action, failures[1..]))
                : ""), failures;
    }

    #! Returns the \c "app/action" keys of the actions in scope whose output-type callbacks the catalog worker attempts
    /** The callbacks that have not been attempted, and, if @p scoped, those that failed whose retry is due (see
        isOutputTypeRetryDue())

        @param scope_apps applications to consider, or all applications when omitted
        @param scope_action action to consider, or all actions when omitted
        @param scoped include failed callbacks whose retry time has arrived
        @param retries set to the keys returned that are retries of callbacks that failed
    */
    private:internal static *list<string> getUnattemptedOutputTypes(*softlist<string> scope_apps,
            *string scope_action, bool scoped = False, *reference<hash<string, bool>> retries,
            bool options_only = False) {
        list<string> rv = ();
        retries = {};
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        foreach hash<auto> i in (resolve_output_types.pairIterator()) {
            if (scope_apps && !inlist(i.key, scope_apps)) {
                continue;
            }
            foreach hash<auto> j in (i.value.pairIterator()) {
                if (scope_action && j.key != scope_action) {
                    continue;
                }
                string key = i.key + "/" + j.key;
                if ((j.value || (scoped && DataProviderActionCatalog::isOutputTypeRetryDue(i.key, j.key)))
                        && DataProviderActionCatalog::hasDeferredValue(i.key, j.key, options_only)) {
                    rv += key;
                    if (!j.value) {
                        retries{key} = True;
                    }
                }
            }
        }
        return rv;
    }

    #! Returns @ref True if the catalog worker attempts an output-type callback that failed again for a reader that
    #! may not publish what it builds; the catalog lock must be held
    /** The retry is due when the time that follows its last failure has passed (see @ref output_type_retry): the time
        doubles with each failure, from @ref OutputTypeRetryBaseUs to @ref OutputTypeRetryMaxUs, so the callback is
        attempted at most once in that time, however many readers there are and whichever threads they run in.  A
        failure with no retry state is due.
    */
    private:internal static bool isOutputTypeRetryDue(string app, string action) {
        *int due_us = output_type_retry{app}{action}.due_us;
        return !exists due_us || DataProviderActionCatalog::getRetryClockUs() >= due_us;
    }

    #! Returns the time that retries of output-type and options callbacks are measured by: the monotonic clock, in
    #! microseconds
    private:internal static int getRetryClockUs() {
%ifdef QoreDebug
        if (*code clock = retry_clock) {
            return clock();
        }
%endif
        return clock_get_monotonic_us();
    }

    #! Returns the retained failures of the output-type callbacks in scope that failed and have not been attempted
    #! again since
    private:internal static list<hash<DataProviderInitializationFailureInfo>> getOutputTypeFailures(
            *softlist<string> scope_apps, *string scope_action, bool options_only = False) {
        list<hash<DataProviderInitializationFailureInfo>> rv = ();
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        foreach hash<auto> i in (resolve_output_types.pairIterator()) {
            if (scope_apps && !inlist(i.key, scope_apps)) {
                continue;
            }
            foreach hash<auto> j in (i.value.pairIterator()) {
                if (scope_action && j.key != scope_action) {
                    continue;
                }
                if (!j.value && DataProviderActionCatalog::hasDeferredValue(i.key, j.key, options_only)
                        && initialization_failure_map{i.key}{j.key}) {
                    rv += initialization_failure_map{i.key}{j.key};
                }
            }
        }
        return rv;
    }

    #! Returns @ref True if an action in the catalog has a callback that has not built its value yet
    /** @param options_only @ref True to look only at \c get_options
    */
    private:internal static bool hasDeferredValue(string app, string action, bool options_only) {
        *hash<DataProviderActionInfo> info = app_actionmap{app}{action};
        return (info.get_options || (!options_only && info.get_output_type)) && top_actionmap{app + "/" + action};
    }

    #! Returns @ref True if the options of an action, or of any action of an application, have not been built yet
    private:internal static bool hasDeferredOptions(string app, *string action) {
        if (exists action) {
            return exists app_actionmap{app}{action}.get_options;
        }
        return exists (map True, app_actionmap{app}.iterator(), $1.get_options)[0];
    }

    #! Describes the actions whose output types resolveOutputTypes() resolves, for an error message
    private:internal static string describeOutputTypeScope(*softlist<string> scope_apps, *string scope_action) {
        if (!scope_apps) {
            return "the actions of every application";
        }
        if (exists scope_action) {
            return sprintf("action %y of application %y", scope_action, scope_apps[0]);
        }
        return sprintf("the actions of application%s %y", scope_apps.size() == 1 ? "" : "s",
            scope_apps.size() == 1 ? scope_apps[0] : scope_apps);
    }

    #! Publishes the output types and deferred values of the actions of an app resolved together; lck is not held
    /** The values are published in groups, each in one publication walk: first the values of the actions whose
        callbacks deferred no value with an owner, then, for each owner (see DataProvider::deferPublishedObject()), the
        values of the actions whose deferred values name it (those of one callback name one owner at most), with
        DataProvider::PublishedSchemaObject::runPublication() of the owner, which holds the lock that the owner's
        writers take (the type build lock of a REST schema), so that no other thread changes the owner's members
        while the walk reads them.  Only one such lock is held at a time: a nested build can take two schemas' locks
        in either order, so holding two here could close a cycle with it.  The lock is taken without lck held, and
        lck after it.

        The output types of the app are stored only once every group has been published, so a refusal of any walk
        has the result of a refused batch: the output types are published one at a time, each with the lock of its
        own group's owner, and no deferred value is committed.  The last group's walk stores the output types with its lock still held, and its commits run under
        it, without lck held; the commits of the groups before it run after it, each with the lock of its own owner.
        A stopped walk or a busy lock raises the exception, with nothing of the app stored.

        @return the failures recorded for the actions of the app
    */
    private:internal static list<hash<DataProviderInitializationFailureInfo>> publishAppBatch(string app,
            reference<list<hash<auto>>> results, list<int> idxs) {
        # the actions whose deferred values name no owner first, then one group per owner; an owner is tested with
        # exists, as the boolean value of an object is read with its member lock, which a writer of the owner can hold
        list<hash<auto>> groups = ({"idxs": ()},);
        foreach int idx in (idxs) {
            *PublishedSchemaObject owner;
            foreach hash<auto> d in (results[idx].deferred_pub) {
                if (exists d.owner) {
                    owner = d.owner;
                    break;
                }
            }
            if (!exists owner) {
                groups[0].idxs += idx;
                continue;
            }
            bool found = False;
            for (int g = 1; g < groups.size(); ++g) {
                if (groups[g].owner == owner) {
                    groups[g].idxs += idx;
                    found = True;
                    break;
                }
            }
            if (!found) {
                groups += {"owner": owner, "idxs": (idx,)};
            }
        }
        if (!groups[0].idxs) {
            shift groups;
        }

        # the state that the walks change, given to them in an object, as they run in closures
        DataProviderBatchState state(results);
        on_exit results = state.results;
        for (int g = 0; g < groups.size(); ++g) {
            bool last = g == (groups.size() - 1);
            list<int> group_idxs = groups[g].idxs;
            code walk = sub () {
                DataProviderActionCatalog::publishBatchGroup(app, state, idxs, group_idxs, last);
            };
            if (exists groups[g].owner) {
%ifdef QoreDebug
                DataProviderActionCatalog::callOwnerHook(app, groups[g].owner);
%endif
                DataProviderActionCatalog::runOutsideOwnerLock(groups[g].owner, walk);
            } else {
                DataProviderActionCatalog::runOutsideOwnerLock(NOTHING, walk);
            }
            if (state.refused) {
                break;
            }
        }
        @assert(state.stored);
        if (state.refused) {
            # the output types of the other groups, each published alone with the lock of its own group's owner, so
            # that no walk reads the values of an owner whose lock it does not hold
            for (int g = 0; g < groups.size(); ++g) {
                list<int> rest = select groups[g].idxs, !state.results[$1].stored;
                if (!rest) {
                    continue;
                }
                code store = sub () {
                    DataProviderCatalogLock al(lck);
                    DataProviderActionCatalog::waitForPublication(app);
                    foreach int idx in (rest) {
                        state.failures += DataProviderActionCatalog::storeOutputType(\state.results[idx], False);
                    }
                };
                DataProviderActionCatalog::runOutsideOwnerLock(groups[g].owner, store);
            }
            return state.failures;
        }
        # the commits of the groups before the last, each with the lock of its own owner, which is not held now
        for (int g = 0; g < (groups.size() - 1); ++g) {
            list<code> commits = DataProviderActionCatalog::getBatchCommits(state.results, groups[g].idxs);
            if (!commits) {
                continue;
            }
            code run_commits = sub () {
                foreach code commit in (commits) {
                    commit();
                }
            };
            if (exists groups[g].owner) {
                groups[g].owner.runPublication(run_commits);
            } else {
                run_commits();
            }
        }
        return state.failures;
    }

%ifdef QoreDebug
    #! Calls the owner hook of the publication, if any, before a walk with an owner's lock; a debug build only
    private:internal static callOwnerHook(string app, PublishedSchemaObject owner) {
        *code owner_hook;
        {
            # read with lck held, as it is set
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            owner_hook = dbg_publication_owner_hook;
        }
        if (owner_hook) {
            # a test hook's exception cannot stop the publication
            try {
                call_function(owner_hook, app, owner);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }
%endif

    #! Runs and clears all thread-local publication batch cleanup callbacks registered for the current batch
    /** Raises no exception: the error of a cleanup is logged (see
        @ref DataProvider::DataProvider::registerPublicationBatchCleanup() "registerPublicationBatchCleanup()"), and
        the exception released as by runForFailure(), so that one that its release raises is not raised either.  The
        cleanups are run by calls, not in a loop: a loop is a cancellation point, and a stop of the thread that is
        pending would end it before the cleanups after it ran, also before the first one; a stop that a cleanup raises
        ends that cleanup only, stays pending, and the next cancellation point after this function raises it.  The
        range of the cleanups is split in halves, so that the calls nest only to the depth of the logarithm of their
        number.  Only \c STACK-LIMIT-EXCEEDED ends the cleanups that are left, should the stack have no room for the
        next one
    */
    private:internal static runPublicationBatchCleanups() {
        *list<code> cleanups = remove _dp_pub_batch_cleanups;
        # the cleanups, with what their closures hold, are released as a value of a callback is (see releaseQuietly())
        on_exit DataProviderActionCatalog::releaseQuietly(\cleanups);
        if (cleanups) {
            try {
                DataProviderActionCatalog::runPublicationBatchCleanupRange(cleanups, 0, cleanups.size());
            } catch (hash<ExceptionInfo> ex) {
                # STACK-LIMIT-EXCEEDED: holds no value of a cleanup, so its release raises nothing
                DataProviderActionCatalog::reportDropped(ex);
            }
        }
    }

    #! Runs the cleanups of a publication batch from index \a start to before \a end; see runPublicationBatchCleanups()
    private:internal static runPublicationBatchCleanupRange(list<code> cleanups, int start, int end) {
        if (end - start == 1) {
            DataProviderActionCatalog::runPublicationBatchCleanup(cleanups[start]);
            return;
        }
        int mid = start + (end - start) / 2;
        DataProviderActionCatalog::runPublicationBatchCleanupRange(cleanups, start, mid);
        DataProviderActionCatalog::runPublicationBatchCleanupRange(cleanups, mid, end);
    }

    #! Runs a cleanup of a publication batch; see runPublicationBatchCleanups()
    private:internal static runPublicationBatchCleanup(code c) {
        {
            # not raised: the other cleanups must run, and the caller must restore the state of an outer batch and
            # keep the results of the output-type callbacks, also the exception that one of them raised.  What the
            # cleanup did not release cannot be used by a later batch, as staged values are used only with the ID
            # of their own batch, which is never used again
            if (*hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(c)) {
                try {
                    DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelError,
                        "Cannot clean up after an output type publication batch: %s: %s", ex.err, ex.desc);
                } catch (hash<ExceptionInfo> log_ex) {
                    # the logger itself failed, so there is nowhere left to report either error
                }
            }
        }
    }

    #! Runs a group of an app batch with its owner's lock, then delivers its changes and releases its kept values
    /** The group's section (see publishBatchGroup()) leaves them to this function, which runs them after
        DataProvider::PublishedSchemaObject::runPublication() has returned or raised an exception, so that no catalog
        change listener and no destructor of a kept value runs with the owner's lock held; the values are released
        also when the delivery or the publication raised an exception

        @param owner the group's owner, if any
        @param walk the group's publication
    */
    private:internal static runOutsideOwnerLock(*PublishedSchemaObject owner, code walk) {
        # the next catalog section of the thread would also deliver and release them, without the owner's lock, but
        # only when it ends: a caller that the publication's exception reaches, or that waits for no other section,
        # gets them here, at once
        on_exit {
            # the values kept are released after the delivery, also if it raised an exception, as a section does
            on_exit remove Priv::_catalog_released;
            DataProviderActionCatalog::deliverCatalogChanges();
        }
        if (exists owner) {
            owner.runPublication(walk);
        } else {
            walk();
        }
    }

    #! Publishes one group of an app batch (see publishAppBatch()); lck is not held, the group's owner lock is
    /** The output types of the app are stored by the walk of the last group, or by the walk that is refused, and the
        commits of the group run after lck is released, with the owner lock still held; the changes are delivered and
        the values kept in the section are released after the owner lock (see runOutsideOwnerLock())
    */
    private:internal static publishBatchGroup(string app, DataProviderBatchState state, list<int> idxs,
            list<int> group_idxs, bool last) {
        list<code> commits = ();
        {
            # the changes are delivered and the values kept in the section released by runOutsideOwnerLock(), after
            # the owner's lock is released: a listener or a destructor that waited for a type build of the owner in
            # another thread would wait for this thread (qore#6947)
            DataProviderCatalogLock al(lck);
            DataProviderActionCatalog::waitForPublication(app);
            list<auto> values = ();
            foreach int idx in (group_idxs) {
                # an action resolved, removed or replaced while its callback ran gets nothing: its values are left
                # out of the batch, and so are its commits (qore#6947)
                if (!DataProviderActionCatalog::outputTypeCurrent(state.results[idx])) {
                    continue;
                }
                state.results[idx].included = True;
                if (exists state.results[idx].value) {
                    push values, state.results[idx].value;
                }
                # the values deferred by the callback are published with the batch: a commit stores its value in a
                # shared object, and the output type need not reach it
                foreach hash<auto> d in (state.results[idx].deferred_pub) {
                    push values, d.value;
                }
            }
            if (values) {
                try {
                    DataProviderActionCatalog::publishForCatalog(app, values);
                } catch (hash<ExceptionInfo> ex) {
                    # a stop of the walk (a cancellation, an interrupt, a limit) or a busy lock is not a refusal of a
                    # value: it ends the resolution, and the actions stay pending
                    if (DataProviderActionCatalog::isTransientFailure(ex)) {
                        rethrow;
                    }
                    # a refused batch publishes each output type alone, so that only the actions whose output types
                    # are refused record failures; no deferred value is committed
                    state.refused = True;
                }
            }
            if (last || state.refused) {
                # a refused walk stores the output types of its own group, each published alone; those of the other
                # groups are stored by publishAppBatch(), each with the lock of its own group's owner
                foreach int idx in (state.refused ? group_idxs : idxs) {
                    # only the values of an action that the batch included are published
                    state.failures += DataProviderActionCatalog::storeOutputType(\state.results[idx], !state.refused);
                }
                state.stored = True;
                if (!state.refused) {
                    commits = DataProviderActionCatalog::getBatchCommits(state.results, group_idxs);
                }
            }
        }
        # the commits of the last group run with its owner's lock still held, without lck
        foreach code commit in (commits) {
            commit();
        }
    }

    #! Returns @ref True if the action of a value built is the one whose callback ran; lck is held
    private:internal static bool outputTypeCurrent(hash<auto> item) {
        string key = item.app + "/" + item.action;
        *hash<DataProviderActionInfo> top_action = top_actionmap{key};
        *hash<DataProviderActionInfo> app_action = app_actionmap{item.app}{item.action};
        return top_action && app_action && top_action{"get_" + item.member} == item.callback;
    }

    #! Returns the commits of the deferred values of the given results that were published and stored
    private:internal static list<code> getBatchCommits(list<hash<auto>> results, list<int> idxs) {
        list<code> commits = ();
        foreach int idx in (idxs) {
            hash<auto> item = results[idx];
            if (item.included && !item.ex) {
                foreach hash<auto> d in (item.deferred_pub) {
                    push commits, d.commit;
                }
            }
        }
        return commits;
    }

    #! Stores a resolved output type, or records the failure of its callback or of its publication; lck is held
    /** @param item the result, which is marked as stored
        @param batch_published @ref True if the batch of the app published the values of the result, if the batch
        included it

        @return the failure recorded, if any
    */
    private:internal static list<hash<DataProviderInitializationFailureInfo>> storeOutputType(
            reference<hash<auto>> item, bool batch_published) {
        item.stored = True;
        if (!item.ex) {
            try {
                DataProviderActionCatalog::publishDeferredValue(item.app, item.action, item.member, item.callback,
                    item.value, batch_published && (item.included ?? False));
            } catch (hash<ExceptionInfo> ex) {
                item.ex = ex;
            }
        }
        if (item.ex) {
            if (*hash<DataProviderInitializationFailureInfo> failure
                    = DataProviderActionCatalog::recordDeferredFailure(item.app, item.action, item.member,
                        item.callback, item.ex, item.ex_plain ?? False)) {
                return (failure,);
            }
        }
        return ();
    }

    #! Publishes the options or the output type that a callback built; the catalog lock must be held
    /** Nothing is published into an action that was resolved, removed or replaced while its callback ran.

        @param member \c "options" or \c "output_type"
        @param callback the \c get_options or \c get_output_type callback that built the value
    */
    private:internal static publishDeferredValue(string app, string action, string member, code callback, auto value,
            bool already_published = False) {
        DataProviderActionCatalog::waitForPublication(app);
        string key = app + "/" + action;
        string getter = "get_" + member;
        *hash<DataProviderActionInfo> top_action = top_actionmap{key};
        *hash<DataProviderActionInfo> app_action = app_actionmap{app}{action};
        if (!top_action || !app_action || top_action{getter} != callback) {
            return;
        }
        if (exists value && !already_published) {
            DataProviderActionCatalog::publishForCatalog(app, value);
        }
        # the stores are made as a whole: a stop of the thread is raised after them
        defer_thread_cancel(\DataProviderActionCatalog::storePublishedValue(), app, action, member, callback, value,
            top_action, app_action);
    }

    #! Stores the value that publishDeferredValue() published in the action; lck is held
    /** Runs with the cancellation of the thread deferred, and runs no code of a caller

        @param member \c "options" or \c "output_type"
        @param callback the callback that built the value
    */
    private:internal static storePublishedValue(string app, string action, string member, code callback, auto value,
            hash<DataProviderActionInfo> top_action, hash<DataProviderActionInfo> app_action) {
        string key = app + "/" + action;
        string getter = "get_" + member;
        # an action without a value has no such member, as when it is registered without one
        if (exists value) {
            top_action{member} = value;
            app_action{member} = value;
        }
        remove top_action{getter};
        remove app_action{getter};
        DataProviderActionCatalog::keepUntilUnlocked(top_actionmap{key});
        DataProviderActionCatalog::keepUntilUnlocked(app_actionmap{app}{action});
        top_actionmap{key} = top_action;
        app_actionmap{app}{action} = app_action;
        # not a callback that the options callback added: it is not part of a registration of the action, which is
        # compared with the callback that the action was registered with (qore#9018)
        *hash<DataProviderActionInfo> completed = completed_registrations{app}{action};
        if (!completed || completed{getter} == callback) {
            if (member == "options") {
                DataProviderActionCatalog::keepUntilUnlocked(resolved_options_callbacks{app}{action});
                resolved_options_callbacks{app}{action} = callback;
            } else {
                DataProviderActionCatalog::keepUntilUnlocked(resolved_output_type_callbacks{app}{action});
                resolved_output_type_callbacks{app}{action} = callback;
            }
        }
        ++catalog_revision;
        DataProviderActionCatalog::replaceSchemeAction(app_action);
        # the state of the action is that of its options while they have not been built, also if they were refused in
        # the publication that stores the output type
        if (app_action.get_options) {
            return;
        }
        if (app_action.get_output_type) {
            resolve_output_types{app}{action} = True;
        } else {
            remove resolve_output_types{app}{action};
            if (!resolve_output_types{app}) {
                remove resolve_output_types{app};
            }
        }
        # a failure retained from an earlier attempt no longer applies
        DataProviderActionCatalog::clearSuccessfulInitializationState(app, action);
    }

    #! Publishes the action that a dynamic-options callback completed; the catalog lock must be held
    /** Nothing is published into an action that was completed, removed, changed or registered again while the
        callback ran: the action in the catalog must still be the one that the callback completed.  The whole action
        is compared, as a registration made again with the same call reference has an equal callback.  The
        registration that the completed action replaces is kept, so that registering it again is a duplicate
        registration (qore#8861).

        @param app registered application name
        @param action registered action name
        @param registered action definition captured before calling the options callback
        @param info action definition completed by the callback
        @param already_published @ref True if the caller published \a info already (see getActionPublication())
    */
    private:internal static publishDynamicOptions(string app, string action, hash<DataProviderActionInfo> registered,
            hash<DataProviderActionInfo> info, bool already_published = False) {
        DataProviderActionCatalog::waitForPublication(app);
        string key = app + "/" + action;
        *hash<DataProviderActionInfo> top_action = top_actionmap{key};
        *hash<DataProviderActionInfo> app_action = app_actionmap{app}{action};
        if (!top_action || !app_action || app_action != registered || top_action != registered) {
            return;
        }
        # the completed action is published before the catalog holds it: what the callback built (option types,
        # allowed values, ...) is then shared by every caller of the process (qore#6947); the application stays
        # reserved while the catalog lock is released for the walk, so the action cannot change meanwhile
        if (!already_published) {
            DataProviderActionCatalog::publishForCatalog(app, info);
        }
        # the action replaced is released when lck is released (see keepUntilUnlocked())
        DataProviderActionCatalog::keepUntilUnlocked(top_actionmap{key});
        DataProviderActionCatalog::keepUntilUnlocked(app_actionmap{app}{action});
        top_actionmap{key} = info;
        app_actionmap{app}{action} = info;
        # a registration kept already is the one that the action came from: every change of the action drops it
        if (!completed_registrations{app}{action}) {
            completed_registrations{app}{action} = registered;
        }
        # an output-type callback that the options callback added is called for the readers that need the output type,
        # by the catalog worker for those that may not publish it (qore#9018); a failure of another callback, which
        # no longer gives the output type, is not one of the action
        if (info.get_output_type != registered.get_output_type) {
            if (info.get_output_type) {
                resolve_output_types{app}{action} = True;
            } else {
                remove resolve_output_types{app}{action};
                if (!resolve_output_types{app}) {
                    remove resolve_output_types{app};
                }
            }
            DataProviderActionCatalog::clearSuccessfulInitializationState(app, action);
        }
        ++catalog_revision;
        DataProviderActionCatalog::replaceSchemeAction(info);
        # the completed action has no callback: no failure is retained for it, also from a callback that is still
        # running for the registration that it completes
        DataProviderActionCatalog::setOptionsGeneration(app, action, False);
    }

    #! Replaces an action in the list of the actions of its application's scheme; the catalog lock must be held
    private:internal static replaceSchemeAction(hash<DataProviderActionInfo> action) {
        *string scheme = appcache{action.app}.scheme;
        if (!scheme) {
            return;
        }
        *list<hash<DataProviderActionInfo>> actions = smap{scheme};
        for (int idx = 0; idx < actions.size(); ++idx) {
            if (actions[idx].app == action.app && actions[idx].action == action.action) {
                actions[idx] = action;
                # the list replaced is released when lck is released (see keepUntilUnlocked())
                DataProviderActionCatalog::keepUntilUnlocked(smap{scheme});
                smap{scheme} = actions;
                break;
            }
        }
    }

    #! Retains the failure of a \c get_options or \c get_output_type callback; the catalog lock must be held
    /** @param member \c "options" or \c "output_type"
        @param callback the callback that failed, or whose value was refused
        @param plain @ref True if \a ex was copied as plain data already (see
        DataProviderSandboxState::toPlainFailure()), before the catalog lock was taken: the failure of a callback is; a
        failure that the catalog raises under its lock (a refused publication) is copied here

        @return the failure retained, or @ref nothing if the action was resolved, removed or replaced while its
        callback ran, in which case the failure no longer describes the action
    */
    private:internal static *hash<DataProviderInitializationFailureInfo> recordDeferredFailure(string app,
            string action, string member, code callback, hash<ExceptionInfo> ex, bool plain = False) {
        *hash<DataProviderActionInfo> app_action = app_actionmap{app}{action};
        if (!app_action || app_action{"get_" + member} != callback) {
            return;
        }
        *list<string> owners = actionmodmap{app}{action} ? sort(keys actionmodmap{app}{action}) : NOTHING;
        # one bound for the error, the description and the argument (see DataProviderSandboxState::toPlainFailure())
        hash<ExceptionInfo> copy = plain ? ex : DataProviderSandboxState::toPlainFailure(ex);
        hash<DataProviderInitializationFailureInfo> failure = <DataProviderInitializationFailureInfo>{
            "kind": "action",
            "app": app,
            "action": action,
            "error": copy.err,
            "description": copy.desc,
            "argument": copy.arg,
            "module_context": owners ? owners[0] : NOTHING,
        };
        resolve_output_types{app}{action} = False;
        # the next attempt of the catalog worker for a reader that may not publish what it builds is due after a
        # time that doubles with each failure, up to a maximum
        int attempts = (output_type_retry{app}{action}.attempts ?? 0) + 1;
        output_type_retry{app}{action} = {
            "attempts": attempts,
            "due_us": DataProviderActionCatalog::getRetryClockUs()
                + min(OutputTypeRetryBaseUs << min(attempts - 1, 16), OutputTypeRetryMaxUs),
        };
        # a retry that fails the same way changes nothing a discovery generation can observe
        if (initialization_failure_map{app}{action} != failure) {
            DataProviderActionCatalog::keepUntilUnlocked(initialization_failure_map{app}{action});
            initialization_failure_map{app}{action} = failure;
            ++catalog_revision;
        }
        return failure;
    }

    #! Records that a module contributes to an app and adds the rollback of what it contributes
    /** The first contribution of each module, and the first one that belongs to no module, adds one closure to the
        module-load transaction (see ImplicitModuleTransaction::add()), which undoes all contributions of the module
        to the app if its load fails.

        A module that is not the one being loaded on this thread gets no closure: the transaction is the one of another
        module, whose failure does not undo what this module contributes.  This is the module of a deferred
        registration that runs, or of a pending app that is registered, while another module is loaded.  If the load
        of the module itself fails meanwhile, the closure of its pending registration undoes it (see
        addPendingRegistrant()).

        Dynamic apps are registered at runtime, outside any module-load transaction, and are removed explicitly with
        deregisterDynamicApp(): no closure is added for them, as it would never be drained.

        The catalog lock is held

        @param name the name of the app; an app that is not registered is ignored
        @param owner the module of the registration (see registrationOwner())
    */
    private:internal static addContributor(string name, *hash<string, string> owner) {
        if (!appcache{name} || appcache{name}.dynamic) {
            return;
        }
        string path = owner.firstKey() ?? "";
        if (app_contributors{name}{path}) {
            return;
        }
        # the closure is for this registration of the app only, not for a later one of the same name
        int serial = app_serials{name};
        if (path == "" || path == get_module_context_path()) {
            ImplicitModuleTransaction::add(sub () {
                DataProviderActionCatalog::rollbackContributor(name, serial, path);
            });
        }
        # after the closure is added, so that no module is recorded without its rollback; if the closure cannot be
        # added, the app stays registered without this contributor
        app_contributors{name}{path} = True;
    }

    #! Records that a module contributes an action to an app (see addContributor()); the catalog lock is held
    private:internal static addActionContributor(hash<DataProviderActionInfo> action, *hash<string, string> owner) {
        # the action that the framework adds belongs to the app: it has the owners of the app
        if (action.action == AbstractDataProvider::GenericApiCallActionName) {
            return;
        }
        DataProviderActionCatalog::addContributor(action.app, owner);
        if (!owner.firstKey().val() && !appcache{action.app}.dynamic) {
            unowned_actions{action.app}{action.action} = True;
        }
    }

    #! Removes what a module contributed to an app if an exception occurs during the module's initialization
    /** The app stays as long as another module contributes to it, or a registration that belongs to no module; without
        any, it is deregistered with all its actions.  If it stays, what the module alone registered is removed: its
        actions and its pending registrations.

        @param name the name of the app
        @param serial the registration of the app that the module contributed to
        @param path the path of the module; empty for the registrations that belong to no module
    */
    private:internal static rollbackContributor(string name, int serial, string path) {
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());

        DataProviderActionCatalog::waitForPublication(name);
        if (app_serials{name} !== serial || !app_contributors{name}{path}) {
            return;
        }
        remove app_contributors{name}{path};
        if (!app_contributors{name}) {
            DataProviderActionCatalog::deregisterAppIntern(name);
            # not in deregisterAppIntern(): it stays if the app waits for its next start (see removeDynamicAppIntern())
            remove app_programs{name};
            return;
        }

        ++catalog_revision;
        # the actions that only this module registered
        if (path == "") {
            foreach string action in (keys unowned_actions{name}) {
                if (!actionmodmap{name}{action}) {
                    DataProviderActionCatalog::removeAction(name, action);
                }
            }
            remove unowned_actions{name};
        } else {
            foreach string action in (keys actionmodmap{name}) {
                if (!exists actionmodmap{name}{action}{path}) {
                    continue;
                }
                remove actionmodmap{name}{action}{path};
                if (actionmodmap{name}{action}) {
                    continue;
                }
                remove actionmodmap{name}{action};
                if (!unowned_actions{name}{action} && action != AbstractDataProvider::GenericApiCallActionName) {
                    DataProviderActionCatalog::removeAction(name, action);
                }
            }
            if (!actionmodmap{name}) {
                remove actionmodmap{name};
            }
            DataProviderActionCatalog::endSelfRefusal(name, path);
            DataProviderActionCatalog::removeAppProgram(name, path);
            if (*string module_name = remove appmodmap{name}{path}) {
                if (!appmodmap{name}) {
                    remove appmodmap{name};
                } else if (inlist(module_name, appmodmap{name}.values())) {
                    # another file of a module with this name still registers the app
                    module_name = NOTHING;
                }
                if (module_name) {
                    DataProviderActionCatalog::removeExternalIoModuleAppFor(name, module_name);
                }
            }
        }
        DataProviderActionCatalog::removePendingActionsOf(name, path);
        # the pending registrations of the module that ran already and failed: the actions are not expected any more,
        # unless another module registered them for later again; the failures stay (see reportInitializationFailure())
        foreach string action in (keys expected_initialization_map{name}) {
            if (path != "" && action != "" && initialization_failure_map{name}{action}.module_context === path
                && !app_actionmap{name}{action} && !initactionmap{name}{action}) {
                DataProviderActionCatalog::clearSuccessfulInitializationState(name, action, True);
            }
        }
        if (lazyactionmap{name}) {
            DataProviderActionCatalog::keepUntilUnlocked(lazyactionmap{name});
            list<hash<auto>> keep = select lazyactionmap{name}, ($1.module_context ?? "") != path;
            if (keep) {
                lazyactionmap{name} = keep;
            } else {
                remove lazyactionmap{name};
            }
        }
    }

    #! Removes one action of an app that stays registered; the catalog lock is held
    /** What is removed is released when the lock is released (see keepUntilUnlocked())
    */
    private:internal static removeAction(string app, string action) {
        # the action is removed as a whole: a stop of the thread is raised after it
        defer_thread_cancel(\DataProviderActionCatalog::removeActionIntern(), app, action);
    }

    #! Removes an action; see removeAction(). Runs with the cancellation of the thread deferred
    private:internal static removeActionIntern(string app, string action) {
        *hash<DataProviderActionInfo> info = remove app_actionmap{app}{action};
        if (!info) {
            return;
        }
        DataProviderActionCatalog::keepUntilUnlocked(info);
        DataProviderActionCatalog::keepUntilUnlocked(remove top_actionmap{app + "/" + action});
        DataProviderActionCatalog::setOptionsGeneration(app, action, False);
        DataProviderActionCatalog::keepUntilUnlocked(remove completed_registrations{app}{action});
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_output_type_callbacks{app}{action});
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_options_callbacks{app}{action});
        remove resolve_output_types{app}{action};
        if (!resolve_output_types{app}) {
            remove resolve_output_types{app};
        }
        remove lazy_action_regs{app}{action};
        if (!lazy_action_regs{app}) {
            remove lazy_action_regs{app};
        }
        remove actionmodmap{app}{action};
        remove unowned_actions{app}{action};
        DataProviderActionCatalog::clearSuccessfulInitializationState(app, action);
        DataProviderActionCatalog::removeSchemeActions(appcache{app}.scheme, app, action);
        # if no remaining action of the app has the same action code, the app does not have the capability any more
        if (*string cap_flag = ActionCodeFlagMap{info.action_code}) {
            if (!(map True, app_actionmap{app}.iterator(), $1.action_code == info.action_code)) {
                appcache{app}{cap_flag} = False;
            }
        }
    }

    #! Deregisters an app and all its actions if an exception occurs during the other module's initialization
    private:internal static *bool deregisterAppIntern(string name) {
        DataProviderActionCatalog::waitForPublication(name);
        bool had_state = exists appcache{name} || exists app_actionmap{name}
            || exists initactionmap{name} || exists lazyactionmap{name}
            || exists initialization_failure_map{name}
            || exists expected_initialization_map{name}
            || exists resolve_output_types{name} || exists appmodmap{name}
            || exists actionmodmap{name}
            || exists pending_generic_api_call_apps{name};
        # what is removed is released when lck is released (see keepUntilUnlocked())
        *hash<DataProviderAppInfo> app = remove appcache{name};
        DataProviderActionCatalog::keepUntilUnlocked(app);
        # capture the app's actions BEFORE dropping the map entry; the top_actionmap cleanup must
        # iterate the captured actions. Previously app_actionmap{name} was removed first and then
        # iterated (now empty) to clean top_actionmap, so every action - and the entire option /
        # data-type graph it holds - was leaked permanently in the static top_actionmap on each
        # deregistration (unbounded growth under app/connection churn)
        *hash<string, hash<DataProviderActionInfo>> actions = remove app_actionmap{name};
        DataProviderActionCatalog::keepUntilUnlocked(actions);
        DataProviderActionCatalog::keepUntilUnlocked(remove initactionmap{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove lazyactionmap{name});
        remove lazy_action_regs{name};
        remove app_serials{name};
        DataProviderActionCatalog::keepUntilUnlocked(remove initialization_failure_map{name});
        remove output_type_retry{name};
        remove expected_initialization_map{name};
        remove unregistered_init_map{name};
        remove resolve_output_types{name};
        # what is removed is released when lck is released (see keepUntilUnlocked())
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_output_type_callbacks{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove resolved_options_callbacks{name});
        DataProviderActionCatalog::keepUntilUnlocked(remove completed_registrations{name});
        DataProviderActionCatalog::removeOptionsGenerations(name);
        DataProviderActionCatalog::removeExternalIoModuleApp(name);
        remove self_refused_apps{name};
        remove app_sandbox_state{name};
        remove appmodmap{name};
        remove actionmodmap{name};
        remove app_contributors{name};
        remove unowned_actions{name};
        remove pending_generic_api_call_apps{name};
        remove stopped_generic_api_call_apps{name};
        if (actions) {
            foreach hash<DataProviderActionInfo> daction in (actions.values()) {
                DataProviderActionCatalog::keepUntilUnlocked(remove top_actionmap{name + "/" + daction.action});
            }
        }
        if (had_state) {
            ++catalog_revision;
        }
        if (!app) {
            return;
        }

        DataProviderActionCatalog::removeSchemeActions(app.scheme, name);

        return True;
    }

    #! Removes one action of an app, or all of them, from the actions of a scheme; the catalog lock is held
    /** Other apps can have the same scheme: their actions stay
    */
    private:internal static removeSchemeActions(*string scheme, string app, *string action) {
        if (!scheme || !smap{scheme}) {
            return;
        }
        # the list replaced is released when lck is released (see keepUntilUnlocked())
        DataProviderActionCatalog::keepUntilUnlocked(smap{scheme});
        smap{scheme} = map $1, smap{scheme}, $1.app != app || (exists action && $1.action != action);
        if (!smap{scheme}) {
            remove smap{scheme};
        }
    }

    #! Returns the module that a pending app is attributed to (qore#8245)
    /** The module that the caller's registration belongs to (see registrationModulePath()), or the module path that
        the caller gives: the attribution decides the owner of the app (getModulePathsForApp(), the presentation
        contributions of the module) and, for an app with uncontrolled external I/O, the module that is marked as
        uncontrolled, so only code that no sandbox governs and that has no restrictions may name a module other than
        its own

        @param app the app, for the error
        @param module_context the module path that the caller gives, if any; an empty one names no module

        @return the module of the registration; see registrationOwner()

        @throw DATA-PROVIDER-REGISTRATION-DENIED restricted code, or code that a sandbox governs, names a module that
        is not its own
    */
    private:internal static *hash<string, string> checkModuleContext(string app, *string module_context) {
        *hash<string, string> owner = DataProviderActionCatalog::registrationOwner();
        *string own = owner.firstKey();
        # compared with the type: an empty path equals @ref nothing otherwise
        if (!exists module_context || module_context === own) {
            return owner;
        }
        if (module_context != own
            && (SandboxManager::isSandboxed() || DataProviderSandboxState::isSandboxRestricted())) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("code that is restricted or that a sandbox governs "
                "cannot attribute application %y to module %y, which is not the module of its registration (%y)",
                app, module_context, own);
        }
        # an empty path: the app belongs to no module, also when it is initialized while a module is being loaded
        return {module_context: module_context.val()
            ? DataProviderActionCatalog::getModuleNameForPath(module_context)
            : ""};
    }

    #! Returns the technical owner path for a provider registration
    /** Registrations made while a module is being loaded belong to that module, which
        \c get_module_context_path() reports.

        Deferred initialization closures (see registerPendingApp() and registerPendingAppAction())
        run when the app is first used and therefore normally outside any module load; the owning
        module path is then taken from \c _mod_init_ctx, which doInit() sets to the path captured
        when the pending registration was made.

        Such a closure can load further modules, and everything a module registers while its own
        initializer runs belongs to it, not to the module whose deferred initialization triggered
        the load.  A nested load is exactly the case where the live module load context differs
        from the one in effect when the deferred initialization started, so that captured context -
        and not merely the presence of a live context - decides here; a deferred initialization
        driven from inside an unrelated module's load must still attribute the closure's own
        registrations to the module that registered them.

        @return the active module path, the deferred initializer path, or
        @ref NOTHING outside a module-owned registration
    */
    private:internal static *string registrationModulePath() {
        *string path = get_module_context_path();
        if (exists _mod_init_ctx && path == _mod_init_load_ctx) {
            return _mod_init_ctx;
        }
        return path ?? _mod_init_ctx;
    }

    #! Returns the module that a registration belongs to: a hash of its path to its name
    /** The path is the one of registrationModulePath().  The name is the one that the module loader has for this
        module: the name of the module being loaded, or, in a deferred initialization, the name that was recorded with
        the path.  It is the module name of the classes of the module, which the checks for sandboxed callers go by.
        The name of the file can be another one: the file of a compiled module can have the module API in its name
        (\c \<module\>-api-\<version\>.qmod), and a module can have a second compiled form without an optional module
        (\c \<module\>.without-\<name\>.qmod).

        @return a hash with one key; the key and the name are empty if the registration was given to no module
        explicitly (see registerPendingApp()); @ref nothing if it belongs to no module otherwise
    */
    private:internal static *hash<string, string> registrationOwner() {
        *string path = DataProviderActionCatalog::registrationModulePath();
        if (!path.val()) {
            # an empty path was given to registerPendingApp() to name no module: it is kept for what the initialization
            # registers for later, so that no module being loaded then takes it
            return exists path ? {"": ""} : NOTHING;
        }
        # as registrationModulePath() decides
        *string load_ctx = get_module_context_path();
        *string name = exists load_ctx && !(exists _mod_init_ctx && load_ctx == _mod_init_load_ctx)
            ? get_module_context_name()
            : _mod_init_owner;
        return {path: name.val() ? name : DataProviderActionCatalog::getModuleNameForPath(path)};
    }

    #! Makes the framework-injected generic API action part of every app owner's presentation catalog
    private:internal static setGenericApiCallActionOwners(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        # A dynamically registered app has no module owner.  Qore lvalues are
        # NOTHING until assigned, so normalize that valid state to an empty
        # typed hash before assigning it to the non-null action-owner map.
        hash<string, string> owners = appmodmap{app} ?? {};
        actionmodmap{app}{AbstractDataProvider::GenericApiCallActionName}
            = owners;
    }

    #! Clears retained failure and pending-declaration state after the same identity succeeds
    /** @param app the application name
        @param action the action name, if any
        @param keep_failure keeps the failure retained for the action: a failure retained again replaces it, so that
        a retry that fails the same way changes no catalog revision (see recordDeferredFailure())
    */
    private:internal static clearSuccessfulInitializationState(string app,
            *string action, bool keep_failure = False) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        string failure_key = action ?? "";
        bool changed;
        if (!exists action) {
            remove unregistered_init_map{app};
        }
        if (exists expected_initialization_map{app}{failure_key}) {
            remove expected_initialization_map{app}{failure_key};
            if (!expected_initialization_map{app}) {
                remove expected_initialization_map{app};
            }
            changed = True;
        }
        if (!keep_failure && exists initialization_failure_map{app}{failure_key}) {
            DataProviderActionCatalog::keepUntilUnlocked(remove initialization_failure_map{app}{failure_key});
            if (!initialization_failure_map{app}) {
                remove initialization_failure_map{app};
            }
            changed = True;
        }
        # the retry state belongs to the failure that is retained
        if (exists action) {
            remove output_type_retry{app}{action};
            if (!output_type_retry{app}) {
                remove output_type_retry{app};
            }
        } else {
            remove output_type_retry{app};
        }
        if (!changed) {
            return;
        }
        ++catalog_revision;
    }

    #! Returns the name of the module that owns a registration
    /** Like registrationModulePath(): the module being loaded, or, in a deferred initialization that loads no
        other module, the module that registered it, if it was recorded (see registerLazyAppActions())
    */
    private:internal static *string registrationModuleName() {
        if (exists _mod_init_name && get_module_context_path() == _mod_init_load_ctx) {
            return _mod_init_name;
        }
        return get_module_context_name() ?? _mod_init_name;
    }

    #! Returns the applications in a pending registration map and those whose deferred initialization is running
    /** The running ones are read after the map: a thread adds an application to them before it takes the
        application's registrations from the map, so an application whose registrations have just been taken is
        returned while they run, and the caller waits for them in initPending()
    */
    private:internal static list<string> getInitApps(hash<auto> pending) {
        list<string> rv = (keys pending) ?? ();
        rv += (keys init_owners) ?? ();
        return rv;
    }

    #! Runs every pending app registration, then every pending action registration, then every lazy registration
    private:internal static initAllPending() {
        foreach string app in (DataProviderActionCatalog::getInitApps(initmap)) {
            DataProviderActionCatalog::initPending(app, InitPendingApp);
        }
        # all pending actions are initialized to ensure that the supports_* flags are set
        foreach string app in (DataProviderActionCatalog::getInitApps(initactionmap)) {
            DataProviderActionCatalog::initPending(app, InitPendingActions);
        }
        DataProviderActionCatalog::initAllLazyActions();
    }

    #! Runs the lazy action registrations of every application
    private:internal static initAllLazyActions() {
        foreach string app in (DataProviderActionCatalog::getInitApps(lazyactionmap)) {
            DataProviderActionCatalog::initPending(app, InitLazyActions);
        }
    }

    #! Runs the pending app registrations whose names match, and the pending and lazy actions of matching apps
    /** @param match called with the app's name and, for a registered app, its description
    */
    private:internal static initMatchingApps(code<bool(string, *string)> match) {
        foreach string app in (DataProviderActionCatalog::getInitApps(initmap)) {
            # a pending app has no description yet
            if (match(app)) {
                DataProviderActionCatalog::initPending(app, InitPendingApp);
            }
        }
        foreach string app in (DataProviderActionCatalog::getInitApps(initactionmap)
                + DataProviderActionCatalog::getInitApps(lazyactionmap)) {
            *hash<DataProviderAppInfo> info = appcache{app};
            if (info && match(app, info.desc)) {
                DataProviderActionCatalog::initPending(app, InitPendingActions | InitLazyActions);
            }
        }
    }

    #! Runs the lazy action registrations of the applications in the scope of a discovery generation
    /** Does nothing if the generation is not open; the caller then raises the error
    */
    private:internal static initDiscoveryLazyActions(DataProviderDiscoverySession session) {
        *hash<string, bool> scope;
        {
            DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
            *hash<DataProviderDiscoveryStateInfo> state = discovery_map{session.getGeneration().toString()};
            if (!state || state.session !== session) {
                return;
            }
            scope = state.app_scope;
        }
        foreach string app in (DataProviderActionCatalog::getInitApps(lazyactionmap)) {
            if (!scope || scope{app}) {
                # a discovery is not complete without what has to wait: the caller gets the error
                DataProviderActionCatalog::initPending(app, InitLazyActions | InitNamed);
            }
        }
    }

    #! Initializes the deferred registrations of an app; for one app, only one thread does so at a time
    /** @param app the app
        @param what what to initialize: a combination of @ref InitPendingApp, @ref InitPendingActions or
        @ref InitPendingAction, and @ref InitLazyActions
        @param action the action for @ref InitPendingAction

        A thread reading the app while another thread initializes it waits until the initialization has ended, so
        that it reads the app with everything the initialization registers, and not a part of it; see enterInit()
        for the cases in which it does not wait.

        A thread that holds the catalog lock runs nothing: what it would run registers through the catalog, which
        it cannot lock again.  It reads what has been registered so far.

        Each pending registration runs once, and an exception it raises is retained as an initialization failure (see
        doInit()); lazy registrations run as doLazyInit() describes.

        A reader that may publish what it builds (see mayPublishBuiltValue()) runs the registrations on its own
        thread, as the module would have run them when it was loaded; for such a reader outside a module load (no
        savepoint open on its thread, see ImplicitModuleTransaction::hasOpenSavepoint()), and for the catalog worker,
        what they register leaves no rollback closure on the thread, so that its death with an exception does not
        remove it (qore#9062).  A reader that may not, as a sandboxed reader or a reader whose
        creations record restrictions (qore#8804), runs only those made by such code, of which there are none, as
        they run when they are made (see registerLazyAppActions()): what a registration that trusted code made
        creates, which every reader of the catalog shares afterwards, would keep the reader's sandbox, including its
        interrupts (an object created while serving sandboxed code keeps that code's sandbox), and the module's own
        resources would be denied to it.  The catalog worker runs those for it: a thread of the %DataProvider Program
        that no sandbox governs, started by the first sandboxed reader that needs it (see initLazyWorker()).  The
        reader waits for the worker; an interrupt or limit of the reader ends only its wait, and registrations that
        have started run to their end for every reader; those that have not stay pending if no reader waits for them.
        While another reader has a job for the app, or another thread initializes it, the reader waits for that on its
        own thread, without a worker, and then looks again at what is pending (see waitForAppJob() and waitForInit()).

        Such a thread that is loading a module is refused with \c DATA-PROVIDER-LAZY-INIT-ERROR when trusted
        registrations are pending (since %DataProvider 3.14 also a thread whose creations record restrictions,
        which ran them itself before): it cannot run them itself, and it cannot wait for the worker, because a
        registration can load a module, and the module that this thread is loading cannot be loaded by another thread
        until this thread has loaded it, whose wait the module loader does not see, so the threads would wait for
        each other for ever.  Without a worker, as after the worker was stopped at the end of the process, such a
        reader is refused as well.  The registrations stay pending for the next reader.

        @throw DATA-PROVIDER-LAZY-INIT-ERROR a reader that may not publish what it builds needs a trusted registration
        and is loading a module, or there is no worker
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the worker ended before it ran the registrations
    */
    private:internal static initPending(string app, int what, *string action) {
        # nothing to do when nothing is pending and no thread is initializing the app
        if (!DataProviderActionCatalog::isInitPending(app, what, action) || lck.lockOwner()) {
            return;
        }
        DataProviderActionCatalog::checkFork();
        int filter = RunAll;
        # a reader that may not publish what it builds, as a sandboxed or restricted reader, runs no registration that
        # trusted code made: the catalog worker does (see initPending())
        if (!DataProviderActionCatalog::mayPublishBuiltValue()) {
            hash<auto> job;
            job.app = app;
            job.what = what;
            if (exists action) {
                job.action = action;
            }
            # decided again after each wait; a job of this reader is the last step, as it has run what is pending then
            while (DataProviderActionCatalog::hasTrustedPending(app, what, action)) {
                if (get_module_context_path()) {
                    throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("the deferred registrations of application %y "
                        "have not run, and a thread that may not run them (a thread that a sandbox governs, or whose "
                        "creations record restrictions) cannot wait for them while it is loading a module", app);
                }
                DataProviderActionCatalog::checkSchemaLockFree(job);
                # no worker is used for a wait that this thread can do itself: for the job of another reader, and for
                # another thread that initializes the app
                if (DataProviderActionCatalog::waitForAppJob(app, \job)
                        || DataProviderActionCatalog::waitForInit(app)) {
                    continue;
                }
                # another reader queued a job for the app meanwhile
                if (DataProviderActionCatalog::runOnWorker(job) === OtherAppJob) {
                    continue;
                }
                break;
            }
            filter = RunGoverned;
        }
        # the registrations that trusted code made are the host's: outside a module load (no savepoint open on the
        # thread), their rollback closures could only run when the thread ends with an exception, which would remove
        # them for the whole process; they are kept (qore#9062).  A reader that may not publish what it builds (also
        # one restricted from process control) runs none of them: the catalog worker does, outside a module load.  The
        # scope ends when the object is released, also with a cancellation or interrupt pending.
        *object scope;
        if (filter == RunAll && !ImplicitModuleTransaction::hasOpenSavepoint()) {
            if (!Priv::rb) {
                Priv::rb = new ImplicitModuleTransaction();
            }
            scope = new Priv::RegistrationScope(Priv::rb);
        }
        DataProviderActionCatalog::runPending(app, what, action, filter);
        delete scope;
    }

    #! Initializes a pending app, if it is not registered, for a registration of its actions
    /** The registration of an action needs only that its app is registered.  When it is, the caller does not wait for
        another thread that initializes the app: the caller can be the code that this thread waits for, such as a
        module that starts each of its apps once, also when the app's connection scheme is looked up first, and that
        registers the app and then its actions.  An action that another thread registers meanwhile for the app can
        therefore be registered before the one with the same name that the app's initialization registers; if they
        differ, the later one is refused: the initialization stops there, is not run again, and is reported by
        getInitializationFailures(), and a list of actions that it registers in one call is refused as a whole.
    */
    private:internal static initPendingForRegistration(string app) {
        if (!appcache{app}) {
            DataProviderActionCatalog::initPending(app, InitPendingApp | InitNamed);
        }
    }

    #! Runs the deferred registrations of an app that a filter selects, in their order: the pending app, the lazy
    #! actions, the pending actions
    private:internal static runPending(string app, int what, *string action, int filter) {
        bool named = exists action || (what & InitNamed);
        # what is left out is recorded until the outermost read of this thread ends; see leaveOut()
        bool outermost = !exists Priv::_left_out;
        if (outermost) {
            Priv::_left_out = {};
        }
        on_exit if (outermost) {
            Priv::_left_out = NOTHING;
        }
        if (what & InitPendingApp) {
            DataProviderActionCatalog::runGated(app, InitPendingApp, NOTHING, filter, named);
        }
        # the app has to wait for a publication: its actions, each of which would run its registration again, wait too
        # or needs a job that no thread could run
        if (initmap{app}.left_out && (DataProviderActionCatalog::isWaitRefused()
                || DataProviderActionCatalog::isLeftOut(initmap{app}))) {
            return;
        }
        if (what & InitLazyActions) {
            DataProviderActionCatalog::runGated(app, InitLazyActions, NOTHING, filter, named);
        }
        if (what & (InitPendingActions | InitPendingAction)) {
            DataProviderActionCatalog::runGated(app, what & (InitPendingActions | InitPendingAction), action, filter,
                named);
        }
    }

    #! Returns @ref True if a deferred registration that trusted code made is pending for what the caller needs
    private:internal static bool hasTrustedPending(string app, int what, *string action) {
        # as in isInitPending()
        if (awaited_apps{app}) {
            what &= InitPendingApp;
        }
        if ((what & InitPendingApp) && initmap{app} && !initmap{app}.governed) {
            return True;
        }
        if ((what & InitLazyActions) && (map 1, lazyactionmap{app}, !$1.governed)) {
            return True;
        }
        if ((what & InitPendingActions) && (map 1, initactionmap{app}.iterator(), !$1.governed)) {
            return True;
        }
        if ((what & InitPendingAction) && exists action && initactionmap{app}{action}
                && !initactionmap{app}{action}.governed) {
            return True;
        }
        # another thread initializes the app: the reader waits for it, or the worker, if it started after the job was
        # queued
        return DataProviderActionCatalog::isInitRunning(app, what, action);
    }

    #! Returns @ref True if a filter of runGated() selects a registration
    private:internal static bool selects(int filter, hash<auto> h) {
        if (DataProviderActionCatalog::isHeld(h)) {
            return False;
        }
        return filter == RunAll || ((filter == RunGoverned) == (h.governed ?? False));
    }

    #! Runs deferred registrations of an app as the thread that initializes it; see initPending()
    /** @param app the app
        @param what what is run
        @param action the action, for @ref InitPendingAction
        @param filter the registrations that are run
        @param named the caller asked for one app or action; see @ref InitNamed
    */
    private:internal static runGated(string app, int what, *string action, int filter, bool named) {
        if (!DataProviderActionCatalog::isInitPending(app, what, action)) {
            return;
        }
        bool guest = False;
        *Counter done = DataProviderActionCatalog::enterInit(app, what, \guest);
        # ending the initialization cannot fail
        on_exit if (done) {
            DataProviderActionCatalog::exitInit(app, done);
        }
        # set if this thread runs what is pending while another thread initializes the app; see init_guests
        on_exit if (guest) {
            DataProviderActionCatalog::exitInitGuest(app);
        }
        # the cycle check of a lazy value that the initialization reads (see readLazyValue()); exitInit() removes it
        if (done) {
            DataProviderActionCatalog::pushFrame("a:" + app);
        }
        if (what & InitPendingApp) {
            if (initmap{app} && DataProviderActionCatalog::selects(filter, initmap{app})) {
                if (*hash<auto> h = remove initmap{app}) {
                    DataProviderActionCatalog::doInit(h, False, named);
                }
            }
        }
        if (what & InitPendingActions) {
            foreach string act in (keys initactionmap{app}) {
                if (*hash<auto> h = DataProviderActionCatalog::takePendingAction(app, act, filter)) {
                    DataProviderActionCatalog::doInit(h, False, named);
                }
            }
            DataProviderActionCatalog::removeEmptyPendingActions(app);
        } else if (what & InitPendingAction) {
            if (*hash<auto> h = DataProviderActionCatalog::takePendingAction(app, action, filter)) {
                DataProviderActionCatalog::doInit(h);
                DataProviderActionCatalog::removeEmptyPendingActions(app);
            }
        }
        if (what & InitLazyActions) {
            list<hash<auto>> lazy = ();
            list<hash<auto>> keep = ();
            foreach hash<auto> h in (lazyactionmap{app}) {
                if (DataProviderActionCatalog::selects(filter, h)) {
                    lazy += h;
                } else {
                    keep += h;
                }
            }
            if (lazy) {
                if (keep) {
                    lazyactionmap{app} = keep;
                } else {
                    remove lazyactionmap{app};
                }
                # kept with the initialization, so that the child of a fork() can run them again
                if (done) {
                    init_owners{app}.running = lazy;
                }
                # the registrations not run yet are restored if one of them is interrupted
                int next = 0;
                on_exit if (next < lazy.size()) {
                    DataProviderActionCatalog::restoreLazy(lazy[next..]);
                }
                while (next < lazy.size()) {
                    hash<auto> h = lazy[next];
                    ++next;
                    DataProviderActionCatalog::doLazyInit(h, named);
                }
            }
        }
    }

    #! Reads a lazy value that was not built when the read started; see getLazyValue()
    /** The read is recorded for the cycle check of the waits for the initialization of apps: a thread that builds the
        value can wait for an app that another thread initializes, whose initialization reads the value, and the two
        threads would wait for each other, the one in LazySharedValue::get(), the other in the catalog (see
        enterInit())

        @throw SHARED-INIT-CYCLE the thread building the value waits, directly or through others, for this thread, or
        this thread builds the value and needs it through the initialization of an app that it started since
    */
    private:internal static auto readLazyValue(string key, LazySharedValue v) {
        DataProviderActionCatalog::checkFork();
        # this thread builds the value, and needs it again through the initialization of an app that it started
        # since: the cycle runs through the app, which another order of the same reads initializes before the value
        if (*list<string> own = Priv::_lazy_frames) {
            *int start = DataProviderActionCatalog::lastIndex(own, "v:" + key);
            if (exists start && (select own[(start + 1)..], $1 =~ /^a:/)) {
                throw "SHARED-INIT-CYCLE", sprintf("lazy value %s cannot be read: it is needed, through the "
                    "initialization of an app, by its own builder", key);
            }
        }
        string tkey = gettid().toString();
        list<string> frames;
        {
            AutoLock al(init_lck);
            if (DataProviderActionCatalog::waitReaches(DataProviderActionCatalog::valueReaders(key, gettid()),
                    gettid())) {
                throw "SHARED-INIT-CYCLE", sprintf("lazy value %s cannot be read: the thread that builds it waits, "
                    "directly or through others, for the initialization of an app that this thread runs", key);
            }
            frames = (value_reads{tkey} ?? ()) + key;
            value_reads{tkey} = frames;
        }
        # removing the read takes no lock and cannot fail, however the read ends
        on_exit {
            pop frames;
            if (frames) {
                value_reads{tkey} = frames;
            } else {
                remove value_reads{tkey};
            }
            DataProviderActionCatalog::popFrame("v:" + key);
        }
        DataProviderActionCatalog::pushFrame("v:" + key);
        return v.get();
    }

    #! Records a lazy value that this thread reads, or an app that it initializes, in its own frames
    private:internal static pushFrame(string frame) {
        if (Priv::_lazy_frames) {
            push Priv::_lazy_frames, frame;
        } else {
            Priv::_lazy_frames = (frame,);
        }
    }

    #! Removes the last frame of this thread that is the given one; raises no exception
    /** The frame is searched for with the cancellation of the thread deferred: the search is a loop, which a stop of
        the thread that is pending would end, and the frame left behind would make every later read of the same value
        on this thread raise \c SHARED-INIT-CYCLE (qore#9682); the stop stays pending
    */
    private:internal static popFrame(string frame) {
        try {
            *int i = defer_thread_cancel(\DataProviderActionCatalog::lastIndex(), Priv::_lazy_frames, frame);
            if (exists i) {
                splice Priv::_lazy_frames, i, 1;
            }
        } catch (hash<ExceptionInfo> ex) {
            # STACK-LIMIT-EXCEEDED: a frame left behind can only make a later read of the same value raise
            # SHARED-INIT-CYCLE on this thread, and keep the ID of an unfinished job below, for whose end a later
            # request of this thread then waits
        }
        # no other thread waits for what this one ran: its next read has nothing to do with an unfinished job
        if (!Priv::_lazy_frames && !Priv::_static_init_running && !Priv::_in_job) {
            remove Priv::_host_job;
        }
    }

    #! Returns the last index of the string in the list, or @ref NOTHING
    private:internal static *int lastIndex(*list<string> l, string s) {
        for (int i = l.size() - 1; i >= 0; --i) {
            if (l[i] == s) {
                return i;
            }
        }
    }

    #! Returns the threads other than the given one that read the given lazy value; init_lck is held
    private:internal static list<int> valueReaders(string key, int tid) {
        string tkey = tid.toString();
        return map $1.key.toInt(), value_reads.pairIterator(), $1.key != tkey && inlist(key, $1.value);
    }

    #! Has the catalog worker run the static initializers of the data provider module for code that may not run them
    #! on its own thread, and waits for it
    /** For DataProvider::checkStaticInit() only; not for direct use.  The static initializers
        (DataProvider::registerStaticInitializer()) are the code of the modules that registered them, which create
        process-wide state, such as the module's pools and the apps that they register, that every later caller uses;
        run on the thread of a caller that may not publish what it builds (a caller that a sandbox governs, also a
        trusted (governed) one, or that may not change a process-wide registry: see
        DataProviderSandboxState::mayRegisterShared(), which fails closed), what they create would record that
        caller's sandbox, whose interrupts and limits would then reach every later caller, and their registrations
        would be refused (qore#8831).  Such a caller has the catalog worker, which no sandbox governs, run them
        (DataProvider::checkStaticInit() on the worker) while it waits; an interrupt or limit of the caller ends only
        its wait.  A caller that may publish what it builds, and the worker for the job that it was given, run them on
        their own thread, so this method returns @ref False for them.

        Such a caller on a thread that runs the initializers already (an initializer that calls code that a sandbox
        governs, which checks static initialization again) leaves the initializers registered meanwhile for the next
        check: the worker would wait for that thread, which waits for the worker.  Such a caller that is loading a
        module is refused, as for the catalog's deferred registrations (see initPending()): the initializers can load
        modules, and the module that this thread is loading cannot be loaded by another thread until this thread has
        loaded it.  As before, an initializer must not wait for another thread that checks static initialization:
        that thread waits until the initializers have run.

        A catalog worker or a host thread that runs a job for a thread that runs the initializers (see runOnWorker())
        leaves those registered meanwhile to the next check as well: that thread holds the lock of the initializers and
        waits for it.  So does any other thread that the one that runs the initializers waits for, directly or through
        others (qore#10132).  A thread that is to run them itself is recorded as waiting for their lock, so that the
        cycle checks follow this wait too (see waitReaches()); the caller removes the record.

        A thread that holds the catalog's lock (in the publisher of publishQualifiedDiscovery()) waits for no other
        thread here: the thread that runs the initializers, also a catalog worker, needs that lock for what they
        register.  It runs them itself if it may and no other thread runs them; otherwise they are left to the other
        thread or to the next check.

        @param no_wait set to @ref True if the caller holds the catalog's lock, so that it must not wait for a thread
        that runs the initializers

        @return @ref False if the caller runs the initializers itself, @ref True if it leaves them to another thread

        @throw DATA-PROVIDER-LAZY-INIT-ERROR the caller is loading a module, or there is no catalog worker
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it ran the initializers

        @since %DataProvider 3.21
    */
    static bool runStaticInitOnWorker(reference<bool> no_wait) {
        no_wait = lck.lockOwner();
        bool own_job = DataProviderActionCatalog::takeOwnJob("static_init");
        # the thread that waits for this catalog worker or host thread runs the initializers (see runOnWorker())
        if (Priv::_host_static_init) {
            return True;
        }
        if (own_job || DataProviderActionCatalog::mayPublishBuiltValue()) {
            # it only tries to take the lock of the initializers when holding the catalog lock or loading a module
            if (no_wait || get_module_context_path()) {
                no_wait = True;
                return False;
            }
            # a cancellation is delivered after the wait, as with the wait itself (see checkStaticInit())
            return !defer_thread_cancel(bool sub () {
                # the child of a fork() has none of the waits of the parent's threads
                DataProviderActionCatalog::checkFork();
                return DataProviderActionCatalog::enterStaticInitWait(gettid());
            });
        }
        # this thread runs the initializers: the worker would wait for it
        if (Priv::_static_init_running) {
            return True;
        }
        if (get_module_context_path()) {
            throw "DATA-PROVIDER-LAZY-INIT-ERROR", "the static initializers of the data provider module have not run, "
                "and a thread that may not run them and that is loading a module cannot wait for them";
        }
        # the worker needs the lock that this thread holds
        if (no_wait) {
            return True;
        }
        DataProviderActionCatalog::checkFork();
        DataProviderActionCatalog::runOnWorker({"static_init": True});
        return True;
    }

    #! Waits for an active static-initializer run to finish on the caller's own thread, if the caller may wait
    /** For DataProvider::checkStaticInit() only; not for direct use.  Returns @ref True if the caller waited for
        \a run to finish, or @ref False if it returned immediately without waiting for one of:
        - the runner itself, or a thread running a job for it (\c _static_init_running, \c _host_static_init)
        - a thread that is loading a module (get_module_context_path())
        - a thread holding the catalog lock or a schema lock (DataProvider::holdsSchemaLock())
        - a catalog worker or a host thread running a job for one (isLazyWorker())
        - a thread that others can wait for: one initializing an app or reading a lazy value
        - a thread whose wait would close a cycle (enterStaticInitWaitLocked())
    */
    static bool waitStaticInitRun(hash<auto> run) {
        int tid = gettid();
        if (run.tid == tid || Priv::_static_init_running || Priv::_host_static_init) {
            return False;
        }
        if (get_module_context_path() || lck.lockOwner() || DataProvider::holdsSchemaLock()
                || DataProviderActionCatalog::isLazyWorker()) {
            return False;
        }
        string tkey = tid.toString();
        on_exit remove Priv::StaticInitRun::waits{tkey};
        bool should_wait = defer_thread_cancel(bool sub () {
            # checkFork() takes init_lck when recovering after fork(), so it must run before init_lck is locked
            DataProviderActionCatalog::checkFork();
            AutoLock al(init_lck);
            if (run.fork_gen != get_fork_generation()) {
                return False;
            }
            if (value_reads{tkey}) {
                return False;
            }
            foreach hash<auto> info in (init_owners.iterator()) {
                if (info.tid == tid) {
                    return False;
                }
            }
            return DataProviderActionCatalog::enterStaticInitWaitLocked(tid);
        });
        if (!should_wait) {
            return False;
        }
        # interruptible by cancellation and sandbox limits, without defer_thread_cancel
        run.done.waitForZero();
        return True;
    }

    #! Returns @ref True if the current thread is a catalog worker, or a host thread that runs a job for one
    /** Also in the code of others that the worker calls: a thread that may run what trusted code registered is one that
        may publish what it builds (mayPublishBuiltValue()), which such code may not if a sandbox governs it or its
        parse options restrict it, on a worker as anywhere else (qore#8407, qore#8970)
    */
    private:internal static bool isLazyWorker() {
        int fork_gen = get_fork_generation();
        return Priv::_host_worker === fork_gen
            || (lazy_worker_fork_gen == fork_gen && (lazy_workers{gettid().toString()} ?? False));
    }

    #! Runs a job on the catalog worker and waits for it, starting the worker if needed
    /** An interrupt or limit of the reader ends its wait, and leaves nothing behind; a worker that has started the job
        runs it to its end, so that the registration it runs ends for every reader.  A job that runs deferred
        registrations and that no reader waits for any more is not started (see claimJob())

        Deferred registrations of an app have one job at a time: if another reader has one, nothing is queued, and the
        caller waits for that job, unless \c own_job is set (see waitForAppJob())

        A reader on the worker's own thread (code that may not publish what it builds, called by a registration or a
        callback that the worker runs) does not queue the job, which could wait for this worker: a host
        thread, started for this job only, runs it as a worker does.  The host thread waits for nothing that this
        thread, which waits for it, initializes or builds: the wait is recorded as the one for a worker, so that the
        cycle checks follow it (see waitReaches()) (qore#6947, qore#8970).  The job of a reader that a worker waits
        for, directly or through others, is run in the same way: a refusal would end a pending registration that needs
        the job for good (qore#10132).  So is a job that was withdrawn from the workers, as none of them could run it
        (see settleBlockedJobs())

        The host thread is not ended with the wait of the reader: it runs the job to its end, as a worker does.  A
        reader has at most one host thread: if a job of an earlier wait still runs on one, the reader first waits for
        the end of that job, and an interrupt or limit ends this wait as well (see waitForHostJob()).  This holds while
        the thread runs the same job, initialization or read of a lazy value, the outermost one: what the thread does
        afterwards, or another thread that gets its TID, does not wait for that job

        A reader that holds the lock of a schema object (in a type build of a REST schema, see
        DataProvider::holdsSchemaLock()) is refused: the worker can need that lock, for the publication of the output
        types or the actions that the job registers, and would wait for the reader, which waits for the worker, and
        every later job would wait behind it (qore#6947)

        @param job the job

        @return the result of the job; the keys attempted for output types; @ref OtherAppJob if another reader has a
        job for the app, so that nothing was run or queued for this one

        @throw DATA-PROVIDER-LAZY-INIT-ERROR the worker needed for this job could not be started, or this thread holds
        the lock of a schema object
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the worker was stopped before it ran the job
        @throw SHARED-INIT-CYCLE an earlier job of this reader, whose wait has ended, still runs on a host thread and
        waits, directly or through others, for this thread; what the reader needs stays pending, and the reader can
        ask again when that job has ended
    */
    private:internal static auto runOnWorker(hash<auto> job) {
        DataProviderActionCatalog::checkSchemaLockFree(job);
        string tkey = gettid().toString();
        string id;
        int worker_ends;
        {
            AutoLock al(lazy_worker_lck);
            id = (++lazy_job_seq).toString();
            worker_ends = lazy_worker_end_count;
        }
        # removing the entries takes no lock and cannot fail, however the wait ends: the wait of a sandboxed reader
        # ends when its sandbox is interrupted, and then this thread cannot take a lock; the wait is removed before
        # the result, and finishJob() removes a result that it stores after the wait was removed, so that no result
        # is left behind
        on_exit {
            remove init_waits{tkey};
            remove lazy_job_waiting{id};
            # the job was withdrawn from the workers, and no host thread runs it: nobody else ends it
            if (lazy_job_results{id}.withdrawn) {
                defer_thread_cancel(\DataProviderActionCatalog::endWithdrawnJob(), id);
            }
            remove lazy_job_results{id};
        }
        # the wait for the worker is registered before the job is queued, so that a worker, which can read an app
        # that this thread initializes, sees it in its cycle check (see initWaitCycle())
        bool on_host_thread;
        # set when the job was withdrawn from the workers: a host thread runs it, so this happens once at most
        bool withdrawn;
        # set where an error says that no thread could run the job; see runRegistration()
        bool no_worker;
        on_error if (no_worker && ($1.err === "DATA-PROVIDER-LAZY-INIT-ERROR"
                || $1.err === "DATA-PROVIDER-LAZY-WORKER-STOPPED")) {
            Priv::_no_worker = $1.err;
        }
        hash<auto> result;
        while (True) {
            on_host_thread = withdrawn || DataProviderActionCatalog::isLazyWorker();
            *string unfinished;
            # no worker takes the job for a host thread: that wait is recorded when the thread is known (see
            # startHostThread())
            {
                AutoLock al(init_lck);
                # a worker that waits already, directly or through others, for this thread would never run the job, and
                # it can be the only one: a host thread runs it, as for a worker (qore#7712, qore#10132)
                if (!on_host_thread) {
                    on_host_thread = DataProviderActionCatalog::lazyWorkerWaitsFor(gettid());
                }
                if (!on_host_thread) {
                    init_waits{tkey} = LazyWorkerKey + id;
                } else if (unfinished = DataProviderActionCatalog::getHostJob()) {
                    # checked and recorded in one step: a job that starts to wait for this thread later finds this wait
                    DataProviderActionCatalog::checkHostJobCycle(unfinished, gettid(), job);
                    init_waits{tkey} = LazyWorkerKey + unfinished;
%ifdef QoreDebug
                    init_wait_cond.broadcast();
%endif
                }
            }
            if (unfinished) {
                DataProviderActionCatalog::waitForHostJob(unfinished);
                # decided again: the workers can have ended their waits meanwhile
                remove init_waits{tkey};
                continue;
            }
%ifdef QoreDebug
            if (!on_host_thread) {
                DataProviderActionCatalog::runWorkerJobHook("queue", job.app);
            }
%endif
            {
                AutoLock al(lazy_worker_lck);
                no_worker = True;
                on_success no_worker = False;
                # output types that another job attempts already are not attempted again: the reader waits for that job;
                # in the child of a fork(), the parent's jobs attempt none
                DataProviderActionCatalog::resetLazyWorkerAfterFork();
                # no thread is started for a withdrawn job after the exit hook stopped the workers
                if (withdrawn && lazy_worker_shutdown) {
                    hash<ExceptionInfo> stopped = DataProviderActionCatalog::stoppedError(job);
                    throw stopped.err, stopped.desc;
                }
                # one job for an app: the reader waits for the other one, unless it must not (see waitForAppJob())
                if (job.what && !job.own_job && !withdrawn && exists lazy_app_jobs{job.app}) {
                    return OtherAppJob;
                }
                if (job.output_keys) {
                    # a withdrawn job has kept its own
                    job.output_keys = map $1, job.output_keys, (lazy_output_types{$1} ?? id) == id;
                    # nothing attempted by this job: the reader waits for the others
                    if (!job.output_keys) {
                        return ();
                    }
                }
                if (!on_host_thread && !DataProviderActionCatalog::startLazyWorker(job)) {
                    throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("%s cannot be initialized on a thread that may not "
                        "publish what it builds (a thread that a sandbox governs, whose creations record restrictions "
                        "or that may not change a process-wide registry): the catalog worker %s",
                        DataProviderActionCatalog::describeJob(job),
                        lazy_worker_shutdown ? "has been stopped" : "is not available");
                }
                # a hash of any values: the job given can be narrowed to the type of its values
                hash<auto> queued;
                queued.id = id;
                queued += job;
                # tell the thread that runs the job if this one, which waits for it, runs the static initializers,
                # itself or through others (qore#10036)
                queued.static_init_running = Priv::_static_init_running || Priv::_host_static_init;
                # nothing is recorded if the thread cannot start; it ends the job with this lock (see finishJob())
                if (on_host_thread) {
                    DataProviderActionCatalog::startHostThread(queued, tkey);
                    # the withdrawal of the job, if it was in the queue before; the thread stores its result next
                    remove lazy_job_results{id};
                }
                lazy_job_waiting{id} = gettid();
                if (job.what && !exists lazy_app_jobs{job.app}) {
                    lazy_app_jobs{job.app} = id;
                }
                if (job.output_keys) {
                    map lazy_output_types{$1} = id, job.output_keys;
                    lazy_output_type_jobs{id} = job.output_keys;
                }
                if (!on_host_thread) {
                    lazy_job_worker_ends{id} = 0;
%ifdef QoreDebug
                    # before a worker can take the job, which it does without this lock
                    ++lazy_jobs_submitted;
                    lazy_queue_cond.broadcast();
%endif
                    lazy_jobs.push(queued);
                    ++lazy_pending;
                }
                worker_ends = lazy_worker_end_count - worker_ends;
            }
            # a worker that ended, or could not register, after the wait was recorded and before the job was queued did
            # not find the job; deferred, as the jobs of other readers are handled too: a stop of this thread is raised
            # in its wait below
            if (worker_ends && !on_host_thread) {
                defer_thread_cancel(\DataProviderActionCatalog::settleBlockedJobs(), False);
            }
            {
                AutoLock al(lazy_worker_lck);
                # an interrupt or limit of the reader ends its wait; a worker that started the job runs it to its end
                while (!exists lazy_job_results{id}) {
                    lazy_job_cond.wait(lazy_worker_lck);
                }
                result = lazy_job_results{id};
            }
            if (!result.withdrawn) {
                break;
            }
            # the ID stays: a thread that waits for the keys of this job waits for this thread, which was recorded for
            # the job when it was withdrawn and can wait for an earlier job above, and then for the host thread
            withdrawn = True;
        }
        # the worker delivered the changes that it made, or queued their delivery (see deliverCatalogChanges())
        if (result.error) {
            no_worker = result.no_worker ?? False;
            throw result.error.err, result.error.desc, result.error.arg;
        }
        # an output-type job returns the keys that it attempted (see resolveOutputTypesOnWorker())
        if (job.output_types) {
            return job.output_keys;
        }
        return result.value;
    }

    #! Refuses a reader that holds the lock of a schema object, which a job of the catalog worker can need
    /** @throw DATA-PROVIDER-LAZY-INIT-ERROR this thread holds the lock of a schema object
    */
    private:internal static checkSchemaLockFree(hash<auto> job) {
        if (DataProvider::holdsSchemaLock()) {
            throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("%s cannot be initialized on a thread that may not "
                "publish what it builds in a type build of a schema: the catalog worker can need the lock of the "
                "schema, which this thread holds", DataProviderActionCatalog::describeJob(job));
        }
    }

    #! Waits for the job of another reader that runs deferred registrations of the app, if there is one
    /** The caller then looks again for what it needs, and does not get an error of the job, which belongs to its
        reader.  An interrupt or limit of this reader ends only its wait

        @param app the app
        @param job the job of this reader: \c own_job is set if there is a job that this thread must not wait for, as
        that job waits, directly or through others, for this thread, or needs a worker that does; the job of this
        reader is then queued beside it, as each of the two can be the only one that ends

        @return @ref True if the thread waited
    */
    private:internal static bool waitForAppJob(string app, reference<hash<auto>> job) {
        remove job.own_job;
        string tkey = gettid().toString();
        *string id;
        {
            AutoLock al(lazy_worker_lck);
            DataProviderActionCatalog::resetLazyWorkerAfterFork();
            id = lazy_app_jobs{app};
        }
        if (!id) {
            return False;
        }
        # removing the entries takes no lock and cannot fail, however the wait ends (see runOnWorker())
        on_exit {
            remove init_waits{tkey};
            remove lazy_job_joined{tkey};
        }
        # the wait is registered for the cycle check of the waits, as in waitForKeyJobs()
        {
            AutoLock al(init_lck);
            if (DataProviderActionCatalog::jobWaitsFor(id, gettid(), lazy_app_jobs{app} === id)) {
                job.own_job = True;
                return False;
            }
            init_waits{tkey} = LazyWorkerKey + id;
%ifdef QoreDebug
            init_wait_cond.broadcast();
%endif
        }
        AutoLock al(lazy_worker_lck);
        DataProviderActionCatalog::resetLazyWorkerAfterFork();
        if (lazy_app_jobs{app} === id) {
            # a worker that takes the job runs it for this reader, also if its own one is gone (see claimJob())
            lazy_job_joined{tkey} = id;
%ifdef QoreDebug
            lazy_queue_cond.broadcast();
%endif
            while (lazy_app_jobs{app} === id) {
                lazy_job_cond.wait(lazy_worker_lck);
            }
        }
        return True;
    }

    #! Waits while another thread initializes the app, on the reader's own thread
    /** As enterInit(), but this thread initializes nothing afterwards

        @return @ref True if the thread waited; @ref False if no other thread initializes the app, or if that thread
        waits, directly or through others, for this one
    */
    private:internal static bool waitForInit(string app) {
        int tid = gettid();
        string tkey = tid.toString();
        *Counter wait_for;
        # removing the entry cannot fail; set before the wait is recorded, so that no entry can stay
        on_exit if (wait_for) {
            remove init_waits{tkey};
        }
        {
            AutoLock al(init_lck);
            *hash<auto> owner = init_owners{app};
            if (!owner || owner.tid == tid || DataProviderActionCatalog::initWaitCycle(app, tid)) {
                return False;
            }
            wait_for = owner.done;
            init_waits{tkey} = app;
%ifdef QoreDebug
            init_wait_cond.broadcast();
%endif
        }
        wait_for.waitForZero();
        return True;
    }

    #! Returns the job of this reader that a host thread runs, if it has not ended; see @ref lazy_host_jobs
    /** In the child of a fork() there is none: the threads of the parent do not run there
    */
    private:internal static *string getHostJob() {
        *string id = Priv::_host_job;
        if (id && lazy_host_jobs{id} && lazy_worker_fork_gen == get_fork_generation()) {
            return id;
        }
    }

    #! Raises an error if the unfinished job of this reader on a host thread waits for this thread; init_lck is held
    /** The wait for the end of that job would not end, and a further host thread for each such call would have no bound

        @param id the unfinished job
        @param tid the current thread
        @param job the new job, for the error message

        @throw SHARED-INIT-CYCLE the unfinished job waits, directly or through others, for this thread
    */
    private:internal static checkHostJobCycle(string id, int tid, hash<auto> job) {
        *int runner = lazy_job_running{id};
        # the thread is removed after the job has ended (see endJob())
        if (exists runner && DataProviderActionCatalog::waitReaches((runner,), tid)) {
            throw "SHARED-INIT-CYCLE", sprintf("%s cannot be initialized now: an earlier job of this reader, whose "
                "wait was ended, still runs and waits, directly or through others, for this thread",
                DataProviderActionCatalog::describeJob(job));
        }
    }

    #! Waits until the job of a reader on a host thread has ended; the caller recorded the wait, and removes it
    /** An interrupt or limit of the reader ends only its wait

        @param id the job
    */
    private:internal static waitForHostJob(string id) {
        AutoLock al(lazy_worker_lck);
        while (lazy_host_jobs{id}) {
            lazy_job_cond.wait(lazy_worker_lck);
        }
    }

    #! Describes a job of the catalog worker for an error message
    private:internal static string describeJob(hash<auto> job) {
        if (job.deliver) {
            return "the delivery of catalog changes";
        }
        if (job.output_types) {
            return sprintf("the %s of actions %y", job.options_only ? "options" : "output types", job.output_keys);
        }
        if (job.static_init) {
            return "the static initialization of the data provider module";
        }
        if (job.dynamic_options) {
            return sprintf("the dynamic options of action %s/%s", job.app, job.action);
        }
        return sprintf("the actions of application %y", job.app);
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Waits until a number of jobs have been queued for the catalog worker since the process started
    /** For tests of the readers that wait for the worker (debug builds only): a test makes the worker run a job that
        blocks, and then knows when another reader's job is queued behind it

        @param count the number of jobs queued since the process started to wait for
        @param timeout_ms the most to wait, in milliseconds

        @return @ref True if the number was reached, @ref False if the time ran out

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static bool waitForLazyInitsQueued(int count, timeout timeout_ms) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot wait for the catalog worker from a context with restricted process "
                "control";
        }
        # test hooks are for trusted test code only
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        AutoLock al(lazy_worker_lck);
        while (lazy_jobs_submitted < count) {
            if (lazy_queue_cond.wait(lazy_worker_lck, timeout_ms)) {
                return lazy_jobs_submitted >= count;
            }
        }
        return True;
    }

    #! Sets the bound of the bytes that a copy of a failure as plain data keeps (debug builds only)
    /** For tests of the bound (see DataProviderSandboxState::PlainDataMaxBytes): a test reaches a small bound with
        small values

        @param max_bytes the bound, or @ref nothing for the default

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static setPlainDataMaxBytes(*int max_bytes) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot change the bound of the catalog's failure copies from a context with "
                "restricted process control";
        }
        # test hooks are for trusted test code only
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        PlainDataCopy::test_max_bytes = max_bytes;
    }

    #! Replaces the clock that the retries of failed output-type and options callbacks are measured by (debug builds
    #! only)
    /** For tests of the retry of the catalog worker (see @ref dataprovider_deferred_output_types): a test advances the
        time without waiting

        @param clock a call that returns the time in microseconds, or @ref nothing for the monotonic clock

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static setOutputTypeRetryClock(*code clock) {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot change the clock of the catalog's retries from a context with "
                "restricted process control";
        }
        # test hooks are for trusted test code only
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        retry_clock = clock;
    }

    #! Waits until a thread waits for the initialization of an app (debug builds only)
    /** For tests of the cycles of waits: a test knows that a thread waits for an app that another thread initializes

        @param tid the thread
        @param app the app; an empty string for the lock of the static initializers
        @param timeout_ms the most to wait, in milliseconds

        @return @ref True if the thread waits for the app, @ref False if the time ran out

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static bool waitForInitWait(int tid, string app, timeout timeout_ms) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot wait for the catalog's initializations from a context with restricted "
                "process control";
        }
        # test hooks are for trusted test code only
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        string tkey = tid.toString();
        AutoLock al(init_lck);
        code waits = bool sub () {
            return app == "" ? (Priv::StaticInitRun::waits{tkey} ?? False) : (init_waits{tkey} == app);
        };
        while (!waits()) {
            if (init_wait_cond.wait(init_lck, timeout_ms)) {
                return waits();
            }
        }
        return True;
    }

    #! Waits until a thread waits for the end of its earlier job on a host thread (debug builds only)
    /** For tests of a reader that ended its wait for a job and asks again (see runOnWorker())

        @param tid the thread
        @param timeout_ms the most to wait, in milliseconds

        @return @ref True if the thread waits for the end of its earlier job, @ref False if the time ran out

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static bool waitForHostJobWait(int tid, timeout timeout_ms) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        string tkey = tid.toString();
        code waits = bool sub () {
            *string wait = init_waits{tkey};
            if (!wait || !wait.equalPartial(LazyWorkerKey)) {
                return False;
            }
            string id = wait.substr(LazyWorkerKey.size());
            # the wait for the job itself is recorded in the same way, but has a reader that waits for the result
            return lazy_host_jobs{id} && !lazy_job_waiting{id};
        };
        AutoLock al(init_lck);
        while (!waits()) {
            if (init_wait_cond.wait(init_lck, timeout_ms)) {
                return waits();
            }
        }
        return True;
    }

    #! Waits until a reader waits for the job of another reader for the same app (debug builds only)
    /** For tests of the readers of an app for which a job is queued or runs (see waitForAppJob())

        @param tid the thread of the reader
        @param timeout_ms the most to wait, in milliseconds

        @return @ref True if the thread waits for the job of another reader, @ref False if the time ran out

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static bool waitForAppJobWait(int tid, timeout timeout_ms) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        string tkey = tid.toString();
        AutoLock al(lazy_worker_lck);
        while (!lazy_job_joined{tkey}) {
            if (lazy_queue_cond.wait(lazy_worker_lck, timeout_ms)) {
                return exists lazy_job_joined{tkey};
            }
        }
        return True;
    }

    #! Returns the number of host threads started since the process started (debug builds only)
    /** @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static int getHostThreadsStarted() [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        return lazy_host_threads_started;
    }

    #! Sets the most catalog workers that run at once, from 1 to @ref MaxLazyWorkers (debug builds only)
    /** For tests that need every worker busy: the workers running already are not stopped

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
        @throw DATA-PROVIDER-LAZY-WORKER-ERROR the number is out of range
    */
    static setMaxLazyWorkers(int count) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("set the catalog workers of DataProviderActionCatalog");
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the catalog workers from a context with restricted process control";
        }
        if (count < 1 || count > MaxLazyWorkers) {
            throw "DATA-PROVIDER-LAZY-WORKER-ERROR", sprintf("the number of catalog workers must be from 1 to %d; got %d",
                MaxLazyWorkers, count);
        }
        AutoLock al(lazy_worker_lck);
        max_lazy_workers = count;
    }

    #! Waits until readers have waited a number of times for output types that another job attempts (debug builds
    #! only)
    /** For tests of the readers that a sandbox governs and that need an output type that a job of the catalog worker
        attempts already (see resolveOutputTypes())

        @param count the number of waits since the process started to wait for
        @param timeout_ms the most to wait, in milliseconds

        @return @ref True if the number was reached, @ref False if the time ran out

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static bool waitForOutputTypeWaits(int count, timeout timeout_ms) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot wait for the catalog worker from a context with restricted process "
                "control";
        }
        # test hooks are for trusted test code only
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        AutoLock al(lazy_worker_lck);
        while (lazy_output_type_waits < count) {
            if (lazy_queue_cond.wait(lazy_worker_lck, timeout_ms)) {
                return lazy_output_type_waits >= count;
            }
        }
        return True;
    }

    #! Returns the number of waits of readers for output types that another job attempts, since the process started
    #! (debug builds only)
    static int getOutputTypeWaits() [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read the catalog worker wait count from a context with restricted "
                "process control";
        }
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        return lazy_output_type_waits;
    }

    #! Returns the number of jobs queued for the catalog worker since the process started (debug builds only)
    static int getLazyInitsQueued() [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read the catalog worker queue count from a context with restricted "
                "process control";
        }
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        return lazy_jobs_submitted;
    }

    #! Returns the TIDs of the catalog workers running (debug builds only)
    static list<int> getLazyWorkers() [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read the catalog worker thread IDs from a context with restricted "
                "process control";
        }
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the catalog's test hooks";
        }
        AutoLock al(lazy_worker_lck);
        return map $1.toInt(), keys lazy_workers;
    }
    #! @endcond
%endif

    #! Creates the capability that starts the catalog worker, and the exit hook that stops it
    /** Called when the module is loaded, in the context of the code loading it: the capability starts the worker in a
        thread that no sandbox governs, also when a sandboxed reader needs it first, and no worker runs until one
        does.  The capability can only be created by code that no sandbox governs, also through a policy barrier, and
        that may use the \c UNCONTROLLED_API domain (the module calls the method by name, so that it can be loaded by
        any Program): from the module path, the module is initialized with no sandbox provenance, also when sandboxed
        code loads it first, and has a worker; when it is loaded first by code restricted with
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", or by path by code that a restricting sandbox
        governs, there is no worker, and every deferred registration runs when it is registered, as before registrations
        were deferred.  Neither is there one when code that its parse options restrict in any functional domain loads
        the module from outside the module path: the capability refuses a callback of a module that has the restrictions
        of such code.  A thread that a trusted sandbox governs, which the capability allows, does not become a worker
        (registerLazyWorker()).  The code of a worker or a host thread may therefore publish what it builds
        (mayPublishBuiltValue()), unless its sandbox cannot be determined; the job that it was given it runs itself in
        any case (see takeOwnJob()).

        @return the capability, or @ref NOTHING if there is no worker
    */
    private:internal static *code initLazyWorker() {
        try {
            code start = call_static_method("SandboxManager", "createSystemThreadCall",
                \DataProviderActionCatalog::lazyWorkerMain());
            register_exit_hook(\DataProviderActionCatalog::stopLazyWorker());
            return start;
        } catch (hash<ExceptionInfo> ex) {
            # no worker: sandboxed readers are refused trusted registrations
        }
    }

    #! Creates the capability that starts a host thread for a job of code that a sandbox governs on a worker's thread
    /** See runOnWorker() (qore#6947)
    */
    private:internal static *code initTrustedDeferredHost() {
        try {
            return call_static_method("SandboxManager", "createSystemThreadCall",
                \DataProviderActionCatalog::trustedDeferredHostMain());
        } catch (hash<ExceptionInfo> ex) {
            # no host-thread capability available
        }
    }

    #! Starts a host thread that runs a job for this thread, a catalog worker; lazy_worker_lck is held
    /** The wait of this thread is recorded when the thread that it waits for is known, and before that thread gets the
        job: another thread sees no wait for a job that no thread runs, which would be one for any worker (see
        waitReaches()), and the host thread, which checks its own waits, finds this one.  No check for a cycle is needed
        here, as the host thread waits for nothing yet

        The thread is not ended with the wait of this thread, and this thread gets no other one until the job has ended
        (see runOnWorker())

        @param job the job
        @param wait_key the key of the wait of this thread in @ref init_waits; the caller removes it

        @throw DATA-PROVIDER-LAZY-INIT-ERROR the thread could not start; no job and no wait is recorded
    */
    private:internal static startHostThread(hash<auto> job, string wait_key) {
        # what the host thread takes over from the thread that waits for it
        job.frames = Priv::_lazy_frames;
        AutoLock al(trusted_deferred_host_lck);
        int fork_gen = get_fork_generation();
        if (trusted_deferred_host_fork_gen != fork_gen) {
            trusted_deferred_host_jobs = {};
            # replaced, not reused: host threads of the parent may have been waiting on it when the process
            # was copied, and a condition variable whose waiters do not exist in the child can lose its
            # wakeups (see resetLazyWorkerAfterFork())
            trusted_deferred_host_cond = new Condition();
            trusted_deferred_host_fork_gen = fork_gen;
        }
        *code start = trusted_deferred_host_start;
%ifdef QoreDebug
        if (dbg_trusted_deferred_host_start_override) {
            start = dbg_trusted_deferred_host_start_override;
        }
%endif
        if (!start) {
            throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("%s cannot be initialized: no thread that no sandbox "
                "governs is available for it", DataProviderActionCatalog::describeJob(job));
        }
        # the job is bound to the exact TID that start() returns under the lock; if start() fails, no job is recorded,
        # and no other thread can take it (qore#6947)
        string id = job.id;
        string wait = LazyWorkerKey + id;
        int tid;
        try {
            tid = start();
        } catch (hash<ExceptionInfo> ex) {
            throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("%s cannot be initialized: the thread that no sandbox "
                "governs could not start (%s: %s)", DataProviderActionCatalog::describeJob(job), ex.err, ex.desc);
        }
        # no lock is taken here: an interrupt of the sandbox would be raised there, and the host thread would wait for
        # its job; the thread that runs the job is recorded before the wait, which leads to it
%ifdef QoreDebug
        ++lazy_host_threads_started;
%endif
        lazy_host_jobs{id} = True;
        Priv::_host_job = id;
        lazy_job_running{id} = tid;
        init_waits{wait_key} = wait;
        trusted_deferred_host_jobs{tid.toString()} = job;
        trusted_deferred_host_cond.broadcast();
    }

    #! Runs one job of a catalog worker on a host thread with no sandbox on its call stack; see startHostThread()
    private:internal static trustedDeferredHostMain() {
        int tid = gettid();
        # with the cancellation of the thread deferred, as the worker that waits for the job is released below
        hash<auto> job = defer_thread_cancel(hash<auto> sub () {
            string key = tid.toString();
            AutoLock al(trusted_deferred_host_lck);
            while (!exists trusted_deferred_host_jobs{key}) {
                trusted_deferred_host_cond.wait(trusted_deferred_host_lck);
            }
            return remove trusted_deferred_host_jobs{key};
        });
        # the worker is released however the job ends; it recorded this thread for the job (see startHostThread())
        hash<auto> result = {"error": DataProviderActionCatalog::stoppedError(job)};
        on_exit DataProviderActionCatalog::endJob(job.id, result, True);
        Priv::_host_worker = get_fork_generation();
        Priv::_lazy_frames = job.frames;
        # an empty hash is a result
        *hash<auto> rv = DataProviderActionCatalog::runJob(job);
        if (exists rv) {
            result = rv;
        }
    }

    #! Records the thread that runs a job
    private:internal static startJob(string id, int tid) {
        AutoLock al(init_lck);
        lazy_job_running{id} = tid;
    }

    #! Claims a job that a catalog worker took from the queue, and records the worker that runs it
    /** In one call, which runs with the cancellation of the thread deferred: a job that was claimed and has no thread
        would never end.  The two locks are not held together

        @param job the job
        @param tid the worker

        @return @ref False if the job was withdrawn from the workers (see settleBlockedJobs()), or if it runs deferred
        registrations and no reader waits for it any more, neither its own nor another one of the app (see
        waitForAppJob()): it is not run here, and there is nothing to end; the registrations stay pending
    */
    private:internal static bool claimJob(hash<auto> job, int tid) {
        string id = job.id;
        {
            AutoLock al(lazy_worker_lck);
            if (remove lazy_jobs_withdrawn{id}) {
                return False;
            }
            remove lazy_job_worker_ends{id};
            if (job.what && !lazy_job_waiting{id} && !(map True, lazy_job_joined.iterator(), $1 == id)) {
                --lazy_pending;
                DataProviderActionCatalog::releaseJobKeys(id);
                return False;
            }
        }
        DataProviderActionCatalog::startJob(id, tid);
        return True;
    }

    #! Delivers the result of a job, and then removes the thread that ran it; never throws
    /** In this order: a thread that finds no thread for a job whose keys are still attempted knows that none has taken
        it (see jobWaitsFor())

        @param id the job
        @param result the result for its reader
        @param host @ref True for a job of a host thread, which was never in the queue of the workers
    */
    private:internal static endJob(string id, hash<auto> result, *bool host) {
        on_exit remove lazy_job_running{id};
        DataProviderActionCatalog::finishJob(id, result, host);
    }

    #! Returns @ref True if the caller is the job of the given kind that the current thread was started or taken for
    /** A catalog worker or a host thread runs the job that it was given itself, also when it cannot be determined
        whether a sandbox governs the thread, and so mayPublishBuiltValue() fails closed: otherwise it would leave the
        job to a further thread, which would do the same, without an end.  The values that it builds are still not
        published then.

        The mark is set immediately before the method that does the job is called (see runJob(), and lazyWorkerMain()
        for a delivery), and that method takes it first, before it calls any other code: code that the job calls, which
        a sandbox can govern, never finds it
    */
    private:internal static bool takeOwnJob(string kind) {
        if (Priv::_own_job !== kind) {
            return False;
        }
        remove Priv::_own_job;
        return True;
    }

    #! Runs a job on the current thread, a catalog worker or a host thread that runs it for one
    /** The reader is code that may not publish what it builds, as sandboxed code is: it gets the failure, which the
        code of the job (host code) raised, with its error, description and argument as plain data, as every later
        reader of a retained failure that no sandbox governs does; its location, call stack and chained exception are
        not kept, and the original is released without ending the worker (see runForFailure()) (qore#9682)

        @return the result for the reader of the job, or @ref NOTHING if a stop of this thread (the host cancelled or
        interrupted it) ended the job
    */
    private:internal static *hash<auto> runJob(hash<auto> job) {
        hash<auto> result = {};
        remove Priv::_no_worker;
        *hash<ExceptionInfo> failure = DataProviderActionCatalog::runForFailure(sub () {
            # each method takes the mark of its job (see takeOwnJob()); a method that has nothing to do can leave it
            on_exit remove Priv::_own_job;
            # for this job only: the next one of a worker can have a reader that does not run the initializers
            *bool prev_static_init = Priv::_host_static_init;
            Priv::_host_static_init = job.static_init_running;
            on_exit Priv::_host_static_init = prev_static_init;
            # so is an unfinished job that the code of this one leaves on a host thread; a delivery before it can have
            # left one as well
            Priv::_in_job = True;
            remove Priv::_host_job;
            on_exit {
                remove Priv::_in_job;
                remove Priv::_host_job;
            }
            if (job.output_types) {
                Priv::_own_job = "output_types";
                # a callback that failed is attempted again if its retry is due (see resolveOutputTypes())
                DataProviderActionCatalog::resolveOutputTypes(NOTHING, NOTHING, False, True, job.output_keys,
                    job.options_only ?? False);
            } else if (job.static_init) {
                Priv::_own_job = "static_init";
                # on the worker, the initializers run on this thread (see runStaticInitOnWorker())
                DataProvider::checkStaticInit();
            } else if (job.dynamic_options) {
                # the attempt of another job can have moved the time of the next one after the reader queued this job:
                # nothing is attempted, and the reader reads the failure that is retained now
                if (!DataProviderActionCatalog::isOptionsAttemptDue(job.app, job.action)) {
                    result = {"value": ()};
                    return;
                }
                Priv::_own_job = "dynamic_options";
                # the worker builds and publishes the options, and its reader gets them
                result = {"value": DataProviderActionCatalog::checkAppActionOptions(job.app, job.action)};
            } else {
                DataProviderActionCatalog::runPending(job.app, job.what, job.action, RunTrusted);
            }
        });
        if (!failure) {
            return result;
        }
        # a stop of this thread is not the reader's: it gets the error of a job that the worker did not run to its end,
        # not the worker's stop, which code that handles a stop of its own would take for one
        if (DataProviderActionCatalog::isWorkerStop(failure)) {
            return;
        }
        # a registration that the reader runs can then be run again too
        return {"error": failure, "no_worker": Priv::_no_worker === failure.err};
    }

%ifdef QoreDebug
    #! Test hook: overrides the starter of the host threads that run the jobs of code that a sandbox governs on a
    #! worker's thread; pass @ref nothing to restore (DEBUG builds only; qore#6947)
    /** @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static dbgSetTrustedDeferredHostStart(*code c) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        AutoLock al(trusted_deferred_host_lck);
        dbg_trusted_deferred_host_start_override = c;
    }

    #! Test hooks of the reservations of a publication; pass @ref nothing to remove them (DEBUG builds only; qore#6947)
    /** @param wait_hook called with the app by a thread that waits for the reservation of the app, after it released
        the catalog lock and before it waits; it runs in that thread, and an exception that it raises is ignored
        @param end_hook called by a thread that published for a registration, after its walk and before it takes the
        catalog lock again and ends its reservations, with the apps that it reserved and those of them that are still
        reserved; it runs in that thread, and an exception that it raises is ignored

        A thread reads the hooks with the catalog lock held, when it starts to wait or to publish.  For tests that
        order a writer in another thread against a publication without waiting for a time

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static dbgSetPublicationHooks(*code wait_hook, *code end_hook) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        # set with lck held, as they are read
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        dbg_publication_wait_hook = wait_hook;
        dbg_publication_end_hook = end_hook;
    }

    #! Test hook of the run of pending actions; pass @ref nothing to remove it (DEBUG builds only)
    /** @param hook called by the thread that runs the pending actions of an app, each time before it takes the catalog
        lock: with the app and the action to take that action, and with the app alone to remove the app's empty entry
        after the last action

        For tests that change the pending actions at that time, without waiting for a time

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static dbgSetPendingActionsHook(*code hook) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        dbg_pending_actions_hook = hook;
    }

    #! Runs the test hook of the run of pending actions (see dbgSetPendingActionsHook())
    private:internal static runPendingActionsHook(string app, *string action) {
        # read once: another thread can remove it
        *code hook = dbg_pending_actions_hook;
        if (hook) {
            call_function(hook, app, action);
        }
    }

    #! Test hook of a catalog worker that a stop ended; pass @ref nothing to remove it (DEBUG builds only; qore#9682)
    /** @param hook called by a catalog worker whose job a stop of its thread ended (see isWorkerStop()), after it
        released the reader of the job and before its thread ends; it runs in that thread with the cancellation of
        the thread deferred, and an exception that it raises is ignored

        For tests that order a reader that waited for the job against the end of the worker without waiting for a time

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static dbgSetWorkerStopHook(*code hook) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the catalog's test hooks from a context with restricted process "
                "control";
        }
        DataProviderActionCatalog::checkTestHookCaller();
        AutoLock al(lazy_worker_lck);
        dbg_worker_stop_hook = hook;
    }

    #! Test hook of a catalog worker that starts; pass @ref nothing to remove it (DEBUG builds only; qore#9682)
    /** @param hook called in the thread of a catalog worker that starts, before it takes the reservation of its start
        (see startLazyWorker()); it runs with the cancellation of the thread deferred, and an exception that it raises
        is ignored

        For tests that stop a worker before it is registered, as a host that cancels a new thread can

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static dbgSetWorkerStartHook(*code hook) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the catalog's test hooks from a context with restricted process "
                "control";
        }
        DataProviderActionCatalog::checkTestHookCaller();
        AutoLock al(lazy_worker_lck);
        dbg_worker_start_hook = hook;
    }

    #! Runs the test hook of a catalog worker that starts (see dbgSetWorkerStartHook()); never throws
    private:internal static runWorkerStartHook() {
        defer_thread_cancel(sub () {
            try {
                *code hook;
                {
                    AutoLock al(lazy_worker_lck);
                    hook = dbg_worker_start_hook;
                }
                if (hook) {
                    call_function(hook);
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        });
    }

    #! Test hooks of the jobs of the catalog workers; pass @ref nothing to remove them (DEBUG builds only)
    /** @param blocked_hook called by a thread that found jobs that no worker can run (see settleBlockedJobs()), before
        it settles them, without a lock held
        @param taken_hook called by a catalog worker with the app of the job, if it has one, after it took the job from
        the queue and before it claims it (see claimJob())
        @param queue_hook called by a reader with the app of its job, if it has one, after it decided that a worker is
        to run the job and before it queues it (see runOnWorker()), without a lock held

        They run with the cancellation of the thread deferred, and an exception that they raise is ignored

        For tests that order the steps of several threads without waiting for a time

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static dbgSetWorkerJobHooks(*code blocked_hook, *code taken_hook, *code queue_hook) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the catalog's test hooks from a context with restricted process "
                "control";
        }
        DataProviderActionCatalog::checkTestHookCaller();
        AutoLock al(lazy_worker_lck);
        dbg_blocked_jobs_hook = blocked_hook;
        dbg_job_taken_hook = taken_hook;
        dbg_job_queue_hook = queue_hook;
    }

    #! Runs a test hook of the jobs of the catalog workers (see dbgSetWorkerJobHooks()); never throws
    /** @param step the step: \c "blocked", \c "taken" or \c "queue"
        @param app the app of the job, if it has one
    */
    private:internal static runWorkerJobHook(string step, *string app) {
        defer_thread_cancel(sub () {
            try {
                *code hook;
                {
                    AutoLock al(lazy_worker_lck);
                    hook = {
                        "blocked": dbg_blocked_jobs_hook,
                        "taken": dbg_job_taken_hook,
                        "queue": dbg_job_queue_hook,
                    }{step};
                }
                if (hook) {
                    call_function_args(hook, step == "blocked" ? () : (app,));
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        });
    }

    #! Test hook of a delivery of catalog changes; pass @ref nothing to remove it (DEBUG builds only; qore#9682)
    /** @param hook called by a thread that delivers catalog changes to listeners (see deliverCatalogChanges()), after
        it marked the revision as delivered and before it reads the listeners to call, with the lock of the listeners
        held; it runs in that thread with the cancellation of the thread deferred, and an exception that it raises is
        ignored

        For tests that stop a delivery before it calls a listener, as a host that cancels the thread can

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL or is sandboxed
    */
    static dbgSetDeliveryMarkHook(*code hook) [dom=PROCESS_CONTROL] {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the catalog's test hooks from a context with restricted process "
                "control";
        }
        DataProviderActionCatalog::checkTestHookCaller();
        AutoLock al(listener_lck);
        dbg_delivery_mark_hook = hook;
    }

    #! Runs the test hook of a delivery of catalog changes (see dbgSetDeliveryMarkHook()), with the lock of the
    #! listeners held; never throws
    private:internal static runDeliveryMarkHook() {
        defer_thread_cancel(sub () {
            try {
                if (dbg_delivery_mark_hook) {
                    call_function(dbg_delivery_mark_hook);
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        });
    }

    #! Runs the test hook of a catalog worker that a stop ended (see dbgSetWorkerStopHook()); never throws
    private:internal static runWorkerStopHook() {
        defer_thread_cancel(sub () {
            try {
                *code hook;
                {
                    AutoLock al(lazy_worker_lck);
                    hook = dbg_worker_stop_hook;
                }
                if (hook) {
                    call_function(hook);
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        });
    }

    #! Test hook of the batch publication of output types; pass @ref nothing to remove it (DEBUG builds only;
    #! qore#6947)
    /** @param owner_hook called with the app and the owner of a group of an app batch (see
        DataProvider::DataProvider::deferPublishedObject()) by the thread that publishes the batch, before it takes the
        owner's lock with DataProvider::PublishedSchemaObject::runPublication(), without the catalog lock or any
        owner lock held; it runs in that thread, and an exception that it raises is ignored

        A thread reads the hook with the catalog lock held.  For tests that order a writer that holds the owner's lock
        in another thread against the publication without waiting for a time

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static dbgSetPublicationOwnerHook(*code owner_hook) [dom=PROCESS_CONTROL] {
        DataProviderActionCatalog::checkTestHookCaller();
        # set with lck held, as it is read
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        dbg_publication_owner_hook = owner_hook;
    }
%endif

    #! Runs a registration's initialization now, on this thread: for code that a sandbox governs, detached from it
    /** The initialization, which the caller registered and which therefore records no sandbox (see
        DataProviderSandboxState::checkRegistrationOf()), registers in the catalog values that every caller uses; for
        code that a trusted (governed) sandbox governs it runs in Qore::SandboxManager::callDetached(), so that what it
        creates does not record that sandbox, whose interrupts and limits would reach every later caller (qore#7745);
        it still runs governed by it
    */
    private:internal static runInitNow(code c) {
        if (DataProviderActionCatalog::isGoverned()) {
            SandboxManager::callDetached(c);
        } else {
            c();
        }
    }

    #! Returns @ref True if a deferred registration (a pending app or action, or a lazy action registration) of the
    #! calling code runs now, on the calling thread
    /** Without a catalog worker (see initLazyWorker()), and for code that a sandbox governs
    */
    private:internal static bool registersNow() {
        return !lazy_worker_start || DataProviderActionCatalog::isGoverned();
    }

    #! Refuses an initialization that cannot be checked for a deferred registration that runs as trusted code
    #! (qore#8245)
    /** The deferred registration of code that no sandbox governs and that has no restrictions runs as trusted code
        (see doInitIntern()), later or, without a catalog worker, now: an initialization that cannot be checked to the
        end is refused to the registrant (fails closed); what code restricted only by parse options created is accepted,
        as such restrictions refuse nothing without a sandbox.  Those of code that a sandbox governs are checked by
        DataProviderSandboxState::checkRegistrationOf()

        @throw DATA-PROVIDER-REGISTRATION-DENIED \a init cannot be checked
    */
    private:internal static checkTrustedInit(string what, string name, code init) {
        if (!DataProviderActionCatalog::isGoverned()) {
            DataProviderSandboxState::checkTrustedInitialization(what, name, init);
        }
    }

    #! Runs a pending app or action registration now, on this thread (see registersNow())
    /** As runInitNow(), with its error retained as an initialization failure (see doInit()); the registration was
        never pending, so a stop that ends it is raised to the registrant, and it is not restored
    */
    private:internal static runRegistrationNow(hash<auto> h) {
        h.own_load = DataProviderActionCatalog::isOwnLoad(h.module_context);
        DataProviderActionCatalog::runInitNow(sub () {
            DataProviderActionCatalog::doInit(h, True);
        });
    }

    #! Returns @ref True if a sandbox governs the current thread's code, also through a policy barrier
    /** Every decision the catalog makes on where code runs uses this: Qore::SandboxManager::isSandboxed() sees the
        sandbox of the code being served also under a policy barrier (Qore::SandboxManager::callWithSystemPolicy())
        or in a system-policy capability, which mask only the sandbox's filesystem and network policy, not its
        interrupts or the provenance of what the code creates; and it is not restricted, so the catalog decides the
        same for callers restricted with @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS"
    */
    private:internal static bool isGoverned() {
        return SandboxManager::isSandboxed();
    }

    #! Returns @ref True if the current thread may call the deferred output-type callbacks that trusted code
    #! registered and publish what they build
    /** It may publish what it builds (mayPublishBuiltValue(), qore#8804); otherwise the catalog worker resolves the
        output types for it (see resolveOutputTypes()), also for a caller whose code only parse options restrict
    */
    private:internal static bool mayResolveOutputTypes() {
        return DataProviderActionCatalog::mayPublishBuiltValue();
    }

    #! Returns @ref True if the current thread may publish a value that it built in the catalog
    /** The catalog is shared by every caller of the process, so it gets no value built by code that a sandbox
        governs (isGoverned()), that may not change a process-wide registry (the rule of the other process-wide
        registries, which also fails closed: a thread whose sandbox cannot be determined publishes nothing), or whose
        creations record the restrictions of a sandboxed Program, of any functional domain, also as code that a
        sandboxed Program calls (Qore::SandboxManager::recordsCreationProvenance(),
        DataProviderSandboxState::mayPublishShared()) (qore#8803, qore#8804).  Such a
        thread also runs no callback or deferred registration that trusted code registered, and calls no catalog
        change listener: the catalog worker does.  This holds as well for such code that a worker calls, for which a
        host thread does (see runOnWorker()).

        Code that only its parse options restrict, with no sandbox, needs no protection (qore#8245), but it is
        handled in the same way: what trusted code registered must not run with the restrictions of the code that
        reads it, or a reader restricted in a functional domain that the registration uses would get the error of
        that domain, and the registration would run again for each reader (qore#8804)
    */
    private:internal static bool mayPublishBuiltValue() {
        return DataProviderSandboxState::mayPublishShared() && !SandboxManager::isCallerRestricted(-1);
    }

    #! Returns @ref True if the getters give the current thread the actions with callables that act for it
    /** A thread that may not publish what it builds (see mayPublishBuiltValue()) runs no callback that trusted code
        registered: the getters give it no such callback, which it could call outside of the catalog's routing and run
        with the rights of the code that registered it (qore#8882); see @ref dataprovider_reader_callbacks
    */
    private:internal static bool readsActingCallbacks() {
        return !DataProviderActionCatalog::mayPublishBuiltValue();
    }

    #! Returns an action as the getters give it to the current thread; see @ref dataprovider_reader_callbacks
    private:internal static *hash<DataProviderActionInfo> readerAction(*hash<DataProviderActionInfo> action) {
        if ((!action.get_output_type && !action.get_dynamic_options && !action.get_options)
                || !DataProviderActionCatalog::readsActingCallbacks()) {
            return action;
        }
        return DataProviderActionCatalog::actingAction(action);
    }

    #! Returns actions as the getters give them to the current thread; see @ref dataprovider_reader_callbacks
    private:internal static *list<hash<DataProviderActionInfo>> readerActions(
            *list<hash<DataProviderActionInfo>> actions) {
        if (!actions || !DataProviderActionCatalog::readsActingCallbacks()) {
            return actions;
        }
        return map DataProviderActionCatalog::actingAction($1), actions;
    }

    #! Returns the actions of an application as the getters give them to the current thread; see
    #! @ref dataprovider_reader_callbacks
    private:internal static *hash<string, hash<DataProviderActionInfo>> readerActionHash(
            *hash<string, hash<DataProviderActionInfo>> actions) {
        if (!actions || !DataProviderActionCatalog::readsActingCallbacks()) {
            return actions;
        }
        return map {$1.key: DataProviderActionCatalog::actingAction($1.value)}, actions.pairIterator();
    }

    #! Returns a copy of an action whose callbacks are replaced by closures of the catalog that act for their caller
    /** The closures call no code that the action's registration gave: the \c get_output_type closure returns the
        output type that getAppActionEx() resolves for its caller, the \c get_options closure the options in the same
        way, and the \c get_dynamic_options closure sets its argument to the action with the options that
        checkAppActionOptions() builds for its caller; all follow the catalog's routing and the rules of the code that
        calls them, when it calls them, and the restrictions of the reader that they were created for, which they record
        (qore#8882)
    */
    private:internal static hash<DataProviderActionInfo> actingAction(hash<DataProviderActionInfo> action) {
        string app = action.app;
        string name = action.action;
        if (action.get_options) {
            action.get_options = *hash<string, hash<ActionOptionInfo>> sub () {
                return DataProviderActionCatalog::getAppActionEx(app, name, False).options;
            };
        }
        if (action.get_output_type) {
            action.get_output_type = *AbstractDataProviderType sub () {
                return DataProviderActionCatalog::getAppActionEx(app, name).output_type;
            };
        }
        if (action.get_dynamic_options) {
            action.get_dynamic_options = sub (reference<hash<DataProviderActionInfo>> info) {
                info = DataProviderActionCatalog::checkAppActionOptions(app, name);
            };
        }
        return action;
    }

    #! Reserves a worker for a reader or a delivery. Only a thread that was started can take the reservation.
    /** queueDelivery() can call this without the worker lock. A failed start must undo just its own increment.
    */
    private:internal static int launchLazyWorker() {
        ++lazy_workers_starting;
        on_error {
            --lazy_workers_starting;
            # A delivery can rely on this reservation even when a reader requested the worker (qore#10027).
            lazy_delivery_requests = 0;
        }
        code start = lazy_worker_start;
        *int tid = start();
        if (!tid || tid < 0) {
            throw "THREAD-CREATION-FAILURE", "the catalog worker start returned no thread";
        }
        return tid;
    }

    #! Starts a catalog worker if needed before queuing a job; lazy_worker_lck is held
    /** The workers run in threads that no sandbox governs (see initLazyWorker()), started when the sandboxed readers
        need them, at most @ref MaxLazyWorkers, counting those started that have not registered yet
        (@ref lazy_workers_starting); none is started after the exit hook stopped them

        @param job the incoming reader's job; if omitted, only ensure a worker is available for delivery
        @param free set to @ref True if the workers that run cannot take the jobs queued: one that is starting or a
        further one is needed

        @return @ref True if a worker is available
        @throw DATA-PROVIDER-LAZY-INIT-ERROR a worker needed for the incoming reader could not be started
    */
    private:internal static bool startLazyWorker(*hash<auto> job, *bool free) {
        DataProviderActionCatalog::resetLazyWorkerAfterFork();
        int count = lazy_workers.size() + lazy_confirmed_starts.size();
        if (lazy_worker_shutdown || !lazy_worker_start) {
            return False;
        }
        if (free) {
            if (lazy_confirmed_starts) {
                return True;
            }
            if (count >= max_lazy_workers) {
                return False;
            }
        }
        # The incoming job is not in lazy_pending yet. At the pool limit it queues normally.
        if (count && !free && (!job || lazy_pending < count || count >= max_lazy_workers)) {
            return True;
        }
        try {
            int tid = DataProviderActionCatalog::launchLazyWorker();
            lazy_confirmed_starts{tid.toString()} = True;
        } catch (hash<ExceptionInfo> ex) {
            # The fixed, zero-argument capability refuses starts once the exit hooks have begun.
            if (job && ex.err != "SANDBOX-CAPABILITY-ERROR") {
                throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("%s cannot be initialized: the catalog worker "
                    "could not start (%s: %s)", DataProviderActionCatalog::describeJob(job), ex.err, ex.desc);
            }
            return False;
        }
        return True;
    }

    #! Registers the thread that a catalog worker runs in, which takes the reservation of its start; returns @ref True
    #! if it runs as a worker
    /** Runs with the cancellation of the thread deferred (see lazyWorkerMain()); takes one lock and calls no code
    */
    private:internal static bool registerLazyWorker(int tid) {
        {
            AutoLock al(lazy_worker_lck);
            # only a thread that startLazyWorker() started runs as a worker, and no more than the pool's maximum: one
            # that the capability starts otherwise, or that calls this method otherwise, ends at once
            if (!lazy_workers_starting || lazy_worker_fork_gen != get_fork_generation()) {
                return False;
            }
            # A delivery thread can use an anonymous delivery reservation, never a reader's confirmed TID.
            string key = tid.toString();
            if (!lazy_confirmed_starts{key} && lazy_workers_starting <= lazy_confirmed_starts.size()) {
                return False;
            }
            bool refused = SandboxManager::isSandboxed() || lazy_workers.size() >= max_lazy_workers;
            # in this order: allWorkersWaitFor() reads both without this lock, and must find the worker in one of them
            if (!refused) {
                lazy_workers{key} = True;
            }
            remove lazy_confirmed_starts{key};
            --lazy_workers_starting;
            if (!refused) {
                return True;
            }
            # Even a refused worker owns its start. Readers may already have queued jobs against its confirmed TID.
            ++lazy_worker_end_count;
            DataProviderActionCatalog::settleLazyJobs(True);
        }
        DataProviderActionCatalog::settleBlockedJobs(True);
        return False;
    }

    #! The catalog worker: runs the jobs queued until it is stopped
    /** Started by the capability that the module created when it was loaded, so it runs only this fixed code; its
        work arrives only through the module's own queue: an app, whose lazy registrations made by trusted modules it
        runs, or a delivery of catalog changes.  When the last worker ends, also when a registration ends its thread,
        the jobs still queued run on another worker that it starts, unless the catalog is stopped or no worker can
        start; then each ends with \c DATA-PROVIDER-LAZY-WORKER-STOPPED, so that no reader waits for it.  A job that
        ends its thread (a registration that ends it, or a stop of the thread, see isWorkerStop()) ends the worker
        before the reader of its job, and those that wait for the job, are released, so that a job that they queue
        then starts another worker, and is not queued for this one, which would never run it: none of them gets
        another thread's stop (qore#9682)
    */
    private:internal static lazyWorkerMain() {
        int tid = gettid();
%ifdef QoreDebug
        DataProviderActionCatalog::runWorkerStartHook();
%endif
        # the start's reservation is taken with the cancellation of the thread deferred: a stop that is pending when
        # the worker starts (the host cancelled the new thread) would otherwise end it in the lock, with the
        # reservation kept, so that no worker would be started for the jobs queued, and their readers would wait
        # forever; the stop is raised in the loop below, which ends the worker as a stop does (qore#9682)
        if (!defer_thread_cancel(\DataProviderActionCatalog::registerLazyWorker(), tid)) {
            return;
        }
        # set when a job ended this thread, and the worker was ended then
        bool ended;
        # set when a stop of this thread ended a job (see isWorkerStop())
        bool stopped;
        on_exit {
            if (!ended) {
                DataProviderActionCatalog::endLazyWorker(tid);
            }
        }
        # a stop of the thread (a cancellation by the host, raised at the next cancellation point also when a job
        # caught it) ends the worker as its end does (above), without an unhandled exception; the worker's jobs are
        # released as they are when it ends
        try {
            while (!stopped) {
                *hash<auto> job = lazy_jobs.get();
                if (!job) {
                    break;
                }
                # a delivery has no reader; the requests made from now on queue another one
                if (job.deliver) {
                    lazy_delivery_requests = 0;
                    if (!lazy_worker_shutdown) {
                        Priv::_own_job = "deliver";
                        DataProviderActionCatalog::deliverCatalogChanges();
                    }
                    continue;
                }
%ifdef QoreDebug
                DataProviderActionCatalog::runWorkerJobHook("taken", job.app);
%endif
                # with the cancellation of the thread deferred, as the block below, which releases the reader, is not
                # set yet
                if (!defer_thread_cancel(\DataProviderActionCatalog::claimJob(), job, tid)) {
                    continue;
                }
                # the reader is released however the job ends, also when a registration ends this thread
                hash<auto> result = {"error": DataProviderActionCatalog::stoppedError(job)};
                # set when the job ran to its end, with or without an error
                bool done;
                on_exit {
                    DataProviderActionCatalog::endJob(job.id, result);
%ifdef QoreDebug
                    if (stopped) {
                        DataProviderActionCatalog::runWorkerStopHook();
                    }
%endif
                }
                # (runs before the block above, which releases the reader also if this one fails) a job that ended this
                # thread ends the worker before its reader is released: a job that the reader queues then starts another
                # worker, and is not queued for this one, which would never run it
                on_exit {
                    if (!done) {
                        ended = True;
                        DataProviderActionCatalog::endLazyWorker(tid);
                    }
                }
                if (lazy_worker_shutdown) {
                    done = True;
                    continue;
                }
                # an empty hash is a result
                *hash<auto> rv = DataProviderActionCatalog::runJob(job);
                if (exists rv) {
                    result = rv;
                } else {
                    # the job did not run to its end (done is not set): the worker ends first (see above), and takes no
                    # other job
                    stopped = True;
                }
                if (!stopped) {
                    done = True;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # a stop of the thread, a cancellation or an interrupt, ends the worker: one that is pending (see
            # stopPending()), not an error by its name; the jobs run in runForFailure(), and a delivery calls its
            # listeners in callListener(), which raise nothing here
            if (!DataProviderActionCatalog::stopPending()) {
                rethrow;
            }
        }
    }

    #! Delivers the result of a job to its reader, if it still waits; never throws
    /** Runs with the cancellation of the thread deferred: a worker whose thread is cancelled (by the host) would
        otherwise raise the request again in the lock, and the reader of its job would wait for it forever; the next
        cancellation point of the worker raises it.  It takes no other lock and calls no code
    */
    private:internal static finishJob(string id, hash<auto> result, *bool host) {
        defer_thread_cancel(sub () {
            AutoLock al(lazy_worker_lck);
            if (!host) {
                --lazy_pending;
            } else if (lazy_host_jobs{id}) {
                # the reader can start another one; it can wait for the end of this one (see waitForHostJob())
                remove lazy_host_jobs{id};
                lazy_job_cond.broadcast();
            }
            DataProviderActionCatalog::releaseJobKeys(id);
            if (lazy_job_waiting{id}) {
                lazy_job_results{id} = result;
                # the reader removes its wait, and then the result, without the lock (see runOnWorker()): a wait
                # removed after it was checked above, and before the result was stored, leaves the result to be
                # removed here
                if (!lazy_job_waiting{id}) {
                    remove lazy_job_results{id};
                }
                lazy_job_cond.broadcast();
            }
        });
    }

    #! Returns @ref True if a failure of a job is a stop of the catalog worker's thread: a cancellation or an interrupt
    /** Only one that is pending is (see stopPending()): a callback can raise an error with the name of a stop itself,
        which its reader gets as the callback's error, as every later reader that no sandbox governs does (see
        retainOptionsFailure()).  Its error code is compared with \c ===, which calls no code of the value
    */
    private:internal static bool isWorkerStop(hash<ExceptionInfo> failure) {
        return (failure.err === "THREAD-CANCELLED" || failure.err === "PROGRAM-INTERRUPTED")
            && DataProviderActionCatalog::stopPending();
    }

    #! Returns the error of a job that the catalog worker did not run to its end
    private:internal static hash<ExceptionInfo> stoppedError(hash<auto> job) {
        return <ExceptionInfo>{
            "err": "DATA-PROVIDER-LAZY-WORKER-STOPPED",
            "desc": sprintf("the catalog worker ended before it initialized %s",
                DataProviderActionCatalog::describeJob(job)),
        };
    }

    #! Ends the catalog worker: no job is queued for it any more, and the jobs still queued fail; never throws
    /** Runs with the cancellation of the thread deferred: a worker whose thread is cancelled (by the host) ends with
        the request, which the lock would raise again, and the worker would stay recorded, with its jobs queued and
        their readers waiting; it calls no code of a caller of the catalog (it can start another worker)
    */
    private:internal static endLazyWorker(int tid) {
        defer_thread_cancel(\DataProviderActionCatalog::endLazyWorkerIntern(), tid);
    }

    #! Ends the catalog worker; see endLazyWorker()
    private:internal static endLazyWorkerIntern(int tid) {
        {
            AutoLock al(lazy_worker_lck);
            remove lazy_workers{tid.toString()};
            ++lazy_worker_end_count;
            DataProviderActionCatalog::settleLazyJobs(False);
        }
        DataProviderActionCatalog::settleBlockedJobs(False);
    }

    #! Handles the queued jobs that no worker left can take, as every one waits for the reader of the job
    /** Called without a lock after a worker was removed.  A worker that waits for a thread, directly or through others,
        does so because another worker could run the job that this thread waits for (see enterStaticInitWaitLocked() and
        initWaitCycle()); when that worker ends, no thread would run the job.  Another worker is started for it, with
        the same bound as in settleLazyJobs(); if none can start, the job is withdrawn from the workers, and its reader
        has a host thread run it (see runOnWorker()).

        A worker can get free, or start for another reader, after the waits were read: a job that a worker has claimed
        meanwhile is left to it, and one that is withdrawn here is not run by a worker any more (see claimJob()).

        The worker is removed before the waits are read here with init_lck held: a wait recorded before is found here,
        and the check of a later one finds the worker gone.  The two locks are never held together.  A reader whose
        job was not queued yet when a worker ended calls this itself (see runOnWorker()).

        Runs with the cancellation of the thread deferred, as it changes the state of other readers

        @param refused the worker that ended could not register: none is started for it (see settleLazyJobs())
    */
    private:internal static settleBlockedJobs(bool refused) {
        # the IDs of the jobs; more than one reader can wait for a job (see waitForKeyJobs())
        hash<string, bool> blocked = {};
        {
            AutoLock al(init_lck);
            foreach hash<auto> wait in (init_waits.pairIterator()) {
                if (!wait.value.equalPartial(LazyWorkerKey)) {
                    continue;
                }
                string id = wait.value.substr(LazyWorkerKey.size());
                if (!exists lazy_job_running{id} && DataProviderActionCatalog::allWorkersWaitFor(wait.key.toInt())) {
                    blocked{id} = True;
                }
            }
        }
        if (!blocked) {
            return;
        }
%ifdef QoreDebug
        DataProviderActionCatalog::runWorkerJobHook("blocked");
%endif
        AutoLock al(lazy_worker_lck);
        # those that no worker has claimed meanwhile
        list<string> ended = map $1, keys blocked, exists lazy_job_worker_ends{$1};
        list<string> kept = ();
        if (!refused && !lazy_worker_shutdown) {
            kept = map $1, ended, lazy_job_worker_ends{$1} < MaxJobWorkerEnds;
        }
        if (kept) {
            map ++lazy_job_worker_ends{$1}, kept;
            bool started;
            try {
                started = DataProviderActionCatalog::startLazyWorker(NOTHING, True);
            } catch (hash<ExceptionInfo> ex) {
            }
            if (started) {
                ended = map $1, ended, !inlist($1, kept);
            }
        }
        foreach string id in (ended) {
            # its entry stays in the queue, where only the mark tells that the job is not to be run
            lazy_jobs_withdrawn{id} = True;
            remove lazy_job_worker_ends{id};
            --lazy_pending;
            # the reader keeps its output types for its host thread, or releases them (see runOnWorker()); it is
            # recorded for the job in the same step, as a host thread is (see startHostThread()): a job that was
            # withdrawn is never without a thread, and the waits for its output types lead to the reader
            if (*int reader = lazy_job_waiting{id}) {
                lazy_job_running{id} = reader;
                lazy_job_results{id} = {"withdrawn": True};
            }
            # An interrupted reader removes its wait without this lock (see finishJob()): other readers that wait for
            # the output types look again
            if (!lazy_job_waiting{id}) {
                remove lazy_job_results{id};
                DataProviderActionCatalog::releaseJobKeys(id);
                remove lazy_job_running{id};
            }
        }
        if (ended) {
            lazy_job_cond.broadcast();
        }
    }

    #! Handles jobs left without a worker; lazy_worker_lck is held
    /** Do not start another worker from a refused registration: the same refusal could repeat indefinitely.
        Leave the registrations for a later reader to retry (qore#10027).
    */
    private:internal static settleLazyJobs(bool refused) {
        # the other workers, and those starting, run the jobs queued; see settleBlockedJobs() for those they cannot run
        if (lazy_workers || lazy_confirmed_starts) {
            return;
        }
        bool deliver;
        # the jobs queued run on another worker, which is started for them: the end of this one is not their result
        # (qore#9682); a job that lost MaxJobWorkerEnds workers this way, and every job when the catalog is stopped or
        # no worker can start (startLazyWorker() keeps to the bound of the workers), ends as below, so that a host
        # that ends every worker does not have workers started for a job without end
        list<hash<auto>> kept = ();
        list<hash<auto>> ended = ();
        while (lazy_jobs.size()) {
            *hash<auto> job = lazy_jobs.get();
            if (!job) {
                continue;
            }
            if (job.deliver) {
                deliver = True;
                continue;
            }
            # its reader has a host thread run it
            if (remove lazy_jobs_withdrawn{job.id}) {
                continue;
            }
            if (!refused && !lazy_worker_shutdown && (lazy_job_worker_ends{job.id} ?? 0) < MaxJobWorkerEnds) {
                lazy_job_worker_ends{job.id} = (lazy_job_worker_ends{job.id} ?? 0) + 1;
                push kept, job;
            } else {
                push ended, job;
            }
        }
        if (kept) {
            map lazy_jobs.push($1), kept;
            bool started;
            try {
                started = DataProviderActionCatalog::startLazyWorker();
            } catch (hash<ExceptionInfo> ex) {
            }
            if (!started) {
                # not run: the queue is left as it was found, with the jobs that end
                ended += map lazy_jobs.get(), kept;
            }
        }
        foreach hash<auto> job in (ended) {
            --lazy_pending;
            remove lazy_job_worker_ends{job.id};
            DataProviderActionCatalog::releaseJobKeys(job.id);
            if (lazy_job_waiting{job.id}) {
                lazy_job_results{job.id} = {"error": refused ? <ExceptionInfo>{
                    "err": "DATA-PROVIDER-LAZY-INIT-ERROR",
                    "desc": sprintf("%s cannot be initialized: the catalog worker could not register",
                        DataProviderActionCatalog::describeJob(job)),
                } : DataProviderActionCatalog::stoppedError(job), "no_worker": True};
                # An interrupted reader removes its wait without this lock (see finishJob()).
                if (!lazy_job_waiting{job.id}) {
                    remove lazy_job_results{job.id};
                }
            }
        }
        lazy_job_cond.broadcast();
        # a delivery requested is not dropped with the worker: another worker delivers it
        if (deliver && !lazy_worker_shutdown) {
            lazy_jobs.push({"deliver": True});
            if (refused || !DataProviderActionCatalog::startLazyWorker()) {
                # No worker will take the delivery and reset the count. Let the next request retry.
                lazy_delivery_requests = 0;
            }
        }
    }

    #! Stops the catalog worker for good; the exit hook created when the module was loaded
    /** The worker ends after the job it runs, if any; the jobs queued for it end with
        \c DATA-PROVIDER-LAZY-WORKER-STOPPED for their readers, and no worker is started afterwards: a later sandboxed
        reader is refused (see initPending()).  The shutdown is marked before the fork generation is compared, and
        startLazyWorker() sets the generation before it reads the mark: a child of a fork() that has started no worker
        of its own returns without taking the lock, which a thread of the parent may have held at the fork()
    */
    private:internal static stopLazyWorker() {
        lazy_worker_shutdown = True;
        if (lazy_worker_fork_gen != get_fork_generation()) {
            return;
        }
        AutoLock al(lazy_worker_lck);
        # one end marker for every worker, also for those started that have not registered yet
        map lazy_jobs.push(NOTHING), xrange(lazy_workers.size() + lazy_workers_starting);
    }

    #! Recovers the deferred initialization state in the child of a fork()
    /** The child has none of the parent's threads: the worker and the initializations running in the parent are
        dropped, and the lazy registrations that those initializations had taken are restored, so that the child
        runs them again
    */
    private:internal static checkFork() {
        int fork_gen = get_fork_generation();
        if (init_fork_gen == fork_gen) {
            return;
        }
        AutoLock al(init_lck);
        if (init_fork_gen == fork_gen) {
            return;
        }
        if (init_fork_gen >= 0) {
            foreach hash<auto> i in (init_owners.pairIterator()) {
                if (i.value.fork_gen != fork_gen && i.value.running) {
                    DataProviderActionCatalog::restoreLazy(i.value.running);
                }
            }
            init_owners = map {$1.key: $1.value}, init_owners.pairIterator(), $1.value.fork_gen == fork_gen;
            init_waits = {};
            # a change of a registry that another thread was making in the parent does not end here: what it has done
            # counts as a change
            string tkey = gettid().toString();
            if (map True, keys unlocked_mutations, $1 != tkey) {
                unlocked_mutations = unlocked_mutations{tkey} ? {tkey: True} : {};
                ++catalog_revision;
            }
            init_guests = map {$1.key: $1.value}, init_guests.pairIterator(), $1.key == gettid().toString();
            Priv::StaticInitRun::waits = {};
            if (Priv::StaticInitRun::run && Priv::StaticInitRun::run.fork_gen != fork_gen) {
                remove Priv::StaticInitRun::run;
            }
            # only this thread runs here
            value_reads = map {$1.key: $1.value}, value_reads.pairIterator(), $1.key == gettid().toString();
            # the parent's worker does not run here; the first sandboxed reader starts one (see startLazyWorker())
        }
        init_fork_gen = fork_gen;
    }

    #! Completes the deferred initialization of an app: a pending app, its pending actions and its lazy actions
    private:internal static initApp(string app) {
        DataProviderActionCatalog::initPending(app, InitAll);
    }

    #! As initApp(), for a caller that needs the app itself: its registration is not left out; see @ref InitNamed
    private:internal static initNamedApp(string app) {
        DataProviderActionCatalog::initPending(app, InitPendingApp | InitNamed);
        DataProviderActionCatalog::initApp(app);
    }

    #! Completes the deferred initialization of an action: a pending app, the pending action and lazy actions
    private:internal static initAppAction(string app, string action) {
        DataProviderActionCatalog::initPending(app, InitPendingApp | InitPendingAction | InitLazyActions, action);
    }

    #! Returns @ref True if a deferred registration of the app is pending, or a thread is initializing the app
    /** The registrations are read before the running initializations; see getInitApps()
    */
    private:internal static bool isInitPending(string app, int what, *string action) {
        # the actions wait with their app; see isHeld()
        if (awaited_apps{app}) {
            what &= InitPendingApp;
        }
        return ((what & InitPendingApp) && exists initmap{app})
            || ((what & InitPendingActions) && exists initactionmap{app})
            || ((what & InitPendingAction) && exists action && exists initactionmap{app}{action})
            || ((what & InitLazyActions) && exists lazyactionmap{app})
            # another thread runs what the caller needs; a caller that needs nothing it runs does not wait for it, as
            # registerAction() for an app whose lazy actions another thread registers
            || DataProviderActionCatalog::isInitRunning(app, what, action);
    }

    #! Returns @ref True if a running initialization of the app runs what the caller needs
    /** An action is taken out of @ref initactionmap before its registration runs, so it is neither pending nor
        registered then.  @ref InitPendingAction and @ref InitPendingActions therefore count as one here: a caller that
        needs one action waits for a thread that runs all of them, and a caller that needs all of them for a thread
        that runs one (qore#10132).

        A caller that needs one action that is registered already has it, and does not wait for a thread that runs all
        of them: the registrations of the others can wait for the caller, which no cycle check sees, and a caller that
        must not wait (see initPending() and enterInit()) would be refused without a need.  Nothing more is needed
        either by the registration that the current thread runs itself.

        What a thread in @ref init_guests runs is not seen here: no thread waits for it.

        @param app the app
        @param what what the caller needs; see initPending()
        @param action the action for @ref InitPendingAction
    */
    private:internal static bool isInitRunning(string app, int what, *string action) {
        # read once: the thread that initializes the app removes it without a lock
        *hash<auto> owner = init_owners{app};
        if (!owner) {
            return False;
        }
        if (owner.what & what) {
            return True;
        }
        if (owner.tid == gettid()) {
            return False;
        }
        if ((what & InitPendingActions) && (owner.what & InitPendingAction)) {
            return True;
        }
        return (what & InitPendingAction) && (owner.what & InitPendingActions) && exists action
            && !app_actionmap{app}{action};
    }

    #! Makes this thread the one initializing an app, waiting while another thread initializes it
    /** @return the counter to pass to exitInit() if this thread now initializes the app; @ref NOTHING if it
        initializes it already, or if it must not wait

        A thread does not wait, and then reads what has been registered so far:
        - if it is initializing the app already: an initialization that reads the app it initializes
        - if it is loading a module: the initialization it would wait for can be waiting for that module to load
        - if the wait would close a cycle: the other thread waits, directly or through others, for an app that
          this thread initializes

        A thread that holds the lock of a schema object (in a type build of a REST schema, see
        DataProvider::holdsSchemaLock()) does not wait for another thread's initialization either, and is refused
        with \c SHARED-INIT-CYCLE: the initialization registers actions with the lock of their schema (see
        @ref dataprovider_registration_owner) and would wait for this thread (qore#6947).  A lazy registration that
        raises the error is left for the next reader; a pending one is recorded as failed, as with any other error

        An exception, as when the thread is interrupted while it waits, leaves the initialization to the thread
        running it, and this thread owns nothing

        @param app the app
        @param what what is run
        @param guest set to @ref True if this thread does not wait for the other thread that initializes the app, and
        was entered in @ref init_guests; the caller then calls exitInitGuest()

        @throw SHARED-INIT-CYCLE another thread initializes the app, and this thread holds the lock of a schema object
    */
    private:internal static *Counter enterInit(string app, int what, reference<bool> guest) {
        int tid = gettid();
        string tkey = tid.toString();
        while (True) {
            *Counter wait_for;
            # removing the entry cannot fail; set before the wait is recorded, so that no entry can stay
            on_exit if (wait_for) {
                remove init_waits{tkey};
            }
            {
                AutoLock al(init_lck);
                *hash<auto> owner = init_owners{app};
                if (!owner) {
                    Counter done(1);
                    init_owners{app} = {"tid": tid, "fork_gen": get_fork_generation(), "done": done, "what": what};
                    return done;
                }
                if (owner.tid == tid || get_module_context_path()
                        || DataProviderActionCatalog::initWaitCycle(app, tid)) {
                    # not in a nested run of the same thread, whose outer run ends later
                    if (owner.tid != tid && !init_guests{tkey}{app}) {
                        guest = True;
                        init_guests{tkey}{app} = True;
                    }
                    return;
                }
                if (DataProvider::holdsSchemaLock()) {
                    throw "SHARED-INIT-CYCLE", sprintf("application %y cannot be read in a type build of a schema "
                        "while another thread initializes it: the initialization can need the lock of the schema, "
                        "which this thread holds", app);
                }
                wait_for = owner.done;
                init_waits{tkey} = app;
%ifdef QoreDebug
                init_wait_cond.broadcast();
%endif
            }
            wait_for.waitForZero();
        }
    }

    #! Returns @ref True if a worker waits, directly or through others, for the thread; init_lck is held
    /** A worker waits for an app that another thread initializes, for a job of another worker, or for a lazy value
        that another thread builds (see waitReaches())
    */
    private:internal static bool lazyWorkerWaitsFor(int tid) {
        if (lazy_worker_fork_gen != get_fork_generation()) {
            return False;
        }
        return DataProviderActionCatalog::waitReaches((map $1.toInt(), keys lazy_workers), tid);
    }

    #! Records that the thread waits for the lock of the static initializers; returns @ref False if it must not, as the
    #! thread that runs them waits, directly or through others, for it
    private:internal static bool enterStaticInitWait(int tid) {
        AutoLock al(init_lck);
        return DataProviderActionCatalog::enterStaticInitWaitLocked(tid);
    }

    #! As enterStaticInitWait(); init_lck is held
    private:internal static bool enterStaticInitWaitLocked(int tid) {
        *int runner = Priv::StaticInitRun::tid;
        # a job that no worker runs yet is run by another worker unless all of them wait for this thread
        if (runner && runner != tid && DataProviderActionCatalog::waitReaches((runner,), tid,
            DataProviderActionCatalog::allWorkersWaitFor(tid))) {
            return False;
        }
        Priv::StaticInitRun::waits{tid.toString()} = True;
%ifdef QoreDebug
        init_wait_cond.broadcast();
%endif
        return True;
    }

    #! Returns @ref True if waiting for the initialization of the app would close a cycle of waits; init_lck is held
    private:internal static bool initWaitCycle(string app, int tid) {
        *int owner = init_owners{app}.tid;
        return exists owner && DataProviderActionCatalog::waitReaches((owner,), tid);
    }

    #! Returns @ref True if one of the given threads waits, directly or through others, for the given thread
    /** init_lck is held.  A thread waits for the initialization of an app (for the thread running it), for a job of
        a catalog worker (for the worker running it), for the lock of the static initializers (for the thread running
        them; see enterStaticInitWait()), or, if it waits for none of them, it reads a lazy value of the catalog
        that is not built (the innermost one: it waits for the thread building it, which is one of the other threads
        reading it).  The waits for other LazySharedValue or LazySharedMap objects, which a builder can use, are not
        followed

        @param start the threads
        @param tid the thread that is searched for
        @param no_worker_free if a job that no worker runs yet waits for the thread; if not given, it does if the
        thread is the current one and a worker, or if every worker waits for the thread (see allWorkersWaitFor())
    */
    private:internal static bool waitReaches(list<int> start, int tid, *bool no_worker_free) {
        hash<string, bool> seen = {};
        list<int> todo = start;
        while (todo) {
            int t = shift todo;
            if (t == tid) {
                return True;
            }
            string tkey = t.toString();
            if (seen{tkey}) {
                continue;
            }
            seen{tkey} = True;
            *string next = init_waits{tkey};
            if (exists next) {
                if (next.equalPartial(LazyWorkerKey)) {
                    # a thread waiting for a job waits for the worker or host thread running it; for a job that no
                    # worker runs yet, any worker could be the one: a worker waiting for it closes a cycle (the thread
                    # of a host thread's job is known before the wait for it, see startHostThread())
                    *int worker = lazy_job_running{next.substr(LazyWorkerKey.size())};
                    if (!exists worker) {
                        if (no_worker_free ?? ((DataProviderActionCatalog::isLazyWorker() && gettid() == tid)
                                || DataProviderActionCatalog::allWorkersWaitFor(tid))) {
                            return True;
                        }
                        continue;
                    }
                    push todo, worker;
                } else if (exists (*int owner = init_owners{next}.tid)) {
                    push todo, owner;
                }
                continue;
            }
            if (Priv::StaticInitRun::waits{tkey}) {
                if (*int runner = Priv::StaticInitRun::tid) {
                    push todo, runner;
                }
                continue;
            }
            if (*list<string> reads = value_reads{tkey}) {
                todo += DataProviderActionCatalog::valueReaders(reads.last(), t);
            }
        }
        return False;
    }

    #! Returns @ref True if every worker waits, directly or through others, for the thread; init_lck is held
    /** A worker can also wait through a job that no worker runs yet, which waits for the workers in turn: this is no
        way out, so such a job is taken to wait for the thread here
    */
    private:internal static bool allWorkersWaitFor(int tid) {
        # a worker that is starting is free; when it registers, it is recorded in lazy_workers, read below, before it is
        # removed from lazy_confirmed_starts (see registerLazyWorker())
        if (!lazy_workers || lazy_confirmed_starts || lazy_worker_fork_gen != get_fork_generation()) {
            return False;
        }
        foreach string worker in (keys lazy_workers) {
            if (!DataProviderActionCatalog::waitReaches((worker.toInt(),), tid, True)) {
                return False;
            }
        }
        return True;
    }

    #! Ends this thread's initialization of an app, and wakes the threads waiting for it
    /** Takes no lock and raises no exception, so that the initialization ends also for a thread that is interrupted,
        cancelled, over a sandbox limit or exits
    */
    private:internal static exitInit(string app, Counter done) {
        if (init_owners{app}.done == done) {
            remove init_owners{app};
        }
        done.dec();
        DataProviderActionCatalog::popFrame("a:" + app);
    }

    #! Removes the entry of this thread in @ref init_guests; takes no lock and raises no exception, as exitInit()
    private:internal static exitInitGuest(string app) {
        string tkey = gettid().toString();
        remove init_guests{tkey}{app};
        if (!init_guests{tkey}) {
            remove init_guests{tkey};
        }
    }

    #! Returns the code that runs a deferred registration in the context of the module that makes it
    /** A registration made under a sandbox would be bound to that sandbox (SandboxManager::bindCall()), but such
        registrations run when they are made and are never deferred (see registerLazyAppActions() and
        registerPendingApp()); this keeps a deferred registration bound if that changes
    */
    private:internal static code makeLazyCall(code init) {
        if (DataProviderActionCatalog::isGoverned()) {
            return SandboxManager::bindCall(init);
        }
        # a closure that the initialization of its library module created runs as deferred module initialization,
        # also for a reader restricted from the domains of what it registers (qore#6337); the qualification is
        # tested now and again when it runs
        if (is_module_init_closure(init)) {
            # library code, so it can run the closure as deferred module initialization: it is kept only in the
            # catalog's private state and must never be returned to other code
            return auto sub () { return call_module_init_closure(init); };
        }
        return init;
    }

    #! Returns @ref True if a stop of the current thread is pending: a cancellation, an interrupt or a limit of its
    #! sandbox
    /** A stop is a request that stays pending until it is cleared, and every cancellation point raises it again: the
        lock of a mutex of its own, which no other thread holds, is one, and raises nothing else but the stack limit,
        which counts as a stop here (\c STACK-LIMIT-EXCEEDED is the name of one, see @ref StopFailures).
        Not in a deferral of the cancellation of the thread (defer_thread_cancel()), where no stop is raised; never
        throws
    */
    private:internal static bool stopPending() {
        try {
            Mutex m();
            m.lock();
            m.unlock();
        } catch (hash<ExceptionInfo> ex) {
            # the exception holds no value of a caller, so its release raises nothing
            return True;
        }
        return False;
    }

    #! Returns @ref True if an exception ended a lazy registration because its thread was stopped
    /** Such a failure belongs to the reader, not to the registration, which is therefore run again by the next
        reader instead of being retained
    */
    private:internal static bool isTransientFailure(hash<ExceptionInfo> ex) {
        # an exception can be raised with any value as its error code (qore#9682); read with type(), which calls no
        # code of the value: a method call (ex.err.typeCode()) would call a method of an object of the same name, or
        # code that a hash holds under that key
        return type(ex.err) == Qore::Type::String && (TransientFailures{ex.err} ?? False);
    }

    #! Returns @ref True if an exception stops the thread: it must reach the caller
    /** The name alone proves no stop: a callback can raise any error code, and a call of it into another sandboxed
        %Program raises the errors of that sandbox's limits, while this thread goes on.  Such an error ends no
        registration: it is an error of this thread only (see isTransientFailure()), and what it left out is tried
        again.  The name is still needed: a stop that came after the error is raised by the next cancellation point
    */
    private:internal static bool isStopFailure(hash<ExceptionInfo> ex) {
        return type(ex.err) == Qore::Type::String && (StopFailures{ex.err} ?? False)
            && DataProviderActionCatalog::stopPending();
    }

    #! Restores lazy registrations that did not run to their end, so that the next reader runs them
    /** Takes no lock and raises no exception; a registration of an app that was deregistered, or deregistered and
        registered again, meanwhile is dropped.  It runs with the cancellation of the thread deferred (a short loop
        over the registrations given, no lock and no code of a caller), as it runs when a stop of the thread ended a
        registration, and its loop, a cancellation point, would raise the stop again before they are restored: the
        registrations would be neither pending nor failed, and lost; the stop stays pending, and the next
        cancellation point raises it
    */
    private:internal static restoreLazy(list<hash<auto>> registrations) {
        defer_thread_cancel(\DataProviderActionCatalog::restoreLazyIntern(), registrations);
    }

    #! Restores lazy registrations; see restoreLazy()
    private:internal static restoreLazyIntern(list<hash<auto>> registrations) {
        list<hash<auto>> keep = ();
        foreach hash<auto> h in (registrations) {
            if ((exists h.serial && app_serials{h.app} == h.serial) || DataProviderActionCatalog::waitsAfterRun(h)) {
                keep += h;
            }
        }
        if (!keep) {
            return;
        }
        string app = keep[0].app;
        lazyactionmap{app} = keep + (lazyactionmap{app} ?? ());
    }

    #! Runs a lazy registration
    /** A failure is retained as an initialization failure of the app, unless the registration was stopped (see
        isTransientFailure()), in which case it is restored and the exception is raised to the reader, or unless the
        app was deregistered meanwhile.  A registration that ends without either, as when its thread exits, is
        restored as well, and so is one whose failure could not be recorded (\c STACK-LIMIT-EXCEEDED).  One whose
        failure is stored has ended, also when a stop of the thread is raised after the store, when the catalog lock is
        released: it is not run again.  The restore and the end run with the cancellation of the thread deferred (see
        restoreLazy())
    */
    private:internal static doLazyInit(hash<auto> h, bool named) {
        bool settled;
        on_exit {
            if (!settled) {
                DataProviderActionCatalog::restoreLazy((h,));
            } else {
                # the registration has ended: what it registered is no longer replaced
                DataProviderActionCatalog::endLazyActionRegs(h.app, h.reg_id);
            }
        }
        # restored when this function ends
        code leave = sub (*bool no_worker) {
            bool log = !named && !h.left_out_logged;
            if (log) {
                h.left_out_logged = True;
            }
            DataProviderActionCatalog::leaveOut(h, named, log, no_worker);
        };
        if (DataProviderActionCatalog::isLeftOut(h)) {
            leave();
            return;
        }
        bool no_worker;
        *hash<ExceptionInfo> ex = DataProviderActionCatalog::runRegistration(h, \no_worker);
        # the app was removed meanwhile, as its start failed: the registration runs again after the next one; it is
        # restored when this function ends
        if (!(ex && DataProviderActionCatalog::isTransientFailure(ex))
                && DataProviderActionCatalog::waitsAfterRun(h)) {
            return;
        }
        if (!ex) {
            settled = True;
            return;
        }
        # what the registration needs could not run now: the next request runs it again
        if (no_worker && app_serials{h.app} == h.serial) {
            leave(True);
            return;
        }
        if (DataProviderActionCatalog::isTransientFailure(ex)) {
            if (DataProviderActionCatalog::cannotWait(ex.err)) {
                leave();
                return;
            }
            throw ex.err, ex.desc, ex.arg;
        }
        # nothing is retained for an app that is no longer the one registered
        if (app_serials{h.app} != h.serial) {
            settled = True;
            return;
        }
        # the registration has ended once its failure is stored: a stop of the thread that the release of the catalog
        # lock raises after the store then does not restore it, which would run it again with its failure retained
        *string path = DataProviderActionCatalog::failureOwnerPath(h.module_context);
        DataProviderActionCatalog::recordFailure(h.kind, h.app, h.action, ex, path, True, sub () {
            settled = True;
        });
    }

    #! Forgets the actions that an ended lazy registration registered; takes no lock and raises no exception
    /** Runs with the cancellation of the thread deferred, as restoreLazy() does: a stop of the thread raised when the
        failure of the registration was recorded would end its loop before the actions are forgotten
    */
    private:internal static endLazyActionRegs(string app, int reg_id) {
        defer_thread_cancel(\DataProviderActionCatalog::endLazyActionRegsIntern(), app, reg_id);
    }

    #! Forgets the actions that an ended lazy registration registered; see endLazyActionRegs()
    private:internal static endLazyActionRegsIntern(string app, int reg_id) {
        foreach hash<auto> i in (lazy_action_regs{app}.pairIterator()) {
            if (i.value == reg_id) {
                remove lazy_action_regs{app}{i.key};
            }
        }
        if (!lazy_action_regs{app}) {
            remove lazy_action_regs{app};
        }
    }

    #! Returns @ref True if an error says that a registration has to wait for a publication and this thread cannot
    private:internal static bool cannotWait(auto err) {
        return type(err) == Qore::Type::String && err == "SANDBOX-REGISTRATION-BUSY"
            && DataProviderActionCatalog::isWaitRefused();
    }

    #! Returns @ref True if this thread loads a module or publishes a value itself; see waitForPublication()
    private:internal static bool isWaitRefused() {
        return get_module_context_path() || Priv::_publishing_catalog_entry;
    }

    #! Ends the read of a registration that stays pending, as this thread cannot wait for a publication
    /** An initialization can read the catalog too: until the outermost read of the thread ends, a registration that is
        left out is not run again (see isLeftOut())

        @param h the registration
        @param named @ref True if the reader asked for one app or action, which gets the error
        @param log @ref True if the reader of a list is the first one to read it without the registration, which is
        reported to the log at the debug level

        @param no_worker @ref True if the registration needs a job that no thread could run (see runRegistration()); if
        not given, the reason for which this read left it out before, if it did

        @throw SANDBOX-REGISTRATION-BUSY the reader asked for one app or action
        @throw DATA-PROVIDER-LAZY-INIT-ERROR the same, if no thread could run the job that the registration needs
    */
    private:internal static leaveOut(hash<auto> h, bool named, bool log, *bool no_worker) {
        string key = DataProviderActionCatalog::leftOutKey(h);
        no_worker = no_worker ?? Priv::_left_out{key} ?? False;
        Priv::_left_out{key} = no_worker;
        string what = exists h.action ? sprintf("action %y of application %y", h.action, h.app)
            : sprintf("application %y", h.app);
        if (named) {
            # the text is not that of the host's code, which the reader may not see
            if (no_worker) {
                # a registration that made this read and ends with this error stays pending too
                Priv::_no_worker = "DATA-PROVIDER-LAZY-INIT-ERROR";
                throw "DATA-PROVIDER-LAZY-INIT-ERROR", sprintf("the registration of %s needs a job that no catalog "
                    "worker and no other thread could run; the registration stays pending: read again later", what);
            }
            throw "SANDBOX-REGISTRATION-BUSY", sprintf("the registration of %s has to wait for another thread, and %s",
                what,
                get_module_context_path()
                    ? "a thread that loads a module cannot wait for it; the registration stays pending: read again "
                        "after the load"
                    : "a thread that publishes a value cannot wait for it; the registration stays pending: read again "
                        "after the publication");
        }
        if (log) {
            DataProviderActionCatalog::reportModuleDiagnostic(LoggerLevel::LevelDebug, "a list comes without %s: its "
                "registration %s, and stays pending", what, no_worker
                    ? "needs a job that no catalog worker and no other thread could run"
                    : "has to wait for a publication of another thread, for which the reader cannot wait");
        }
    }

    #! Returns the key of a registration in the registrations that a read left out
    private:internal static string leftOutKey(hash<auto> h) {
        return sprintf("%s:%s/%s", h.kind, h.app, h.action ?? (h.reg_id ?? "").toString());
    }

    #! Returns @ref True if the current read of this thread left a registration out, and is not to run it
    /** One that needs a job that no thread could run is not run again by the same read, and one that has to wait for a
        publication is not while the thread cannot wait
    */
    private:internal static bool isLeftOut(hash<auto> h) {
        *bool no_worker = Priv::_left_out{DataProviderActionCatalog::leftOutKey(h)};
        return exists no_worker && (no_worker || DataProviderActionCatalog::isWaitRefused());
    }

    #! Runs a deferred registration, and returns its failure as plain data (see runForFailure())
    /** @param h the registration
        @param no_worker set to @ref True if the registration ended with the error of a read that it made, for which no
        catalog worker and no other thread could run the job (see runOnWorker()): this is not its failure.  An error
        of its own with the same error code after such a read is taken for that one
    */
    private:internal static *hash<ExceptionInfo> runRegistration(hash<auto> h, reference<bool> no_worker) {
        # the mark of a registration that this one runs in is kept
        *string outer = remove Priv::_no_worker;
        on_exit Priv::_no_worker = outer;
        *hash<ExceptionInfo> ex = DataProviderActionCatalog::runForFailure(sub () {
            DataProviderActionCatalog::doInitIntern(h);
        });
        no_worker = ex && Priv::_no_worker === ex.err;
        return ex;
    }

    #! Makes a registration pending again that has to wait, and ends the read of it; see leaveOut()
    /** @param h the registration
        @param named see leaveOut()
        @param no_worker see leaveOut()

        @return @ref False if it is not pending again, as what it registers is registered or pending
    */
    private:internal static bool leavePending(hash<auto> h, bool named, *bool no_worker) {
        bool log = !named && !h.left_out_logged;
        if (log) {
            h.left_out_logged = True;
        }
        h.left_out = True;
        if (!defer_thread_cancel(\DataProviderActionCatalog::restorePending(), h)) {
            return False;
        }
        DataProviderActionCatalog::leaveOut(h, named, log, no_worker);
        return True;
    }

    #! Runs a pending registration, and retains its failure as an initialization failure
    /** A stop of the thread that ended the registration (one that is pending, see stopPending()) is not its failure:
        nothing is recorded, and the exception is raised to the reader.  A registration that was pending is restored,
        and the next reader runs it again, as a lazy registration that a stop ended (see doLazyInit()), unless what it
        registers was registered or made pending again meanwhile, by itself before the stop or by another registration.
        A registration that runs at once (\a now, see runRegistrationNow()) is not restored: it was never pending, and
        it runs only where it was registered, under the sandbox that governs its registrant, if any (qore#9682)

        A registration that has to wait for a publication where this thread cannot wait (see cannotWait()) has not
        failed either, and is restored in the same way, once for each read: a reader of a list reads it without what
        the registration makes, and a reader that asked for one app or action gets the error.  The same holds for one
        that ended with the error of a read for which no thread could run the job (see runRegistration())

        @param h the registration
        @param now @ref True if the registration runs at once, on the registrant's thread
        @param named @ref True if the reader asked for one app or action
    */
    private:internal static doInit(hash<auto> h, bool now = False, bool named = True) {
        if (DataProviderActionCatalog::dropFailed(h)) {
            return;
        }
        if (!now && DataProviderActionCatalog::isLeftOut(h)) {
            DataProviderActionCatalog::leavePending(h, named);
            return;
        }
        bool no_worker;
        *hash<ExceptionInfo> ex = DataProviderActionCatalog::runRegistration(h, \no_worker);
        # the initialization of the module can have failed meanwhile, on another thread
        if (DataProviderActionCatalog::dropFailed(h)) {
            return;
        }
        if (ex) {
            if (DataProviderActionCatalog::isTransientFailure(ex) && DataProviderActionCatalog::stopPending()) {
                if (!now) {
                    defer_thread_cancel(\DataProviderActionCatalog::restorePending(), h);
                }
                throw ex.err, ex.desc, ex.arg;
            }
            if (!now && (no_worker || DataProviderActionCatalog::cannotWait(ex.err))
                    && DataProviderActionCatalog::leavePending(h, named, no_worker)) {
                return;
            }
            # the app was removed meanwhile, as its start failed: the action waits for the next one
            if (!now && DataProviderActionCatalog::waitsAfterRun(h)) {
                defer_thread_cancel(\DataProviderActionCatalog::restorePending(), h);
                return;
            }
            # a copy as plain data already
            DataProviderActionCatalog::recordFailure(h.kind, h.app, h.action, ex,
                DataProviderActionCatalog::failureOwnerPath(h.module_context), True);
        }
    }

    #! Records the module that makes a pending registration, and adds the rollback of what its initialization registers
    /** The initialization can run on another thread while the module is loaded.  The catalog lock is held

        @return the path and the name of the module, if the registration belongs to one (see registrationOwner())
    */
    private:internal static *hash<string, string> addPendingRegistrant(string app) {
        *hash<string, string> registrant = DataProviderActionCatalog::registrationOwner();
        *string path = registrant.firstKey();
        if (path.val() && path == get_module_context_path()) {
            ImplicitModuleTransaction::add(sub () {
                DataProviderActionCatalog::removeRegistrant(app, path);
            });
        }
        return registrant;
    }

    #! Removes what a module whose load failed registered for an app
    private:internal static removeRegistrant(string app, string path) {
        {
            # a module is not recorded as a contributor if it registered an action for later before the app was in the
            # catalog, also while the app was published for the first time, or if the app is dynamic.  A pending action
            # is not published, so this waits for no publication
            bool needs_lock = !lck.lockOwner();
            if (needs_lock) {
                lck.lock();
            }
            on_exit if (needs_lock) {
                DataProviderActionCatalog::unlockCatalog();
            }
            DataProviderActionCatalog::removePendingActionsOf(app, path);
            DataProviderActionCatalog::removeAwaitedModule(app, path);
            DataProviderActionCatalog::endSelfRefusal(app, path);
            DataProviderActionCatalog::removeAppProgram(app, path);
        }
        if (exists (*int serial = app_serials{app})) {
            DataProviderActionCatalog::rollbackContributor(app, serial, path);
        }
    }

    #! Removes a module whose load failed from the record of an app that waits for its next start; lck is held
    /** With the module go its ownership of the app and its claim that it refuses the app to sandboxed code (see
        deregisterFailedApp()): neither counts for a module that is loaded later, also not for one with the same path
    */
    private:internal static removeAwaitedModule(string app, string path) {
        if (*string module_name = awaited_apps{app}.modules{path}) {
            remove awaited_apps{app}.modules{path};
            remove awaited_apps{app}.statement;
            DataProviderActionCatalog::clearAwaitedPending(app, module_name);
        }
    }

    #! An app that waits for its next start is no longer pending in a module; lck is held
    /** @param app the app
        @param module_name the name of the module; another file of a module with this name can still have the app
    */
    private:internal static clearAwaitedPending(string app, string module_name) {
        hash<string, string> modules = awaited_apps{app}.modules;
        if (*string path = (select keys modules, modules{$1} == module_name)[0]) {
            # a module of the app with the same name: the declarations are not known, whatever the other one stated
            DataProviderSandboxState::setAppPending(module_name, app, path, False);
        } else {
            DataProviderSandboxState::clearAppPendingFor(module_name, app);
        }
    }

    #! Returns @ref True if there is a pending registration, and the initialization of its module did not fail
    /** If it has several modules, one that did not fail is enough (see makePendingAgain()).  Only the mark of a module
        counts: a module that is being loaded is not in the list of modules yet
    */
    private:internal static bool isPending(*hash<auto> h) {
        hash<string, string> owners = h.registered.owners ?* (h.registrant ?? {});
        return h && (!owners.firstValue().val() || DataProviderActionCatalog::withoutFailed(owners));
    }

    #! Returns the given modules without those whose initialization failed
    /** @param owners path -> name
    */
    private:internal static hash<string, string> withoutFailed(*hash<string, string> owners) {
        hash<string, string> rv = {};
        if (owners) {
            hash<auto> modules = get_module_hash();
            map rv{$1.key} = $1.value, owners.pairIterator(), !modules{$1.value}.init_failed;
        }
        return rv;
    }

    #! Returns the modules in which an app is pending, without those whose initialization failed
    /** The pending app of such a module is dropped (see isPending())

        @return the path and the name of each module; see registrationOwner()
    */
    private:internal static hash<string, string> getPendingOwners(string app) {
        return DataProviderActionCatalog::withoutFailed(DataProviderSandboxState::getPendingOwners(app));
    }

    #! Drops a pending registration, taken out to be run, if the initialization of the module that made it failed
    /** @return @ref True if it was dropped, with what its initialization registered for the app and the module
    */
    private:internal static bool dropFailed(hash<auto> h) {
        # an action that several modules registered goes on for the others (see makePendingAgain())
        *hash<string, string> kept = h.registered.owners;
        if (kept) {
            map DataProviderActionCatalog::removeRegistrant(h.app, $1),
                keys (kept - keys DataProviderActionCatalog::withoutFailed(kept));
        }
        if (DataProviderActionCatalog::isPending(h)) {
            return False;
        }
        if (!kept) {
            DataProviderActionCatalog::removeRegistrant(h.app, h.registrant.firstKey());
        }
        DataProviderCatalogLock al(lck, \DataProviderActionCatalog::deliverCatalogChanges());
        # nothing is expected any more, unless another registration was made meanwhile
        if (h.kind == "app" ? !appcache{h.app} && !initmap{h.app}
            : !app_actionmap{h.app}{h.action} && !initactionmap{h.app}{h.action}) {
            remove expected_initialization_map{h.app}{h.action ?? ""};
            if (!expected_initialization_map{h.app}) {
                remove expected_initialization_map{h.app};
            }
            if (h.kind == "app") {
                remove unregistered_init_map{h.app};
                DataProviderActionCatalog::clearFailedPending(h.app, h.module_owner);
            }
            ++catalog_revision;
        }
        return True;
    }

    #! An app is no longer pending in a module whose initialization failed; lck is held
    /** The modules of an app that waits for its next start stay recorded (see deregisterFailedApp())
    */
    private:internal static clearFailedPending(string app, *string module_name) {
        if (!awaited_apps{app}) {
            DataProviderSandboxState::clearAppPending(app);
            return;
        }
        if (module_name.val()) {
            DataProviderActionCatalog::clearAwaitedPending(app, module_name);
        }
    }

    #! Restores a pending registration that a stop ended (see doInit()), unless what it registers is registered or
    #! pending
    /** Runs with the cancellation of the thread deferred, as a stop is pending; it is raised at the next cancellation
        point.  It runs no code of a caller; for an action that several modules registered, it goes through these
        modules and reads the list of loaded modules (see withoutFailed()).  The catalog lock is released without a
        delivery of changes: a declaration that is restored here is delivered at the next release of the lock with a
        delivery

        @return @ref True if the registration is pending again
    */
    private:internal static bool restorePending(hash<auto> h) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            lck.unlock();
        }
        if (h.kind == "app") {
            if (!appcache{h.app} && !initmap{h.app}) {
                # the initialization can have removed the app itself: it is expected and pending again, for a sandboxed
                # caller of an object of its module too (see DataProviderSandboxCheck), without a statement about its
                # declarations then.  The state is set first, as in registerPendingApp()
                if (h.module_context.val()) {
                    DataProviderSandboxState::restoreAppPending(h.module_owner, h.app, h.module_context,
                        h.sandbox_allowed);
                }
                initmap{h.app} = h;
                if (!exists expected_initialization_map{h.app}{""}) {
                    expected_initialization_map{h.app}{""} = h.registrant.firstValue() ?? "";
                    ++catalog_revision;
                }
                return True;
            }
        } else if (!app_actionmap{h.app}{h.action} && !initactionmap{h.app}{h.action}) {
            # the load of one of several modules can have failed while the registration was running
            hash<string, string> owners = DataProviderActionCatalog::withoutFailed(h.registered.owners);
            if (owners && owners != h.registered.owners) {
                h = DataProviderActionCatalog::setKeptOwners(h, owners);
                expected_initialization_map{h.app}{h.action} = owners.firstValue();
                ++catalog_revision;
            }
            initactionmap{h.app}{h.action} = h;
            return True;
        }
        return False;
    }

%ifdef QoreDebug
    #! Debug helper: returns the number of pending trusted deferred host-handoff jobs (must be 0 when idle)
    static int dbgGetTrustedDeferredHostJobCount() {
        AutoLock al(trusted_deferred_host_lck);
        return trusted_deferred_host_jobs.size();
    }
%endif

    #! Runs initialization in the registration context of its module
    private:internal static doInitIntern(hash<auto> h) {
        *string save = _mod_init_ctx;
        *string save_owner = _mod_init_owner;
        *string save_load = _mod_init_load_ctx;
        *string save_name = _mod_init_name;
        *bool save_own_load = _mod_init_own_load;
        *int save_reg = _lazy_reg_id;
        *bool save_deferred = _trusted_deferred_init;
        *hash<auto> save_app = _app_init;
        on_exit {
            _app_init = save_app;
            _mod_init_ctx = save;
            _mod_init_owner = save_owner;
            _mod_init_load_ctx = save_load;
            _mod_init_name = save_name;
            _mod_init_own_load = save_own_load;
            _lazy_reg_id = save_reg;
            _trusted_deferred_init = save_deferred;
        }
        # code that is restricted and that a sandbox governs, or acts for such code, registers no deferred
        # initialization, and code that a sandbox governs only one that records no sandbox (qore#7745); so a stored
        # one is trusted code's or library code's, which may register also when a sandboxed reader runs it (see
        # DataProviderSandboxState::checkRegistrationOf())
        _trusted_deferred_init = True;
        # see registerPendingAppAction()
        if (h.kind == "app") {
            _app_init = {"app": h.app, "again": h.left_out ?? False};
        }
        # set only for lazy action registrations; see replaceAction()
        _lazy_reg_id = h.reg_id;
        _mod_init_ctx = h.module_context;
        _mod_init_owner = h.module_owner;
        # recorded only for lazy action registrations; see registrationModuleName()
        _mod_init_name = h.module_name;
        # capture the module load context in effect here, so that a module loaded by the
        # closure below can be told apart from this one and own what it registers itself
        _mod_init_load_ctx = get_module_context_path();
        # set only for a registration that runs at once
        _mod_init_own_load = h.own_load;
        # the action definitions that the initializer builds can name their owner for its registrations (see
        # DataProvider::runRegistrationScope()); the record ends with the initializer
        if (h.registered) {
            DataProviderActionCatalog::registerAgain(h.registered);
        } else {
            DataProvider::runRegistrationScope(h.init);
        }
        if (h.kind == "app") {
            DataProviderActionCatalog::checkAppInitialized(h.app);
        }
    }

    #! Records an app whose deferred initializer returned without registering it or raising an error
    /** Such an app stays declared for discovery, but no application getter returns it; see
        @ref getAppNamesNoInit()
    */
    private static checkAppInitialized(string app) {
        bool needs_lock = !lck.lockOwner();
        if (needs_lock) {
            lck.lock();
        }
        on_exit if (needs_lock) {
            DataProviderActionCatalog::unlockCatalog();
        }
        # an initializer can also register the app pending again, or fail and have the failure retained
        if (!appcache{app} && !initmap{app} && exists expected_initialization_map{app}{""}
                && !exists initialization_failure_map{app}{""}) {
            unregistered_init_map{app} = True;
            DataProviderSandboxState::dropAppStatement(app);
        }
    }
}
}

namespace Priv {
#! An action that DataProviderActionCatalog::prepareAction() prepared for its registration; module-private
/** DataProviderActionCatalog::checkActionDestination() sets where it goes, and DataProviderActionCatalog::storeAction()
    stores it
*/
hashdecl DataProviderPreparedActionInfo {
    #! the action definition, normalized and, if its callbacks ran at registration, completed by them
    hash<DataProviderActionInfo> action;
    #! the \c "app/action" key of the action
    string key;
    #! @ref True if the action keeps a deferred output type (\c get_output_type)
    bool has_get_output_type = False;
    #! for a duplicate: @ref True if the options that its \c get_options callback built are published into the action
    #! registered
    bool publish_deferred_options = False;
    #! @ref True if the callbacks of the action ran at registration, on the registering thread
    bool callbacks_ran = False;
    #! the exception of a \c get_options or \c get_output_type callback that ran at registration and failed, which is
    #! retained: that of \c get_options if the action still has it, as the output type is built only after the options
    *hash<ExceptionInfo> output_type_failure;
    #! the exception of a \c get_dynamic_options callback that ran at registration and failed, which is retained
    *hash<ExceptionInfo> options_failure;
    #! the registration as given, if its callbacks completed it at registration
    *hash<DataProviderActionInfo> completed_registration;
    #! @ref True if the \c get_dynamic_options callback added a \c get_output_type callback at registration
    bool output_type_added = False;
    #! where the action goes: \c "new", \c "replace" or \c "duplicate"; set by checkActionDestination()
    *string kind;
    #! for a duplicate: the action registered
    *hash<DataProviderActionInfo> act;
    #! for a duplicate: @ref True if its callbacks did not run for code that may not publish what it builds
    bool trusted_run = False;
    #! for a duplicate: @ref True if the output type that its callbacks built is published into the action registered
    bool publish_output_type = False;
    #! for a duplicate: @ref True if the options that its callbacks built are published into the action registered
    bool publish_options = False;
}

#! An application that was removed after a failed start and waits for its next one; module-private
/** See DataProviderActionCatalog::removeFailedApp()
*/
hashdecl DataProviderAwaitedAppInfo {
    #! the serial of the last registration of the application, if any, which the lazy registrations kept for it have
    *int serial;
    #! the modules of the application: path -> name
    hash<string, string> modules = {};
    #! the actions that the next start registers again; see DataProviderActionCatalog::staysForNextStart()
    *hash<string, bool> actions;
    #! set while the caller's claim that it refuses sandboxed code the application counts: the statement about the
    #! declarations of the application that counts without the claim
    *bool statement;
}

#! What the catalog keeps of an action that was taken out and is registered again; module-private
/** See DataProviderActionCatalog::makePendingAgain()
*/
hashdecl DataProviderKeptActionInfo {
    #! the action as it was registered
    hash<DataProviderActionInfo> action;
    #! the registration that the action came from, if a callback completed it
    *hash<DataProviderActionInfo> completed;
    #! the callback that gave the output type of the action
    *code output_type_callback;
    #! the callback that gave the options of the action (\c get_options)
    *code options_callback;
    #! the modules that registered the action: path -> name
    hash<string, string> owners = {};
}

thread_local *string _mod_init_ctx;
#! The name of the module whose path is in \c _mod_init_ctx; see DataProviderActionCatalog::registrationOwner()
thread_local *string _mod_init_owner;
#! The module load context in effect when the deferred initialization in progress was started
thread_local *string _mod_init_load_ctx;
#! @ref True if the initialization in progress runs at once, in the load of the module that it belongs to
/** See DataProviderActionCatalog::isOwnLoad()
*/
thread_local *bool _mod_init_own_load;
#! The name of the module that made the lazy action registration in progress
thread_local *string _mod_init_name;

#! The ID of the lazy action registration that the current thread runs, if any; see DataProviderActionCatalog
thread_local *int _lazy_reg_id;

#! True while the current thread runs the static initializers of the data provider module (see
#! DataProviderActionCatalog::runStaticInitOnWorker()); module-private
thread_local *bool _static_init_running;

#! The state of the lock of the static initializers of the data provider module; module-private
class StaticInitRun {
    public {
        #! the thread that holds the lock and runs the initializers, or @ref NOTHING (in the child of a fork(), kept if
        #! this thread made it, so that cycle checks find it; see DataProvider::checkStaticInitFork())
        static *int tid;

        #! the active run: \c {tid, fork_gen, done}, or @ref NOTHING when no run is in progress
        static *hash<auto> run;

        #! the initializers that the runs in progress have taken and not begun, a list for each; a nested run is last
        static list<list<code>> taken = ();

        #! monotonically incremented when a new run is published in DataProvider::runStaticInit()
        static int seq = 0;

        #! the threads that wait for the lock or the end of the active run: TID -> @ref True; see
        #! DataProviderActionCatalog::enterStaticInitWait()
        static hash<string, bool> waits = {};
    }
}

#! The fork generation (see Qore::get_fork_generation()) in which the current thread is a host thread that runs a job
#! for a catalog worker, if it is one (see DataProviderActionCatalog::startHostThread()); module-private
thread_local *int _host_worker;

#! The last job that a host thread was started for by the current thread: while it has not ended, the thread gets no
#! other host thread (see DataProviderActionCatalog::runOnWorker()); module-private
/** For the outermost job, initialization, read of a lazy value or run of the static initializers of the thread only
*/
thread_local *string _host_job;

#! True while the current thread, a catalog worker or a host thread, runs a job (see
#! DataProviderActionCatalog::runJob()); module-private
thread_local *bool _in_job;

#! The kind of the job that the current thread, a catalog worker or a host thread, is about to do, until the method
#! that does it takes it (see DataProviderActionCatalog::takeOwnJob()); module-private
thread_local *string _own_job;

#! True if the current thread, a catalog worker or a host thread, runs a job for a thread that runs the static
#! initializers of the data provider module and waits for it (see DataProviderActionCatalog::runJob()); module-private
/** Also in the child of a fork() in the job, unlike _host_worker: the job is a part of an initializer, so the
    initializers that had not begun wait there too until the job has ended
*/
thread_local *bool _host_static_init;

#! True while the current thread runs a deferred initialization that trusted code registered; module-private
thread_local *bool _trusted_deferred_init;

#! True while the current thread runs a registration that the value-aware checks allowed for code that a trusted
#! (governed) sandbox governs, detached from it (see DataProviderSandboxState::runRegistration()); module-private
thread_local *bool _checked_registration;

#! The lazy values that the current thread reads (\c "v:" + ID) and the apps that it initializes (\c "a:" + app),
#! innermost last; see DataProviderActionCatalog::readLazyValue()
thread_local *list<string> _lazy_frames;

#! True while this thread publishes a catalog value outside the catalog mutex
thread_local *bool _publishing_catalog_entry;

#! The pending application whose initialization the current thread runs (\c app), and if it runs again after it had to
#! wait for a publication (\c again); see DataProviderActionCatalog::registerPendingAppAction()
thread_local *hash<auto> _app_init;

#! The error code of the last read of this thread for which no catalog worker and no other thread could run the job,
#! while it runs a deferred registration or a job; see DataProviderActionCatalog::runRegistration(); module-private
thread_local *string _no_worker;

#! The deferred registrations that the current read of this thread left out, while it runs any: @ref True for one that
#! needs a job that no thread could run, @ref False for one that has to wait for a publication; see
#! DataProviderActionCatalog::leaveOut()
thread_local *hash<string, bool> _left_out;

#! The values that the catalog removed or replaced while this thread held its lock, released when it releases it
#! (see DataProviderActionCatalog::keepUntilUnlocked())
thread_local *list<auto> _catalog_released;
}
