# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProvider class definition

/* AbstractDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Constant replacement for a sensitive subtree in a request observation
public const string DataProviderRedactedValue = "[REDACTED]";

#! Reason why a data provider cannot replace its connection client in place
/** Passed in the \c "reason" key of the exception argument when
    @ref AbstractDataProvider::updateConnectionObjects() raises \c UPDATE-CONNECTION-UNSUPPORTED.

    When more than one reason applies, the most specific one takes precedence: @ref UCUR_SIGN_IN over
    @ref UCUR_WEBHOOK over @ref UCUR_POSITION over @ref UCUR_CLIENT.

    @since %DataProvider 3.76
*/
public enum UpdateConnectionUnsupportedReason : string {
    #! The provider holds a client or live connection that cannot be swapped in place
    UCUR_CLIENT = "client",

    #! The provider tracks a persistent account-specific cursor or position
    UCUR_POSITION = "position",

    #! The provider registered a remote webhook under the previous connection
    UCUR_WEBHOOK = "webhook",

    #! The new connection is not known to belong to the sign-in of the provider
    /** See @ref AbstractDataProvider::setConnectionSignIn()
    */
    UCUR_SIGN_IN = "sign-in",
}

#! Renewed token information for @ref AbstractDataProvider::updateConnectionToken()
/** @since %DataProvider 3.76
*/
public hashdecl ConnectionTokenInfo {
    #! The token type (e.g. \c "Bearer")
    string token_type = "Bearer";

    #! The access token
    string token;

    #! An optional OAuth2 refresh token
    *string refresh_token;

    #! An optional token expiry timestamp
    *date token_expiry;

    #! The mark of the sign-in that the token belongs to; see @ref AbstractDataProvider::setConnectionSignIn()
    *string sign_in;
}

#! The sign-in that the connection of a data provider belongs to
hashdecl ConnectionSignInState {
    #! The unique hash of the provider that this applies to; it does not apply to a copy, which has another one
    string owner;

    #! The mark of the sign-in, if the provider has one
    *string mark;

    #! True once a change of the connection was begun, also if it was refused or failed
    bool change_begun = False;
}

#! The outcome of one observed request
public hashdecl DataProviderRequestObservation {
    #! True when the provider returned normally, including a return of NOTHING
    bool success = False;
    #! True when the provider entered its request implementation
    bool dispatched = False;
    #! True when the effective request and successful response were captured without redaction or omissions
    bool complete = False;
    #! Snapshot of the input at dispatch, with sensitive fields redacted
    auto effective_request;
    #! Snapshot of the successful result, with sensitive fields redacted
    auto response;
    #! Safe failure category, either "preparation" or "execution"
    *string error;
}

/** @defgroup db_provider_upsert_results DB Provider Upsert Result Codes
    These are the results codes returned with single-record upsert actions
*/
#/@{
#! Indicates that the record was inserted
public const string UpsertResultInserted = "inserted";

#! Indicates that the record was updated
public const string UpsertResultUpdated = "updated";

#! Indicates that the upsert completed without distinguishing insertion from an unconditional update
/** Optimized database implementations can return this result when the final row state is verified but the backend
    does not expose whether the row was inserted or updated.
*/
public const string UpsertResultVerified = "verified";

#! Indicates that the record was left unchanged
public const string UpsertResultUnchanged = "unchanged";

#! Indicates that the record was deleted
public const string UpsertResultDeleted = "deleted";
#/@}

#! Base class for recording simulated data-provider requests
/** @since DataProvider 3.4
*/
public class AbstractSimulationRecorder {
    #! Records a simulated data-provider action
    /** @param app the data-provider application name
        @param action the data-provider action name
        @param input the input data passed to the action
        @param fidelity the simulation fidelity marker
    */
    abstract record(string app, string action, auto input, string fidelity = "app-simulator");

    #! Returns recorded simulated data-provider actions
    /** @param app optional data-provider application filter
        @param action optional data-provider action filter
        @return recorded simulated actions matching the optional filters
    */
    abstract list<hash<auto>> recorded(*string app, *string action);
}

#! Declares which entries of an option's hash value are sensitive
/** For an option whose value holds some entries with credentials among harmless ones, such as the headers of a
    connection, where \c sensitive would hide all of them.  @ref SensitiveOptionEntries judges the entries of a value
    with it.

    @par Example:
    @code{.py}
"headers": <ConnectionOptionInfo>{
    "type": "hash",
    "desc": "optional headers",
    "sensitive_entries": SensitiveOptionEntries::HttpHeaderEntries,
},
    @endcode

    @see @ref dataprovider_sensitive_entries

    @since %DataProvider 3.67
*/
public hashdecl SensitiveEntriesInfo {
    #! How the entries are judged: one of @ref SensitiveOptionEntries::Rules
    /** A value whose rule is not known (from a module that is newer than this one) is sensitive as a whole
    */
    string rule;

    #! The names of further entries that are always sensitive, compared without regard to case
    *list<string> names;

    #! The name of the option of the same declarations whose value lists the names of further sensitive entries
    *string names_option;
}

#! Base option info with common fields shared by DataProviderOptionInfo, ActionOptionInfo, and ConnectionOptionInfo
/** @since %DataProvider 3.1
*/
public hashdecl BaseOptionInfo inherits DisplayDescInfo {
    #! Is the option value sensitive?
    bool sensitive = False;

    #! Which entries of the option's hash value are sensitive, if the option is not sensitive as a whole
    /** @ref sensitive "sensitive" declares the whole value sensitive, also if this member is set

        @see @ref dataprovider_sensitive_entries

        @since %DataProvider 3.67
    */
    *hash<SensitiveEntriesInfo> sensitive_entries;

    #! List of allowed values (enum)
    *softlist<hash<Util::AllowedValueInfo>> allowed_values;

    #! Does the option accept values not defined in allowed_values too?
    bool allowed_values_creatable = False;

    #! List of allowed values for elements of list types (enum)
    *softlist<hash<Util::AllowedValueInfo>> element_allowed_values;

    #! Does the option accept values for elements not defined in element_allowed_values too?
    bool element_allowed_values_creatable = False;

    #! Any default value
    auto default_value;

    #! Any optional example value for the option
    auto example_value;

    #! The value that the remote system assumes when the option is not given, if it documents one
    /** An annotation to show beside the option only; it is never applied, pre-filled or sent, and it is not
        translated; see @ref dataprovider_remote_default_values

        @since DataProvider 3.11
    */
    auto remote_default_value;

    #! Free-form metadata on options
    *hash<auto> metadata;

    #! Messages related to the option
    *list<hash<UiMessageInfo>> messages;

    #! Any icon info for the option
    *string icon;

    #! Any image info for the option
    *string image;

    #! Optional UI type override for frontend rendering
    /** If not set, the UI should derive ui_type from the base type (e.g., @c "string" → @c "richtext").
        Set this to override the default mapping (e.g., @c "processor", @c "password", @c "file-picker").

        @since %DataProvider 3.3
    */
    *string ui_type;

    #! Required flag
    bool required = False;

    #! Is this option read-only?
    bool readonly = False;

    #! Is this option disabled?
    bool disabled = False;

    #! Should the option be preselected in UIs?
    bool preselected = False;

    #! Does any other option depend on this one?
    bool has_dependents = False;

    #! A list of other options that must be set before this option can be chosen
    /** Each element is either:
        - a string: a single option name that must have a value (e.g. @c "driver")
        - a string with @c "=": option must equal a specific value (e.g. @c "driver=jdbc")
        - a list of strings: a group where at least one must have a value

        @since %DataProvider 3.3
    */
    *softlist<softstring> depends_on;

    #! How to react to changes (e.g. @c "refetch" to reload options from the server)
    /** @since %DataProvider 3.3
    */
    *softlist<softstring> on_change;

    #! Will any expression specified by this option be handled by the server?
    /** @since %DataProvider 3.3
    */
    bool server_expression_handling = False;

    #! If True, allowed values should be populated from the pipeline input type's field names
    /** This marker tells host applications which options should get dynamic field-name allowed values
        from the preceding pipeline state's output type.

        @since %DataProvider 3.4
    */
    *bool input_field_names;
}

#! Data provider option info shared by data providers and the data provider index
/** @see
    - @ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo" for the option info of a data provider,
      with type objects
    - @ref DataProvider::IndexedDataProviderOptionInfo "IndexedDataProviderOptionInfo" for the option info of an
      action from the data provider index, with type descriptions

    @since %DataProvider 3.8
*/
public hashdecl DataProviderOptionBaseInfo inherits BaseOptionInfo {
    #! Is the option part of a required group?
    /** A required group is a group of options of which at least one must be set; each group name is an arbitrary
        string that is used to mark membership in the group by different options
    */
    *softlist<string> required_groups;

    #! Is the option exclusive with other options?
    *softlist<string> exclusive_with;

    #! A tag allowing allowed values to be returned dynamically as reference data
    /** The value is the name of the reference data; if allowed_values are not present, calls will be made to
        @ref DataProvider::AbstractDataProvider::getReferenceData() "AbstractDataProvider::getReferenceData()"
        in the available DataProvider when resolving application actions if this attribute is set
    */
    *string ref_data;

    #! A tag allowing element allowed values to be returned dynamically as reference data
    /** The value is the name of the reference data; if allowed_values are not present, calls will be made to
        @ref DataProvider::AbstractDataProvider::getElementReferenceData() "AbstractDataProvider::getElementReferenceData()"
        in the available DataProvider when resolving application actions if this attribute is set
    */
    *string element_ref_data;

    #! A tag allowing the default value for the option to be returned dynamically
    *string default_ref_data;

    #! Does the option support expressions?
    /** @ref False for an option whose value is data that must not be evaluated or template-expanded, such as a DPQL
        string, which has its own \c $ctx:value template references and backslash escapes; it is passed to actions
        as \c supports_expressions in @ref DataProvider::ActionOptionInfo "ActionOptionInfo"

        @ref nothing (the default) means that the option supports expressions; the member has no value unless it is
        set, like the other members of this hashdecl that other option hashdecls do not have, so that an option
        hash without it can still be converted to another option hashdecl, such as
        @ref ConnectionProvider::ConnectionOptionInfo "ConnectionOptionInfo"

        @since %DataProvider 3.9
    */
    *bool supports_expressions;
}

#! Data provider option info
/** @see @ref DataProvider::IndexedDataProviderOptionInfo "IndexedDataProviderOptionInfo" for the plain data form in
    actions from the data provider index
*/
public hashdecl DataProviderOptionInfo inherits DataProviderOptionBaseInfo {
    #! The option value type or types
    softlist<AbstractDataProviderType> type;
}

#! Data provider option info from the data provider index
/** The option's types are described by plain data; a type object can be created from each description with
    @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()"

    @since %DataProvider 3.8
*/
public hashdecl IndexedDataProviderOptionInfo inherits DataProviderOptionBaseInfo {
    #! Descriptions of the option value type or types
    softlist<hash<DataTypeInfo>> type_info;
}

/** @defgroup option_interaction_kinds Option Interaction Kinds
    The kinds of @ref DataProvider::DataProviderOptionInteraction "DataProviderOptionInteraction"

    @since %DataProvider 3.9
*/
#/@{
#! The option must not be set when the other option has the given value (or any value if none is given)
public const OI_Conflicts = "conflicts";
#! The option's default is \c default_value when the other option has the given value
public const OI_Default = "default";
#! The option has no effect when the other option has the given value or value type
public const OI_Ignored = "ignored";
#! The option has an effect only when the other option has the given value (or any value if none is given)
public const OI_Requires = "requires";
#/@}

#! The key in the \c metadata of an option that holds its interactions with other options
/** The value is a list of @ref DataProvider::DataProviderOptionInteraction "DataProviderOptionInteraction"
    hashes; see @ref DataProvider::AbstractDataProvider::getOptionInteractions()

    @since %DataProvider 3.9
*/
public const OptionInteractionsKey = "interactions";

#! The \c encoding_errors option of the data providers that read text
/** Says what input text that is not valid in its @ref character_encoding "character encoding" gives; the value is
    passed to the text reader (ex: @ref Qore::StreamReader "StreamReader" or
    @ref Qore::InputStreamLineIterator "InputStreamLineIterator"), which checks it; one of the
    @ref encoding_errors_constants "encoding error constants" below.
    - \c "raise" (the default): raises an \c INVALID-ENCODING exception
    - \c "latin1": the text that is not valid (a whole line, for data read by line) is read as \c ISO-8859-1, with
      its bytes
    - \c "keep": the text is kept in the encoding of the input as read, without a check

    The data providers that read text, such as the CSV, fixed-length, NDJSON, JSON file, EDIFACT and HL7 v2 read
    data providers, declare it as a constructor option; see @ref encoding_errors

    @since %DataProvider 3.12
*/
public const EncodingErrorsOptionInfo = <DataProviderOptionInfo>{
    "display_name": "Encoding errors",
    "short_desc": "What text that is not valid in its character encoding gives",
    "type": AbstractDataProviderTypeMap."string",
    "desc": "What input text that is not valid in its character encoding gives: `raise` (the default) raises an "
        "`INVALID-ENCODING` error, `latin1` reads the invalid text (a whole line, for data read by line) as "
        "`ISO-8859-1`, and `keep` keeps it in the input encoding without a check",
    "default_value": ENCODING_ERRORS_RAISE,
    "allowed_values": (
        <AllowedValueInfo>{
            "value": ENCODING_ERRORS_RAISE,
            "display_name": "Raise an error",
            "desc": "Raise an `INVALID-ENCODING` error for text that is not valid; the default",
        },
        <AllowedValueInfo>{
            "value": ENCODING_ERRORS_LATIN1,
            "display_name": "Read as Latin-1",
            "desc": "Read text that is not valid (a whole line, for data read by line) as `ISO-8859-1`, with its "
                "bytes",
        },
        <AllowedValueInfo>{
            "value": ENCODING_ERRORS_KEEP,
            "display_name": "Keep without a check",
            "desc": "Keep the text in the input encoding as read, without a check",
        },
    ),
};

#! A machine-readable interaction of an option with another option of the same data provider or action
/** Interactions are kept in the option's \c metadata under @ref OptionInteractionsKey, so they are carried
    unchanged into action options and the data provider index without changing the option hashdecls.  They
    describe what the code does when options are combined, such as a default that depends on another option, so
    that tools and agents do not have to derive it from the option descriptions.

    @par Example
    @code{.py}
"header_lines": <DataProviderOptionInfo>{
    ...
    "default_value": 0,
    "metadata": {
        OptionInteractionsKey: (<DataProviderOptionInteraction>{
            "kind": OI_Default,
            "option": "header_names",
            "value": True,
            "default_value": 1,
            "desc": "when `header_names` is `true`, one header line is assumed",
        },),
    },
},
    @endcode

    @since %DataProvider 3.9
*/
public hashdecl DataProviderOptionInteraction {
    #! The kind of interaction; see @ref option_interaction_kinds
    string kind;

    #! The name of the other option
    string option;

    #! The value of the other option that the interaction applies to; no value means any value
    auto value;

    #! The type of the other option's value that the interaction applies to (ex: \c "string"), if any
    *string value_type;

    #! The default value of this option, for @ref OI_Default
    auto default_value;

    #! A description of the interaction in markdown
    string desc;
}

#! Data provider summary info
public hashdecl DataProviderSummaryInfo inherits NameDescInfo {
    #! The name of the provider type
    string type;

    #! Does the data provider support reading
    bool supports_read = False;

    #! Does the data provider support record creation?
    bool supports_create = False;

    #! Does the data provider support record updates?
    bool supports_update = False;

    #! Does the data provider support record upserts (create or update)?
    bool supports_upsert = False;

    #! Does the data provider support record deletion?
    bool supports_delete = False;

    #! Does the data provider support native record searching?
    bool supports_native_search = False;

    #! Does the data provider support native / optimized bulk reads?
    /** if this is @ref False and \a supports_read is @ref True, the data provider will still support bulk read
        APIs but without any performance improvements for bulk data (simulated bulk reads)
    */
    bool supports_bulk_read = False;

    #! Native bulk read shapes supported by the data provider
    /** If not set, the provider is assumed to return
        @ref DataProvider::DataProviderShape::HashOfLists "HashOfLists" from bulk read APIs.  Providers that can preserve dense columnar data should include
        @ref DataProvider::DataProviderShape::BufferColumns "BufferColumns" or
        @ref DataProvider::DataProviderShape::DataFrameBlock "DataFrameBlock".

        @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_read_shapes;

    #! Does the data provider support native / optimized bulk creation?
    /** if this is @ref False and \a supports_creation is @ref True, the data provider will still support bulk write
        APIs but without any performance improvements for bulk data (simulated bulk creates)
    */
    bool supports_bulk_create = False;

    #! Native bulk create input shapes supported by the data provider
    /** If not set, the provider is assumed to accept
        @ref DataProvider::DataProviderShape::HashOfLists "HashOfLists".  Providers that can consume dense columnar data directly should include
        @ref DataProvider::DataProviderShape::BufferColumns "BufferColumns" or
        @ref DataProvider::DataProviderShape::DataFrameBlock "DataFrameBlock".

        @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_create_shapes;

    #! Does the data provider support native / optimized bulk upserts?
    /** if this is @ref False and \a supports_upsert is @ref True, the data provider will still support bulk upsert
        APIs but without any performance improvements for bulk data (simulated bulk upserts)
    */
    bool supports_bulk_upsert = False;

    #! Native bulk upsert input shapes supported by the data provider
    /** If not set, the provider is assumed to accept
        @ref DataProvider::DataProviderShape::HashOfLists "HashOfLists".  Providers that can consume dense columnar data directly should include
        @ref DataProvider::DataProviderShape::BufferColumns "BufferColumns" or
        @ref DataProvider::DataProviderShape::DataFrameBlock "DataFrameBlock".

        @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_upsert_shapes;

    #! Does the data provider support the request API?
    bool supports_request = False;

    #! Whether the request API can change provider or external state
    /** Producers must derive this value from implementation or protocol semantics.  Names, descriptions, and
        translated presentation text are not valid evidence.  An unset value must be treated conservatively.

        @since %DataProvider 3.7
    */
    *bool mutates_state;

    #! Does the data provider support children?
    bool supports_children = False;

    #! Does the data provider require transaction management?
    bool transaction_management = False;

    #! Does the data provider provide a record?
    bool has_record = False;

    #! Does this data provide support advanced search expressions?
    bool supports_search_expressions = False;

    #! Does this data provider support the event API / observer pattern?
    /**
        @since DataProvider 2.5
    */
    bool supports_observable = False;

    #! Message support
    /** This describes the data provider's support for output messages, if any, and the relationship to observed
        events, if any.

        @see dataprovider_message_support

        @since DataProvider 2.5
    */
    string supports_messages = MSG_None;

    #! Does the data provider support connections and connection status reporting?
    /** @since DataProvider 3.0
    */
    bool supports_connections = False;

    #! Does the data provider support automatic reconnection?
    /** @since DataProvider 3.0
    */
    bool supports_auto_reconnect = False;

    #! Can any child data providers offer API services (request - response data providers)?
    /** @since DataProvider 2.7
    */
    bool children_can_support_apis = False;

    #! Can any child data providers offer record-based providers?
    /** @since DataProvider 2.7
    */
    bool children_can_support_records = False;

    #! Can any child data providers support the observer pattern / event API?
    /** @since DataProvider 2.7
    */
    bool children_can_support_observers = False;

    #! Can any child data providers support messages?
    /** @since DataProvider 2.7
    */
    bool children_can_support_messages = False;

    #! Can any child data providers support transaction management?
    /** @since DataProvider 2.8
    */
    bool children_can_support_transactions = False;

    #! Are all children always of the same data provider class that support the same options?
    /** @since DataProvider 3.0
    */
    bool children_identical = False;

    #! Does the data provider support being used as a pipeline processor?
    /** @since %DataProvider 3.3
    */
    bool supports_pipeline_processor = False;

    #! Processor capability bitfield (DPC_* constants)
    /** @since %DataProvider 3.3
    */
    int processor_capabilities = 0;

    #! Can any child data providers support being used as pipeline processors?
    /** @since %DataProvider 3.3
    */
    bool children_can_support_pipeline_processors = False;
}

#! Data provider message and event info
public hashdecl DataProviderMessageInfo {
    #! The description of the message or event
    /** Markdown is supported
    */
    string desc;

    #! The data type of the message or event
    AbstractDataProviderType type;
}

#! Data provider message and event info from the data provider index
/** @since %DataProvider 3.8
*/
public hashdecl IndexedDataProviderMessageInfo {
    #! The description of the message or event
    /** Markdown is supported
    */
    string desc;

    #! Description of the data type of the message or event
    hash<DataTypeInfo> type_info;
}

/** @defgroup dataprovider_message_support Output Message Support

    These constants describe the data provider's support for output messages, if any, and the relationship to observed
    events, if any.

    @since DataProvider 2.5
*/
#/@{
#! No output type
/** The data provider does not support output messages
*/
public const string MSG_None = "NONE";

#! Synchronous output type, an output message is expected after each observed event
/** The data provider supports output messages, and an output message is expected after each input message.

    This can be used to support the server-side request-response API integration pattern
*/
public const string MSG_Sync = "SYNC";

#! Asynchronous output type, output can happen any time
/** Input (i.e. observed events) may not be related or supported
*/
public const string MSG_Async = "ASYNC";
#/@}

/** @defgroup signature_type_codes Signature Type Codes

    @since DataProvider 2.3
*/
#/@{
#! Indicates any valid expression that returns the given type (default)
public const ST_Any = 1;

#! Indicates any literal value of the given type; i.e. not an operator or other expression
public const ST_Value = 2;

#! The signature type indicates a string field name when used as an argument, and the type is the field type
/** In this case the value must always be a string (referring to the field name), and the type is always "any",
    referring to the fact that the final type reflects the field's type, which can be of any supported type
*/
public const ST_Field = 3;
#/@}

#! Maps signature type codes to descriptions
public const hash<string, string> SignatureTypeCodeMap = {
    ST_Any: "any",
    ST_Value: "value",
    ST_Field: "field reference",
};

#! Maps signature description values to integer codes
public const SignatureTypeDescMap = map {$1.value: $1.key.toInt()}, SignatureTypeCodeMap.pairIterator();

/** @defgroup expression_role_codes Expression Role Codes

    @since DataProvider 2.3
*/
#/@{
#! Indicates an expression that can be used in a search operation
public const int ER_Search = (1 << 0);

#! Indicates an expression that can be used in a field
public const int ER_Field = (1 << 1);

#! Indicates an expression that can be used in all contexts
public const ER_All = ER_Search | ER_Field;
#/@}

#! Role map from codes to descriptions
public const hash<string, string> RoleCodeMap = {
    ER_Search: "search",
    ER_Field: "field",
    ER_All: "all",
};

#! Role map from descriptions to codes
public const RoleDescMap = map {$1.value: $1.key.toInt()}, RoleCodeMap.pairIterator();

/** @defgroup logic_capability_codes Logic Capability Codes

    @since DataProvider 2.3
*/
#/@{
#! Indicates that boolean expressions can be combined with AND logic
public const int LC_And = (1 << 0);

#! Indicates that boolean expressions can be combined with OR logic
public const int LC_Or = (1 << 1);

#! Indicates that all logic capabilities are supported
public const LC_All = (LC_And | LC_Or);
#/@}

#! Logic map from codes to descriptions
public const hash<string, string> LogicCodeMap = {
    LC_And: "AND",
    LC_Or: "OR",
};

#! Logic map from descriptions to integer codes
public const LogicDescMap = map {$1.value: $1.key.toInt()}, LogicCodeMap.pairIterator();

#! Data provider signature argument info
public hashdecl DataProviderSignatureTypeInfo {
    #! Argument types
    AbstractDataProviderType type;

    #! The signature type code
    int type_code = ST_Any;
}

#! Data provider signature argument info from the data provider index
/** @since %DataProvider 3.8
*/
public hashdecl IndexedDataProviderSignatureTypeInfo {
    #! Description of the argument type
    hash<DataTypeInfo> type_info;

    #! The signature type code
    int type_code = ST_Any;
}

#! Data provider signature field type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureFieldType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."any",
    "type_code": ST_Field,
};

#! Data provider signature string value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureStringValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."string",
    "type_code": ST_Value,
};

#! Data provider signature optional string value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalStringValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*string",
    "type_code": ST_Value,
};

#! Data provider signature int value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureIntValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."int",
    "type_code": ST_Value,
};

#! Data provider signature *int value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalIntValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*int",
    "type_code": ST_Value,
};

#! Data provider signature bool value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureBoolValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."bool",
    "type_code": ST_Value,
};

#! Data provider signature *int value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalBoolValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*bool",
    "type_code": ST_Value,
};

#! Data provider signature list value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureListValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."list",
    "type_code": ST_Value,
};

#! Data provider signature optional list value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalListValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*list",
    "type_code": ST_Value,
};

#! Data provider signature optional string list value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalStringListValueType = <DataProviderSignatureTypeInfo>{
    "type": new ListDataType("*list<string>", StringType, True),
    "type_code": ST_Value,
};

#! Data provider signature hash value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureHashValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."hash",
    "type_code": ST_Value,
};

#! Data provider signature optional hash value type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalHashValueType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*hash",
    "type_code": ST_Value,
};

#! Data provider signature any type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureAnyType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."any",
    "type_code": ST_Any,
};

#! Data provider signature list type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureListType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."list",
    "type_code": ST_Any,
};

#! Data provider signature list type that also accepts @ref nothing and any other value, as a soft list does
/** A value that is not a list is a list with that value; @ref nothing is an empty list

    @since %DataProvider 3.11
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalSoftListType
        = <DataProviderSignatureTypeInfo>{
    "type": new SoftListDataType("*softlist<auto>", AutoType, True),
    "type_code": ST_Any,
};

#! Data provider signature bool type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureBoolType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."bool",
    "type_code": ST_Any,
};

#! Data provider signature optional bool type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalBoolType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*bool",
    "type_code": ST_Any,
};

#! Data provider signature int type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureIntType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."int",
    "type_code": ST_Any,
};

#! Data provider signature optional int type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalIntType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*int",
    "type_code": ST_Any,
};

#! Data provider signature string type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureStringType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."string",
    "type_code": ST_Any,
};

#! Data provider signature optional string type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalStringType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*string",
    "type_code": ST_Any,
};

#! Data provider signature date type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureDateType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."date",
    "type_code": ST_Any,
};

#! Data provider signature optional date type
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalDateType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*date",
    "type_code": ST_Any,
};

#! Data provider signature float type
/** @since DataProvider 3.3
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureFloatType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."float",
    "type_code": ST_Any,
};

#! Data provider signature optional float type
/** @since DataProvider 3.3
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalFloatType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*float",
    "type_code": ST_Any,
};

#! Data provider signature number type (accepts int, float, or number)
/** The argument's value is not converted: an expression gets the integer, float or number that it was given

    @since DataProvider 3.3
    @since %DataProvider 3.9 the type is @ref QoreNumericDataType instead of \c any, so an argument that is not a
    number is reported (\c DPQL-W004) and refused when the expression is verified
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureNumberType = <DataProviderSignatureTypeInfo>{
    "type": new QoreNumericDataType(),
    "type_code": ST_Any,
};

#! Data provider signature data type (string or binary)
/** @since DataProvider 3.3
    @since %DataProvider 3.9 the type is \c data instead of \c any, so an argument that is neither a string nor
    binary data is reported (\c DPQL-W004) and refused when the expression is verified
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureDataType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."data",
    "type_code": ST_Any,
};

#! Data provider signature optional data type (*string or *binary)
/** The type also accepts @ref nothing, which declares the argument optional

    @since DataProvider 3.3
    @since %DataProvider 3.9 the type is \c *data instead of \c any, so the argument is declared optional
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalDataType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."*data",
    "type_code": ST_Any,
};

#! Data provider signature optional any type
/** @since DataProvider 3.3
*/
public const hash<DataProviderSignatureTypeInfo> DataProviderSignatureOptionalAnyType = <DataProviderSignatureTypeInfo>{
    "type": AbstractDataProviderTypeMap."any",
    "type_code": ST_Any,
};

/** @defgroup dataprovider_expression_type_codes DataProvider Expression Type Codes

    @since DataProvider 2.3
*/
#/@{
#! Indicates an operator expression
public const DET_Operator = 1;

#! Indicates a function expression
public const DET_Function = 2;
#/@}

#! Maps DataProvider expression type codes to descriptions
public const hash<string, string> ExpressionTypeCodeMap = {
    DET_Operator: "operator",
    DET_Function: "function",
};

#! Maps DataProvider expression type descriptions to integer codes
public const ExpressionTypeDescMap = map {$1.value: $1.key.toInt()}, ExpressionTypeCodeMap.pairIterator();

/** @defgroup dataprovider_expression_subtype_codes DataProvider Expression Subtype Codes

    @since DataProvider 3.0
*/
#/@{
#! Indicates a generic subtyp
public const DES_Generic = 1;

#! Indicates a logical operator type
public const DES_LogicOperator = 2;
#/@}

#! Maps DataProvider expression subtype codes to descriptions
public const hash<string, string> ExpressionSubtypeCodeMap = {
    DES_Generic: "generic",
    DES_LogicOperator: "logic-operator",
};

#! Maps DataProvider expression subtype descriptions to integer codes
public const ExpressionSubtypeDescMap = map {$1.value: $1.key.toInt()}, ExpressionSubtypeCodeMap.pairIterator();

#! Data provider expression arg info
public hashdecl DataProviderArgInfo {
    #! Argument display name
    string display_name;

    #! Argument short description in plain text
    *string short_desc;

    #! The argument description
    string desc;

    #! Any default value
    auto default_value;

    #! Is the argument value sensitive?
    bool sensitive = False;

    #! List of allowed values (enum)
    /* In case the arg type is a list, then this will provide the discrete values that can appear in the list
    */
    *softlist<hash<Util::AllowedValueInfo>> allowed_values;

    #! Does the option accept values not defined in allowed_values too?
    *bool allowed_values_creatable;

    #! List of allowed values for elements of list types (enum)
    /* In case the option type is a list, then this will provide the discrete values that can appear in the list
    */
    *softlist<hash<Util::AllowedValueInfo>> element_allowed_values;

    #! Does the option accept values for elements not defined in element_allowed_values too?
    bool element_allowed_values_creatable;

    #! Any optional example value for the argument
    /** The value must be acceptable by the argument's type
    */
    auto example_value;

    #! A label hint for display before the argument
    *string label_before;

    #! A label hint for display after the argument
    *string label_after;

    #! Must the argument be written as a literal in the expression?
    /** If @ref True, the argument must be a literal that is known before the expression is expanded: a template
        reference, a field reference or another expression is refused when the expression is validated (see
        @ref DataProvider::AbstractDataProvider::getLiteralArgIssues() "AbstractDataProvider::getLiteralArgIssues()");
        a string must be valid in its encoding, a literal of another type is refused if the type of the argument's
        signature is a string type that does not accept it, and if the argument has @ref allowed_values and
        @ref allowed_values_creatable is not @ref True, the literal must be one of them (compared strictly, with
        @ref logical_absolute_equality_operator "===")

        @since DataProvider 3.18
    */
    *bool literal;
}

#! Data provider expression info shared by data providers and the data provider index
/** @see
    - @ref DataProvider::DataProviderExpressionInfo "DataProviderExpressionInfo" for the expression info of a data
      provider, with type objects
    - @ref DataProvider::IndexedDataProviderExpressionInfo "IndexedDataProviderExpressionInfo" for the expression
      info of an action from the data provider index, with type descriptions

    @since %DataProvider 3.8
*/
public hashdecl DataProviderExpressionBaseInfo {
    #! The type of expression; see @ref dataprovider_expression_type_codes
    int type;

    #! The expression subtype
    /** @see @ref dataprovider_expression_subtype_codes
    */
    int subtype = DES_Generic;

    #! The technical name or internal label used for the expression
    /** Must correspond to the key used in any expression hash
    */
    string name;

    #! The display name
    string display_name;

    #! The short description of the operation
    string short_desc;

    #! The description of the operation
    /** With markdown formatting
    */
    string desc;

    #! The symbol to use when rendering expressions
    string symbol;

    #! The groups that the expression belongs to
    softlist<string> groups = ("Miscellaneous",);

    #! The expression role code / bitfield
    /** @see @ref expression_role_codes
    */
    int role = ER_All;

    #! Whether the expression can be pushed down to the provider backend
    /** Set to @ref False for expressions that are available for generic client-side evaluation but have no native
        backend implementation in the current provider context.

        @since DataProvider 3.5
    */
    bool supports_pushdown = True;

    #! Whether the expression is internal: never offered for picking; drawn only inside the construct that makes it
    /** An internal expression is part of the expression form of another construct and is never written or chosen
        on its own.  A user interface does not offer it in a list of expressions to pick from or to wrap an
        expression in, and DPQL completion does not offer it; it is drawn only as part of the construct that makes
        it.  It is still a valid expression: it is parsed, evaluated, typed and serialized as part of that
        construct, and its \c role still gives the contexts where the construct can be used.

        @ref DP_FUNC_WILDCARD_ITEM is internal: it is the item of a list wildcard (<tt>[*]</tt>), which the accessors after
        the wildcard start from when they do not start with a field, as in <tt>\@matrix[*][0]</tt>; the wildcards
        themselves (@ref DP_FUNC_LIST_WILDCARD and @ref DP_FUNC_HASH_WILDCARD) are not internal.

        Expression info serialized as data (@ref DataProvider::DataProvider::getInfoAsData() "getInfoAsData()",
        @ref DataProvider::DataProvider::getIndexedInfo() "getIndexedInfo()", the \c expressions of
        @ref DataProvider::DpqlActionSession "DpqlActionSession") carries it as the boolean \c internal key of each
        expression, which is \c true only for an internal expression.

        @since %DataProvider 3.11
    */
    bool internal = False;

    #! Any template to render the expression
    /** Placeholders are:
        - $symbol: the expression symbol
        - $arg[n]: the nth argument (0-based index), followed optionally by a dot and attribute name to access attributes of
          argument hashes
        - $args: all arguments as a comma-separated list
    */
    *string render_template;

    #! Argument info
    *softlist<hash<DataProviderArgInfo>> arg_info;

    #! The last argument can be repeated indefinitely
    bool varargs = False;

    #! The minimum number of arguments
    /** If not set, the minimum is the number of arguments up to the last one that is not optional; see
        @ref AbstractDataProvider::getRequiredArgCount()

        @since DataProvider 3.9 also for expressions without \c varargs
    */
    *int min_args;

    #! Return type argument priority list
    /** A list of types that indicate the priority order when determining the final return type
        based on argument types; to determine the final return type, the first type in this list that matches
        any of the argument types is used as the return type; i.e. the earlier the type appears in this list, the
        higher its priority

        If there are no matches, the declared \a return_type is used; normally \c "any"

        This is useful for expressions that take multiple argument types and return different types depending on the
        argument types

        @note It is an error to set both this and \c return_type_first_arg to @ref True

        @since DataProvider 3.3
    */
    *list<string> return_type_arg_priority;

    #! Use the first argument's type as the return type
    /** If set to @ref True, the type of the first argument is used as the return type

        @note It is an error to set both this and \c return_type_arg_priority

        @since DataProvider 3.3
    */
    *bool return_type_first_arg;
}

#! Data provider expression info
public hashdecl DataProviderExpressionInfo inherits DataProviderExpressionBaseInfo {
    #! Argument types
    softlist<hash<DataProviderSignatureTypeInfo>> args;

    #! The return type
    AbstractDataProviderType return_type;
}

#! Data provider expression info from the data provider index
/** @since %DataProvider 3.8
*/
public hashdecl IndexedDataProviderExpressionInfo inherits DataProviderExpressionBaseInfo {
    #! Argument types, described by plain data
    softlist<hash<IndexedDataProviderSignatureTypeInfo>> args;

    #! Description of the return type
    hash<DataTypeInfo> return_type_info;
}

#! Range specification for DPQL slice accessors
/** Represents a range with optional start and end bounds.
    Either start or end (or both) must be present.
    Both bounds are inclusive (Qore-style).

    @since DataProvider 3.3
*/
public hashdecl DataProviderRangeSpec {
    #! Start index of the range (NOTHING for open start, e.g., <tt>[..5]</tt>)
    *int start;
    #! End index of the range (NOTHING for open end, e.g., <tt>[2..]</tt>)
    *int end;
}

#! Data provider field reference
public hashdecl DataProviderFieldReference {
    #! The field path of the field being referenced
    /** Dots separate the parts of the path, the keys read one after the other from the record; a dot that is part
        of a key is escaped with a backslash, and so is a backslash: \c "order.id" is the key \c id of the key
        \c order, and <tt>&quot;Unit\\\\.Price&quot;</tt> (the text <tt>Unit\\.Price</tt>) the key \c Unit.Price
        (@ref AbstractDataProvider::getFieldPath(), @ref AbstractDataProvider::escapeFieldPathKey(),
        @ref dpql_field_paths).  A query language names it by its keys, never by this text
        (@ref AbstractDataProvider::getFieldPathName())
    */
    string field;

    #! Pre-computed split field path segments (populated by @ref AbstractDataProvider::prepareExpression())
    /** When set, @ref AbstractDataProvider::evalGenericExpressionValue() skips the per-call regex split/unescape,
        which eliminates ~65% overhead for field reference evaluation in hot loops.

        @since DataProvider 3.3
    */
    *list<string> field_path;
}

#! Data provider template reference
/** Represents a contextual data reference resolved at runtime via callback.
    @par Syntax
    - Simple: \c $context:value (e.g., \c $static:account.id)
    - Bracketed: \c $context:{value with special chars}
    @since DataProvider 3.3
*/
public hashdecl DataProviderTemplateReference {
    #! Template context name (e.g., "static", "dynamic", "config")
    string tmpl_context;
    #! Template value path (e.g., "account.id", "threshold")
    string tmpl_value;
    #! Original raw text for round-trip serialization
    string raw;
}

#! Data provider expression
public hashdecl DataProviderExpression {
    #! Expression name
    string exp;

    #! Expression arguments
    /** Either values, field references (hash<DataProviderFieldReference>), or further expressions
        (hash<DataProviderExpression> values) to be evaluated
    */
    softlist<auto> args;
}

#! Data provider info shared by data providers and the data provider index
/** @see
    - @ref DataProvider::DataProviderInfo "DataProviderInfo" for the info of a data provider, with type objects
    - @ref DataProvider::IndexedDataProviderInfo "IndexedDataProviderInfo" for the data provider info of an action
      from the data provider index, with type descriptions

    @since %DataProvider 3.8
*/
public hashdecl DataProviderBaseInfo {
    #! Data provider name
    /** @note this is a dynamic attribute; it differs for different data providers of the same type
    */
    string name;

    #! Data provider display name
    string display_name;

    #! Data provider short description in plain text
    *string short_desc;

    #! A markdown description of the data provider
    /** @note this is a dynamic attribute; it differs for different data providers of the same type
    */
    *string desc;

    #! The name of the provider type
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    string type;

    #! Does the data provider support reading
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_read = False;

    #! Does the data provider support record creation?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_create = False;

    #! Does the data provider support record updates?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_update = False;

    #! Does the data provider support record upserts (create or update)?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_upsert = False;

    #! Does the data provider support record deletion?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_delete = False;

    #! Does the data provider support native record searching?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_native_search = False;

    #! Does the data provider support native / optimized bulk reads?
    /** if this is @ref False and \a supports_read is @ref True, the data provider will still support bulk read
        APIs but without any performance improvements for bulk data (simulated bulk reads)

        @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_bulk_read = False;

    #! Native bulk read shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_read_shapes;

    #! Does the data provider support native / optimized bulk creation?
    /** if this is @ref False and \a supports_creation is @ref True, the data provider will still support bulk write
        APIs but without any performance improvements for bulk data (simulated bulk creates)

        @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_bulk_create = False;

    #! Native bulk create input shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_create_shapes;

    #! Does the data provider support native / optimized bulk upserts?
    /** if this is @ref False and \a supports_upsert is @ref True, the data provider will still support bulk upsert
        APIs but without any performance improvements for bulk data (simulated bulk upserts)

        @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_bulk_upsert = False;

    #! Native bulk upsert input shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    *softlist<DataProviderShape> bulk_upsert_shapes;

    #! Does the data provider support the request API?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_request = False;

    #! Whether the request API can change provider or external state
    /** Producers must derive this value from implementation or protocol semantics.  Names, descriptions, and
        translated presentation text are not valid evidence.  An unset value must be treated conservatively.

        @since %DataProvider 3.7
    */
    *bool mutates_state;

    #! Does the data provider support children?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool supports_children = False;

    #! Does the data provider require transaction management?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool transaction_management = False;

    #! Does the data provider provide a record?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool has_record = False;

    #! Do we require search options to retrieve the record type?
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    bool record_requires_search_options = False;

    #! Does the data provider support creating new child providers?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    bool supports_child_create = False;

    #! Does the data provider support deleting new child providers?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    bool supports_child_delete = False;

    #! Does the data provider support adding new fields?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    bool supports_add_field = False;

    #! Does the data provider support updating existing fields?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    bool supports_update_field = False;

    #! Does the data provider support deleting fields?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    bool supports_delete_field = False;

    #! Does the data provider support a schema?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.2
    */
    bool supports_schema = False;

    #! Does this data provide support advanced search experssions?
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.2
    */
    bool supports_search_expressions = False;

    #! Does this data provider support the event API / observer pattern?
    /** If this is @ref True, then the data provider will inherit @ref Observable and can be observed

        @since DataProvider 2.5
    */
    bool supports_observable = False;

    #! Whether the source redelivers an event refused by an observer
    /** An exception from @ref DataProvider::Observer::update() "Observer::update()" refuses the event.
        When this flag is @ref True, the provider leaves the event unacknowledged and the source delivers it
        again, possibly after a back-off. With the default @ref False, a refused event may be lost.

        @see dataprovider_watch_delivery
        @since %DataProvider 3.13
    */
    bool supports_refusal_redelivery = False;

    #! Output message support
    /** @see dataprovider_message_support

        This attribute defines if the message API is supported by the data provider as well as the relationship to
        observable events, if any

        @since DataProvider 2.5
    */
    string supports_messages = MSG_None;

    #! Does the data provider support connections and connection status reporting?
    /** @since DataProvider 3.0
    */
    bool supports_connections = False;

    #! Does the data provider support automatic reconnection?
    /** @since DataProvider 3.0
    */
    bool supports_auto_reconnect = False;

    #! Can any child data providers offer API services (request - response data providers)?
    /** @since DataProvider 2.6
    */
    bool children_can_support_apis = False;

    #! Can any child data providers offer record-based providers?
    /** @since DataProvider 2.6
    */
    bool children_can_support_records = False;

    #! Can any child data providers support the observer pattern / event API?
    /** @since DataProvider 2.6
    */
    bool children_can_support_observers = False;

    #! Can any child data providers support messages?
    /** @since DataProvider 2.7
    */
    bool children_can_support_messages = False;

    #! Can any child data providers support transaction management?
    /** @since DataProvider 2.8
    */
    bool children_can_support_transactions = False;

    #! Are all children always of the same data provider class that support the same options?
    /** @since DataProvider 3.0
    */
    bool children_identical = False;

    #! Returns the schema type supported by this data provider
    /**
        @since DataProvider 2.2
    */
    *string schema_type;

    #! Required constructor option combinations
    /** If set it indicates that there are multiple possibilities for the set of required options for the data
        provider's hash constructor (if any); the format of this string is the required option names separated by
        commas (\c ","); multiple possibilities must be separated by pipe chars (<tt>|</tt>); ex:
        \c "client_id,client_secret,tenant|token";if this option is set, then the \c required attribute of options is
        ignored
    */
    *string required_constructor_options;

    #! Supported search logic capabilities
    /** This is a bitfield of capabilities; see @ref logic_capability_codes for more info
    */
    int search_logic_capabilities = LC_All;

    #! A hash of mapper key information
    /** @note
        - this is a static attribute; it is the same for all data providers of the same type
        - the \a handler keys are not returned as they are only valid at runtime
    */
    hash<string, hash<MapperRuntimeKeyInfo>> mapper_keys = Mapper::MapperKeyInfo;

    #! Connection event for event-based connection-capable data providers
    /** @since DataProvider 3.0
    */
    *string connection_event;

    #! Disconnection event for event-based connection-capable data providers
    /** @since DataProvider 3.0
    */
    *string disconnection_event;

    #! A list of child data providers in this data provider
    /** @note this is a dynamic attribute; it differs for different data providers of the same type
    */
    *list<string> children;

    #! Any optional provider-specific information
    *hash<auto> info;

    #! Does the data provider support being used as a pipeline processor?
    /** @since %DataProvider 3.3
    */
    bool supports_pipeline_processor = False;

    #! Processor capability bitfield (DPC_* constants)
    /** @since %DataProvider 3.3
    */
    int processor_capabilities = 0;

    #! Can any child data providers support being used as pipeline processors?
    /** @since %DataProvider 3.3
    */
    bool children_can_support_pipeline_processors = False;
}

#! Data provider info
/** @see @ref DataProvider::IndexedDataProviderInfo "IndexedDataProviderInfo" for the plain data form in actions from
    the data provider index
*/
public hashdecl DataProviderInfo inherits DataProviderBaseInfo {
    #! Constructor options supported by the data provider for the constructor variant taking a hash
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<DataProviderOptionInfo>> constructor_options;

    #! Create options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<DataProviderOptionInfo>> create_options;

    #! Upsert options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<DataProviderOptionInfo>> upsert_options;

    #! Search options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<DataProviderOptionInfo>> search_options;

    #! Request options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<DataProviderOptionInfo>> request_options;

    #! Child creation options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> child_create_options;

    #! Child deletion options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> child_delete_options;

    #! Add field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> add_field_options;

    #! Update field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> update_field_options;

    #! Delete field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> delete_field_options;

    #! Send message options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<DataProviderOptionInfo>> send_message_options;

    #! Pipeline processor options, if applicable
    /** @since %DataProvider 3.3
    */
    *hash<string, hash<DataProviderOptionInfo>> pipeline_processor_options;

    #! Expressions (operators and functions) supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.3
    */
    *hash<string, hash<DataProviderExpressionInfo>> expressions;

    #! hash of observable events and event types
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<DataProviderMessageInfo>> events;

    #! List of output message IDs and message types
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<DataProviderMessageInfo>> messages;
}

#! Data provider info from the data provider index
/** The types of options, expressions, events, and messages are described by plain data, so the info can be
    serialized, and reading it never requires the provider module that defines a type.
    @ref DataProvider::DataProvider::restoreIndexedInfo() "DataProvider::restoreIndexedInfo()" creates the
    @ref DataProvider::DataProviderInfo "DataProviderInfo" form with type objects, and
    @ref DataProvider::DataProvider::getIndexedInfo() "DataProvider::getIndexedInfo()" creates this form from it.

    @since %DataProvider 3.8
*/
public hashdecl IndexedDataProviderInfo inherits DataProviderBaseInfo {
    #! Constructor options supported by the data provider for the constructor variant taking a hash
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> constructor_options;

    #! Create options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> create_options;

    #! Upsert options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> upsert_options;

    #! Search options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> search_options;

    #! Request options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> request_options;

    #! Child creation options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> child_create_options;

    #! Child deletion options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> child_delete_options;

    #! Add field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> add_field_options;

    #! Update field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> update_field_options;

    #! Delete field options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.0
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> delete_field_options;

    #! Send message options supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> send_message_options;

    #! Pipeline processor options, if applicable
    /** @since %DataProvider 3.3
    */
    *hash<string, hash<IndexedDataProviderOptionInfo>> pipeline_processor_options;

    #! Expressions (operators and functions) supported by the data provider
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.3
    */
    *hash<string, hash<IndexedDataProviderExpressionInfo>> expressions;

    #! hash of observable events and event types
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<IndexedDataProviderMessageInfo>> events;

    #! List of output message IDs and message types
    /** @note this is a static attribute; it is the same for all data providers of the same type

        @since DataProvider 2.5
    */
    *hash<string, hash<IndexedDataProviderMessageInfo>> messages;
}

#! The members of @ref DataProvider::DataProviderInfo "DataProviderInfo" that hold option info
/** Each holds a hash of @ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo" hashes, or of
    @ref DataProvider::IndexedDataProviderOptionInfo "IndexedDataProviderOptionInfo" hashes in
    @ref DataProvider::IndexedDataProviderInfo "IndexedDataProviderInfo"

    @since %DataProvider 3.8
*/
public const DataProviderInfoOptionMembers = (
    "constructor_options", "create_options", "upsert_options", "search_options", "request_options",
    "child_create_options", "child_delete_options", "add_field_options", "update_field_options",
    "delete_field_options", "send_message_options", "pipeline_processor_options",
);

#! Data provider connection info
public hashdecl DataProviderConnectionInfo {
    #! Is the underlying transport connected?
    bool connected;

    #! Is a reconnect in progress?
    bool reconnecting;

    #! Is auto reconnect supported?
    bool auto_reconnect;

    #! Any target URL if available
    *string url;

    #! Additional data-provider-dependent connection information
    *hash<auto> info;
}

#! Data provider generic expression map
public const DataProviderGenericExpressions = cast<hash<string, hash<DataProviderExpressionInfo>>>(
    map {$1.key: $1.value."exp"}, AbstractDataProvider::GenericExpressionImplementations.pairIterator()
);

#! Returns all available expression metadata including module-conditional expressions
/** Use this function to get the complete expression map including module-conditional serialization expressions
    (YAML, JSON, XML) that are registered at module init time.

    @param locale optional presentation locale (since DataProvider 3.20). Without a locale the original
        definitions are returned.
        Use the localized copy for display and the original definitions for validation and evaluation.
        Missing or stale translations fall back to the original text. Technical names, symbols, types,
        allowed values and examples are preserved.
    @param discovery_opts optional catalog discovery options for @ref DataProviderPresentationCatalog

    @return a hash of expression name to DataProviderExpressionInfo; includes all built-in and extra expressions

    @since DataProvider 3.3
*/
public hash<string, hash<DataProviderExpressionInfo>> sub dp_get_all_expression_info(*string locale,
        *hash<auto> discovery_opts) {
    hash<string, hash<DataProviderExpressionInfo>> rv = DataProviderGenericExpressions;
    rv += AbstractDataProvider::getExtraExpressionInfo();
    if (locale.val()) {
        DataProviderPresentationCatalog catalog(DataProviderPresentation::defaultCatalogDomain(QoreApp::AppName),
            locale, discovery_opts);
        return dp_expression_texts(rv, string sub (string id, string source) {
            return catalog.lookupSourceMessage(id, source) ?? source;
        });
    }
    return rv;
}

#! Regular expression options
public const hash<auto> RegexOpts = {
    "RE_Caseless": RE_Caseless,
    "RE_DotAll": RE_DotAll,
    "RE_Extended": RE_Extended,
    "RE_MultiLine": RE_MultiLine,
    "RE_Unicode": RE_Unicode,
    "RE_Global": RE_Global,
    "RE_DollarEndOnly": RE_DollarEndOnly,
    # Short flag names (as emitted by DPQL parser from /pattern/flags syntax)
    "i": RE_Caseless,
    "s": RE_DotAll,
    "x": RE_Extended,
    "m": RE_MultiLine,
    "u": RE_Unicode,
    "g": RE_Global,
    "D": RE_DollarEndOnly,
};

#! Regular expression argument info
public const list<hash<DataProviderArgInfo>> RegularExpressionArgInfo = (
    <DataProviderArgInfo>{
        "display_name": "String value",
        "short_desc": "The string value to be matched to the next argument",
        "desc": "The string value to be matched to the next argument",
        "label_after": "~= /",
    },
    <DataProviderArgInfo>{
        "display_name": "Regular expression",
        "short_desc": "The regular expression to use to match with the first argument",
        "desc": "The regular expression to use to match with the first argument",
        "example_value": "^[A-Z][0-9]+$",
        "label_after": "/",
    },
    <DataProviderArgInfo>{
        "display_name": "Regex options",
        "short_desc": "The regular expression options to use when performing the match",
        "desc": "The regular expression options to use when performing the match",
        "allowed_values": (
            <AllowedValueInfo>{
                "display_name": "Dot matches newline?",
                "short_desc": "The dot '.' character matches also a newline",
                "desc": "The dot `.` character matches also a newline",
                "value": "RE_DotAll",
            },
            <AllowedValueInfo>{
                "display_name": "Extended regex?",
                "short_desc": "Ignores whitespace characters and enables comments prefixed by '#'",
                "desc": "Ignores whitespace characters and enables comments prefixed by `#`",
                "value": "RE_Extended",
            },
            <AllowedValueInfo>{
                "display_name": "Full Unicode?",
                "short_desc": "Character matches match the full Unicode character set",
                "desc": "Character matches match the full Unicode character set",
                "value": "RE_Unicode",
            },
            <AllowedValueInfo>{
                "display_name": "Ignore case?",
                "short_desc": "Ignore case when matching",
                "desc": "Ignore case when matching",
                "value": "RE_Caseless",
            },
            <AllowedValueInfo>{
                "display_name": "Multiline?",
                "short_desc": "Makes start-of-line '^' or end-of-line '$' match after or before any "
                    "newline in the subject string",
                "desc": "Makes start-of-line `^` or end-of-line `$` match after or before any "
                    "newline in the subject string",
                "value": "RE_MultiLine",
            },
            <AllowedValueInfo>{
                "display_name": "End of text only?",
                "short_desc": "An end-of-line '$' matches only at the very end of the text, not before a newline at "
                    "its end",
                "desc": "An end-of-line `$` matches only at the very end of the text, not before a newline at its "
                    "end; has no effect together with `RE_MultiLine`.  In SQL, this applies only to a `$` that is the "
                    "last character of the pattern",
                "value": "RE_DollarEndOnly",
            },
            <AllowedValueInfo>{
                "display_name": "Global?",
                "short_desc": "Match all occurrences, not just the first",
                "desc": "Match all occurrences, not just the first",
                "value": "RE_Global",
            },
        ),
    },
);

#! Returns all member names of a typed hash including inherited members
/** @param th the TypedHash to get member names from
    @return a list of all member names including inherited members

    @since %DataProvider 3.1
*/
list<string> sub dp_get_all_typed_hash_member_names(TypedHash th) {
    list<string> rv = map $1.getName(), th.getMembers();
    *TypedHash parent = th.getParentTypedHash();
    if (parent) {
        rv += dp_get_all_typed_hash_member_names(parent);
    }
    return rv;
}

#! The AbstractDataProvider class
public class AbstractDataProvider inherits Logger::LoggerWrapper, Qore::Serializable, AbstractDataProcessor {
    private:internal {
        #! The extra expression implementations (process-wide): the module-dependent ones that the module registers at
        #! initialization and those that trusted code registers
        /** Only this class's own methods reach it: not subclasses, other classes or code outside the module; see
            registerExpressionImplementation() (qore#9497)
        */
        static hash<auto> extra_expression_implementations = {};

        #! The operators of evalPlainComparison(), by the names that it takes
        const PlainComparisonOps = {
            DP_SEARCH_OP_EQ: DP_SEARCH_OP_EQ, DP_SEARCH_OP_NE: DP_SEARCH_OP_NE, DP_SEARCH_OP_LT: DP_SEARCH_OP_LT,
            DP_SEARCH_OP_LE: DP_SEARCH_OP_LE, DP_SEARCH_OP_GT: DP_SEARCH_OP_GT, DP_SEARCH_OP_GE: DP_SEARCH_OP_GE,
        };
    }

    public {
        #! Generic expression implementations for data providers without native search functionality
        const GenericExpressionImplementations = dp_add_value_args(ExtendedExpressionImplementations + {
            DP_OP_AND: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "subtype": DES_LogicOperator,
                    "name": DP_OP_AND,
                    "display_name": "and (&&)",
                    "short_desc": "Returns True if all arguments are True with logic short-circuiting",
                    "desc": "Returns `True` if all arguments are `True`; supports logic short-circuiting",
                    "symbol": "&&",
                    "groups": "Logical",
                    "args": (DataProviderSignatureBoolType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Boolean",
                            "short_desc": "A boolean expression or value",
                            "desc": "A condition; every one must be true",
                        },
                    ),
                    "varargs": True,
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return AbstractDataProvider::evalLogic(False, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return AbstractDataProvider::evalLogic(False, rec, exp, template_context);
                },
            },
            DP_OP_OR: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "subtype": DES_LogicOperator,
                    "name": DP_OP_OR,
                    "display_name": "or (||)",
                    "short_desc": "Returns True if at least one argument is True with logic short-circuiting",
                    "desc": "Returns `True` if at least one argument is `True`; supports logic short-circuiting",
                    "symbol": "||",
                    "groups": "Logical",
                    "args": (DataProviderSignatureBoolType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Boolean",
                            "short_desc": "A boolean expression or value",
                            "desc": "A condition; at least one must be true",
                        },
                    ),
                    "varargs": True,
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return AbstractDataProvider::evalLogic(True, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return AbstractDataProvider::evalLogic(True, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_NOT: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_NOT,
                    "display_name": "logical not (!)",
                    "short_desc": "This operator reverses the logical value of the argument",
                    "desc": "This operator reverses the logical value of the argument",
                    "symbol": "!",
                    "groups": "Logical",
                    "args": (DataProviderSignatureBoolType,),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Boolean",
                            "short_desc": "A boolean expression or value",
                            "desc": "A boolean expression or value; the operator will negate the value of the "
                                "expression",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_not(rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_not(rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_EQ: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_EQ,
                    "display_name": "equals (==)",
                    "short_desc": "Returns True if the two arguments are logically equal; types are converted if "
                        "necessary",
                    "desc": "Returns `True` if the two arguments are logically equal; types are converted if "
                        "necessary",
                    "symbol": "==",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; both values must be equal for the "
                                "overall expression to return `True`",
                            "label_after": "==",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; both values must be equal for the "
                                "overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_eq(rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_eq(rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_NE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_NE,
                    "display_name": "not equals (!=)",
                    "short_desc": "Returns True if the arguments are not equal",
                    "desc": "Returns `True` if the arguments are not equal; type conversions are performed",
                    "symbol": "!=",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; both values must not be equal for the "
                                "overall expression to return `True`",
                            "label_after": "!=",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; both values must not be equal for the "
                                "overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_not3(dp_cond_eq(rec, exp, template_context)) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_not3(dp_cond_eq(rec, exp, template_context));
                },
            },
            DP_SEARCH_OP_LT: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_LT,
                    "display_name": "less than (<)",
                    "short_desc": "Returns True if the first argument is strictly less than the second argument",
                    "desc": "Returns `True` if the first argument is strictly less than the second argument; type "
                        "conversions are performed if necessary",
                    "symbol": "<",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be strictly less than the second value "
                                "for the overall expression to return `True`",
                            "label_after": "<",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be strictly less than the second value "
                                "for the overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_LT, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_LT, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_LE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_LE,
                    "display_name": "less than or equals (<=)",
                    "short_desc": "Returns True if the first argument is less than or equal to the second argument",
                    "desc": "Returns `True` if the first argument is less than or equal to the second argument; type "
                        "conversions are performed if necessary",
                    "symbol": "<=",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be less than or equal to the second "
                                "value for the overall expression to return `True`",
                            "label_after": "<=",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be less than or equal to the second "
                                "value for the overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_LE, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_LE, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_GT: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_GT,
                    "display_name": "greater than (>)",
                    "short_desc": "Returns True if the first argument is strictly greater than the second argument",
                    "desc": "Returns `True` if the first argument is strictly greater than the second argument; type "
                        "conversions are performed if necessary",
                    "symbol": ">",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be strictly greater than the second "
                                "value for the overall expression to return `True`",
                            "label_after": ">",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be strictly greater than the second "
                                "value for the overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_GT, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_GT, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_GE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_GE,
                    "display_name": "greater than or equals (>=)",
                    "short_desc": "Returns True if the first argument is greater than or equal to the second argument",
                    "desc": "Returns `True` if the first argument is greater than or equal to the second argument; "
                        "type conversions are performed if necessary",
                    "symbol": ">=",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be greater than or equal to the second "
                                "value for the overall expression to return `True`",
                            "label_after": ">=",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; the first value must be greater than or equal to the second "
                                "value for the overall expression to return `True`",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_GE, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_order(DP_SEARCH_OP_GE, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_BETWEEN: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_BETWEEN,
                    "display_name": "between",
                    "short_desc": "Returns True if the first argument is greater than or equal to the second and "
                        "less than or equal to the third",
                    "desc": "Returns `True` if the first argument is greater than or equal to the second and less "
                        "than or equal to the third (inclusive on both bounds, like SQL `BETWEEN`)",
                    "symbol": "between",
                    "groups": "Comparison",
                    "render_template": "$arg[0] between $arg[1] and $arg[2]",
                    "args": (
                        DataProviderSignatureAnyType,
                        DataProviderSignatureAnyType,
                        DataProviderSignatureAnyType,
                    ),
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to compare",
                            "desc": "A value to compare; first value must be greater than or equal to the second "
                                "and less than or equal to the third for the overall expression to return `True`",
                            "label_after": "between",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Lower bound",
                            "short_desc": "The lower bound for the first argument",
                            "desc": "The lower bound for the first argument",
                            "label_after": "and",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Upper bound",
                            "short_desc": "The upper bound for the first argument",
                            "desc": "The upper bound for the first argument",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_range(DP_SEARCH_OP_LE, rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_range(DP_SEARCH_OP_LE, rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_IN: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_IN,
                    "display_name": "in",
                    "short_desc": "Returns True if the first argument is found in the second argument",
                    "desc": "Returns `True` if the first argument is found in the second argument",
                    "symbol": "in",
                    "groups": "Comparison",
                    "render_template": "$arg[0] in ($arg[1])",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    # the haystack may be supplied either as a single list argument (the canonical
                    # "(field, list)" form) or as a variable number of value arguments (the
                    # "(field, v1, v2, ...)" form that the DPQL parser produces)
                    "varargs": True,
                    "min_args": 2,
                    "arg_info": (
                        <DataProviderArgInfo>{
                            "display_name": "Value",
                            "short_desc": "A value to look for (needle)",
                            "desc": "A value to look for; first value must be found in the second for the overall "
                                "expression to return `True`",
                            "label_after": "in",
                        },
                        <DataProviderArgInfo>{
                            "display_name": "Search source",
                            "short_desc": "The value to look for the value in (haystack)",
                            "desc": "The value to look for the value in (haystack)",
                        },
                    ),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_in(rec, exp, template_context) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_in(rec, exp, template_context);
                },
            },
            DP_SEARCH_OP_REGEX: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_SEARCH_OP_REGEX,
                    "display_name": "regular expression match",
                    "desc": "regular expression operator; the first argument will be processed with the second as a "
                        "regular expression pattern",
                    "symbol": "regex",
                    "groups": "Comparison",
                    "render_template": "$arg[0] =~ /$arg[1]/$arg[2]",
                    "args": (
                        DataProviderSignatureStringType,
                        DataProviderSignatureStringType,
                        DataProviderSignatureOptionalStringListValueType,
                    ),
                    "arg_info": RegularExpressionArgInfo,
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return dp_cond_text(\dp_text_regex_match(), rec, exp, template_context,
                        \dp_values_regex_match()) ?? False;
                },
                "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp,
                        *hash<auto> template_context) {
                    return dp_cond_text(\dp_text_regex_match(), rec, exp, template_context,
                        \dp_values_regex_match());
                },
            },
            DP_EXPR_VALUE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_EXPR_VALUE,
                    "display_name": "value",
                    "short_desc": "Evaluates and returns a field reference value",
                    "desc": "Evaluates the given field reference and returns its value. "
                        "This allows field references to be used as standalone expressions.",
                    "symbol": "",
                    "args": (DataProviderSignatureAnyType,),
                    "return_type": AbstractDataProviderTypeMap."any",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], template_context);
                },
                "stands_for_argument": True,
            },
            DP_EXPR_TEMPLATE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": DP_EXPR_TEMPLATE,
                    "display_name": "template",
                    "short_desc": "Evaluates and returns a template reference value",
                    "desc": "Evaluates the given template reference via the registered callback and returns "
                        "its value. This allows template references to be used as standalone expressions.",
                    "symbol": "",
                    "args": (DataProviderSignatureAnyType,),
                    "return_type": AbstractDataProviderTypeMap."any",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    return AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], template_context);
                },
                "stands_for_argument": True,
            },
            DP_FUNC_INDEX: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Function,
                    "role": ER_All,
                    "name": DP_FUNC_INDEX,
                    "display_name": "index",
                    "short_desc": "Returns a single element from a list or string by index",
                    "desc": "Returns a single element from a list or a single character from a string by "
                        "index; supports negative indices",
                    "symbol": "index()",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureIntType),
                    "return_type": AbstractDataProviderTypeMap."any",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    auto value = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], template_context);
                    int index = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[1], template_context);
                    if (value.typeCode() == NT_STRING) {
                        int len = value.length();
                        int idx = index >= 0 ? index : len + index;
                        if (idx < 0 || idx >= len) {
                            return NOTHING;
                        }
                        return substr(value, idx, 1);
                    }
                    if (value.typeCode() != NT_LIST) {
                        throw "INVALID-OPERATION", sprintf("index accessor [%d] applied to value of "
                            "type %y; expected list or string", index, value.fullType());
                    }
                    int len = value.size();
                    int idx = index >= 0 ? index : len + index;
                    if (idx < 0 || idx >= len) {
                        return NOTHING;
                    }
                    return value[idx];
                },
            },
            DP_FUNC_SLICE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Function,
                    "role": ER_All,
                    "name": DP_FUNC_SLICE,
                    "display_name": "slice",
                    "short_desc": "Returns a sub-list from a list by indices and/or ranges",
                    "desc": "Returns a sub-list from a list by indices and/or ranges; supports negative indices "
                        "and open-ended ranges",
                    "symbol": "slice()",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
                    "varargs": True,
                    "return_type": AbstractDataProviderTypeMap."any",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    auto value = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], template_context);
                    if (value.typeCode() != NT_LIST) {
                        throw "INVALID-OPERATION", sprintf("slice accessor applied to non-list value of "
                            "type %y", value.fullType());
                    }
                    int len = value.size();
                    list<auto> result = ();
                    for (int i = 1; i < exp.args.size(); ++i) {
                        auto item = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[i], template_context);
                        if (item.typeCode() == NT_HASH) {
                            hash<auto> range = item;
                            int start = exists range.start
                                ? (range.start >= 0 ? range.start : len + range.start) : 0;
                            int end = exists range.end
                                ? (range.end >= 0 ? range.end : len + range.end) : len - 1;
                            if (start < 0) start = 0;
                            if (end >= len) end = len - 1;
                            for (int j = start; j <= end; ++j) {
                                push result, value[j];
                            }
                        } else {
                            int idx = item >= 0 ? item : len + item;
                            if (idx >= 0 && idx < len) {
                                push result, value[idx];
                            }
                        }
                    }
                    return result;
                },
            },
            DP_FUNC_KEY: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Function,
                    "role": ER_All,
                    "name": DP_FUNC_KEY,
                    "display_name": "key",
                    "short_desc": "Returns hash values by key",
                    "desc": "Returns hash values by one or more keys; for a single key returns the value directly; "
                        "for multiple keys returns a hash subset; when applied to a list, maps over each element",
                    "symbol": "key()",
                    "args": (DataProviderSignatureAnyType, DataProviderSignatureStringType),
                    "varargs": True,
                    "return_type": AbstractDataProviderTypeMap."any",
                },
                "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> template_context) {
                    auto value = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], template_context);
                    list<string> key_list = ();
                    for (int i = 1; i < exp.args.size(); ++i) {
                        key_list += AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[i], template_context);
                    }
                    return AbstractDataProvider::applyKeyAccessorImpl(value, key_list);
                },
            },
        });

        #! Generic search operator expressions
        /** The following are generic search operator expressions implemented for all data providers that do not
            provide native search functionality

            @since DataProvider 2.3
        */
        const GenericExpressions = map {$1.key: $1.value.exp}, GenericExpressionImplementations.pairIterator();

        #! A list of member names of the DataProviderSummaryInfo hashdecl (including inherited members)
        const DataProviderSummaryInfoKeys = dp_get_all_typed_hash_member_names(
            TypedHash::forName("DataProviderSummaryInfo"));

        #! 'Requires Result' option info
        const hash<DataProviderOptionInfo> RequiresResultOption = <DataProviderOptionInfo>{
            "display_name": "Requires result",
            "short_desc": "If True, the operation requires a result or affected records",
            "desc": "If `True`, then an operation that returns no result or affects no records results in an error",
            "type": AbstractDataProviderTypeMap."bool",
        };

        #! Generic record search options; see details below
        /** Each record-based data provider should support the following search options:
            - \c columns: a list of one or more field names; allows a subset of fields to be output in searches
            - \c limit: the maximum number of records to return; zero returns no records without sending a query
            - \c max_records: the maximum number of records to return or to affect; if more records are returned
              or affected, the operation results in an error; for data provider supporting transactions; this will
              normally result in a transaction rollback if a transaction is in progress
            - \c offset: the offset number in records to return
            - \c requires_result: if \c True, then an operation that returns no result or affects no records
              results in an error
        */
        const hash<auto> GenericRecordSearchOptions = {
            "columns": <DataProviderOptionInfo>{
                "display_name": "Columns",
                "short_desc": "Columns to include in output",
                "desc": "Allows a subset of fields to be output in searches",
                "type": AbstractDataProviderTypeMap."any",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "The limit on the number of records to return from the data provider",
                "desc": "The limit on the number of records to return from the data provider; additional "
                    "records are silently ignored. This option is normally enforced by the server interfaced by the "
                    "data provider",
                "type": AbstractDataProviderTypeMap."int",
            },
            "max_records": <DataProviderOptionInfo>{
                "display_name": "Max records",
                "short_desc": "The maximum number of records to return or to affect",
                "desc": "The maximum number of records to return or to affect; if more records are returned or "
                    "affected, the operation results in an error; for data providers supporting transactions, this "
                    "normally results in the mutation being rolled back. The framework verifies affected counts, and "
                    "providers can additionally enforce the limit transactionally",
                "type": AbstractDataProviderTypeMap."int",
            },
            "offset": <DataProviderOptionInfo>{
                "display_name": "Offset",
                "short_desc": "The offset in the record list for records to return",
                "desc": "The offset in the record list for records to return",
                "type": Priv::get_data_type(IntType),
            },
            "requires_result": RequiresResultOption,
        };

        #! Reserved child-provider name for the framework-injected generic "Make an API call" action
        /** When a data provider exposes a non-NOTHING value via @ref getRestClientForGenericCall(), the framework
            automatically injects a virtual child provider with this name. The child provider accepts arbitrary
            method/path/headers/query/body input and dispatches the request through the provider's authenticated
            REST client. The action catalog auto-registers a corresponding <tt>make-api-call</tt> DPAT_API action for every
            REST-capable app, pointing at this child.

            Do not use this name for any user-defined child provider; the framework reserves it.

            @since DataProvider 3.5
        */
        const string GenericApiCallChildName = "__call__";

        #! Action name used by the auto-injected generic "Make an API call" action
        /** @since DataProvider 3.5
        */
        const string GenericApiCallActionName = "make-api-call";

        #! Convention-based member name used by reflective REST-client discovery
        /** The default @ref getRestClientForGenericCallImpl() walks the actual class hierarchy of
            @c self for a member with this name, returning its value if the value is an object that
            responds to @c restDoRequest(). Every REST-based data provider in the qore qlib follows
            this convention (e.g. <tt>private { RestClientIo rest; }</tt>), so framework auto-injection
            works for them with no per-provider override required.

            @since DataProvider 3.5
        */
        const string GenericApiCallRestMemberName = "rest";

        #! Convention-based member name of the REST client that a watch data provider uses for its current look
        /** A provider whose client can be replaced while it polls takes the client in
            @ref GenericApiCallRestMemberName "rest" when a look starts, and makes all requests of the look with it.  It
            has it in a member with this name while the look runs, and only then: the member is empty again when the
            look has ended, also after an error.
            @ref DataProvider::AbstractWatchDataProviderBase::getServiceClockOffset()
            "AbstractWatchDataProviderBase::getServiceClockOffset()" takes the time of the service from this client.

            @since DataProvider 3.77
        */
        const string ActivePollRestMemberName = "active_poll_rest";

        #! Convention-based connection member name used by reflective REST-client discovery
        /** Some frameworks (notably the @c TypeScriptActionInterface module in module-v8) hold an
            @c AbstractConnection in a member named @c "conn" rather than storing the REST client
            directly. The default @ref getRestClientForGenericCallImpl() falls back to this convention
            when no direct @ref GenericApiCallRestMemberName "rest" member is found: it reads the
            @c conn member, calls @c get(False) on it to acquire the underlying client without
            establishing a network connection, and returns the client if it responds to
            @c restDoRequest().

            @since DataProvider 3.5
        */
        const string GenericApiCallConnectionMemberName = "conn";
    }

    private:internal {
        #! flag if callbacks are locked
        static bool callbacks_locked = False;

        #! reads the member with the REST client of a provider that the host lent to restricted code
        /** A capability that the module creates when it is loaded, or @ref nothing if it was loaded by code that may
            not create it; see getGenericApiCallMember() (qore#9939)
        */
        static *code<*object(AbstractDataProvider, string)> read_host_member
            = AbstractDataProvider::initHostMemberReader();

        #! static callback the returns a bool if the value needs dynamic resolution
        static code cb_value_needs_resolution;

        #! static callback for dynamic value resolution
        static code cb_resolve_value;

        #! static callback for template reference expansion
        /** @since DataProvider 3.3
        */
        static *code<auto(string, string, *hash<auto>)> cb_expand_template;

        #! static callback for resolving template reference types
        /** @since DataProvider 3.3
        */
        static *code<*AbstractDataProviderType(string, string, *hash<auto>)> cb_resolve_template_type;

        #! static callback for listing available template contexts
        /** @since DataProvider 3.3
        */
        static *code<auto(*hash<auto>)> cb_list_template_contexts;

        #! static callback for listing available template values for a context
        /** @since DataProvider 3.3
        */
        static *code<auto(string, string, *hash<auto>)> cb_list_template_values;

        #! flag if template callbacks are locked
        static bool template_callbacks_locked = False;

        #! Static builder callback that constructs the framework-injected generic API call child provider
        /** Signature: <tt>*AbstractDataProvider sub (object rest_client)</tt>; the argument is the value
            returned by @ref getRestClientForGenericCall() (typically a @c RestClientIo instance). The
            builder may return @ref NOTHING to indicate that the given client type is unsupported, in
            which case the framework skips auto-injection for that provider. The builder is normally
            registered once by the @c RestClientDataProvider module's init block.

            @since DataProvider 3.5
        */
        static *code<*AbstractDataProvider(object)> cb_build_generic_api_call_child;

        #! Optional debug info collector
        /** @since DataProvider 3.3
        */
        *AbstractDebugInfoCollector debug_collector;

        #! Flag: an ancestor provider already exposes the framework-injected generic API call child
        /** Set by @ref getChildProvider() and @ref getChildProviderEx() on every child handed out by a
            provider that itself exposes the @ref GenericApiCallChildName "__call__" child (or that has
            already inherited this flag), so that the generic API call provider appears exactly once, at
            the root of the provider tree.

            Without this flag the reflective REST-client discovery in
            @ref getRestClientForGenericCallImpl() matches every descendant provider as well, since the
            @ref GenericApiCallRestMemberName "rest" (or
            @ref GenericApiCallConnectionMemberName "conn") member is normally declared on a shared
            provider base class inherited by every provider in the app's tree. The resulting per-node
            copies are exact duplicates — the generic API call child is built from the REST client alone
            and carries no context from its parent — and the generic API call provider would even
            rediscover its own client member and advertise an infinitely-nested \c __call__ chain.

            @since DataProvider 3.5
        */
        bool generic_api_call_suppressed = False;

        #! The sign-in of the connection; see setConnectionSignIn()
        /** To be read and changed with \c connection_sign_in_lock held

            @since %DataProvider 3.81
        */
        transient *hash<ConnectionSignInState> connection_sign_in;

        #! Lock for \c connection_sign_in of all providers: held only to read or set it, without a call of other code
        static Mutex connection_sign_in_lock();
    }

    #! Creates the data provider
    /** Checks static initialization first (see DataProvider::checkStaticInit())

        @throw DATA-PROVIDER-LAZY-INIT-ERROR code that may not run the static initializers registered with
        DataProvider::registerStaticInitializer() is loading a module, or has no catalog worker to run them
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it ran the static initializers
    */
    constructor() {
        DataProvider::checkStaticInit();
    }

    #! Creates the data provider with the given Logger
    /** Checks static initialization first (see DataProvider::checkStaticInit())

        @throw DATA-PROVIDER-LAZY-INIT-ERROR code that may not run the static initializers registered with
        DataProvider::registerStaticInitializer() is loading a module, or has no catalog worker to run them
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it ran the static initializers
    */
    constructor(LoggerInterface logger) : LoggerWrapper(logger) {
        DataProvider::checkStaticInit();
    }

    #! Returns static provider information as data; no objects are returned
    /** @param with_type_info if @ref True then more type information will be returned in the response

        @note the \c name and \c children attributes are not returned as they are dynamic attributes
    */
    hash<auto> getInfoAsData(*bool with_type_info) {
        return DataProvider::getInfoAsData(getInfo(), with_type_info);
    }

    #! Returns data provider info
    hash<DataProviderInfo> getInfo() {
        hash<DataProviderInfo> rv();
        rv += getStaticInfoImpl() + {
            "children": getChildProviderNames(),
        };
        if (!rv.name) {
            rv.name = getName();
        }
        if (!rv.display_name) {
            rv.display_name = getDisplayName();
        }
        if (!rv.short_desc) {
            rv.short_desc = getShortDesc() ?? "no description available";
        }
        if (!rv.desc) {
            rv.desc = getDesc() ?? "no description available";
        }
        if (!exists rv.has_record) {
            rv.has_record = rv.supports_read;
        }
        if (self instanceof AbstractWatchDataProviderBase) {
            rv.supports_refusal_redelivery = True;
        }
        if (!rv.events && rv.supports_observable) {
            rv.events = getEventTypes();
        }
        if (!rv.messages && rv.supports_messages != MSG_None) {
            rv.messages = getMessageTypes();
        }
        if (!rv.info) {
            rv.info = getAdditionalInfo();
        }
        return rv;
    }

    #! Return data provider summary info
    hash<DataProviderSummaryInfo> getSummaryInfo() {
        hash<DataProviderInfo> info = getStaticInfoImpl();
        if (!info.name) {
            info.name = getName();
        }
        if (!info.display_name) {
            info.display_name = getDisplayName();
        }
        if (!info.short_desc) {
            info.short_desc = getShortDesc() ?? "no description available";
        }
        if (!info.desc) {
            info.desc = getDesc() ?? "no description available";
        }
        return cast<hash<DataProviderSummaryInfo>>(info{DataProviderSummaryInfoKeys});
    }

    #! Returns the data provider display name
    /** @since DataProvider 3.0
    */
    string getDisplayName() {
        hash<DataProviderInfo> info = getStaticInfoImpl();
        return info.display_name ?? AbstractDataField::getDisplayName(info.name ?? getName());
    }

    #! Returns the data provider short description
    /** @since DataProvider 3.0
    */
    *string getShortDesc() {
        hash<DataProviderInfo> info = getStaticInfoImpl();
        return info.short_desc ?? AbstractDataField::getShortDescription(info.desc ?? getDesc());
    }

    #! Returns the data provider description
    *string getDesc() {
        return getStaticInfoImpl().desc;
    }

    #! Returns additional provider-specific information
    /** @since DataProvider 3.0
    */
    *hash<auto> getAdditionalInfo() {
    }

    #! Creates the given record in the data provider from create action options
    /** @param options create action options

        @return the data written to the data provider

        @throw INVALID-OPERATION the data provider does not support record creation
        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record

        @since DataProvider 3.3
    */
    *hash<auto> createRecordWithOptions(*hash<auto> options) {
        return createRecord(options.rec, options - "rec");
    }

    #! Creates the given record in the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options; will be processed by validateCreateOptions()

        @return the data written to the data provider

        @throw INVALID-OPERATION the data provider does not support record creation
        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
    */
    *hash<auto> createRecord(hash<auto> rec, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        return createRecordImpl(rec, validateCreateOptions(create_options));
    }

    #! Creates the given records in the data provider from create action options
    /** @param options create action options

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
        @throw CREATE-RECORD-ERROR no \c recs option was given; an empty list of records creates no records

        @since DataProvider 3.3
    */
    *hash<auto> createRecordsBulkWithOptions(*hash<auto> options) {
        if (!exists options.recs) {
            throw "CREATE-RECORD-ERROR", sprintf("data provider %y (%s): no records were given to create; the "
                "\"recs\" option is required", getName(), self.className());
        }
        return createRecordsBulk(options.recs, options - "recs");
    }

    #! Completes the create operations made with this data provider
    /** Called once by the code running a create action after all of the action's records have been created; a data
        provider that buffers created records writes them to their destination here, so that errors are reported to
        the caller instead of being raised when the data provider is destroyed.

        A data provider that generates data in memory, for example a spreadsheet with no output location, returns it
        as the output of actions with the @ref DPAD_CREATE_OUTPUT "create-output" output data type.

        @return the output generated from the created records, if any; for actions with the
        @ref DPAD_CREATE_OUTPUT "create-output" output data type, a value of the action's output type (normally
        @ref GeneratedDataInfo, described by @ref GeneratedDataOutputDataType)

        @note
        - This is not a transaction commit; data providers that require transaction management are committed or
          rolled back with commit() and rollback() as before
        - The default implementation does nothing and returns no value

        @par Example
        @code{.py}
AbstractDataProvider prov = DataProvider::getFactoryObject("excelwrite", {"headers": ("sku", "qty")});
prov.createRecordsBulk({"sku": ("A-1", "B-2"), "qty": (5, 7)});
hash<GeneratedDataInfo> output = prov.finishCreate();
        @endcode

        @since %DataProvider 3.9
    */
    auto finishCreate() {
        return finishCreateImpl();
    }

    #! Creates the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are field names and values are either
        lists of field values or a single value that applies to all records
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
    */
    *hash<auto> createRecordsBulk(hash<auto> recs, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        create_options = validateCreateOptions(create_options);
        return createRecordsShapeIntern(recs, detectBulkHashShape(recs), create_options);
    }

    #! Creates the given records in the data provider from any supported bulk shape
    /** @param recs a shaped record block; supported shapes are @ref DataProviderShape::HashOfLists "HashOfLists",
        @ref DataProviderShape::BufferColumns "BufferColumns",
        @ref DataProviderShape::DataFrameBlock "DataFrameBlock", and a single row record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format

        @throw INVALID-OPERATION the data provider does not support record creation
        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code

        @since DataProvider 3.5
    */
    *hash<auto> createRecordsBulk(auto recs, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        create_options = validateCreateOptions(create_options);
        DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
        return createRecordsShapeIntern(recs, shape, create_options);
    }

    #! Creates the given shaped records in the data provider
    /** @param recs a shaped record block
        @param shape the shape of \a recs
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code

        @since DataProvider 3.5
    */
    *hash<auto> createRecordsShape(auto recs, DataProviderShape shape, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        create_options = validateCreateOptions(create_options);
        return createRecordsShapeIntern(recs, shape, create_options);
    }

    #! Creates the given records in the data provider
    /** @anchor dataprovider_create_records_bulk_list
        @param recs a list of hashes representing input records, where the keys are field names and values are field
        values; the records may have different fields: they are aligned, so that a field that a record does not have
        is @ref nothing in its row; a record with no fields is created as createRecord() creates it, also by a data
        provider that supports bulk creation (see @ref dataprovider_bulk_empty_records)
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values); @ref nothing for an empty list, which creates no record

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
        @throw CREATE-RECORD-ERROR an element of \a recs is not a hash; no record is written then
    */
    *hash<auto> createRecordsBulk(list<auto> recs, *hash<auto> create_options) {
        foreach auto rec in (recs) {
            if (rec.typeCode() != NT_HASH) {
                throw "CREATE-RECORD-ERROR", sprintf("Each record must be a hash; got type %y instead", rec.fullType());
            }
        }
        # an empty list is no records, not a single record with no value; records with different fields are aligned
        # as a RowRecords list is on every other path (qore#7980)
        return createRecordsShape(recs, DataProviderShape::RowRecords, create_options);
    }

    #! Creates the given records in the data provider
    /** @param stream a record stream for insert
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record

        @since DataProvider 3.3
    */
    *hash<auto> createRecordsBulk(AbstractDataProviderBulkRecordInterface stream, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        create_options = validateCreateOptions(create_options);
        hash<auto> rv;
        while (*auto recs = stream.getShapedValue()) {
            DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
            *hash<auto> r = createRecordsShapeIntern(recs, shape, create_options);
            # the blocks may have different fields; every column has one value for each record (qore#7933)
            rv = AbstractDataProcessor::appendHashListBlock(rv, r);
        }
        return rv;
    }

    #! Creates the given records in the data provider
    /** @param i a record iterator for insert
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)

        @throw CREATE-RECORD-ERROR the data provider raised an exception in the record creation operation; a sandbox
        or security policy denial (see @ref DataProvider::DpqlSandboxDenialErrorCodes "DpqlSandboxDenialErrorCodes")
        and an error that ended the work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) are raised
        with their own code
        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record

        @since DataProvider 3.3
    */
    *hash<auto> createRecordsBulk(HashListIterator i, *hash<auto> create_options) {
        checkCreate();
        on_error {
            # a sandbox or security policy denial is raised unchanged, as by the record updates and deletes
            # (qore#8947, qore#9135), and so is an error that ends the work of the thread
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "CREATE-RECORD-ERROR"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "CREATE-RECORD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        create_options = validateCreateOptions(create_options);
        hash<auto> rv;
        while (i.next()) {
            hash<auto> recs = i.getValue();
            # a record with no fields is created as createRecord() creates it (qore#7980)
            *hash<auto> r = recs
                ? createRecordsBulkIntern(recs, create_options)
                : createRecordsIntern(new ListIterator(({},)), create_options);
            # the blocks may have different fields; every column has one value for each record (qore#7933)
            rv = AbstractDataProcessor::appendHashListBlock(rv, r);
        }
        return rv;
    }

    #! Upserts the given record in the data provider from upsert action options
    /** @param options upsert action options

        @return see UpsertResultInserted and related constants for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations

        @since DataProvider 3.3
    */
    string upsertRecordWithOptions(*hash<auto> options) {
        return upsertRecord(options.rec, options - "rec");
    }

    #! Upserts the given record in the data provider
    /** @param rec a hash representing a single input record
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return see UpsertResultInserted and related constants for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations
    */
    string upsertRecord(hash<auto> rec, *hash<auto> upsert_options) {
        checkUpsert();
        return upsertRecordImpl(rec, validateUpsertOptions(upsert_options));
    }

    #! Upserts the given records in the data provider from upsert action options
    /** @param options upsert action options

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations
        @throw CREATE-RECORD-ERROR no \c recs option was given; an empty list of records upserts no records

        @since DataProvider 3.3
    */
    *list<string> upsertRecordsBulkWithOptions(*hash<auto> options) {
        if (!exists options.recs) {
            throw "CREATE-RECORD-ERROR", sprintf("data provider %y (%s): no records were given to upsert; the "
                "\"recs\" option is required", getName(), self.className());
        }
        return upsertRecordsBulk(options.recs, options - "recs");
    }

    #! Upserts the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are field names and values are either
        lists of field values or a single value that applies to all records to be upserted
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations
    */
    *list<string> upsertRecordsBulk(hash<auto> recs, *hash<auto> upsert_options) {
        checkUpsert();
        upsert_options = validateUpsertOptions(upsert_options);
        return upsertRecordsShapeIntern(recs, detectBulkHashShape(recs), upsert_options);
    }

    #! Upserts the given records in the data provider from any supported bulk shape
    /** @param recs a shaped record block; supported shapes are @ref DataProviderShape::HashOfLists "HashOfLists",
        @ref DataProviderShape::BufferColumns "BufferColumns",
        @ref DataProviderShape::DataFrameBlock "DataFrameBlock", and a single row record
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order

        @since DataProvider 3.5
    */
    *list<string> upsertRecordsBulk(auto recs, *hash<auto> upsert_options) {
        checkUpsert();
        upsert_options = validateUpsertOptions(upsert_options);
        DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
        return upsertRecordsShapeIntern(recs, shape, upsert_options);
    }

    #! Upserts the given shaped records in the data provider
    /** @param recs a shaped record block
        @param shape the shape of \a recs
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order

        @since DataProvider 3.5
    */
    *list<string> upsertRecordsShape(auto recs, DataProviderShape shape, *hash<auto> upsert_options) {
        checkUpsert();
        upsert_options = validateUpsertOptions(upsert_options);
        return upsertRecordsShapeIntern(recs, shape, upsert_options);
    }

    #! Upserts the given records in the data provider
    /** @anchor dataprovider_upsert_records_bulk_list
        @param recs a list of hashes representing input records, where the keys are field names and values are field
        values; records with different fields are split into neighbouring groups with the same set of fields in order,
        so that a field omitted from a record is not written as @ref nothing (which would overwrite stored data); a
        record with no fields is upserted as upsertRecord() upserts it, also by a data provider that supports bulk
        upserts (see @ref dataprovider_bulk_empty_records)
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values; an empty list for an empty list, which upserts no record

        @throw INVALID-OPERATION the data provider does not support upsert operations
        @throw UPSERT-RECORD-ERROR an element of \a recs is not a hash; no record is written then
    */
    *list<string> upsertRecordsBulk(list<auto> recs, *hash<auto> upsert_options) {
        # a failed upsert raises the error the provider raised, as for every other record shape: it is not a create
        # error (an on_error block copied from createRecordsBulk() wrapped it as CREATE-RECORD-ERROR, so the same
        # upsert raised another code by the shape of its records)
        foreach auto rec in (recs) {
            if (rec.typeCode() != NT_HASH) {
                # an upsert's input error, not a create's
                throw "UPSERT-RECORD-ERROR", sprintf("Each record to upsert must be a hash; got type %y instead",
                    rec.fullType());
            }
        }
        # an empty list is no records, not a single record with no value; records with different fields are split into
        # neighbouring groups with the same field set so omitted fields are not written as NULL (qore#10403)
        return upsertRecordsShape(recs, DataProviderShape::RowRecords, upsert_options);
    }

    #! Upserts the given records in the data provider
    /** @param stream a record stream for upserting records
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations

        @note For transactional providers, any per-call transaction covers one block of records from \a stream, not the
        blocks of the whole stream.

        @since DataProvider 3.3
    */
    *list<string> upsertRecordsBulk(AbstractDataProviderBulkRecordInterface stream, *hash<auto> upsert_options) {
        checkUpsert();
        upsert_options = validateUpsertOptions(upsert_options);
        list<string> rv;
        while (*auto recs = stream.getShapedValue()) {
            DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
            rv += upsertRecordsShapeIntern(recs, shape, upsert_options);
        }
        return rv;
    }

    #! Upserts the given records in the data provider
    /** @param i a record iterator for upserting records
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values

        @throw INVALID-OPERATION the data provider does not support upsert operations

        @since DataProvider 3.3
    */
    *list<string> upsertRecordsBulk(HashListIterator i, *hash<auto> upsert_options) {
        checkUpsert();
        upsert_options = validateUpsertOptions(upsert_options);
        list<string> rv;
        while (i.next()) {
            hash<auto> recs = i.getValue();
            # a record with no fields is upserted as upsertRecord() upserts it (qore#7980)
            if (!recs) {
                push rv, upsertRecordImpl({}, upsert_options);
            } else if (!supportsBulkUpsert()) {
                rv += map upsertRecordImpl($1, upsert_options), recs.contextIterator();
            } else {
                rv += upsertRecordsBulkImpl(recs, upsert_options);
            }
        }
        return rv;
    }

    #! Returns the first record matching the search action options
    /** @param options search action options

        @throw INVALID-OPERATION the data provider does not support reading
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 3.3
    */
    *hash<auto> searchFirstRecordWithOptions(*hash<auto> options) {
        return searchFirstRecord(options.where_cond, options - "where_cond");
    }

    #! Returns the first record matching the DPQL search expression
    /** @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 3.3
    */
    *hash<auto> searchFirstRecord(string dpql_where, *hash<auto> search_options) {
        return searchFirstRecord(DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Returns the first record matching the search options
    /** @param where_cond the search criteria; will be processed by processSearchParameters()
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 2.3
    */
    *hash<auto> searchFirstRecord(hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        *hash<auto> rv = search_options.limit === 0 ? NOTHING
            : searchFirstRecordImpl(processSearchParameters(where_cond, search_options), search_options);
        if (!rv && search_options.requires_result) {
            error("NO-DATA", "No record found for search: %y", where_cond);
        }
        return rv;
    }

    #! Returns the first record matching the search options
    /** @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw NO-DATA the \c required_result search option was set and no record was found
    */
    *hash<auto> searchFirstRecord(hash<auto> where_cond, *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        *hash<auto> rv = search_options.limit === 0 ? NOTHING
            : searchFirstRecordImpl(getSearchExpression(where_cond, search_options), search_options);
        if (!rv && search_options.requires_result) {
            error("NO-DATA", "No record found for search: %y", where_cond);
        }
        return rv;
    }

    #! Returns a single record matching the search action options
    /** @param options search action options

        @throw INVALID-OPERATION the data provider does not support reading
        @throw MULTIPLE-RECORDS-ERROR multiple records found
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 3.3
    */
    *hash<auto> searchSingleRecordWithOptions(*hash<auto> options) {
        return searchSingleRecord(options.where_cond, options - "where_cond");
    }

    #! Returns a single record matching the DPQL search expression
    /** @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw MULTIPLE-RECORDS-ERROR multiple records found
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 3.3
    */
    *hash<auto> searchSingleRecord(string dpql_where, *hash<auto> search_options) {
        return searchSingleRecord(DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Returns a single record matching the search options
    /** @param where_cond the search criteria; will be processed by processSearchParameters()
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw MULTIPLE-RECORDS-ERROR multiple records found
        @throw NO-DATA the \c required_result search option was set and no record was found

        @since DataProvider 2.3
    */
    *hash<auto> searchSingleRecord(hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        *hash<auto> rv = search_options.limit === 0 ? NOTHING
            : searchSingleRecordImpl(processSearchParameters(where_cond, search_options), search_options);
        if (!rv && search_options.requires_result) {
            error("NO-DATA", "No record found for search: %y", where_cond);
        }
        return rv;
    }

    #! Returns a single record matching the search options
    /** @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw MULTIPLE-RECORDS-ERROR multiple records found
        @throw NO-DATA the \c required_result search option was set and no record was found
    */
    *hash<auto> searchSingleRecord(*hash<auto> where_cond, *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        *hash<auto> rv = search_options.limit === 0 ? NOTHING
            : searchSingleRecordImpl(getSearchExpression(where_cond, search_options), search_options);
        if (!rv && search_options.requires_result) {
            error("NO-DATA", "No record found for search: %y", where_cond);
        }
        return rv;
    }

    #! Returns an iterator iterating all records
    /** @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
    */
    AbstractDataProviderRecordIterator getRecordIterator(*hash<auto> search_options) {
        checkRead();
        return searchRecords(NOTHING, validateSearchOptions(search_options));
    }

    #! Returns an iterator iterating all records with the bulk read API
    /** @param block_size the number of records in a read block; must be a positive number
        @param search_options the search options; will be processed by validateSearchOptions()

        @return a bulk record interface object that will return the records in bulk format

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading
    */
    AbstractDataProviderBulkRecordInterface getBulkRecordInterface(int block_size = 1000,
            *hash<auto> search_options) {
        checkRead();
        return searchRecordsBulk(block_size, NOTHING, validateSearchOptions(search_options));
    }

    #! Returns an iterator for zero or more records matching the search action options
    /** @param options search action options

        @return a bulk record interface object that will return the records in bulk format

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 3.3
    */
    AbstractDataProviderBulkRecordInterface searchRecordsBulkWithOptions(*hash<auto> options) {
        return searchRecordsBulk(options.block_size, options.where_cond, options - ("block_size", "where_cond"));
    }

    #! Returns an iterator for zero or more records matching the DPQL search expression
    /** @param block_size the number of records in a read block; must be a positive number
        @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @return a bulk record interface object that will return the records in bulk format

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 3.3
    */
    AbstractDataProviderBulkRecordInterface searchRecordsBulk(int block_size = 1000,
            string dpql_where, *hash<auto> search_options) {
        return searchRecordsBulk(block_size, DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param block_size the number of records in a read block; must be a positive number
        @param where_cond the search criteria; will be processed by processSearchParameters(); if there is no condition
        after this, getSearchExpression() is called without one, as a provider that overrides it can limit the records
        @param search_options the search options; will be processed by validateSearchOptions()

        @return a bulk record interface object that will return the records in bulk format

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 2.3
    */
    AbstractDataProviderBulkRecordInterface searchRecordsBulk(int block_size = 1000,
            *hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkRead();
        if (block_size <= 0) {
            throw "INVALID-BLOCK-SIZE", sprintf("block_size %d is invalid; the block size mst be a positive number",
                block_size);
        }
        search_options = validateSearchOptions(search_options);
        if (search_options.limit === 0) {
            return new DefaultBulkRecordInterface(block_size, emptySearch(search_options),
                search_options.requires_result, search_options.max_records, 0);
        }
        # a call without a condition comes here; the provider's getSearchExpression() can add a condition of its own
        return searchRecordsBulkImpl(block_size, processSearchParameters(where_cond, search_options)
            ?? getSearchExpression(NOTHING, search_options), search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param block_size the number of records in a read block; must be a positive number
        @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options; will be processed by validateSearchOptions()

        @return a bulk record interface object that will return the records in bulk format

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading
    */
    AbstractDataProviderBulkRecordInterface searchRecordsBulk(int block_size = 1000, *hash<auto> where_cond,
            *hash<auto> search_options) {
        checkRead();
        if (block_size <= 0) {
            throw "INVALID-BLOCK-SIZE", sprintf("block_size %d is invalid; the block size mst be a positive number",
                block_size);
        }
        search_options = validateSearchOptions(search_options);
        if (search_options.limit === 0) {
            return new DefaultBulkRecordInterface(block_size, emptySearch(search_options),
                search_options.requires_result, search_options.max_records, 0);
        }
        return searchRecordsBulkImpl(block_size, getSearchExpression(where_cond, search_options), search_options);
    }

    #! Returns an iterator for zero or more records matching the search action options
    /** param options search action options

        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 3.3
    */
    AbstractDataProviderRecordIterator searchRecordsWithOptions(*hash<auto> options) {
        return searchRecords(options.where_cond, options - "where_cond");
    }

    #! Returns an iterator for zero or more records matching the DPQL search expression
    /** @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 3.3
    */
    AbstractDataProviderRecordIterator searchRecords(string dpql_where, *hash<auto> search_options) {
        return searchRecords(DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** Text that is a number is compared with a number as that number, so a record with the text \c "5" in \c n is
        found by <tt>\@n == 5</tt> and by <tt>\@n == "5"</tt>, while searchQuery() finds it only by the second one; a
        condition that a database evaluates follows the rules of the database.

        @param where_cond the search criteria; will be processed by processSearchParameters(); if there is no condition
        after this, getSearchExpression() is called without one, as a provider that overrides it can limit the records
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 2.3
    */
    AbstractDataProviderRecordIterator searchRecords(*hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        if (search_options.limit === 0) {
            return emptySearch(search_options);
        }
        # a call without a condition comes here; the provider's getSearchExpression() can add a condition of its own
        return searchRecordsImpl(processSearchParameters(where_cond, search_options)
            ?? getSearchExpression(NOTHING, search_options), search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options; will be processed by validateSearchOptions()

        @throw INVALID-OPERATION the data provider does not support reading
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, or an invalid
        \c "not" argument
    */
    AbstractDataProviderRecordIterator searchRecords(*hash<auto> where_cond, *hash<auto> search_options) {
        checkRead();
        search_options = validateSearchOptions(search_options);
        if (search_options.limit === 0) {
            return emptySearch(search_options);
        }
        return searchRecordsImpl(getSearchExpression(where_cond, search_options), search_options);
    }

    #! Returns the exact query capabilities declared by this provider for @ref planQuery() and @ref searchQuery()
    /** Providers that do not override @ref getQueryCapabilitiesImpl() declare no native query support and
        \c complete_results = @ref False, preserving existing behavior unchanged.

        @param query optional query being planned
        @param query_opts optional execution options

        @return the declared @ref DataProviderQueryCapabilities

        @since DataProvider 3.77
    */
    hash<DataProviderQueryCapabilities> getQueryCapabilities(*hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts) {
        return getQueryCapabilitiesImpl(query, query_opts);
    }

    #! Plans a single-provider DPQL query without reading records
    /** Accepts the same options as @ref planQuery(). For a grouped or aggregate query, omitted
        @c max_groups and @c max_bytes default to 10000 and 67108864 respectively. Local execution
        still requires explicit permission and a scan limit.

        @throw DPQL-PARSE-ERROR the text is not a query
    */
    hash<DataProviderQueryPlan> planDpqlQuery(string text, *hash<DataProviderQueryOptions> query_opts,
            *hash<auto> search_options) {
        hash<DataProviderQuery> query = parseQueryText(text, search_options);
        return planQuery(query, textQueryOptions(query, query_opts), search_options);
    }

    #! Executes a single-provider DPQL query with the defaults of @ref planDpqlQuery()
    /** See @ref searchQuery() for execution limits and exceptions. */
    AbstractDataProviderRecordIterator searchDpqlQuery(string text, *hash<DataProviderQueryOptions> query_opts,
            *hash<auto> search_options) {
        hash<DataProviderQuery> query = parseQueryText(text, search_options);
        return searchQuery(query, textQueryOptions(query, query_opts), search_options);
    }

    private hash<DataProviderQuery> parseQueryText(string text, *hash<auto> search_options) {
        checkRead();
        return DataProvider::parseDpqlQuery(text, DataProviderGenericExpressions
            + getExpressionsWithOptions(search_options));
    }

    private static *hash<DataProviderQueryOptions> textQueryOptions(hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> opts) {
        if (!query.group_by && !(select query.output, exists $1.aggregate)) {
            return opts;
        }
        hash<DataProviderQueryOptions> bounded = opts ?? <DataProviderQueryOptions>{};
        bounded.max_groups = bounded.max_groups ?? 10000;
        bounded.max_bytes = bounded.max_bytes ?? 67108864;
        return bounded;
    }

    #! Plans a @ref DataProviderQuery without reading any records from the source
    /** Validates query structure, expression depth/size limits, and conflicting search options, then partitions
        clauses between source pushdown and local execution according to @ref getQueryCapabilities().

        @param query the typed query specification
        @param query_opts optional execution options (local work is off by default)
        @param search_options optional provider-specific search options (conflicting options such as \c columns or
        \c limit are refused)

        @return a @ref DataProviderQueryPlan describing the steps and any refusal problems or warnings

        @throw INVALID-OPERATION the data provider does not support reading

        @since DataProvider 3.77
    */
    hash<DataProviderQueryPlan> planQuery(hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts, *hash<auto> search_options) {
        checkRead();
        return DataProviderQueryPlanner::plan(self, query, query_opts, search_options);
    }

    #! Executes a @ref DataProviderQuery using the exact plan produced by @ref planQuery()
    /** If the plan is not executable, throws \c QUERY-NOT-EXECUTABLE before reading any records from the source.

        A comparison of text with a number is unknown, also with \c \<, \c \>, \c in and \c between and also if the
        source evaluates it, so a record with the text \c "5" in \c n is found by <tt>\@n == "5"</tt> and not by
        <tt>\@n == 5</tt>, while searchRecords() finds it by both.

        @param query the typed query specification
        @param query_opts optional execution options (local work is off by default)
        @param search_options optional provider-specific search options

        @return a record iterator yielding the query results

        @throw INVALID-OPERATION the data provider does not support reading
        @throw QUERY-NOT-EXECUTABLE the query cannot be executed under the provider's capabilities and \a query_opts
        (the \c arg member contains \c problems from the plan)
        @throw QUERY-LIMIT-EXCEEDED a runtime execution limit (\c max_scan_records, \c max_groups, \c max_bytes,
        \c max_requests, or \c max_time) was exceeded

        @since DataProvider 3.77
    */
    AbstractDataProviderRecordIterator searchQuery(hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts, *hash<auto> search_options) {
        hash<DataProviderQueryPlan> plan = planQuery(query, query_opts, search_options);
        if (!plan.executable) {
            list<string> descs = map sprintf("%s: %s", $1.code, $1.desc), plan.problems;
            throw "QUERY-NOT-EXECUTABLE",
                sprintf("query cannot be executed: %s", descs.join("; ")),
                {"problems": plan.problems, "plan": plan};
        }
        if (plan.execution_spec.limit_zero) {
            return new DataProviderQueryRecordIterator(NOTHING, plan.execution_spec);
        }
        return searchQueryImpl(plan);
    }

    #! Override in subclasses to declare exact native query capabilities
    /** @note Subclasses that declare native capabilities beyond \c supports_where (such as \c supports_output,
        \c supports_group_by, \c supports_having, \c supports_order_by, \c supports_limit, or \c supports_offset)
        MUST also override @ref searchQueryImpl() to execute those pushed clauses natively; the base
        @ref searchQueryImpl() forwards only \c source_where and \c search_options to @ref searchRecords().

        @since DataProvider 3.77
    */
    private hash<DataProviderQueryCapabilities> getQueryCapabilitiesImpl(*hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts) {
        return <DataProviderQueryCapabilities>{};
    }

    #! Override in subclasses to execute pushed query clauses natively
    /** The default implementation executes any pushed @c source_where via @ref searchRecords() and wraps the
        resulting iterator in @ref DataProviderQueryRecordIterator to run remaining clauses locally.

        @since DataProvider 3.77
    */
    private AbstractDataProviderRecordIterator searchQueryImpl(hash<DataProviderQueryPlan> plan) {
        hash<auto> spec = plan.execution_spec;
        AbstractDataProviderRecordIterator src = searchRecords(spec.source_where, spec.search_options);
        return new DataProviderQueryRecordIterator(src, spec);
    }

    #! Returns an iterator for zero or more records matching the search options according to an API request
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria; will be processed by processSearchParameters(); if there is no condition
        after this, getSearchExpression() is called without one, as a provider that overrides it can limit the records
        @param search_options the search options after processing by validateSearchOptions()

        This will execute the request and perform a default search on any record(s) returned

        @throw INVALID-OPERATION the data provider does not support reading records or the request / response API

        @since DataProvider 2.3
    */
    AbstractDataProviderRecordIterator requestSearchRecords(auto req, *hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        checkRead();
        checkRequest();
        # a call without a condition comes here; the provider's getSearchExpression() can add a condition of its own
        return requestSearchRecordsImpl(req, processSearchParameters(where_cond, search_options)
            ?? getSearchExpression(NOTHING, search_options), search_options);
    }

    #! Returns an iterator for zero or more records matching the search options according to an API request
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options after processing by validateSearchOptions()

        This will execute the request and perform a default search on any record(s) returned

        @throw INVALID-OPERATION the data provider does not support reading records or the request / response API
    */
    AbstractDataProviderRecordIterator requestSearchRecords(auto req, *hash<auto> where_cond,
            *hash<auto> search_options) {
        checkRead();
        checkRequest();
        return requestSearchRecordsImpl(req, getSearchExpression(where_cond, search_options), search_options);
    }

    #! Updates a single record using update action options
    /** @param options update action options

        @returns @ref True if the record was updated, @ref False if not (no record found)

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw UPDATE-SINGLE-RECORD-ERROR more than one record matched the update

        @since DataProvider 3.3
    */
    bool updateSingleRecordWithOptions(*hash<auto> options) {
        return updateSingleRecord(options.set, options.where_cond, options - ("set", "where_cond"));
    }

    #! Updates a single record matching the search options
    /** @param set the hash of field data to set; will be processed by processFieldValues(); a key present with
        @ref nothing or @ref NULL sets the field to empty without substituting any field default (a mandatory field
        raises an error and leaves the record unchanged), while an omitted key leaves the field unchanged
        @param where_cond the search criteria; will be processed by processSearchParameters()
        @param search_options the search options; will be processed by validateSearchOptions()

        @returns @ref True if the record was updated, @ref False if not (no record found)

        @note A comparison (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between", \c "inRange", \c "in" and
        \c "not in") of a field that does not take text with an empty or blank string is an error
        (\c FIELD-VALUE-ERROR) at any level of the expression, also with the field on the right side.  Comparisons of two
        fields, of the result of another expression, with a template reference and with a field that the record type does
        not describe are not checked, and neither are operators for patterns and those that look for elements in a list
        field.  A condition for the items of a list or hash (ex: in \c any or \c select) is checked with the fields of
        the items if the list or hash is a field whose type describes them.

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)

        @since DataProvider 2.3
    */
    bool updateSingleRecord(hash<auto> set, hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkUpdate();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "UPDATE-RECORDS-ERROR"
                    && $1.err != "UPDATE-SINGLE-RECORD-ERROR" && !dp_raise_unchanged($1.err)) {
                rethrow "UPDATE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        return updateSingleRecordImpl(processFieldValues(set, search_options),
            getMutationSearchParameters(where_cond, search_options), search_options);
    }

    #! Updates a single record matching the search options
    /** @param set the hash of field data to set; will be processed by processFieldValues(); a key present with
        @ref nothing or @ref NULL sets the field to empty without substituting any field default (a mandatory field
        raises an error and leaves the record unchanged), while an omitted key leaves the field unchanged
        @param where_cond the search criteria; will be processed by processFieldValues(); an empty or blank string
        for a field that does not take text is an error (\c FIELD-VALUE-ERROR) and is never converted to the field's
        type
        @param search_options the search options; will be processed by validateSearchOptions()

        @returns @ref True if the record was updated, @ref False if not (no record found)

        @note The base type of a field decides whether it takes text, so a numeric database column refuses empty text
        also if the database could convert it.  A field with a union type that has a text alternative, and a field
        that takes any value, such as a database column whose native type has no type mapping, take empty text.  The
        values of comparison operators (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between",
        \c "inRange", \c "in" and \c "notIn", also in a \c "not" operator) are refused in the same way, and an empty
        \c "regex" pattern is refused in update and delete conditions (both hash conditions and expressions, including
        inside \c "not", \c "and" and \c "or").  The arguments of other pattern operators and of those that look for
        elements in a list field are not checked.

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw UPDATE-SINGLE-RECORD-ERROR more than one record matched the update
    */
    bool updateSingleRecord(hash<auto> set, hash<auto> where_cond, *hash<auto> search_options) {
        checkUpdate();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "UPDATE-RECORDS-ERROR"
                    && $1.err != "UPDATE-SINGLE-RECORD-ERROR" && !dp_raise_unchanged($1.err)) {
                rethrow "UPDATE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        return updateSingleRecordImpl(processFieldValues(set, search_options),
            getMutationSearchExpression(where_cond, search_options), search_options);
    }

    #! Updates zero or more records matching the update action options
    /** @param options update action options

        @return the number of records updated

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw MAX-RECORDS-EXCEEDED more than c max_records records were affected

        @since DataProvider 3.3
    */
    int updateRecordsWithOptions(*hash<auto> options) {
        return updateRecords(options.set, options.where_cond, options - ("set", "where_cond"));
    }

    #! Updates zero or more records matching the DPQL search expression
    /** @param set the hash of field data to set; a key present with @ref nothing or @ref NULL sets the field to empty
        without substituting any field default (a mandatory field raises an error and leaves records unchanged), while
        an omitted key leaves the field unchanged
        @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records updated

        @note A comparison (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between", \c "inRange", \c "in" and
        \c "not in") of a field that does not take text with an empty or blank string is an error
        (\c FIELD-VALUE-ERROR) at any level of the expression, also with the field on the right side.  Comparisons of two
        fields, of the result of another expression, with a template reference and with a field that the record type does
        not describe are not checked, and neither are operators for patterns and those that look for elements in a list
        field.  A condition for the items of a list or hash (ex: in \c any or \c select) is checked with the fields of
        the items if the list or hash is a field whose type describes them.

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)

        @since DataProvider 3.3
    */
    int updateRecords(hash<auto> set, string dpql_where, *hash<auto> search_options) {
        return updateRecords(set, DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set; a key present with @ref nothing or @ref NULL sets the field to empty
        without substituting any field default (a mandatory field raises an error and leaves records unchanged), while
        an omitted key leaves the field unchanged
        @param where_cond a hash for identifying the record(s) to be updated; will be processed by
        processSearchParameters(); if there is no condition after this, getSearchExpression() is called without one,
        as a provider that overrides it can limit the records
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records updated

        @note A comparison (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between", \c "inRange", \c "in" and
        \c "not in") of a field that does not take text with an empty or blank string is an error
        (\c FIELD-VALUE-ERROR) at any level of the expression, also with the field on the right side.  Comparisons of two
        fields, of the result of another expression, with a template reference and with a field that the record type does
        not describe are not checked, and neither are operators for patterns and those that look for elements in a list
        field.  A condition for the items of a list or hash (ex: in \c any or \c select) is checked with the fields of
        the items if the list or hash is a field whose type describes them.

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)

        @since DataProvider 2.3
    */
    int updateRecords(hash<auto> set, *hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkUpdate();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "UPDATE-RECORDS-ERROR"
                    && $1.err != "MAX-RECORDS-EXCEEDED" && !dp_raise_unchanged($1.err)) {
                rethrow "UPDATE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        # a call without a condition comes here; the provider's getSearchExpression() can add a condition of its own
        int rc = updateRecordsImpl(processFieldValues(set, search_options),
            getMutationSearchParameters(where_cond, search_options)
                ?? getMutationSearchExpression(NOTHING, search_options), search_options);
        checkAffectedRecordCount(rc, search_options);
        if (!rc && search_options.requires_result) {
            throw "UPDATE-RECORDS-ERROR", "no records updated but 'requires_result' is True";
        }
        return rc;
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set; a key present with @ref nothing or @ref NULL sets the field to empty
        without substituting any field default (a mandatory field raises an error and leaves records unchanged), while
        an omitted key leaves the field unchanged
        @param where_cond a hash for identifying the record(s) to be updated; will be processed by
        processFieldValues(); an empty or blank string for a field that does not take text is an error
        (\c FIELD-VALUE-ERROR) and is never converted to the field's type
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records updated

        @note The base type of a field decides whether it takes text, so a numeric database column refuses empty text
        also if the database could convert it.  A field with a union type that has a text alternative, and a field
        that takes any value, such as a database column whose native type has no type mapping, take empty text.  The
        values of comparison operators (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between",
        \c "inRange", \c "in" and \c "notIn", also in a \c "not" operator) are refused in the same way, and an empty
        \c "regex" pattern is refused in update and delete conditions (both hash conditions and expressions, including
        inside \c "not", \c "and" and \c "or").  The arguments of other pattern operators and of those that look for
        elements in a list field are not checked.

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw UPDATE-RECORDS-ERROR error updating records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw MAX-RECORDS-EXCEEDED more than c max_records records were affected
    */
    int updateRecords(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        checkUpdate();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DUPLICATE-RECORD" && $1.err != "UPDATE-RECORDS-ERROR"
                    && $1.err != "MAX-RECORDS-EXCEEDED" && !dp_raise_unchanged($1.err)) {
                rethrow "UPDATE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        int rc = updateRecordsImpl(processFieldValues(set, search_options),
            getMutationSearchExpression(where_cond, search_options), search_options);
        checkAffectedRecordCount(rc, search_options);
        if (!rc && search_options.requires_result) {
            throw "UPDATE-RECORDS-ERROR", "no records updated but 'requires_result' is True";
        }
        return rc;
    }

    #! Deletes zero or more records from delete action options
    /** @param options action options
        @return the number of records deleted

        @throw INVALID-OPERATION the data provider does not support record deletion
        @throw DELETE-RECORDS-ERROR error deleting records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw MAX-RECORDS-EXCEEDED more than c max_records records were affected

        @since DataProvider 3.3
    */
    int deleteRecordsWithOptions(*hash<auto> options) {
        return deleteRecords(options.where_cond, options - "where_cond");
    }

    #! Deletes zero or more records matching the DPQL search expression
    /**
        @param dpql_where the DPQL search expression string (e.g. \c '\@name == "John"')
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records deleted

        @note A comparison (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between", \c "inRange", \c "in" and
        \c "not in") of a field that does not take text with an empty or blank string is an error
        (\c FIELD-VALUE-ERROR) at any level of the expression, also with the field on the right side.  Comparisons of two
        fields, of the result of another expression, with a template reference and with a field that the record type does
        not describe are not checked, and neither are operators for patterns and those that look for elements in a list
        field.  A condition for the items of a list or hash (ex: in \c any or \c select) is checked with the fields of
        the items if the list or hash is a field whose type describes them.

        @throw INVALID-OPERATION the data provider does not support record deletion
        @throw DELETE-RECORDS-ERROR error deleting records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)

        @since DataProvider 3.3
    */
    int deleteRecords(string dpql_where, *hash<auto> search_options) {
        return deleteRecords(DataProvider::parseDpqlExpression(dpql_where), search_options);
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted; will be processed by
        processSearchParameters(); if there is no condition after this, getSearchExpression() is called without one,
        as a provider that overrides it can limit the records
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records deleted

        @note A comparison (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between", \c "inRange", \c "in" and
        \c "not in") of a field that does not take text with an empty or blank string is an error
        (\c FIELD-VALUE-ERROR) at any level of the expression, also with the field on the right side.  Comparisons of two
        fields, of the result of another expression, with a template reference and with a field that the record type does
        not describe are not checked, and neither are operators for patterns and those that look for elements in a list
        field.  A condition for the items of a list or hash (ex: in \c any or \c select) is checked with the fields of
        the items if the list or hash is a field whose type describes them.

        @throw INVALID-OPERATION the data provider does not support record deletion
        @throw DELETE-RECORDS-ERROR error deleting records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)

        @since DataProvider 2.3
    */
    int deleteRecords(*hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        checkDelete();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DELETE-RECORDS-ERROR" && $1.err != "MAX-RECORDS-EXCEEDED"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "DELETE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        # a call without a condition comes here; the provider's getSearchExpression() can add a condition of its own
        int rc = deleteRecordsImpl(getMutationSearchParameters(where_cond, search_options)
            ?? getMutationSearchExpression(NOTHING, search_options), search_options);
        checkAffectedRecordCount(rc, search_options);
        if (!rc && search_options.requires_result) {
            throw "DELETE-RECORDS-ERROR", "no records deleted but 'requires_result' is True";
        }
        return rc;
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted; will be processed by
        processFieldValues(); an empty or blank string for a field that does not take text is an error
        (\c FIELD-VALUE-ERROR) and is never converted to the field's type
        @param search_options the search options; will be processed by validateSearchOptions()

        @return the number of records deleted

        @note The base type of a field decides whether it takes text, so a numeric database column refuses empty text
        also if the database could convert it.  A field with a union type that has a text alternative, and a field
        that takes any value, such as a database column whose native type has no type mapping, take empty text.  The
        values of comparison operators (\c "==", \c "!=", \c "<", \c "<=", \c ">", \c ">=", \c "between",
        \c "inRange", \c "in" and \c "notIn", also in a \c "not" operator) are refused in the same way, and an empty
        \c "regex" pattern is refused in update and delete conditions (both hash conditions and expressions, including
        inside \c "not", \c "and" and \c "or").  The arguments of other pattern operators and of those that look for
        elements in a list field are not checked.

        @throw INVALID-OPERATION the data provider does not support record deletion
        @throw DELETE-RECORDS-ERROR error deleting records; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code
        @throw WHERE-ERROR the condition has an operator without an \c "arg" key, an unknown operator, an invalid
        \c "not" argument, or an empty \c "regex" pattern
        (a sandbox or security policy denial, as in @ref DataProvider::DpqlSandboxDenialErrorCodes
        "DpqlSandboxDenialErrorCodes", is raised with its own code)
        @throw MAX-RECORDS-EXCEEDED more than c max_records records were affected
    */
    int deleteRecords(*hash<auto> where_cond, *hash<auto> search_options) {
        checkDelete();
        search_options = validateSearchOptions(search_options);
        on_error {
            # a sandbox or security policy denial (qore#8947) and an error that ends the work of the thread are raised
            # unchanged
            if ($1.err != "DELETE-RECORDS-ERROR" && $1.err != "MAX-RECORDS-EXCEEDED"
                    && !dp_raise_unchanged($1.err)) {
                rethrow "DELETE-RECORDS-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
            }
        }
        int rc = deleteRecordsImpl(getMutationSearchExpression(where_cond, search_options), search_options);
        checkAffectedRecordCount(rc, search_options);
        if (!rc && search_options.requires_result) {
            throw "DELETE-RECORDS-ERROR", "no records deleted but 'requires_result' is True";
        }
        return rc;
    }

    #! Enforces max_records for record mutation APIs
    private checkAffectedRecordCount(int affected, *hash<auto> search_options) {
        *int max_records = search_options.max_records;
        if (exists max_records && max_records > 0 && affected > max_records) {
            throw "MAX-RECORDS-EXCEEDED", sprintf("The maximum number of records (max_records = %d) has been "
                "exceeded by a mutation affecting %d records", max_records, affected);
        }
    }

    #! Makes a request and returns the response
    /** The request is checked with the request type for the request data (see getRequestTypeWithData()) before the
        request is made.

        @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw TYPE-VALUE-ERROR the request type does not accept a value of the request: a request that is not a
        hash for a hash request type, a field with a value of the wrong type, or a value that is not one of a field's
        allowed values; the description gives the type details; raised by getRequestTypeWithData(), whose default
        implementation checks the request with the request type
        @throw INVALID-REQUEST the request type does not accept the request when it is converted to the request type
        after getRequestTypeWithData(): a required value is missing (which getRequestTypeWithData() accepts, as data
        can be partial), or, for a data provider whose getRequestTypeWithDataImpl() does not check the request, any
        value that the request type does not accept; the description names the original error, which is the \c ex
        key of the exception argument; an error that ended the work of the thread (see
        @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code

        @note data providers can raise other errors for requests that they check themselves
    */
    auto doRequest(auto req, *hash<auto> request_options) {
        return runRequest(req, request_options, NOTHING);
    }

    #! Returns whether this provider implements observation for its active request dispatch
    /** A class that overrides doRequest() must also override doRequestObservedImpl() to report its actual dispatch.
        The check also detects a further subclass overriding just doRequest(). Data-dependent types and values are
        checked when making the request.

        @since DataProvider 3.13
    */
    final bool supportsRequestObservation() {
        try {
            if (!supportsRequest()) {
                return False;
            }
            Reflection::Class cls = Reflection::Class::getClass(self);
            Reflection::AbstractMethod ordinary = cls.findNormalMethod("doRequest").method;
            Reflection::AbstractMethod observed = cls.findNormalMethod("doRequestObservedImpl").method;
            if (!ordinary.getClass().isEqual(observed.getClass())) {
                return False;
            }
            # Overloads can dispatch differently for different arguments. Only a single matching pair is supported.
            Reflection::Class base("DataProvider::AbstractDataProvider");
            foreach Reflection::AbstractMethod method in ((ordinary, observed)) {
                list<Reflection::AbstractMethodVariant> variants = method.getVariants();
                if (variants.size() != 1) {
                    return False;
                }
                list<string> actual = map $1.getName(), variants[0].getParamTypes();
                list<Reflection::Type> parameters = base.getMethod(method.getName()).getVariants()[0].getParamTypes();
                list<string> expected = map $1.getName(), parameters;
                if (actual != expected) {
                    return False;
                }
            }
            return True;
        } catch () {
            return False;
        }
    }

    #! Makes one request and synchronously reports its effective input and actual outcome
    /** Returns the result or rethrows the exception of the request. The observer runs once for a supported
        invocation. An exception in the observer cannot change the outcome. The observation records only a fixed
        failure category. Exception codes, descriptions, arguments and stacks can contain secrets.

        A field's \c attr.sensitive or its type's \c sensitive tag replaces its whole value with
        @ref DataProviderRedactedValue and clears \c complete; a field with \c attr.sensitive_entries (see
        @ref dataprovider_sensitive_entries) has each entry that is not known to be harmless, or holds the value of a
        sensitive field beside it, replaced. The same rules apply to nested fields and container elements. An opaque
        value or unresolved metadata clears \c complete and omits that side of the observation.
        Consumers requiring faithful receipts must check all three booleans. Never repeat a dispatched request.

        @throw REQUEST-OBSERVATION-UNSUPPORTED the active provider dispatch does not implement observation. This error
        is raised before dispatch. Ordinary doRequest() remains available.

        @code{.py}
if (provider.supportsRequestObservation()) {
    auto result = provider.doRequestObserved(request, NOTHING, sub (hash<DataProviderRequestObservation> obs) {
        if (obs.success && obs.dispatched && obs.complete) {
            recordReceipt(obs.effective_request, obs.response);
        }
    });
}
        @endcode

        @since DataProvider 3.13
    */
    final auto doRequestObserved(auto req, *hash<auto> request_options,
            code<nothing(hash<DataProviderRequestObservation>)> observer) {
        if (!supportsRequestObservation()) {
            throw "REQUEST-OBSERVATION-UNSUPPORTED", "this provider does not implement request observation";
        }
        hash<DataProviderRequestObservation> obs();
        *AbstractDataProviderType response_type;
        bool complete = True;
        code<nothing(auto, *AbstractDataProviderType)> at_dispatch = sub (auto effective,
                *AbstractDataProviderType request_type) {
            if (obs.dispatched) {
                throw "REQUEST-OBSERVATION-ERROR", "a single request cannot report two dispatches";
            }
            try {
                obs.effective_request = snapshotRequestValue(effective, request_type, \complete, 0);
            } catch () {
                complete = False;
            }
            try {
                response_type = getResponseTypeWithData(effective);
            } catch () {
                complete = False;
            }
            obs.dispatched = True;
        };
        auto result;
        try {
            result = doRequestObservedImpl(req, request_options, at_dispatch);
        } catch () {
            obs.error = obs.dispatched ? "execution" : "preparation";
            notifyRequestObserver(observer, obs);
            rethrow;
        }
        if (obs.dispatched) {
            try {
                obs.response = snapshotRequestValue(result, response_type, \complete, 0);
                obs.complete = complete;
            } catch () {
                # An opaque result must not enter the receipt. The caller still receives it.
            }
        }
        obs.success = True;
        notifyRequestObserver(observer, obs);
        return result;
    }

    private:internal static notifyRequestObserver(code<nothing(hash<DataProviderRequestObservation>)> observer,
            hash<DataProviderRequestObservation> obs) {
        try {
            observer(obs);
        } catch () {
            # An audit callback cannot replace the original outcome.
        }
    }

    #! Override alongside a custom doRequest() to report its actual dispatch
    /** Call \a at_dispatch once with the effective request and its field type immediately before dispatch.
        The observed entry point must run the same operation as doRequest() and return its actual result. A provider
        that only normalizes input before calling the base class can normalize it here too and delegate to
        AbstractDataProvider::doRequestObservedImpl().
    */
    private auto doRequestObservedImpl(auto req, *hash<auto> request_options,
            code<nothing(auto, *AbstractDataProviderType)> at_dispatch) {
        return runRequest(req, request_options, at_dispatch);
    }

    private:internal auto runRequest(auto req, *hash<auto> request_options,
            *code<nothing(auto, *AbstractDataProviderType)> at_dispatch) {
        checkRequest();
        *AbstractDataProviderType request_type = getRequestTypeWithData(req);
        if (request_type) {
            try {
                req = request_type.acceptsValue(req);
            } catch (hash<ExceptionInfo> ex) {
                # the work of the thread was ended while the request was checked; the request was not refused
                if (dp_is_ended_error(ex.err)) {
                    rethrow;
                }
                rethrow "INVALID-REQUEST", sprintf("invalid request argument for request %y: %s: %s", getName(),
                    ex.err, ex.desc), getWrappedExceptionArg(ex);
            }
        }
        *hash<auto> opts = validateRequestOptions(request_options);
        if (at_dispatch) {
            at_dispatch(req, request_type);
        }
        return doRequestImpl(req, opts);
    }

    #! Returns what is sensitive in the value of a field that declares sensitive entries
    /** The values of the sensitive fields beside it, and those of the sensitive fields nested in it or in the fields
        beside it, are searched for in its entries, as those of sensitive options are

        @param value the hash with the field
        @param type the type of the hash
        @param name the name of the field
        @param entries the declaration of the field
    */
    private:internal static *hash<SensitiveValueInfo> getFieldEntries(hash<auto> value, AbstractDataProviderType type,
            string name, hash<auto> entries) {
        # hash<auto!>: the declarations have values of different types
        hash<auto!> options = {name: {"sensitive_entries": entries}};
        if (entries.names_option) {
            options{entries.names_option} = {"desc": ""};
        }
        list<auto> nested = ();
        foreach string key in (keys value) {
            *AbstractDataField field = type.getField(key);
            if (key != name && field && AbstractDataProvider::isSensitiveField(field)) {
                options{key} = {"sensitive": True};
                continue;
            }
            AbstractDataProvider::addSensitiveFieldValues(\nested, value{key},
                SensitiveOptionEntries::getMemberType(type, key), 0);
        }
        hash<auto!> values = value{keys options};
        if (nested) {
            # a name that is not the one of a field
            string key = " nested";
            while (value.hasKey(key)) {
                key += " ";
            }
            options{key} = {"sensitive": True};
            values{key} = nested;
        }
        return SensitiveOptionEntries::get(options, values){name};
    }

    #! Returns True if a field or its type is sensitive as a whole
    private:internal static bool isSensitiveField(AbstractDataField field) {
        return field.getAttributes().sensitive || field.getType().getTag("sensitive") ? True : False;
    }

    #! Adds the values of the sensitive fields in a value to a list
    /** @param values the list to add to
        @param value the value
        @param type the type of the value
        @param depth the number of values that hold this one; the snapshot refuses a value with more than 64 levels
    */
    private:internal static addSensitiveFieldValues(reference<list<auto>> values, auto value,
            *AbstractDataProviderType type, int depth) {
        if (!type || depth > 64) {
            return;
        }
        if (type.getTag("sensitive")) {
            push values, value;
            return;
        }
        switch (value.typeCode()) {
            case NT_HASH:
                foreach hash<auto> i in (value.pairIterator()) {
                    *AbstractDataField field = type.getField(i.key);
                    if (field && AbstractDataProvider::isSensitiveField(field)) {
                        push values, i.value;
                    } else {
                        AbstractDataProvider::addSensitiveFieldValues(\values, i.value,
                            SensitiveOptionEntries::getMemberType(type, i.key), depth + 1);
                    }
                }
                break;
            case NT_LIST: {
                *AbstractDataProviderType element = type.getElementType();
                foreach auto item in (value) {
                    AbstractDataProvider::addSensitiveFieldValues(\values, item, element, depth + 1);
                }
                break;
            }
        }
    }

    #! Returns the value of a field with its sensitive entries replaced, and what the types of the others make sensitive
    /** @param value the value of the field
        @param type the type of the field
        @param info the sensitive entries of the value, if any; the value is not sensitive as a whole
        @param intact set to False if anything is replaced
        @param depth the number of values that hold the hash with the field

        @return the value itself if nothing is replaced
    */
    private:internal static auto maskFieldEntries(hash<auto> value, AbstractDataProviderType type,
            *hash<SensitiveValueInfo> info, reference<bool> intact, int depth) {
        # the entries that are replaced can have values that no snapshot can be made of
        hash<auto> rest = {};
        foreach hash<auto> i in (value.pairIterator()) {
            if (inlist(i.key, info.names ?? ()) && !info.nested{i.key}) {
                continue;
            }
            *AbstractDataField field = type.getField(i.key);
            *AbstractDataProviderType member_type = SensitiveOptionEntries::getMemberType(type, i.key);
            if (i.value.typeCode() != NT_HASH || (field && AbstractDataProvider::isSensitiveField(field))
                    || (member_type && (member_type.getTag("sensitive")
                        # the alternatives of a union can describe the entries
                        || member_type instanceof QoreUnionDataType))) {
                rest{i.key} = i.value;
                continue;
            }
            # the rules name every hash but headers, whose entries were judged one by one: those that the type does not
            # describe stay as they are
            hash<auto> described = {};
            foreach hash<auto> h in (i.value.pairIterator()) {
                if (member_type && SensitiveOptionEntries::getMemberType(member_type, h.key)
                        && !inlist(h.key, info.nested{i.key} ?? ())) {
                    described{h.key} = h.value;
                }
            }
            if (described) {
                rest{i.key} = described;
            }
        }
        bool types_intact = True;
        auto shown = snapshotRequestValue(rest, type, \types_intact, depth + 1);
        if (!info && types_intact) {
            return value;
        }
        intact = False;
        hash<auto> rv = info ? SensitiveOptionEntries::maskValue(value, info, DataProviderRedactedValue) : value;
        if (types_intact) {
            return rv;
        }
        foreach hash<auto> i in (shown.pairIterator()) {
            if (i.value.typeCode() == NT_HASH) {
                rv{i.key} += i.value;
            } else {
                rv{i.key} = i.value;
            }
        }
        return rv;
    }

    private:internal static auto snapshotRequestValue(auto value, *AbstractDataProviderType type,
            reference<bool> complete, int depth) {
        if (type && type.getTag("sensitive")) {
            complete = False;
            return DataProviderRedactedValue;
        }
        if (!exists value) {
            return value;
        }
        if (!type || type instanceof QoreUnionDataType || depth > 64) {
            throw "REQUEST-OBSERVATION-UNSUPPORTED", "value has no unambiguous observation type";
        }
        int actual = call_pseudo(value, "typeCode");
        int declared = type.getBaseTypeCode();
        if (declared != actual && (declared == NT_HASH || declared == NT_LIST
                || ((actual == NT_HASH || actual == NT_LIST) && declared != NT_ALL))) {
            throw "REQUEST-OBSERVATION-UNSUPPORTED", "value and schema have different container shapes";
        }
        switch (actual) {
            case NT_HASH: {
                hash<auto> snapshot = {};
                bool intact = True;
                foreach string key in (keys value) {
                    *AbstractDataField field = type.getField(key);
                    if (field && AbstractDataProvider::isSensitiveField(field)) {
                        snapshot{key} = DataProviderRedactedValue;
                        intact = False;
                        continue;
                    }
                    if (field && exists value{key}
                            && (*hash<auto> entries = field.getAttributes().sensitive_entries)) {
                        # the receipt can be stored: every entry that is not known to be harmless is redacted
                        *hash<SensitiveValueInfo> info = AbstractDataProvider::getFieldEntries(value, type, key,
                            entries);
                        if (info.whole) {
                            snapshot{key} = DataProviderRedactedValue;
                            intact = False;
                            continue;
                        }
                        if (value{key}.typeCode() == NT_HASH) {
                            snapshot{key} = AbstractDataProvider::maskFieldEntries(value{key}, field.getType(), info,
                                \intact, depth);
                            continue;
                        }
                    }
                    snapshot{key} = snapshotRequestValue(value{key}, SensitiveOptionEntries::getMemberType(type, key),
                        \intact, depth + 1);
                }
                if (intact) {
                    return value;
                }
                complete = False;
                return snapshot;
            }
            case NT_LIST: {
                list<auto> snapshot = ();
                bool intact = True;
                *AbstractDataProviderType element = type.getElementType();
                foreach auto item in (value) {
                    push snapshot, snapshotRequestValue(item, element, \intact, depth + 1);
                }
                if (intact) {
                    return value;
                }
                complete = False;
                return snapshot;
            }
            case NT_INT:
            case NT_STRING:
            case NT_BOOLEAN:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BINARY:
            case NT_DATE:
            case NT_NULL:
                return value;
        }
        throw "REQUEST-OBSERVATION-UNSUPPORTED", "cannot snapshot an opaque value";
    }

    #! @name Async CRUD API
    /** @{
    */

    #! Creates a record asynchronously
    /** The default implementation runs createRecord() in a background thread using Promise/Future.

        @param rec a hash representing a single input record
        @param create_options the create options

        @return a Future that will resolve to the record creation result

        @throw INVALID-OPERATION the data provider does not support record creation

        @since DataProvider 3.3
    */
    Future createRecordAsync(hash<auto> rec, *hash<auto> create_options) {
        checkCreate();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.createRecord(rec, create_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    #! Searches for records asynchronously
    /** The default implementation runs searchRecords() in a background thread using Promise/Future.

        @param where_cond the search criteria
        @param search_options the search options

        @return a Future that will resolve to a list of matching record hashes

        @throw INVALID-OPERATION the data provider does not support reading / searching

        @since DataProvider 3.3
    */
    Future searchRecordsAsync(*hash<auto> where_cond, *hash<auto> search_options) {
        checkRead();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.searchRecordsForAsync(where_cond, search_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    #! Updates records asynchronously
    /** The default implementation runs updateRecords() in a background thread using Promise/Future.

        @param set the hash of field data to set; a key present with @ref nothing or @ref NULL sets the field to empty
        without substituting any field default (a mandatory field raises an error and leaves records unchanged), while
        an omitted key leaves the field unchanged
        @param where_cond the search criteria
        @param search_options the search options

        @return a Future that will resolve to the number of records updated

        @throw INVALID-OPERATION the data provider does not support record updates

        @since DataProvider 3.3
    */
    Future updateRecordsAsync(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        checkUpdate();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.updateRecords(set, where_cond, search_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    #! Deletes records asynchronously
    /** The default implementation runs deleteRecords() in a background thread using Promise/Future.

        @param where_cond the search criteria
        @param search_options the search options

        @return a Future that will resolve to the number of records deleted

        @throw INVALID-OPERATION the data provider does not support record deletion

        @since DataProvider 3.3
    */
    Future deleteRecordsAsync(*hash<auto> where_cond, *hash<auto> search_options) {
        checkDelete();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.deleteRecords(where_cond, search_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    #! Upserts a record asynchronously
    /** The default implementation runs upsertRecord() in a background thread using Promise/Future.

        @param rec a hash representing a single input record
        @param upsert_options the upsert options

        @return a Future that will resolve to the upsert result string

        @throw INVALID-OPERATION the data provider does not support record upserts

        @since DataProvider 3.3
    */
    Future upsertRecordAsync(hash<auto> rec, *hash<auto> upsert_options) {
        checkUpsert();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.upsertRecord(rec, upsert_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    #! Executes a request asynchronously
    /** The default implementation runs doRequest() in a background thread using Promise/Future.

        @param req the request body
        @param request_options the request options

        @return a Future that will resolve to the request response

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.3
    */
    Future doRequestAsync(auto req, *hash<auto> request_options) {
        checkRequest();
        Promise p();
        Future f = p.getFuture();
        Queue job();
        # the variable keeps the provider: a closure alone does not
        AbstractDataProvider prov = self;
        job.push(auto sub () { return prov.doRequest(req, request_options); });
        background BackgroundCall::set(job, p);
        return f;
    }

    /** @} */

    #! Returns the records of a search for @ref searchRecordsAsync()
    private list<hash<auto>> searchRecordsForAsync(*hash<auto> where_cond, *hash<auto> search_options) {
        AbstractDataProviderRecordIterator i = searchRecords(where_cond, search_options);
        list<hash<auto>> results = ();
        foreach auto record in (i) {
            results += record;
        }
        return results;
    }

    #! Creates a new child data provider and returns it after adding as a child
    /** @param name the name of the new child data provider
        @param fields the fields for the new child data provider; must have at least one field
        @param child_create_options the options for creating the new child data provider

        @return the new child data provider

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw CREATE-CHILD-PROVIDER-ERROR error creating the child provider

        @since DataProvider 2.0
    */
    AbstractDataProvider createChildProvider(string name, hash<string, AbstractDataField> fields,
            *hash<auto> child_create_options) {
        checkCreateChild();
        child_create_options = validateChildCreateOptions(child_create_options);
        if (!fields) {
            throw "CREATE-CHILD-PROVIDER-ERROR", "at least one field must be present in the field hash";
        }
        on_error if ($1.err != "CREATE-CHILD-PROVIDER-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "CREATE-CHILD-PROVIDER-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        AbstractDataProvider child = createChildProviderImpl(name, fields, child_create_options);
        # the logger, read once, is passed on only to a child that the caller may change (issue 6842, qore#9623)
        *LoggerInterface l = logger;
        if (l && !child.logger && Logger::LoggerWrapper::mayGiveLoggerTo(child, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(child, l, self);
        }
        return child;
    }

    #! Deletes a child data provider
    /** @param name the name of the new child data provider
        @param child_delete_options the options for deleting a child data provider

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw DELETE-CHILD-PROVIDER-ERROR error creating the child provider

        @since DataProvider 2.0
    */
    deleteChildProvider(string name, *hash<auto> child_delete_options) {
        checkDeleteChild();
        child_delete_options = validateChildDeleteOptions(child_delete_options);
        on_error if ($1.err != "DELETE-CHILD-PROVIDER-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "DELETE-CHILD-PROVIDER-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return deleteChildProviderImpl(name, child_delete_options);
    }

    #! Creates a new field
    /**
        @param field the field to add
        @param field_add_options the options for adding the new field

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw ADD-FIELD-ERROR error adding the field

        @since DataProvider 2.0
    */
    addField(AbstractDataField field, *hash<auto> field_add_options) {
        checkAddField();
        field_add_options = validateFieldAddOptions(field_add_options);
        on_error if ($1.err != "ADD-FIELD-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "ADD-FIELD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        addFieldImpl(field, field_add_options);
    }

    #! Updates an existing field
    /** @param name the name of the current field to update
        @param field the new definition of the field
        @param field_update_options the options for adding the new field

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw UPDATE-FIELD-ERROR error adding the field

        @since DataProvider 2.0
    */
    updateField(string name, AbstractDataField field, *hash<auto> field_update_options) {
        checkUpdateField();
        field_update_options = validateFieldUpdateOptions(field_update_options);
        on_error if ($1.err != "UPDATE-FIELD-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "UPDATE-FIELD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return updateFieldImpl(name, field, field_update_options);
    }

    #! Deletes an existing field
    /** @param name the name of the field to delete
        @param field_delete_options the options for deleting the new field; processed by validateFieldDeleteOptions()

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw DELETE-FIELD-ERROR error adding the field

        @since DataProvider 2.0
    */
    deleteField(string name, *hash<auto> field_delete_options) {
        checkDeleteField();
        field_delete_options = validateFieldDeleteOptions(field_delete_options);
        on_error if ($1.err != "DELETE-FIELD-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "DELETE-FIELD-ERROR", sprintf("%s: %s", $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return deleteFieldImpl(name, field_delete_options);
    }

    #! Sends a message from message-capable data providers
    /**
        @param message_id the message ID to send; must correspond to a valid message ID
        @param msg the message to send
        @param send_message_options the options for sending the message; processed by validateSendMessageOptions()

        @throw INVALID-OPERATION thrown if the data provider does not support this API
        @throw INVALID-MESSAGE the message_id is not valid
        @throw SEND-MESSAGE-ERROR error sending the message; the exception that the provider raised is preserved
        under the \c "ex" key of this exception's argument, so a caller can recover the protocol-specific error
        code and any structured detail the provider attached to it - a protocol status code, for example -
        without parsing the description text; see getWrappedExceptionArg(); an error that ended the work of the
        thread (see @ref AbstractDataProviderType::isCheckEnded()) is raised with its own code

        @since DataProvider 2.5
    */
    sendMessage(string message_id, auto msg, *hash<auto> send_message_options) {
        checkMessages();
        send_message_options = validateSendMessageOptions(send_message_options);
        hash<DataProviderMessageInfo> message_info = getMessageInfoImpl(message_id);
        on_error if ($1.err != "SEND-MESSAGE-ERROR" && !dp_is_ended_error($1.err)) {
            rethrow "SEND-MESSAGE-ERROR", sprintf("%s: (message ID %y) %s", $1.err, message_id, $1.desc),
                getWrappedExceptionArg($1);
        }
        msg = message_info.type.acceptsValue(msg);
        sendMessageImpl(message_id, msg, send_message_options);
    }

    #! Returns the schema supporting this data provider
    /** @return the schema supporting this data provider

        @throw INVALID-OPERATION thrown if the data provider does not support this API

        @since DataProvider 2.2
    */
    object getSchemaObject() {
        checkSchema();
        return getSchemaObjectImpl();
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider

        @throw INVALID-OPERATION the data provider does not support the request API
    */
    *AbstractDataProviderType getRequestType() {
        checkRequest();
        return getRequestTypeImpl();
    }

    #! Returns the description of a successful request message with call data, if any
    /** @param req sample request data that can be used to determine the final type

        @return the request type for this provider according to any call data passed

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw TYPE-VALUE-ERROR the request type does not accept a value of the request data: data that is not a
        hash for a hash request type, a field with a value of the wrong type, or a value that is not one of a field's
        allowed values; the description gives the type details; the default implementation checks the data with the
        request type, and a missing value is accepted, as the data can be partial

        @note
        - This API is meant to provide information about request data types that can depend on the call data
        - data providers that determine the request type from the data can raise other errors for data that they
          check themselves

        @since DataProvider 3.0
    */
    *AbstractDataProviderType getRequestTypeWithData(auto req) {
        checkRequest();
        return getRequestTypeWithDataImpl(req);
    }

    #! Returns the description of a successful request message in the context of the given option data
    /** @param options action option data for the data provider

        @return the request type for this provider in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @note This API is meant to provide information about request data types that can depend on the option data

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getRequestTypeWithOptions(*hash<auto> options) {
        checkRequest();
        return getRequestTypeWithOptionsImpl(options);
    }

    #! Returns action options corresponding to the request type with the given request data, if possible
    /** @param req sample request data that can be used to determine the final type

        @return action options corresponding to the request type

        @throw INVALID-OPERATION the data provider does not support the request API

        @note This API is meant to provide information about request data types that can depend on the call data

        @since DataProvider 3.0
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsFromRequestTypeWithData(auto req) {
        try {
            checkRequest();
            *AbstractDataProviderType rt;
            try {
                rt = getRequestTypeWithData(req);
            } catch (hash<ExceptionInfo> ex) {
                DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::RequestTypeFailed);
                logCaughtError("%s (%s): failed to get the request type for data of type %y; using the request "
                    "type without the data: %s", getName(), self.className(), req.fullType(),
                    log_get_masked_exception_string(ex));
                rt = getRequestType();
            }
            if (rt && (*hash<auto> fields = rt.getFields())) {
                return DataProviderActionCatalog::getActionOptionFromFields(fields);
            }
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::RequestTypeFailed);
            logCaughtError("%s (%s): failed to get the request type for data of type %y; no action options can be "
                "returned: %s", getName(), self.className(), req.fullType(), log_get_masked_exception_string(ex));
        }
    }

    #! Logs an error caught by an API that returns no value instead of raising it
    /** The error is logged with the data provider's logger, or with the global data provider logger if the data
        provider has none, so that it is not lost; messages must not contain option or data values, which can hold
        credentials.  With the global logger, which the host sets for the whole process, the line breaks and other
        control characters of the message are written as escapes, and the message of an object of a class that
        sandboxed code declares is marked with the Program of the object's class
        (<tt>[sandboxed Program &lt;id&gt;]</tt>),
        so that a subclass cannot pass its messages off as the module's; the messages of the objects of the classes of
        modules and of the host keep their form otherwise

        @param message the message format string for @ref Qore::vsprintf() "vsprintf()"

        @since %DataProvider 3.9
    */
    private logCaughtError(string message, ...) {
        if (*LoggerInterface logger = getLogger()) {
            logger.logArgs(Qore::Logger::LoggerLevel::LevelError, message, argv);
            return;
        }
        # the global logger is used directly, as the message is produced by the module also for sandboxed callers; the
        # message of an object of a class that sandboxed code declares is marked as such (qore#7110)
        DataProviderGlobalLogger::logObjectArgs(self, Qore::Logger::LoggerLevel::LevelError, message, argv);
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message

        @throw INVALID-OPERATION the data provider does not support the request API
    */
    *AbstractDataProviderType getResponseType() {
        checkRequest();
        return getResponseTypeImpl();
    }

    #! Returns the description of a successful response message with call data, if any
    /** @param req sample request data that can be used to determine the final type

        @return the response type for this provider according to any call data passed

        @throw INVALID-OPERATION the data provider does not support the request / response API

        @note This API is meant to provide information about response data types that can depend on the call data

        @since DataProvider 3.0
    */
    *AbstractDataProviderType getResponseTypeWithData(auto req) {
        checkRequest();
        return getResponseTypeWithDataImpl(req);
    }

    #! Returns the description of a successful response message in the context of the given option data
    /** @param options action option data for the data provider

        @return the response type for this provider in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request / response API

        @note This API is meant to provide information about response data types that can depend on the call data

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getResponseTypeWithOptions(*hash<auto> options) {
        checkRequest();
        return getResponseTypeWithOptionsImpl(options);
    }

    #! Returns a hash of error responses, if any
    /** @return a hash of error responses, if any, keyed by response code or string

        @throw INVALID-OPERATION the data provider does not support the request API
    */
    *hash<string, AbstractDataProviderType> getErrorResponseTypes() {
        checkRequest();
        return getErrorResponseTypesImpl();
    }

    #! Returns the type for the given error code
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return the type for the given error code

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known
    */
    AbstractDataProviderType getErrorResponseType(string error_code) {
        checkRequest();
        return getErrorResponseTypeImpl(error_code);
    }

    #! Returns the input type for the pipeline processor, if any
    /** @return the input type for the pipeline processor; NOTHING means any type is accepted

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getPipelineProcessorInputType() {
        checkPipelineProcessor();
        return getPipelineProcessorInputTypeImpl();
    }

    #! Returns the input type for the pipeline processor in the context of the given option data
    /** @param options action option data for the data provider

        @return the input type for the pipeline processor in the context of the given option data;
        NOTHING means any type is accepted

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @note This API is meant to provide information about input data types that can depend on the option data

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getPipelineProcessorInputTypeWithOptions(*hash<auto> options) {
        checkPipelineProcessor();
        return getPipelineProcessorInputTypeWithOptionsImpl(options);
    }

    #! Returns the output type for the pipeline processor, if any
    /** @return the output type for the pipeline processor; NOTHING means any type is produced

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getPipelineProcessorOutputType() {
        checkPipelineProcessor();
        return getPipelineProcessorOutputTypeImpl();
    }

    #! Returns the output type for the pipeline processor in the context of the given option data
    /** @param options action option data for the data provider

        @return the output type for the pipeline processor in the context of the given option data;
        NOTHING means any type is produced

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @note This API is meant to provide information about output data types that can depend on the option data

        @since DataProvider 3.3
    */
    *AbstractDataProviderType getPipelineProcessorOutputTypeWithOptions(*hash<auto> options) {
        checkPipelineProcessor();
        return getPipelineProcessorOutputTypeWithOptionsImpl(options);
    }

    #! Returns the output type for the pipeline processor given the input type from the preceding state
    /** For processors whose output type depends on the input (e.g., select-fields, remove-fields,
        set-fields), this method computes the output type based on the input type and the processor's
        configuration.

        @param input_type the output type from the preceding pipeline state; NOTHING if unknown

        @return the computed output type, or NOTHING if the output type cannot be determined

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @since %DataProvider 3.4
    */
    *AbstractDataProviderType getPipelineProcessorOutputTypeWithInputType(*AbstractDataProviderType input_type) {
        checkPipelineProcessor();
        return getPipelineProcessorOutputTypeWithInputTypeImpl(input_type);
    }

    #! Returns the description of an observable event, if any
    /** @param event_id the event ID of the event

        @return the observable event type for this provider

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 2.5
    */
    hash<DataProviderMessageInfo> getEventInfo(string event_id) {
        checkObservable();
        return getEventInfoImpl(event_id);
    }

    #! Returns the description of an observable event, if any with option data, if any
    /** @param event_id the event ID of the event
        @param options example option data that can be used to determine the final type

        @return the event type for this provider according to any call data passed

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @note This API is meant to provide information about event data types that can depend on option data

        @since DataProvider 3.0
    */
    hash<DataProviderMessageInfo> getEventInfoWithOptions(string event_id, *hash<auto> options) {
        checkObservable();
        return getEventInfoWithOptionsImpl(event_id, options);
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API

        @since DataProvider 2.5
    */
    hash<string, hash<DataProviderMessageInfo>> getEventTypes() {
        checkObservable();
        return getEventTypesImpl();
    }

    #! Returns a hash of all supported event types in the context of the given options
    /** @return a hash of all supported event types in the context of the given options

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API

        @since DataProvider 3.3
    */
    hash<string, hash<DataProviderMessageInfo>> getEventTypesWithOptions(*hash<auto> options) {
        checkObservable();
        return getEventTypesWithOptionsImpl(options);
    }

    #! Returns action options corresponding to the given option data
    /** @param action action info for the event action
        @param options sample option data that can be used to determine the final type

        @return action options according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.1
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsWithOptions(hash<DataProviderActionInfo> action,
            *hash<auto> options) {
        try {
            action = DataProviderActionCatalog::resolveActionOptions(action);
            return action.data_dependent_options
                ? tryGetActionOptionsWithOptionsImpl(action, options)
                : action.options;
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of action %s/%s with options %y; no action options "
                "can be returned: %s", getName(), self.className(), action.app, action.action, keys options,
                log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for an event action
    /** @param action action info for the request action
        @param options sample option data that can be used to determine the final type

        @return action options for an event action according to the available option data

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForEventWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkObservable();
            return tryGetActionOptionsForEventWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of event action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a request action
    /** @param action action info for the send message action
        @param options sample option data that can be used to determine the final type

        @return request options for a request action according to the available option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForRequestWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkRequest();
            return tryGetActionOptionsForRequestWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of request action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a send message action
    /** @param action action info for the search action
        @param options sample option data that can be used to determine the final type

        @return request options for a send message action according to the available option data

        @throw INVALID-OPERATION the data provider does not support sending messages

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForMessageWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkMessages();
            return tryGetActionOptionsForMessageWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of message action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a search action
    /** @param action action info for the create action
        @param options sample option data that can be used to determine the final type

        @return action options for a search action according to the available option data

        @throw INVALID-OPERATION the data provider does not support reading

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForSearchWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkRead();
            return tryGetActionOptionsForSearchWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of search action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a create action
    /** @param action action info for the upsert action
        @param options sample option data that can be used to determine the final type

        @return action options for a create action according to the available option data

        @throw INVALID-OPERATION the data provider does not support record creation

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForCreateWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkCreate();
            return tryGetActionOptionsForCreateWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of create action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for an upsert action
    /** @param action action info for the update action
        @param options sample option data that can be used to determine the final type

        @return action options for an upsert action according to the available option data

        @throw INVALID-OPERATION the data provider does not support record upserting

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForUpsertWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkUpsert();
            return tryGetActionOptionsForUpsertWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of upsert action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for an update action
    /** @param action action info for the delete action
        @param options sample option data that can be used to determine the final type

        @return action options for an update action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForUpdateWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkUpdate();
            return tryGetActionOptionsForUpdateWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of update action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a delete action
    /** @param action action info for the event action
        @param options sample option data that can be used to determine the final type

        @return action options for a delete action according to the available option data

        @throw INVALID-OPERATION the data provider does not support record deletion

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForDeleteWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkDelete();
            return tryGetActionOptionsForDeleteWithOptionsImpl(DataProviderActionCatalog::resolveActionOptions(action),
                options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of delete action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns action options corresponding to the given option data for a pipeline processor action
    /** @param action action info for the pipeline processor action
        @param options sample option data that can be used to determine the final type

        @return action options for a pipeline processor action according to the available option data

        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForPipelineProcessorWithOptions(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        try {
            checkPipelineProcessor();
            return tryGetActionOptionsForPipelineProcessorWithOptionsImpl(
                DataProviderActionCatalog::resolveActionOptions(action), options);
        } catch (hash<ExceptionInfo> ex) {
            DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ActionOptionsFailed,
                NOTHING, action.app, action.action);
            logCaughtError("%s (%s): failed to get the options of pipeline processor action %s/%s with options %y; no "
                "action options can be returned: %s", getName(), self.className(), action.app, action.action,
                keys options, log_get_masked_exception_string(ex));
        }
    }

    #! Returns the description of an outbound message, if any
    /** @param message_id the ID of the message

        @return the message type for this provider

        @throw INVALID-OPERATION the data provider does not support sending messages
        @throw INVALID-MESSAGE the message_id is not valid

        @since DataProvider 2.5
    */
    hash<DataProviderMessageInfo> getMessageInfo(string message_id) {
        checkMessages();
        return getMessageInfoImpl(message_id);
    }

    #! Returns a hash of all supported outbound messages
    /** @return a hash of all supported outbound messages

        @throw INVALID-OPERATION the data provider does not support sending messages

        @since DataProvider 2.5
    */
    hash<string, hash<DataProviderMessageInfo>> getMessageTypes() {
        checkMessages();
        return getMessageTypesImpl();
    }

    #! Returns a hash of all supported outbound messages with options
    /** @param options any action options that can affect the message types returned

        @return a hash of all supported outbound messages

        @throw INVALID-OPERATION the data provider does not support sending messages

        @since DataProvider 3.3
    */
    hash<string, hash<DataProviderMessageInfo>> getMessageTypesWithOptions(*hash<auto> options) {
        checkMessages();
        return getMessageTypesWithOptionsImpl(options);
    }

    #! Returns example data for a request message
    /** @return example data for a request message

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.0
    */
    auto getExampleRequestData() {
        checkRequest();
        if (exists (auto v = getExampleRequestDataImpl())) {
            return v;
        }
        if (*AbstractDataProviderType rt = getRequestTypeImpl()) {
            return rt.getExampleValue();
        }
    }

    #! Returns example data for a successful request message
    /** @return example data for a successful request message

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.0
    */
    auto getExampleResponseData() {
        checkRequest();
        if (exists (auto v = getExampleResponseDataImpl())) {
            return v;
        }
        if (*AbstractDataProviderType rt = getResponseTypeImpl()) {
            return rt.getExampleValue();
        }
    }

    #! Returns example data for the error message with the given error code
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return example data for the error message with the given error code

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known

        @since DataProvider 3.0
    */
    auto getExampleErrorResponseData(string error_code) {
        checkRequest();
        if (exists (auto v = getExampleErrorResponseDataImpl(error_code))) {
            return v;
        }
        if (*AbstractDataProviderType rt = getErrorResponseTypeImpl(error_code)) {
            return rt.getExampleValue();
        }
    }

    #! Returns example data for the given observable event
    /** Requests that a data provider makes for the example data are made once, without retries
        (see @ref DataProviderRetryUtil::runWithoutRetries() and @ref dataprovider_retries)

        @param event_id the event ID of the event

        @return example data for the given observable event

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.0
    */
    auto getExampleEventData(string event_id) {
        checkObservable();
        return DataProviderRetryUtil::runWithoutRetries(auto sub () {
            if (exists (auto v = getExampleEventDataImpl(event_id))) {
                return v;
            }
            if (*AbstractDataProviderType rt = getEventInfoImpl(event_id).type) {
                return rt.getExampleValue();
            }
        });
    }

    #! Returns example data for the record type
    /** Requests that a data provider makes for the example data are made once, without retries
        (see @ref DataProviderRetryUtil::runWithoutRetries() and @ref dataprovider_retries)

        @return example data for the record type

        @since DataProvider 3.0
    */
    hash<auto> getExampleRecordData() {
        checkRead();
        return DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
            if (exists (auto v = getExampleRecordDataImpl())) {
                return v;
            }
            if (*hash<string, AbstractDataField> rt = getRecordTypeImpl()) {
                return generateExampleData(rt);
            }
            return {};
        });
    }

    #! Returns example data for a request message in the context of the given option data
    /** @param options option data that can be used to determine the final type

        @return example data for a request message in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.3
    */
    auto getExampleRequestDataWithOptions(*hash<auto> options) {
        checkRequest();
        if (exists (auto v = getExampleRequestDataWithOptionsImpl(options))) {
            return v;
        }
        return getExampleRequestDataWithOptionsImpl(options)
            ?? getRequestTypeWithOptionsImpl(options).getExampleValue();
    }

    #! Returns example data for a successful request message in the context of the given option data
    /** @param options option data that can be used to determine the final type

        @return example data for a successful request message in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.3
    */
    auto getExampleResponseDataWithOptions(*hash<auto> options) {
        checkRequest();
        if (exists (auto v = getExampleResponseDataWithOptionsImpl(options))) {
            return v;
        }
        if (*AbstractDataProviderType rt = getResponseTypeWithOptionsImpl(options)) {
            return rt.getExampleValue();
        }
    }

    #! Returns example data for the error message with the given error code in the context of the given option data
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @param options option data that can be used to determine the final type
        @return example data for the error message with the given error code in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known

        @since DataProvider 3.3
    */
    auto getExampleErrorResponseDataWithOptions(string error_code, *hash<auto> options) {
        checkRequest();
        if (exists (auto v = getExampleErrorResponseDataWithOptionsImpl(error_code, options))) {
            return v;
        }
        if (*AbstractDataProviderType rt = getErrorResponseTypeWithOptionsImpl(error_code, options)) {
            return rt.getExampleValue();
        }
    }

    #! Returns example data for the given observable event in the context of the given option data
    /** Requests that a data provider makes for the example data are made once, without retries
        (see @ref DataProviderRetryUtil::runWithoutRetries() and @ref dataprovider_retries)

        @param options option data that can be used to determine the final type
        @param event_id the event ID of the event

        @return example data for the given observable event in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.3
    */
    auto getExampleEventDataWithOptions(string event_id, *hash<auto> options) {
        checkObservable();
        return DataProviderRetryUtil::runWithoutRetries(auto sub () {
            if (exists (auto v = getExampleEventDataWithOptionsImpl(event_id, options))) {
                return v;
            }
            if (*AbstractDataProviderType rt = getEventInfoWithOptionsImpl(event_id, options).type) {
                return rt.getExampleValue();
            }
        });
    }

    #! Returns example data for the record type in the context of the given option data
    /** Requests that a data provider makes for the example data are made once, without retries
        (see @ref DataProviderRetryUtil::runWithoutRetries() and @ref dataprovider_retries)

        @param options option data that can be used to determine the final type

        @return example data for the record type in the context of the given option data

        @since DataProvider 3.3
    */
    hash<auto> getExampleRecordDataWithOptions(*hash<auto> options) {
        checkRead();
        return DataProviderRetryUtil::runWithoutRetries(hash<auto> sub () {
            if (exists (auto v = getExampleRecordDataWithOptionsImpl(options))) {
                return v;
            }
            if (*hash<string, AbstractDataField> rt = getRecordTypeWithOptionsImpl(options)) {
                return generateExampleData(rt);
            }
            return {};
        });
    }

    #! Returns simulated response data for a request without side effects
    /** The default implementation records the attempted action with fidelity
        \c "example" and returns structural example data based on the provider
        capabilities. Data-provider subclasses can override
        \c simulateRequestImpl() to provide app-specific dry-run behavior.

        @param app stable data-provider application name used in recorder entries
        @param action data-provider action name
        @param input input record passed to the action
        @param recorder simulation recorder owned by the caller

        @return simulated response data

        @throw DRY-RUN-NOT-SUPPORTED when no structural example can be produced

        @since DataProvider 3.4
    */
    auto simulateRequest(string app, string action, auto input, AbstractSimulationRecorder recorder) {
        return simulateRequestImpl(app, action, input, recorder);
    }

    #! Returns volatile input paths for simulated action signature hashing
    /** Returned paths are relative to the action input root.

        @param app stable data-provider application name
        @param action data-provider action name

        @return volatile input paths that callers should remove before hashing

        @since DataProvider 3.4
    */
    softlist<string> getSimulationVolatileFields(string app, string action) {
        return getSimulationVolatileFieldsImpl(app, action);
    }

    #! Returns connection info if the data provider supports connections, otherwise returns @ref NOTHING
    /** @return connection info if the data provider supports connections, otherwise returns @ref NOTHING

        @since DataProvider 3.0
    */
    *hash<DataProviderConnectionInfo> getConnectionInfo() {
        return getConnectionInfoImpl();
    }

    #! Return data provider summary info
    /** @note This creates an AbstractDataProvider object for each child; for cases when this is expensive, this
        method must be overridden / reimplemented in the child class for performance reasons
    */
    *list<hash<DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        *list<hash<DataProviderSummaryInfo>> rv;
        foreach string name in (getChildProviderNames()) {
            try {
                rv += getChildProviderEx(name).getSummaryInfo();
            } catch (hash<ExceptionInfo> ex) {
                # ignore exception
            }
        }
        return rv;
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any

        @note If @ref hasGenericApiCallChild() returns @ref True, the framework-injected
        @ref GenericApiCallChildName "__call__" child is appended to the list automatically (unless the
        provider's own @ref getChildProviderNamesImpl() already includes it). The generic API call child
        is injected only at the root of the provider tree; see @ref hasGenericApiCallChild() for the
        gating rules.
    */
    *list<string> getChildProviderNames() {
        *list<string> rv = getChildProviderNamesImpl();
        if (hasGenericApiCallChild() && (!rv || !inlist(GenericApiCallChildName, rv))) {
            list<string> appended = rv ?? ();
            appended += GenericApiCallChildName;
            rv = appended;
        }
        return rv;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @param name the name of the child

        @return the given child provider or @ref nothing if the given child is unknown

        @throw INVALID-CHILD-PROVIDER unknown child provider

        @note \a name is never passed to @ref getChildProviderImpl() when it is
        @ref GenericApiCallChildName "__call__": the name is reserved framework-wide, so the framework
        builds the child itself when @ref hasGenericApiCallChild() returns @ref True and returns
        @ref NOTHING otherwise. Delegating the reserved name would make providers that resolve children
        dynamically issue a remote request for a child that cannot exist.

        @note Children returned by this method never expose the framework-injected
        @ref GenericApiCallChildName "__call__" child themselves if this provider (or an ancestor of it)
        already does; see @ref hasGenericApiCallChild().

        @see getChildProviderEx()
    */
    *AbstractDataProvider getChildProvider(string name) {
        *AbstractDataProvider child = resolveChildProvider(name);
        if (child) {
            propagateGenericApiCallSuppression(child);
            # the logger, read once, is passed on only to a child that the caller may change (issue 6842, qore#9623)
            *LoggerInterface l = logger;
            if (l && !child.logger && Logger::LoggerWrapper::mayGiveLoggerTo(child, l, self)) {
                Logger::LoggerWrapper::setLoggerOf(child, l, self);
            }
        }
        return child;
    }

    #! Returns the given child provider or throws an exception if the given child is unknown
    /** @param name the name of the child

        @return the given child provider or throws an exception if the given child is unknown

        @throw INVALID-CHILD-PROVIDER unknown child provider

        @note If \a name is @ref GenericApiCallChildName "__call__", the framework builds the
        auto-injected generic API call child itself when @ref hasGenericApiCallChild() returns @ref True
        and raises \c INVALID-CHILD-PROVIDER otherwise; the reserved name is never delegated to
        @ref getChildProviderImpl(). This mirrors the behavior of @ref getChildProvider().

        @see getChildProvider()
    */
    AbstractDataProvider getChildProviderEx(string name) {
        *AbstractDataProvider provider = resolveChildProvider(name);
        if (!provider) {
            throw "INVALID-CHILD-PROVIDER", sprintf("provider %y is unknown; known children of %y: %y", name,
                getName(), getChildProviderNames());
        }
        propagateGenericApiCallSuppression(provider);
        # the logger, read once, is passed on only to a child that the caller may change (issue 6842, qore#9623)
        *LoggerInterface l = logger;
        if (l && !provider.logger && Logger::LoggerWrapper::mayGiveLoggerTo(provider, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(provider, l, self);
        }
        return provider;
    }

    #! Synchronizes the logger of a lazily-created client with this provider's logger (or a fallback client's logger)
    /** Publish-before-sync pattern for lazily-created clients (qore#10282):
        - The lazy getter assigns the newly-created client to its member first, then calls this method with the
          primary client as \a fallback_client (so when this provider has no logger of its own, the lazy client
          inherits the primary client's logger).
        - After @ref Logger::LoggerWrapper::setLoggerAndGiveTo() completes in \c setLogger(), the setter re-reads
          the lazy client member; if a client appeared that was not in the snapshot passed to
          @ref Logger::LoggerWrapper::setLoggerAndGiveTo(), it calls this method with no \a fallback_client so the
          newly-created client receives this provider's present logger (including @ref nothing when clearing).

        No lock is held across any call into a logger or client.  All-or-nothing rollback of
        @ref Logger::LoggerWrapper::setLoggerAndGiveTo() stays intact for the clients that were in its list.  When
        \a skip_disallowed is @ref True "True" (used by lazy getters so reading data never fails because of a logger
        on a host-owned or foreign client), clients for which
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()" returns @ref False "False"
        are skipped and keep their logger.  When \a skip_disallowed is @ref False "False" (the default, used by the
        post-step in \c setLogger()), if giving the logger to a newly-created lazy client is refused (for example,
        \c SANDBOX-OBJECT-ACCESS-ERROR or a client error), the exception is raised directly rather than silently
        leaving a stale logger on the client; in that case this provider and the clients that were in the initial
        list already have the new logger while the newly-created lazy client keeps its prior logger.

        The providers of SendCloud and of signed Google Cloud Storage URLs use @ref True "True" in the post-step too:
        their \c setLogger() gives a client the logger only if the calling code may give it, and a client that was
        created meanwhile is treated as those in the list, of which
        @ref Logger::LoggerWrapper::setLoggerAndGiveTo() "LoggerWrapper::setLoggerAndGiveTo()" leaves out the same ones.
        A client error is raised with both values.

        @param client the lazily-created client; nothing is done if @ref nothing or identical to \a fallback_client
        @param fallback_client optional primary client whose logger is used when this provider has no logger of its
        own; pass @ref nothing to synchronize strictly to this provider's own logger
        @param skip_disallowed if @ref True "True", skip calling
        @ref Logger::LoggerWrapper::setLoggerOf() "LoggerWrapper::setLoggerOf()" when
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()" returns @ref False "False"
    */
    private syncLazyClientLogger(*object client, *object fallback_client, bool skip_disallowed = False) {
        if (!client || client === fallback_client) {
            return;
        }
        # what decides about another turn are the loggers that the provider and the fallback client hold, and never what
        # getLogger() returns, which can be a new object with every call (such as a RestrictedLogger); a fallback
        # client whose logger is not known (see LoggerOwnerDelegation::loggerStateOf()) is read once for each change
        # of the provider's own logger
        *LoggerInterface own = logger;
        *LoggerInterface held = fallback_client ? loggerStateOf(fallback_client).logger : NOTHING;
        *LoggerInterface l = own ?? (fallback_client ? fallback_client.getLogger() : NOTHING);
        if (l !== client.getLogger()
                && (!skip_disallowed || Logger::LoggerWrapper::mayGiveLoggerTo(client, l, self))) {
            Logger::LoggerWrapper::setLoggerOf(client, l, self);
        }
        while (True) {
            *LoggerInterface own2 = logger;
            *LoggerInterface held2 = fallback_client ? loggerStateOf(fallback_client).logger : NOTHING;
            if (own2 === own && (own2 || held2 === held)) {
                break;
            }
            own = own2;
            held = held2;
            l = own ?? (fallback_client ? fallback_client.getLogger() : NOTHING);
            if (!skip_disallowed || Logger::LoggerWrapper::mayGiveLoggerTo(client, l, self)) {
                Logger::LoggerWrapper::setLoggerOf(client, l, self);
            }
        }
    }

    #! Resolves a child provider, handling the reserved generic API call child name framework-side
    /** @ref GenericApiCallChildName "__call__" is reserved framework-wide, so it is always resolved here
        and never passed to @ref getChildProviderImpl(); providers that resolve children dynamically would
        otherwise issue a remote lookup for a child that cannot exist — returning an error and logging a
        spurious 404 — every time the name is resolved, whether or not this provider exposes the generic
        API call child.

        @param name the name of the child

        @return the child provider, or @ref NOTHING if the given child is unknown

        @since DataProvider 3.5
    */
    private:internal *AbstractDataProvider resolveChildProvider(string name) {
        if (name == GenericApiCallChildName) {
            return hasGenericApiCallChild() ? buildGenericApiCallChild() : NOTHING;
        }
        return getChildProviderImpl(name);
    }

    #! Suppresses the framework-injected generic API call child on the given child provider, if applicable
    /** Called for every child handed out by @ref getChildProvider() and @ref getChildProviderEx(); the
        generic API call child is injected only at the root of the provider tree, so any provider reached
        through a parent that already exposes it (or that is itself already inside such a subtree) must
        not expose it again.

        @param child the child provider that was just resolved

        @since DataProvider 3.5
    */
    private:internal propagateGenericApiCallSuppression(AbstractDataProvider child) {
        # note: the cheap flag is tested first, so no reflective REST-client discovery is performed
        # anywhere below the root of a suppressed subtree
        if (generic_api_call_suppressed || hasGenericApiCallChild()) {
            child.setGenericApiCallSuppressed();
        }
    }

    #! Marks this provider as being inside a subtree whose root already exposes the generic API call child
    /** @since DataProvider 3.5
    */
    private:internal setGenericApiCallSuppressed() {
        generic_api_call_suppressed = True;
    }

    #! Returns the REST client object that backs the framework-injected generic API call action
    /** REST-based data providers should expose their underlying authenticated REST client (typically a
        @c RestClientIo instance) by overriding @ref getRestClientForGenericCallImpl() to return it. The
        framework uses the returned object to auto-inject a virtual @ref GenericApiCallChildName "__call__"
        child provider and a corresponding <tt>make-api-call</tt> DPAT_API action for every REST-capable app.

        Non-REST data providers should leave the default implementation in place, which returns @ref NOTHING.

        The returned value is typed as @c *object rather than a specific class so the @c DataProvider module
        does not need to depend on @c RestClientIo. At runtime the framework passes the object verbatim to
        the generic API call child builder registered via @ref setGenericApiCallChildBuilder().

        @return the REST client object that backs the generic API call action, or @ref NOTHING if this
        provider is not REST-based, or if a sandbox (see @ref Qore::SandboxManager "SandboxManager") governs the
        caller and did not create this provider: such code gets the generic API call child of the provider and makes its
        calls with it, but not the client itself; parse options alone do not restrict the caller in this sense

        @since DataProvider 3.5
    */
    *object getRestClientForGenericCall() {
        if (!SandboxManager::isObjectOwnedByCaller(self)) {
            return;
        }
        return getRestClientForGenericCallImpl();
    }

    #! Returns @ref True if this provider exposes a framework-injected generic API call child
    /** The generic API call child is injected exactly once per provider tree, at its root. All of the
        following must hold:
        - this provider was not handed out as a child by a provider that already exposes the generic API
          call child; the framework marks children in @ref getChildProvider() and
          @ref getChildProviderEx(), so providers obtained from a factory, from a connection, or by
          direct construction are treated as roots
        - a generic API call child builder has been registered via @ref setGenericApiCallChildBuilder()
        - the provider has not opted out via @ref hasGenericApiCallChildImpl()
        - the provider has a REST client (see @ref getRestClientForGenericCallImpl())

        This is also so for a provider that the host lent to restricted code: the code gets the child, whose calls
        are made with the host's client under the network policy and the limits of the code.

        @return @ref True if this provider exposes the framework-injected generic API call child;
        @ref False otherwise

        @since DataProvider 3.5
    */
    bool hasGenericApiCallChild() {
        return !generic_api_call_suppressed
            && cb_build_generic_api_call_child
            && hasGenericApiCallChildImpl()
            && exists getRestClientForGenericCallImpl();
    }

    #! Sets the static builder used to construct the framework-injected generic API call child provider
    /** This setter is normally called once at module initialization time by the @c RestClientDataProvider
        module. Subsequent calls with the same builder return @ref True; calls with a different builder when
        a builder is already registered return @ref False without changing the registered builder.

        @param builder a closure with signature
        <tt>AbstractDataProvider sub (object rest_client)</tt> that constructs a generic API call child
        provider from the value returned by @ref getRestClientForGenericCall()

        @return @ref True if the builder was successfully set (first call) or if the same builder is being
        re-registered; @ref False if a different builder is already registered

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or a sandbox governs
        it and the callback records the provenance of a sandbox (qore#7745): the builder would run on the threads of
        other tenants and of trusted code

        @since DataProvider 3.5
    */
    static bool setGenericApiCallChildBuilder(code<*AbstractDataProvider(object)> builder) [dom=PROCESS_CONTROL] {
        # a process-wide callback runs on the threads of every caller, of other tenants and of trusted code
        AbstractDataProvider::checkNotRestricted("set the generic API call child builder", builder);
        if (cb_build_generic_api_call_child) {
            return cb_build_generic_api_call_child == builder;
        }
        cb_build_generic_api_call_child = builder;
        return True;
    }

    #! Clears the registered generic API call child builder
    /** This method is primarily for testing purposes.

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or a sandbox governs
        it and the callback records the provenance of a sandbox (qore#7745)

        @since DataProvider 3.5
    */
    static clearGenericApiCallChildBuilder() [dom=PROCESS_CONTROL] {
        AbstractDataProvider::checkNotRestricted("clear the generic API call child builder", NOTHING);
        delete cb_build_generic_api_call_child;
    }

    #! Throws \c DATA-PROVIDER-CALLBACK-ERROR if the caller cannot change a process-wide callback with the given value
    /** Code that is restricted or acts for restricted code cannot change it, also under a policy barrier, and code
        that a trusted (governed) sandbox governs cannot set a callback that records the provenance of a sandbox or
        runs the code of a sandboxed Program, which would run with the sandbox's interrupts and limits for every later
        caller (Qore::SandboxManager::isProcessWideRegistrationAllowedFor(); qore#7745); it creates such callbacks in
        Qore::SandboxManager::callDetached().  Fails closed.

        @param what what the caller tried to do, for the error
        @param value the callback or callbacks set; @ref nothing for a removal or a lock
    */
    private:internal static checkNotRestricted(string what, auto value) {
        # a callback is checked and marked as registered: one that trusted sandboxed code created in
        # Qore::SandboxManager::callDetached() is accepted if it holds nothing that a sandbox governs (qore#6948)
        if (!(exists value
                ? SandboxManager::markProcessWideRegistrationOf(what, value)
                : SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING))) {
            throw "DATA-PROVIDER-CALLBACK-ERROR", sprintf("code that is restricted or acts for restricted code cannot "
                "%s, nor code that a sandbox governs with a callback that records the provenance of a sandbox or runs "
                "the code of a sandboxed Program: it would run on the threads of other tenants and of trusted code",
                what);
        }
    }

    #! Returns @ref True if a generic API call child builder is currently registered
    /** @since DataProvider 3.5
    */
    static bool hasGenericApiCallChildBuilder() {
        return exists cb_build_generic_api_call_child;
    }

    #! Builds the framework-injected generic API call child provider for this provider, if any
    /** @return the generic API call child provider, or @ref NOTHING if this provider is not REST-capable or
        no builder has been registered

        @note The child returned is always marked as suppressed: it holds the REST client itself, so
        without this it would rediscover its own client member reflectively and advertise an
        infinitely-nested @ref GenericApiCallChildName "__call__" chain

        @since DataProvider 3.5
    */
    private *AbstractDataProvider buildGenericApiCallChild() {
        if (!cb_build_generic_api_call_child) {
            return;
        }
        *object rest = getRestClientForGenericCallImpl();
        if (!rest) {
            return;
        }
        auto rv = call_function_args(cb_build_generic_api_call_child, (rest,));
        if (!(rv instanceof AbstractDataProvider)) {
            return;
        }
        AbstractDataProvider child = cast<AbstractDataProvider>(rv);
        child.setGenericApiCallSuppressed();
        return child;
    }

    #! Returns the given child provider from a \c "/" separated path string
    /** throws an exception with unknown path elements

        @param path a string giving a path to the target provider where child elements are separated by \c "/" characters

        @return the target child provider; throws an exception if any element in the path is unknown

        @throw INVALID-CHILD-PROVIDER unknown child provider
    */
    AbstractDataProvider getChildProviderPath(string path) {
        AbstractDataProvider provider = self;
        if (path =~ /^\//) {
            path =~ s/^\/+//;
        }
        map provider = provider.getChildProviderEx($1), path.split("/");
        # the logger, read once, is passed on only to a child that the caller may change (issue 6842, qore#9623)
        *LoggerInterface l = logger;
        if (l && !provider.logger && Logger::LoggerWrapper::mayGiveLoggerTo(provider, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(provider, l, self);
        }
        return provider;
    }

    #! Returns @ref True if the data provider requires transaction management
    /** @return @ref True if the data provider requires transaction management, in which case commit() or rollback()
        must be called to flush or discard pending changes to the data provider
    */
    bool requiresTransactionManagement() {
        return getStaticInfoImpl().transaction_management;
    }

    #! Begins a transaction with a data provider
    /** Has no effect if the data provider does not require transaction management

        @see:
        - commit()
        - rollback()

        @since DataProvider 1.2.2
    */
    beginTransaction() {
    }

    #! Commits data written to the data provider
    /** Has no effect if the data provider does not support transaction management

        @see:
        - beginTransaction()
        - rollback()
    */
    commit() {
    }

    #! Rolls back data written to the data provider
    /** Has no effect if the data provider does not support transaction management

        @see:
        - beginTransaction()
        - commit()
    */
    rollback() {
    }

    #! Returns @ref True if the current thread is in a transaction
    /** @return @ref True if the current thread is in a transaction

        @throw INVALID-OPERATION the data provider does not support transaction management

        @since DataProvider 3.3
    */
    bool currentThreadInTransaction() {
        if (!requiresTransactionManagement()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support transaction management",
                getName(), self.className());
        }
        return currentThreadInTransactionImpl();
    }

    #! Returns a bulk insert operation object for the data provider
    /** @param block_size the block size for the bulk operation; if not given, the default block size for the data
        provider is used (normally 1000 records)

        @return a bulk insert operation object for the data provider

        @throw INVALID-OPERATION the data provider does not support create operations
    */
    AbstractDataProviderBulkOperation getBulkInserter(*int block_size) {
        checkCreate();
        return new DefaultBulkInserter(self, block_size);
    }

    #! Returns a bulk upsert operation object for the data provider
    /** @param block_size the block size for the bulk operation; if not given, the default block size for the data
        provider is used (normally 1000 records)

        @return a bulk upsert operation object for the data provider

        @throw INVALID-OPERATION the data provider does not support upsert operations
    */
    AbstractDataProviderBulkOperation getBulkUpserter(*int block_size) {
        checkUpsert();
        return new DefaultBulkUpserter(self, block_size);
    }

    #! Returns custom data mapper runtime keys
    /** @return custom data mapper runtime keys

        This base method returns @ref nothing; reimplment in child classes to return a value
    */
    *hash<string, hash<MapperRuntimeKeyInfo>> getMapperRuntimeKeys() {
        # this method intentionally left empty
    }

    #! Ensures that the data provider supports read operations
    /**
        @throw INVALID-OPERATION the data provider does not support read operations
    */
    checkRead() {
        if (!supportsRead()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support reading records",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports record creation
    /**
        @throw INVALID-OPERATION the data provider does not support record creation
    */
    checkCreate() {
        if (!supportsCreate()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support record creation",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports record upserts
    /**
        @throw INVALID-OPERATION the data provider does not support upsert operations
    */
    checkUpsert() {
        if (!supportsUpsert()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support record upserts",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports record upserts
    /**
        @throw INVALID-OPERATION the data provider does not support record updating
    */
    checkUpdate() {
        if (!supportsUpdate()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support record updating",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports record deletion
    /**
        @throw INVALID-OPERATION the data provider does not support record deletion
    */
    checkDelete() {
        if (!supportsDelete()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support record deletion",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports the request API
    /**
        @throw INVALID-OPERATION the data provider does not support the request API
    */
    checkRequest() {
        if (!supportsRequest()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support the request API",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports the pipeline processor API
    /**
        @throw INVALID-OPERATION the data provider does not support the pipeline processor API

        @since DataProvider 3.3
    */
    checkPipelineProcessor() {
        if (!supportsPipelineProcessor()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support the pipeline "
                "processor API", getName(), self.className());
        }
    }

    #! Ensures that the data provider supports creating children
    /**
        @throw INVALID-OPERATION the data provider does not support the child creation API

        @since DataProvider 2.0
    */
    checkCreateChild() {
        if (!supportsCreateChild()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support creating children",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports deleting children
    /**
        @throw INVALID-OPERATION the data provider does not support the child deletion API

        @since DataProvider 2.0
    */
    checkDeleteChild() {
        if (!supportsDeleteChild()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support deleting children",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports adding fields
    /**
        @throw INVALID-OPERATION the data provider does not support the add field API

        @since DataProvider 2.0
    */
    checkAddField() {
        if (!supportsAddField()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support adding fields",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports updating fields
    /**
        @throw INVALID-OPERATION the data provider does not support the update field API

        @since DataProvider 2.0
    */
    checkUpdateField() {
        if (!supportsUpdateField()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support updating fields",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports deleting fields
    /**
        @throw INVALID-OPERATION the data provider does not support the delete field API

        @since DataProvider 2.0
    */
    checkDeleteField() {
        if (!supportsDeleteField()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support deleting fields",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports a schema
    /**
        @throw INVALID-OPERATION the data provider does not support a schema

        @since DataProvider 2.2
    */
    checkSchema() {
        if (!supportsSchema()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support schemas",
                getName(), self.className());
        }
    }

    #! Ensures that the data provider supports advanced search expressions
    /**
        @throw INVALID-OPERATION the data provider does not support advanced search expressions

        @since DataProvider 2.2
    */
    checkSearchExpressions() {
        if (!supportsSearchExpressions()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support advanced search "
                "expressions", getName(), self.className());
        }
    }

    #! Ensures that the data provider supports observer pattern / event API
    /**
        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API

        @since DataProvider 2.5
    */
    checkObservable() {
        if (!supportsObservable()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support the observer pattern / "
                "event API", getName(), self.className());
        }
    }

    #! Ensures that the data provider supports sending messages
    /**
        @throw INVALID-OPERATION the data provider does not support sending messages

        @since DataProvider 2.5
    */
    checkMessages() {
        if (!supportsMessages()) {
            throw "INVALID-OPERATION", sprintf("data provider %y (type %y) does not support sending messages",
                getName(), self.className());
        }
    }

    #! Returns a search expression for a standard search hash
    /** @param where_cond the search criteria; if the data provider supports advanced search, and the value is an
        expression, it will be processed by processSearchParameters(), otherwise by processFieldValues()
        @param search_options the search options; will be processed by validateSearchOptions()

        @return a search expression corresponding to \a where_cond

        @throw DATA-PROVIDER-EXPRESSION-ERROR the condition has more levels or places than an expression can have
        (@ref dpql_levels, @ref dpql_places); a hash condition is checked as well since %DataProvider 3.71

        @note a data provider that overrides this method and does not call it for the whole condition must call
        @ref DataProvider::DpqlParser::checkLevels() "DpqlParser::checkLevels()" first, as the size of the condition
        is not checked otherwise

        @since DataProvider 2.3
    */
    *hash<auto> getSearchExpression(*hash<auto> where_cond, *hash<auto> search_options) {
        # processSearchParameters() checks an expression
        if (where_cond && !(where_cond instanceof hash<DataProviderExpression>)) {
            # once here: the condition can be read for each record later
            DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", where_cond);
        }
        return getSearchExpressionIntern(where_cond, search_options);
    }

    #! Returns a search expression for a standard search hash whose levels and places have been checked
    /** For a data provider that overrides getSearchExpression() and calls it for the parts of a condition: it can check
        the whole condition once and then call this method for each part

        @param where_cond the search criteria (see getSearchExpression())
        @param search_options the search options

        @return a search expression corresponding to \a where_cond

        @since %DataProvider 3.71
    */
    private *hash<auto> getSearchExpressionIntern(*hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            return processSearchParameters(where_cond, search_options);
        }
        if (!where_cond) {
            return where_cond;
        }
        if (!supportsSearchExpressions()) {
            return processFieldValues(where_cond, search_options, True);
        }
        where_cond = processFieldValues(where_cond, search_options, True);
        hash<DataProviderInfo> info = getInfo();
        hash<DataProviderExpressionInfo> expinfo = getExpression(ER_Search, DP_OP_AND, info.expressions);
        hash<DataProviderExpression> rv;
        if (where_cond.size() != 1) {
            rv = <DataProviderExpression>{
                "exp": DP_OP_AND,
                "args": map getSimpleArgumentIntern(ER_Search, info, expinfo, $1.key, $1.value),
                    where_cond.pairIterator(),
            };
        } else {
            rv = getSimpleArgumentIntern(ER_Search, info, expinfo, where_cond.firstKey(), where_cond.firstValue());
        }
        return rv;
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        @ref getReferenceData()

        @since DataProvider 3.0
    */
    *hash<string, bool> getSupportedReferenceData() {
        # intentionally empty
    }

    #! Returns reference data of the given kind if available; logs but ignores exceptions retrieving the data
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data or nothing if an exception occured retrieving the reference
        data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getReferenceDataSafe(string type, *hash<auto> action_opts) {
        try {
            return getReferenceData(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data or nothing if an exception occured retrieving the reference
        data

        Logs but ignores exceptions retrieving the data; throws an exception if the data type is unsupported

        @throw UNSUPPORTED-REFERENCE-DATA thrown if \a type is not supported as reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getReferenceDataSafeEx(string type, *hash<auto> action_opts) {
        try {
            return getReferenceData(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }

        if (!(*hash<string, bool> rd = getSupportedReferenceData()){type}) {
            throw "UNSUPPORTED-REFERENCE-DATA", sprintf("Reference data type %y is unsupported; supported "
                "reference data types: %y", type, rd);
        }
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @throw REFERENCE-DATA-ERROR thrown if there is an error retrieving the reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getReferenceData(string type, *hash<auto> action_opts) {
        on_error if (!dp_is_ended_error($1.err)) {
            rethrow "REFERENCE-DATA-ERROR", sprintf("Failed to retrieve reference data of type %y: %s: %s",
                type, $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return getReferenceDataImpl(type, action_opts);
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @throw REFERENCE-DATA-ERROR thrown if there is an error retrieving the reference data
        @throw UNSUPPORTED-REFERENCE-DATA thrown if \a type is not supported as reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getReferenceDataEx(string type, *hash<auto> action_opts) {
        if (*list<hash<AllowedValueInfo>> rv = getReferenceData(type, action_opts)) {
            return rv;
        }
        if (!(*hash<string, bool> rd = getSupportedReferenceData()){type}) {
            throw "UNSUPPORTED-REFERENCE-DATA", sprintf("Reference data type %y is unsupported; supported "
                "reference data types: %y", type, rd);
        }
    }

    #! Returns information on supported element reference data
    /** @return a hash of supported element reference data; keys in the hash returned are supported in calls to
        @ref getElementReferenceData()

        @since DataProvider 3.0
    */
    *hash<string, bool> getSupportedElementReferenceData() {
        # intentionally empty
    }

    #! Returns element reference data of the given kind if available; logs but ignores exceptions retrieving the data
    /** @param type the unique type name of the element reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data or nothing if an exception occured retrieving the element
        reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getElementReferenceDataSafe(string type, *hash<auto> action_opts) {
        try {
            return getElementReferenceData(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }
    }

    #! Returns element reference data of the given kind if available
    /** @param type the unique type name of the element reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data or nothing if an exception occured retrieving the element
        reference data

        Logs but ignores exceptions retrieving the data; throws an exception if the data type is unsupported

        @throw UNSUPPORTED-ELEMENT-REFERENCE-DATA thrown if \a type is not supported as element reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getElementReferenceDataSafeEx(string type, *hash<auto> action_opts) {
        try {
            return getElementReferenceData(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }

        if (!(*hash<string, bool> rd = getSupportedElementReferenceData()){type}) {
            throw "UNSUPPORTED-ELEMENT-REFERENCE-DATA", sprintf("Element reference data type %y is unsupported; "
                "supported element reference data types: %y", type, rd);
        }
    }

    #! Returns element reference data of the given kind if available
    /** @param type the unique type name of the element reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @throw ELEMENT-REFERENCE-DATA-ERROR thrown if there is an error retrieving the element reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getElementReferenceData(string type, *hash<auto> action_opts) {
        on_error if (!dp_is_ended_error($1.err)) {
            rethrow "ELEMENT-REFERENCE-DATA-ERROR", sprintf("Failed to retrieve element reference data of "
                "type %y: %s: %s", type, $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return getElementReferenceDataImpl(type, action_opts);
    }

    #! Returns element reference data of the given kind if available
    /** @param type the unique type name of the element reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @throw ELEMENT-REFERENCE-DATA-ERROR thrown if there is an error retrieving the element reference data
        @throw UNSUPPORTED-ELEMENT-REFERENCE-DATA thrown if \a type is not supported as element reference data

        @since DataProvider 3.0
    */
    *list<hash<AllowedValueInfo>> getElementReferenceDataEx(string type, *hash<auto> action_opts) {
        if (*list<hash<AllowedValueInfo>> rv = getElementReferenceData(type, action_opts)) {
            return rv;
        }
        if (!(*hash<string, bool> rd = getSupportedElementReferenceData()){type}) {
            throw "UNSUPPORTED-ELEMENT-REFERENCE-DATA", sprintf("Element reference data type %y is unsupported; "
                "supported element reference data types: %y", type, rd);
        }
    }

    #! Returns information on supported reference data values
    /** @return a hash of supported reference data values; keys in the hash returned are supported in calls to
        @ref getReferenceDataValue()

        @since DataProvider 3.0
    */
    *hash<string, bool> getSupportedReferenceDataValues() {
        # intentionally empty
    }

    #! Returns a reference data value of the given kind if available; logs but ignores exceptions retrieving the data
    /** @param type the unique type name of the reference data value
        @param action_opts an optional hash of action options when called when working with an app action

        @return the reference data value or nothing if an exception occured retrieving the reference data value

        @since DataProvider 3.0
    */
    auto getReferenceDataValueSafe(string type, *hash<auto> action_opts) {
        try {
            return getReferenceDataValue(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data or nothing if an exception occured retrieving the reference
        data

        Logs but ignores exceptions retrieving the data; throws an exception if the data type is unsupported

        @throw UNSUPPORTED-REFERENCE-DATA thrown if \a type is not supported as reference data

        @since DataProvider 3.0
    */
    auto getReferenceDataValueSafeEx(string type, *hash<auto> action_opts) {
        try {
            return getReferenceDataValue(type, action_opts);
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::debug("%s", log_get_masked_exception_string(ex));
        }

        if (!(*hash<string, bool> rd = getSupportedReferenceDataValues()){type}) {
            throw "UNSUPPORTED-REFERENCE-DATA", sprintf("Reference data value type %y is unsupported; supported "
                "reference data value types: %y", type, rd);
        }
    }

    #! Returns a reference data value of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return the value of the reference data

        @throw REFERENCE-DATA-ERROR thrown if there is an error retrieving the reference data

        @since DataProvider 3.0
    */
    auto getReferenceDataValue(string type, *hash<auto> action_opts) {
        on_error if (!dp_is_ended_error($1.err)) {
            rethrow "REFERENCE-DATA-ERROR", sprintf("Failed to retrieve reference data value of type %y: %s: %s",
                type, $1.err, $1.desc), getWrappedExceptionArg($1);
        }
        return getReferenceDataValueImpl(type, action_opts);
    }

    #! Returns a reference data value of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return the value of the reference data

        @throw REFERENCE-DATA-ERROR thrown if there is an error retrieving the reference data
        @throw UNSUPPORTED-REFERENCE-DATA thrown if \a type is not supported as reference data

        @since DataProvider 3.0
    */
    auto getReferenceDataValueEx(string type, *hash<auto> action_opts) {
        if (exists (auto rv = getReferenceDataValue(type, action_opts))) {
            return rv;
        }
        if (!(*hash<string, bool> rd = getSupportedReferenceDataValues()){type}) {
            throw "UNSUPPORTED-REFERENCE-DATA", sprintf("Reference data value type %y is unsupported; supported "
                "reference data value types: %y", type, rd);
        }
    }

    #! Marks the connection of the provider with the sign-in that it belongs to
    /** The code that makes a provider for a connection with a login calls this method once, right after it made the
        provider.  The provider belongs to that sign-in for its whole life: @ref updateConnectionToken() takes a token
        only with the same mark, and @ref updateConnectionObjects() a new client only with the same mark.  So a
        provider that watches the account of one sign-in never goes on with the login of another one.

        The mark is an opaque text that the caller makes for each sign-in, such as a random one.  It must not be a login
        or a token, or be made from one.  A renewal of the login has the same mark, and a client that is made anew for
        the same sign-in, for example after a change of the address, has it, too.  A new sign-in has another mark, also
        that of the same person; if it is not known whether the sign-in is the same one, it is a new one.

        The provider does not give out its mark.  A copy of the provider and a provider that is deserialized have none.

        @param sign_in the mark of the sign-in

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it
        @throw CONNECTION-SIGN-IN-ERROR the mark is empty, the provider has a mark already, or a change of its
        connection with @ref updateConnectionObjects() was begun, also if that was refused or failed

        @note
        - The provider stops nothing.  After a new sign-in the caller stops every provider of the former one at once,
          and not only when the next token comes: a client with a refresh token renews the former login itself.  After
          @ref updateConnectionToken() returned @ref False, or @ref updateConnectionObjects() raised an exception, the
          provider goes on with the login that it has until it is stopped, also with events that it has got already.
        - A provider for a new sign-in is made anew.  Events in between can be missed if the provider keeps its
          position only in memory.
        - A client can report a renewed token to its \c update_options callback after a new sign-in.  The callback does
          not get the mark: the caller makes each callback for the sign-in of its client, and ignores a late report.
        - The login and the mark have to be read together, so that a provider never gets the mark of another login.
        - Providers that share a client need the same mark, as a token that one of them gets is the token of all.  A
          token that is given to a client directly, for example with
          @ref RestClient::RestClient::setToken() "RestClient::setToken()", is not compared with any mark.  Neither is a
          client that is given to the provider with another method, such as \c setRestClient(): the caller gives it only
          one of the same sign-in.

        @since %DataProvider 3.81
    */
    final setConnectionSignIn(string sign_in) {
        SandboxManager::checkObjectOwnedByCaller(self, "set the sign-in of the connection of");
        if (!sign_in.val()) {
            throw "CONNECTION-SIGN-IN-ERROR", sprintf("the mark of the sign-in for data provider %y is empty",
                self.className());
        }
        string owner = get_object_unique_hash(self);
        *string err;
        {
            AutoLock al(connection_sign_in_lock);
            *hash<ConnectionSignInState> state = getConnectionSignInUnlocked(owner);
            if (state.change_begun) {
                err = "a change of its connection was begun already";
            } else if (exists state.mark) {
                err = "it has one already";
            } else {
                connection_sign_in = <ConnectionSignInState>{"owner": owner, "mark": sign_in};
            }
        }
        if (err) {
            throw "CONNECTION-SIGN-IN-ERROR", sprintf("cannot set the mark of the sign-in for data provider %y: %s",
                self.className(), err);
        }
    }

    #! Returns the sign-in of this provider, if any; that of the original does not apply to a copy
    /** To be called with \c connection_sign_in_lock held
    */
    private:internal *hash<ConnectionSignInState> getConnectionSignInUnlocked(string owner) {
        return connection_sign_in.owner === owner ? connection_sign_in : NOTHING;
    }

    #! Checks that a new connection belongs to the sign-in of the provider, and notes that a change was begun
    /** An implementation of @ref updateConnectionObjects() in a subclass calls this method after its check of the
        caller and before it changes anything.  Both have to have the same mark, or both none.

        @param sign_in the mark of the sign-in of the new connection, if any; an empty text is always refused

        @throw UPDATE-CONNECTION-UNSUPPORTED the marks differ, or only one of them is given; the exception argument is
        \c {"reason": UCUR_SIGN_IN}

        @since %DataProvider 3.81
    */
    final private checkConnectionSignIn(*string sign_in) {
        string owner = get_object_unique_hash(self);
        bool same;
        {
            AutoLock al(connection_sign_in_lock);
            *hash<ConnectionSignInState> state = getConnectionSignInUnlocked(owner);
            # an empty text is never the same, as the mark of a provider is not empty
            same = state.mark === sign_in;
            connection_sign_in = <ConnectionSignInState>{
                "owner": owner,
                "mark": state.mark,
                "change_begun": True,
            };
        }
        if (!same) {
            throwUpdateConnectionUnsupported(UCUR_SIGN_IN);
        }
    }

    #! Update any connection used by the data provider
    /** @param conn the new AbstractConnection object
        @param connobj the new connection object itself (ex: RestClient for a "rest" connection)
        @param sign_in the mark of the sign-in that the new connection belongs to; it has to be the one that was set
        with @ref setConnectionSignIn(), and must not be given if none was set; an empty text stands for a sign-in that
        is not known, and is always refused

        This is useful for event-driven providers that require a connection object to generate events.

        Event-source providers (those where @ref supportsObservable() is @ref True or that inherit
        @ref Observable) refuse in-place updates by default with \c UPDATE-CONNECTION-UNSUPPORTED
        (\c {"reason": UCUR_CLIENT}) unless the subclass explicitly opts in by overriding
        @ref getUpdateConnectionUnsupportedReasonImpl() to return @ref nothing and implementing
        @ref updateConnectionObjectsImpl().

        \c UPDATE-CONNECTION-UNSUPPORTED and \c UPDATE-CONNECTION-ERROR are raised before anything is changed; with any
        other exception, such as an error when the new client gets the logger of the provider, the provider can have the
        new connection object already.

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it
        @throw UPDATE-CONNECTION-UNSUPPORTED the provider cannot replace its connection in place; the exception
        argument is \c {"reason": <UpdateConnectionUnsupportedReason>}; with @ref UCUR_SIGN_IN the new connection
        does not have the mark of the provider's sign-in, and the provider goes on as before
        @throw UPDATE-CONNECTION-ERROR \a connobj has the wrong type for this provider

        @note
        - @ref setConnectionSignIn() has to be called before this method: it is refused after the first call that passed
          the check of the caller, also if this method raised an exception.
        - A subclass implements @ref updateConnectionObjectsImpl() and does not override this method.  One that has to
          override it takes all three arguments, checks its caller, and calls @ref checkConnectionSignIn() before it
          does anything else.  A method with only the two arguments of %Qore 2.2 does not override this one but stands
          beside it, and compares no marks: a call without the third argument, or with @ref nothing for it, runs that
          method.  So a caller that has set a mark always gives a text here, an empty one if the sign-in of the new
          connection is not known.  With the mark of the provider the call then changes nothing, or is refused with
          @ref UCUR_CLIENT for an event source, until the class implements @ref updateConnectionObjectsImpl().
        - A method in a subclass that takes further arguments of any type gets every call, and has to compare the marks
          with @ref checkConnectionSignIn() itself.

        @since
        - %DataProvider 3.0
        - %DataProvider 3.76 refuses by default for event-source providers unless opted in and checks caller
          ownership
        - %DataProvider 3.81 added the \a sign_in argument
    */
    updateConnectionObjects(object conn, object connobj, *string sign_in) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the connection of");
        checkConnectionSignIn(sign_in);
        if (*string reason = getUpdateConnectionUnsupportedReasonImpl()) {
            throwUpdateConnectionUnsupported(reason);
        }
        updateConnectionObjectsImpl(conn, connobj);
    }

    #! Updates a renewed token in place on the provider's running client without replacing the client
    /** Used for same-sign-in token renewals (such as OAuth2 access token refresh) so running event sources —
        including webhook, account-position, and non-swapping providers — keep running without recreating the
        trigger, re-registering webhooks, or dropping cursors or in-memory caches.

        The token is taken over only if it has the mark that was set with @ref setConnectionSignIn(): otherwise it can
        be that of another sign-in, and so of another account.  One that expires earlier than the token of the client is
        a late renewal then, and the client keeps the token that it has.
        This is also so if the server has made the lifetime of its tokens shorter: a caller that sees a shorter
        lifetime than before makes the provider anew.

        Neither the token nor any digest of it is logged.

        @param info the renewed token information with the mark of its sign-in

        @return @ref True if the running client now holds the renewed token (or already held a token with a later
        expiry); @ref False if this provider holds no token-bearing client or does not support in-place token
        updates, if it has no mark of a sign-in, or if \a info has none or another one (nothing changed, no exception)

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it

        @note A subclass implements @ref updateConnectionTokenImpl(); it cannot have a method of this name that accepts
        the same argument.

        @since %DataProvider 3.76
    */
    final bool updateConnectionToken(hash<ConnectionTokenInfo> info) {
        SandboxManager::checkObjectOwnedByCaller(self, "update the connection token of");
        string owner = get_object_unique_hash(self);
        *string mark;
        {
            AutoLock al(connection_sign_in_lock);
            mark = getConnectionSignInUnlocked(owner).mark;
        }
        # the mark of a provider never changes, so it still applies when the token is set
        if (!exists mark || mark !== info.sign_in) {
            return False;
        }
        info.sign_in = NOTHING;
        return updateConnectionTokenImpl(info);
    }

    #! Selects the highest-precedence unsupported reason from a list of candidate reasons
    /** Precedence: @ref UCUR_SIGN_IN > @ref UCUR_WEBHOOK > @ref UCUR_POSITION > @ref UCUR_CLIENT > @ref nothing.

        @param reasons candidate reason values (entries may be @ref nothing)

        @return the highest-precedence reason, or @ref nothing if none apply

        @since %DataProvider 3.76
    */
    static *string selectUpdateConnectionUnsupportedReason(*softlist<*string> reasons) {
        bool has_webhook = False;
        bool has_pos = False;
        bool has_client = False;
        foreach *string r in (reasons) {
            if (r == UCUR_SIGN_IN) {
                return UCUR_SIGN_IN;
            }
            if (r == UCUR_WEBHOOK) {
                has_webhook = True;
            } else if (r == UCUR_POSITION) {
                has_pos = True;
            } else if (r.val()) {
                has_client = True;
            }
        }
        if (has_webhook) {
            return UCUR_WEBHOOK;
        }
        if (has_pos) {
            return UCUR_POSITION;
        }
        return has_client ? UCUR_CLIENT : NOTHING;
    }

    #! Returns the reason why @ref updateConnectionObjects() cannot replace the client in place, or @ref nothing
    /** Refusing is the default for event sources: returns @ref UCUR_CLIENT if @ref supportsObservable() is
        @ref True or the object is an @ref Observable, and @ref nothing otherwise.

        Subclasses that hold a client and cannot swap it in place override this to return @ref UCUR_WEBHOOK,
        @ref UCUR_POSITION, or @ref UCUR_CLIENT (in order of precedence).  Event-source subclasses that safely
        swap their client in place override this to return @ref nothing and implement
        @ref updateConnectionObjectsImpl().

        @since %DataProvider 3.76
    */
    private *string getUpdateConnectionUnsupportedReasonImpl() {
        if (supportsObservable() || self instanceof Observable) {
            return UCUR_CLIENT;
        }
        return NOTHING;
    }

    #! Throws \c UPDATE-CONNECTION-UNSUPPORTED for the given reason with a matching description
    /** @param reason one of @ref UpdateConnectionUnsupportedReason

        @since %DataProvider 3.76
    */
    private throwUpdateConnectionUnsupported(string reason) {
        string msg;
        switch (reason) {
            case UCUR_SIGN_IN:
                msg = sprintf("Data provider %y cannot update its connection in place because the new connection is "
                    "not known to belong to the same sign-in", self.className());
                break;
            case UCUR_WEBHOOK:
                msg = sprintf("Data provider %y cannot update its connection in place because it registered a "
                    "webhook under the previous connection", self.className());
                break;
            case UCUR_POSITION:
                msg = sprintf("Data provider %y cannot update its connection in place because it tracks an "
                    "account-specific cursor or position", self.className());
                break;
            default:
                msg = sprintf("Data provider %y cannot update its connection client in place",
                    self.className());
                break;
        }
        throw "UPDATE-CONNECTION-UNSUPPORTED", msg, {"reason": reason};
    }

    #! Subclass hook to replace the provider's connection client in place
    /** Called by @ref updateConnectionObjects() after the checks of the caller, the sign-in and the support succeed.

        The default implementation is intentionally blank for providers that hold no connection client.

        @param conn the new AbstractConnection object
        @param connobj the new connection object itself

        @since %DataProvider 3.76
    */
    private updateConnectionObjectsImpl(object conn, object connobj) {
        # intentionally blank
    }

    #! Subclass hook to install a renewed token in place on the provider's running client
    /** Called by @ref updateConnectionToken() after the caller and the mark of the sign-in were checked: the token
        belongs to the sign-in of the provider, so an implementation can leave out one that expires earlier than the
        one that the client has.

        @param info the renewed token information without the mark of the sign-in

        @return @ref True if the token was applied (or skipped because a newer expiry is already held);
        @ref False if the provider has no client that accepts a token

        @since %DataProvider 3.76
    */
    private bool updateConnectionTokenImpl(hash<ConnectionTokenInfo> info) {
        return False;
    }

    #! Returns the structured argument for an exception rethrown as a generic data provider error
    /** The generic APIs in this class report failures with their own error code, so the provider-specific
        exception that caused the failure is no longer identified by the exception the caller catches.  Any
        machine-readable detail the provider attached to it - a protocol status code, for example - was lost with
        it, leaving the rendered description as the only place that detail still appeared; description text is
        meant for humans and cannot be parsed reliably by a caller.

        The complete original exception is therefore preserved under the \c "ex" key of the wrapper's argument, so
        a caller can recover the original error code and argument by walking \c arg.ex.  This is the same
        convention @ref Util::get_exception_string() "get_exception_string()" renders as the source exception.
        Any keys of the original argument are preserved alongside it, so consumers reading the wrapped
        argument's keys directly are unaffected.

        @param ex the original exception

        @return the structured argument for the wrapping exception

        @note if the original argument is a hash with an \c "ex" key of its own, the original exception takes
        that key in the wrapper's argument, and the replaced value remains reachable at \c arg.ex.arg.ex

        @since DataProvider 3.6
    */
    static auto getWrappedExceptionArg(hash<ExceptionInfo> ex) {
        return (ex.arg.typeCode() == NT_HASH ? ex.arg : {}) + {"ex": ex};
    }

    #! Creates the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are field names and values are either
        lists of field values or a single value that applies to all records
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)
    */
    private *hash<auto> createRecordsBulkIntern(hash<auto> recs, *hash<auto> create_options) {
        if (!supportsBulkCreate()) {
            return createRecordsIntern(recs.contextIterator(), create_options);
        }
        return createRecordsBulkImpl(recs, create_options);
    }

    #! Creates the given records one at a time with createRecordImpl()
    /** @param i an iterator of the records to create
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written for each record in bulk format, or @ref nothing if no record was given

        @since %DataProvider 3.13
    */
    private *hash<auto> createRecordsIntern(AbstractIterator i, *hash<auto> create_options) {
        # the records written may have different fields; each value is one cell of its column, and every column
        # has one value for each record (qore#7933)
        list<auto> out = ();
        foreach hash<auto> row in (i) {
            # a record that gives no data written has no value in any column of its row
            push out, createRecordImpl(row, create_options) ?? {};
        }
        return out ? AbstractDataProcessor::alignedRecordsToHashList(out) : NOTHING;
    }

    #! Detects hash-based bulk shape while preserving mixed scalar/list bulk records
    private DataProviderShape detectBulkHashShape(hash<auto> recs) {
        if (AbstractDataProcessor::isHashOfBuffers(recs)) {
            return DataProviderShape::BufferColumns;
        }
        foreach auto value in (recs.iterator()) {
            if (value.typeCode() == NT_LIST) {
                return DataProviderShape::HashOfLists;
            }
        }
        return DataProviderShape::RowRecords;
    }

    #! Converts any shaped record block to the compatibility hash-of-lists representation
    private hash<auto> shapedRecordsToHashOfLists(auto recs, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::HashOfLists:
                return recs;
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(recs)) {
                    return AbstractDataProcessor::bufferColumnsToHashList(recs.toColumnHash());
                }
                return AbstractDataProcessor::bufferColumnsToHashList(recs);
            case DataProviderShape::DataFrameBlock:
                return AbstractDataProcessor::bufferColumnsToHashList(recs.toColumnHash());
            case DataProviderShape::RowRecords:
                # records with different fields are aligned: a field that a record does not have is NOTHING in its
                # row (qore#7980)
                if (recs.typeCode() == NT_LIST) {
                    return AbstractDataProcessor::alignedRecordsToHashList(recs);
                }
                return AbstractDataProcessor::alignedRecordsToHashList((recs,));
        }

        throw "BULK-SHAPE-ERROR", sprintf("unsupported DataProvider bulk shape %s",
            AbstractDataProcessor::shapeName(shape));
    }

    #! Creates records from a shaped block, preserving native columnar input for providers that support it
    private *hash<auto> createRecordsShapeIntern(auto recs, DataProviderShape shape, *hash<auto> create_options) {
        if (shape == DataProviderShape::RowRecords && recs.typeCode() == NT_LIST) {
            # an empty list is no records
            if (!recs) {
                return;
            }
            # records with no fields have no hash-of-lists form: each is created as createRecord() creates it, also
            # by a provider that supports bulk creation (qore#7980)
            if (AbstractDataProcessor::hasOnlyEmptyRecords(recs)) {
                return createRecordsIntern(recs.iterator(), create_options);
            }
            return createRecordsBulkIntern(shapedRecordsToHashOfLists(recs, shape), create_options);
        }
        AbstractDataProcessor::validateShapeRecordCount(recs, shape);
        if (shape != DataProviderShape::HashOfLists && supportsBulkCreateShape(shape)) {
            return createRecordsShapeImpl(recs, shape, create_options);
        }
        return createRecordsBulkIntern(shapedRecordsToHashOfLists(recs, shape), create_options);
    }

    #! Upserts records from a shaped block, preserving native columnar input for providers that support it
    private *list<string> upsertRecordsShapeIntern(auto recs, DataProviderShape shape, *hash<auto> upsert_options) {
        if (shape == DataProviderShape::RowRecords && recs.typeCode() == NT_LIST) {
            # an empty list is no records and no results
            if (!recs) {
                return ();
            }
            # Split into neighbouring groups of records with the same field set, in order, so omitted fields are
            # never padded with NOTHING / NULL (qore#10403).  When all records share the same non-empty field set,
            # this takes the exact same single bulk-upsert path as before.
            list<auto> groups = AbstractDataProcessor::groupRecordsByFieldSet(recs);
            if (groups.size() == 1) {
                if (groups[0].typeCode() == NT_LIST) {
                    if (groups[0].size() == 1) {
                        return (upsertRecordImpl({}, upsert_options),);
                    }
                    return upsertRecordsGroupsImpl(groups, upsert_options);
                }
                return upsertRecordsBulkIntern(groups[0], upsert_options);
            }
            return upsertRecordsGroupsImpl(groups, upsert_options);
        }
        AbstractDataProcessor::validateShapeRecordCount(recs, shape);
        if (shape != DataProviderShape::HashOfLists && supportsBulkUpsertShape(shape)) {
            return upsertRecordsShapeImpl(recs, shape, upsert_options);
        }
        return upsertRecordsBulkIntern(shapedRecordsToHashOfLists(recs, shape), upsert_options);
    }

    #! Upserts neighbouring groups of records with the same field set, in order
    /** Subclasses that manage per-call transactions (such as @ref DbDataProvider::DbTableDataProvider) override this
        method to execute all groups inside a single transaction so that a failure in a later group rolls back
        earlier groups.

        @param groups list of groups: each element is either a hash-of-lists block (for non-empty records) or a list
        of empty hashes (for empty records)
        @param upsert_options validated upsert options

        @return an array of upsert results corresponding to each record in order

        @since DataProvider 3.64
    */
    private *list<string> upsertRecordsGroupsImpl(list<auto> groups, *hash<auto> upsert_options) {
        list<string> rv = ();
        foreach auto group in (groups) {
            if (group.typeCode() == NT_LIST) {
                rv += map upsertRecordImpl($1, upsert_options), group;
            } else {
                rv += upsertRecordsBulkIntern(group, upsert_options);
            }
        }
        return rv;
    }

    #! Upserts the given records in hash-of-lists compatibility bulk format
    private *list<string> upsertRecordsBulkIntern(hash<auto> recs, *hash<auto> upsert_options) {
        if (!supportsBulkUpsert()) {
            return map upsertRecordImpl($1, upsert_options), recs.contextIterator();
        }
        return upsertRecordsBulkImpl(recs, upsert_options);
    }

    #! Returns create options as action options
    private *hash<string, hash<ActionOptionInfo>> getCreateOptionsAsActionOptions() {
        return getOptionsAsActionOptions(getCreateOptions());
    }

    #! Returns search options as action options
    private hash<string, hash<ActionOptionInfo>> getSearchOptionsAsActionOptions() {
        return cast<hash<string, hash<ActionOptionInfo>>>({
            "block_size": <ActionOptionInfo>{
                "display_name": "Block size",
                "desc": "The maximum number of records to return in a single block when opening a record stream",
                "type": AbstractDataProviderTypeMap."*int",
            },
        } + getOptionsAsActionOptions(getSearchOptions()));
    }

    #! Returns upsert options as action options
    private *hash<string, hash<ActionOptionInfo>> getUpsertOptionsAsActionOptions() {
        return getOptionsAsActionOptions(getUpsertOptions());
    }

    #! Returns search options as action options
    private *hash<string, hash<ActionOptionInfo>> getOptionsAsActionOptions(
                *hash<string, hash<DataProviderOptionInfo>> options) {
        return cast<*hash<string, hash<ActionOptionInfo>>>(map {$1.key: cast<hash<ActionOptionInfo>>($1.value - "type" + {
            "type": $1.value.type[0],
        })}, options.pairIterator());
    }

    #! Returns action options corresponding to the given option data for an event action
    /** @param action action info for the request action
        @param options sample option data that can be used to determine the final type

        @return action options for an event action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForEventWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        hash<string, hash<ActionOptionInfo>> rv = {
            "event_id": <ActionOptionInfo>{
                "display_name": "Event",
                "desc": "The event to subscribe to",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "allowed_values": (map <AllowedValueInfo>{
                    "value": $1.key,
                    "desc": $1.value.desc,
                }, getEventTypesWithOptions(options).pairIterator()) ?? (),
            },
        };
        return action.options + rv;
    }

    #! Returns action options corresponding to the given option data for a request action
    /** @param action action info for the send message action
        @param options sample option data that can be used to determine the final type

        @return request options for a request action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForRequestWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        *hash<string, hash<ActionOptionInfo>> rv = action.options;
        # an action whose request type is the nothing type takes no request: it has no request data option
        *AbstractDataProviderType type = getRequestTypeWithOptions(options);
        if (!AbstractDataProviderType::isNothingType(type)) {
            if (*hash<auto> fields = type.getFields()) {
                rv += DataProviderActionCatalog::getActionOptionFromFields(fields);
            } else {
                rv.request_data = <ActionOptionInfo>{
                    "display_name": "API request data",
                    "desc": "The request data",
                    "type": type,
                };
            }
        }
        return rv + getOptionsAsActionOptions(getRequestOptions());
    }

    #! Returns action options corresponding to the given option data for a send message action
    /** @param action action info for the search action
        @param options sample option data that can be used to determine the final type

        @return request options for a send message action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForMessageWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        hash<string, hash<ActionOptionInfo>> rv = {
            "message_id": <ActionOptionInfo>{
                "display_name": "Message",
                "desc": "The message to send",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "allowed_values": (map <AllowedValueInfo>{
                    "value": $1.key,
                    "desc": $1.value.desc,
                }, getMessageTypesWithOptions(options).pairIterator()) ?? (),
            },
        };
        return action.options + rv + getOptionsAsActionOptions(getSendMessageOptions());
    }

    #! Returns action options corresponding to the given option data for a search action
    /** @param action action info for the create action
        @param options sample option data that can be used to determine the final type

        @return action options for a search action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForSearchWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return action.options + {
            "where_cond": getWhereCondActionOption(),
        } + getSearchOptionsAsActionOptions();
    }

    #! Returns action options corresponding to the given option data for a create action
    /** @param action action info for the upsert action
        @param options sample option data that can be used to determine the final type

        @return action options for a create action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForCreateWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return addCreateRecordOption(action, options) + getCreateOptionsAsActionOptions();
    }

    #! Returns action options corresponding to the given option data for an upsert action
    /** @param action action info for the update action
        @param options sample option data that can be used to determine the final type

        @return action options for an upsert action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForUpsertWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return addCreateRecordOption(action, options) + getUpsertOptionsAsActionOptions();
    }

    #! Returns action options corresponding to the given option data for an update action
    /** @param action action info for the delete action
        @param options sample option data that can be used to determine the final type

        @return action options for an update action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForUpdateWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        hash<string, hash<ActionOptionInfo>> rv;
        if (*hash<string, AbstractDataField> rt = getUpdateRecordTypeWithOptionsImpl(options)) {
            rv.set = <ActionOptionInfo>{
                "display_name": "Set",
                "desc": "The field data to set on the records matched",
                "type": new HashDataType(AutoHashType, "RecordInfo", rt),
            };
        }
        return action.options + rv + {
            "where_cond": getWhereCondActionOption(),
        } + getSearchOptionsAsActionOptions();
    }

    #! Returns action options corresponding to the given option data for a delete action
    /** @param action action info for the delete action
        @param options sample option data that can be used to determine the final type

        @return action options for a delete action according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForDeleteWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return action.options + {
            "where_cond": getWhereCondActionOption(),
        } + getSearchOptionsAsActionOptions();
    }

    #! Returns action options corresponding to the given option data for a pipeline processor action
    /** @param action action info for the pipeline processor action
        @param options sample option data that can be used to determine the final type

        @return action options for a pipeline processor action according to the available option data

        The default implementation returns the static options unchanged; subclasses can override this to add
        dynamic options (e.g. a \c where_cond option for filters).

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForPipelineProcessorWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return action.options;
    }

    #! Returns action options corresponding to the given option data
    /** @param action action info to determine options
        @param options sample option data that can be used to determine the final type

        @return action options according to the available option data

        @note This API is meant to provide information about options that can depend on option data

        @since DataProvider 3.1
    */
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        switch (action.action_code) {
            case DPAT_EVENT:
                return tryGetActionOptionsForEventWithOptionsImpl(action, options);
            case DPAT_API:
                return tryGetActionOptionsForRequestWithOptionsImpl(action, options);
            case DPAT_SEND_MESSAGE:
                return tryGetActionOptionsForMessageWithOptionsImpl(action, options);
            case DPAT_FIND:
            case DPAT_FIND_SINGLE:
                return tryGetActionOptionsForSearchWithOptionsImpl(action, options);
            case DPAT_CREATE:
                return tryGetActionOptionsForCreateWithOptionsImpl(action, options);
            case DPAT_UPSERT:
                return tryGetActionOptionsForUpsertWithOptionsImpl(action, options);
            case DPAT_UPDATE:
                return tryGetActionOptionsForUpdateWithOptionsImpl(action, options);
            case DPAT_DELETE:
                return tryGetActionOptionsForDeleteWithOptionsImpl(action, options);
            case DPAT_PIPELINE_PROCESSOR:
                return tryGetActionOptionsForPipelineProcessorWithOptionsImpl(action, options);
        }
        return action.options;
    }

    #! Adds a record option to the given action options based on the given option data
    /**
        @since DataProvider 3.3
    */
    private *hash<string, hash<ActionOptionInfo>> addCreateRecordOption(hash<DataProviderActionInfo> action,
            *hash<auto> options) {
        *hash<string, hash<ActionOptionInfo>> rv = action.options;
        *HashDataType record_type;
        if (*hash<string, AbstractDataField> rt = getCreateRecordTypeWithOptionsImpl(options)) {
            record_type = new HashDataType(AutoHashType, "RecordInfo", rt);
        }
        if (!rv.recs) {
            rv.recs = <ActionOptionInfo>{
                "display_name": "Record data",
                "desc": "The records to create",
                # a provider with an open record type accepts records with any fields
                "type": new SoftListDataType("RecordSet", record_type ?? AbstractDataProviderTypeMap."hash"),
            };
        } else if (record_type) {
            rv.recs.type = new SoftListDataType("RecordSet", record_type);
        }
        return rv;
    }

    #! Returns an action where condition option in the context of the given option data
    /**
        @since DataProvider 3.3
    */
    private hash<ActionOptionInfo> getWhereCondActionOption() {
        return <ActionOptionInfo>{
            "display_name": "Search expression",
            "desc": "A boolean expression to be applied to each record to determine if it will be "
                "processed by the current operation",
            "type": AbstractDataProviderTypeMap."*bool",
            "supports_templates": False,
            "supports_custom_values": False,
            "supports_expressions": True,
            "server_expression_handling": True,
            "preselected": True,
            "default_view": UiOptionView::Expression,
        };
    }

    #! Returns supported expression in the context of the given option data
    /**
        @since DataProvider 3.3
    */
    *hash<string, hash<DataProviderExpressionInfo>> getExpressionsWithOptions(*hash<auto> options) {
        return getStaticInfoImpl().expressions;
    }

    #! Returns @ref True if the value is an operator hash in a where hash
    /** An operator hash has a string \c op key and an \c arg key, as a
        @ref DataProvider::SearchOperatorInfo "SearchOperatorInfo" hash returned by the search operator functions
        such as @ref DataProvider::dp_op_gt() "dp_op_gt()" has, or an operator hash of another module of the same
        shape, such as a SqlUtil \c OperatorInfo hash

        @since DataProvider 3.11
    */
    static private bool isOperatorHash(auto value) {
        return value.typeCode() == NT_HASH && value.op.typeCode() == NT_STRING && value.hasKey("arg");
    }

    #! Returns @ref True if @a op is a known search operator name or alias
    /** Checks generic operators (@ref DefaultGenericSearchOpMap), aliases (@ref OperatorAliasMap), and optional
        provider-specific @a expressions (including aliases mapped through @ref OperatorAliasMap).
    */
    static bool isKnownOperator(string op, *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        if (AbstractDataProvider::isEncodingInvalid(op)) {
            return False;
        }
        if (DefaultGenericSearchOpMap{op} ?? DefaultGenericSearchOpMap{OperatorAliasMap{op}}) {
            return True;
        }
        if (expressions) {
            if (expressions{op}) {
                return True;
            }
            *string mapped = OperatorAliasMap{op};
            if (mapped && expressions{mapped}) {
                return True;
            }
        }
        return False;
    }

    #! Validates an operator hash in a where condition; refuses known operators without "arg" and unknown operators
    static private checkOperatorHashValue(string field_name, auto value,
            *hash<string, hash<DataProviderExpressionInfo>> expressions, bool require_operator = False,
            bool field_has_op = False) {
        if (value.typeCode() != NT_HASH || value instanceof hash<DataProviderExpression>
                || value instanceof hash<DataProviderFieldReference>
                || value instanceof hash<DataProviderTemplateReference>) {
            return;
        }
        if (!value.hasKey("op") || value.op.typeCode() != NT_STRING) {
            return;
        }
        bool known = AbstractDataProvider::isKnownOperator(value.op, expressions);
        if (!value.hasKey("arg")) {
            if (field_has_op && !require_operator) {
                return;
            }
            if (known || require_operator) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field_name, value.op);
            }
            return;
        }
        if (!known) {
            if (require_operator) {
                # Do not echo the unknown operator name: user-supplied condition values must not appear in error
                # messages (checked by ConditionRows.qm checkMarker())
                throw "WHERE-ERROR", sprintf("field %y: unknown operator", field_name);
            }
            return;
        }
        if (AbstractDataProvider::getOperatorName(value.op) == DP_SEARCH_OP_NOT) {
            if (value.arg.typeCode() != NT_HASH || !value.arg.hasKey("op") || value.arg.op.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("field %y: the argument of operator %y must be another operator; got "
                    "type %y", field_name, value.op, value.arg.type());
            }
            AbstractDataProvider::checkOperatorHashValue(field_name, value.arg, expressions, True);
        }
    }

    #! Returns the expression for an operator hash applied to a field in a where hash
    /** The number of arguments that the operator takes after the field is the \c op_args key of the operator hash,
        when it has one, as a @ref DataProvider::SearchOperatorInfo "SearchOperatorInfo" hash does: with more than one,
        the \c arg list gives them.  An operator hash without an \c op_args key, such as a SqlUtil \c OperatorInfo
        hash, gives the arguments in an \c arg list when the operator's expression takes more than two arguments
        (for example \c "between"), and otherwise in \c arg itself.  An operator whose argument is an operator hash,
        such as \c "not", applies to the expression of that operator on the field.

        @since DataProvider 3.11 an operator hash without an \c op_args key no longer raises \c INVALID-MEMBER when
        it is a typed hash, and the argument of an operator whose argument is an operator hash may be any value
    */
    private hash<DataProviderExpression> getOperatorExpressionIntern(int role, hash<DataProviderInfo> info,
            string key, hash<auto> value) {
        hash<DataProviderExpressionInfo> op_info = getExpression(role, value.op, info.expressions);
        if (AbstractDataProvider::isOperatorHash(value.arg)) {
            return <DataProviderExpression>{
                "exp": op_info.name,
                "args": (getOperatorExpressionIntern(role, info, key, value.arg),),
            };
        }
        # the list is assigned element by element, so it keeps the type list<auto> for the arguments that follow
        list<auto> args = ();
        push args, <DataProviderFieldReference>{"field": key};
        # a typed operator hash may have no "op_args" member, which then cannot be read with the "." operator
        *int op_args = value.hasKey("op_args") ? value{"op_args"} : NOTHING;
        if (!exists op_args && value.arg.typeCode() == NT_LIST && op_info.args.size() > 2) {
            op_args = op_info.args.size() - 1;
        }
        if (op_args && op_args != 1) {
            if (exists value.arg) {
                args += value.arg;
            }
        } else {
            # an operator with one argument has it even if it is NOTHING (ex: dp_op_ne() for != NOTHING), so
            # the expression has all its required arguments
            push args, value.arg;
        }
        return <DataProviderExpression>{
            "exp": op_info.name,
            "args": args,
        };
    }

    #! Returns an argument for an expression
    /**
        @since DataProvider 2.3
    */
    private hash<DataProviderExpression> getSimpleArgumentIntern(int role, hash<DataProviderInfo> info,
            hash<DataProviderExpressionInfo> expinfo, string key, auto value) {
        # remove any unique suffix from key to get field name
        key =~ s/:.*//g;
        bool field_has_op = False;
        if (value.typeCode() == NT_HASH && !(value instanceof hash<DataProviderExpression>)
                && !(value instanceof hash<DataProviderFieldReference>)
                && !(value instanceof hash<DataProviderTemplateReference>)
                && value.hasKey("op") && !value.hasKey("arg") && info.has_record) {
            *hash<string, AbstractDataField> rec = getRecordTypeImpl();
            *AbstractDataField f = rec{key};
            if (f && f.getType().getFields(){"op"}) {
                field_has_op = True;
            }
        }
        AbstractDataProvider::checkOperatorHashValue(key, value, info.expressions, False, field_has_op);
        hash<DataProviderExpression> rv;
        if (AbstractDataProvider::isOperatorHash(value)) {
            rv = getOperatorExpressionIntern(role, info, key, value);
        } else {
            rv = getEqualityComparisonExpression(role, info, key, value);
        }
        int caps = role == ER_Search ? info.search_logic_capabilities : 0;
        verifyExpression(role, info.expressions, caps, AbstractDataProviderTypeMap."bool", rv);
        return rv;
    }

    #! Returns an equality comparison expression
    /** Must be reimplemented by data provider implementations that support expressions and use a symbol different
        from '=' for the comparison operator

        @since DataProvider 2.3
    */
    private hash<DataProviderExpression> getEqualityComparisonExpression(int role, hash<DataProviderInfo> info,
            string key, auto value) {
        if (!info.expressions."==") {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("data provider %s (type %y) provides no '==' operator; "
                "operators provided: %y", getName(), self.className(), keys info.expressions);
        }
        return <DataProviderExpression>{
            "exp": "==",
            "args": (<DataProviderFieldReference>{"field": key}, value),
        };
    }

    #! Returns an expression definition for an expression code or throws an exception
    /**
        @since DataProvider 2.3
    */
    static private hash<DataProviderExpressionInfo> getExpression(int role, string exp,
            *hash<string, hash<DataProviderExpressionInfo>> expmap) {
        # a name that is not valid in its encoding is no expression, and cannot be looked up (a UTF-16 name raises
        # ENCODING-CONVERSION-ERROR as a hash key) nor written (qore#9006)
        *hash<DataProviderExpressionInfo> expinfo = AbstractDataProvider::isEncodingInvalid(exp)
            ? NOTHING : (expmap{exp} ?? expmap{OperatorAliasMap{exp}});
        if (!expinfo) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("There is no operation %s",
                AbstractDataProvider::getErrorName(exp));
        }
        if (!(expinfo.role & role)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y is invalid in role %y; valid "
                "expressions for this role: %y", exp, RoleCodeMap{role},
                (map $1.key, expmap.pairIterator(), $1.value.role & role));
        }
        return expinfo;
    }

    #! Returns True if the host's callback for dynamic value resolution says that the value needs resolution
    /** For subclasses that resolve dynamic values; the callback itself is not visible to subclasses, as it is the
        host's (qore#6748)

        @param value the value to check

        @return False if no callback has been set (see setDynamicValueCallbacks())

        @since DataProvider 3.12
    */
    private static bool valueNeedsResolution(auto value) {
        *code cb = cb_value_needs_resolution;
        return cb ? cb(value).toBool() : False;
    }

    #! Resolves a dynamic value with the host's callback for dynamic value resolution
    /** For subclasses that resolve dynamic values; the callback itself is not visible to subclasses, as it is the
        host's (qore#6748)

        @param value the value to resolve

        @return the resolved value, or \a value if no callback has been set (see setDynamicValueCallbacks())

        @since DataProvider 3.12
    */
    private static auto resolveValue(auto value) {
        *code cb = cb_resolve_value;
        return cb ? cb(value) : value;
    }

    #! Ensures that no callbacks can be set for dynamic URI resolution
    /** @return False if this call was ignored because callbacks are locked, True if the call was successful

        @note after this call, callbacks cannot be changed
    */
    static bool setDynamicValueCallbacks() [dom=PROCESS_CONTROL] {
        AbstractDataProvider::checkNotRestricted("lock the dynamic value callbacks", NOTHING);
        if (!AbstractDataProvider::checkCallbacks()) {
            return !exists cb_resolve_value;
        }
        return True;
    }

    #! Evaluates the given expression with the generic internal implementation and returns the result
    /** @param rec the record hash to evaluate against
        @param val the value to evaluate (field reference, template reference, expression, or literal)
        @param template_context optional context hash passed through to template callbacks

        A field reference with a path (<tt>\@customer.name</tt>) gives the value of each key in the value of the key
        before it; when a value on the path is not a hash or an object (a plain value such as \c 5, a list, or no
        value), the field reference has no value.  A list is not searched by key in a path; use an index
        (<tt>\@items[0].name</tt>) or a @ref dpql_wildcards "wildcard" (<tt>\@items[*].name</tt>) instead.

        @throw INVALID-OPERATION the first key of a field reference is not in the record

        @since DataProvider 2.3
        @since DataProvider 3.10.1 a field reference whose path goes through a value that is not a hash or an object
        has no value; it gave that value before
    */
    static auto evalGenericExpressionValue(hash<auto> rec, auto val, *hash<auto> template_context) {
        if (val instanceof hash<DataProviderFieldReference>) {
            # Use pre-computed field path if available (from prepareExpression); otherwise compute on the fly
            list<string> f = val.field_path
                ?? AbstractDataProvider::getFieldPath(val.field);
            auto rv = rec;
            foreach string field in (f) {
                if (rv.typeCode() != NT_HASH && rv.typeCode() != NT_OBJECT) {
                    # only throw exceptions on the top-level key
                    if (!$#) {
                        throw "INVALID-OPERATION", sprintf("expression references invalid key %y of a value of type "
                            "%y in field reference %y", field, rv.fullType(), val.field);
                    }
                    # otherwise there is no value at the end of the path
                    return;
                }
                auto new_rv = rv{field};
                # only throw exceptions on the top-level key
                if (!$# && !exists new_rv && !rv.hasKey(field)) {
                    # in a condition on a record, a field that the record does not have is a missing value
                    if (template_context{DpConditionKey} === DpConditionRecord) {
                        return;
                    }
                    throw "INVALID-OPERATION", sprintf("expression references invalid key %y in field reference "
                        "%y; valid keys: %y", field, val.field, keys rv);
                }
                rv = new_rv;
            }
            return rv;
        }
        if (val instanceof hash<DataProviderTemplateReference>) {
            if (!cb_expand_template) {
                throw "TEMPLATE-RESOLUTION-ERROR",
                    sprintf("template reference %y cannot be resolved: no template callback registered", val.raw);
            }
            return call_function_args(cb_expand_template,
                (val.tmpl_context, val.tmpl_value, dp_callback_context(template_context)));
        }
        if (val instanceof hash<DataProviderExpression>) {
            return AbstractDataProvider::evalGenericExpression(rec, val, template_context);
        }
        return val;
    }

    # process-wide registry (qore#8245, qore#9497)
    #! Registers an extra expression implementation, or replaces the one with the same name
    /** The implementation is process-wide: it is used for the expressions of every caller, also of other sandboxes
        and of trusted code, so code that is sandboxed or acts for sandboxed code cannot register one (see
        @ref sandbox_process_wide_registries)

        @param name the name of the expression
        @param impl the implementation: a hash with the keys \c exp (a @ref DataProviderExpressionInfo hash) and
        \c impl (the code that evaluates it), as in @ref GenericExpressionImplementations, and optionally
        \c condition: code that takes the same arguments as \c impl and returns @ref True, @ref False or
        @ref nothing "NOTHING" for unknown (see evalGenericCondition()); \c impl then returns @ref False for unknown

        The code gets the record, the expression and the template context.  It evaluates an argument at most once with
        <tt>AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[n], template_context)</tt>, with the
        template context as it was given.  In a condition, the result is @ref nothing "NOTHING" for a field that the
        record does not have; @ref nothing "NOTHING" and @ref null are missing values.  The result is data: it is not
        evaluated again, also if it looks like an expression.

        An implementation that an application has for an operator of this module, or for its definition under another
        name, follows the rules of evalGenericCondition() for missing values without code of its own.  Under another
        name, all arguments are evaluated and the result is unknown if one is missing, except for an option of a text
        operator (for \c contains-any, only one that is written without a value); otherwise the registered code
        decides, as its meaning can be another one.  With \c condition,
        another name has only the rules of that code.  A default value in the definition of an
        argument is for an argument that is left out: one that is written and has no value is missing.

        The definitions of \c value and \c template stand for their argument under any name: in a condition, an
        expression given as the argument is evaluated by this module without calling the registered code, unless that
        has \c condition, and a list with elements or a hash that is not an expression is refused.  As an operand of
        another operator, such as the list of \c in, any other argument is a value, which \c impl gives.

        In a condition, the code gets an option without a value, such as the separators of \c format_number or the last
        argument of \c starts-with, as @ref nothing "NOTHING", also if it is @ref null.  The code of the ternary
        operator gets its first argument as @ref True or @ref False, and @ref False if the condition is unknown; it
        evaluates the other two arguments itself.

        @throw DATA-PROVIDER-EXPRESSION-ERROR \a impl has no @ref DataProviderExpressionInfo hash under \c exp named
        \a name, no code under \c impl, or a value that is not code under \c condition
        @throw SANDBOX-REGISTRATION-ERROR the calling code is sandboxed or acts for sandboxed code, or the
        implementation holds code or objects that sandboxed code created

        @note this method and the others of this registry replace the public static member
        \c ExtraExpressionImplementations, which was removed: any code could write it (qore#9497)

        @since DataProvider 3.24
    */
    static registerExpressionImplementation(string name, hash<auto> impl) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("register a data provider expression implementation", impl);
        # an invalid implementation would fail the expressions of every caller when they are evaluated
        if (!(impl.exp instanceof hash<DataProviderExpressionInfo>) || impl.exp.name != name) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("the implementation of expression %y has no "
                "DataProviderExpressionInfo hash with the same name under \"exp\"", name);
        }
        if (!(impl.impl instanceof code)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("the implementation of expression %y has no code under "
                "\"impl\"", name);
        }
        if (exists impl.condition && !(impl.condition instanceof code)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("the implementation of expression %y has a value that is "
                "not code under \"condition\"", name);
        }
        # one that replaces a function of this module, such as make_json, needs the same values in a condition
        *hash<auto> own = extra_expression_implementations{name};
        if (own.value_args && !impl.condition && !impl.hasKey("value_args")) {
            impl = dp_replace_implementation(own, impl, False);
        }
        extra_expression_implementations{name} = impl;
    }

    # process-wide registry (qore#8245, qore#9497)
    #! Removes an extra expression implementation
    /** @param name the name of the expression

        @return @ref True if an implementation with the name was registered and is removed

        @throw SANDBOX-REGISTRATION-ERROR the calling code is sandboxed or acts for sandboxed code

        @since DataProvider 3.24
    */
    static bool removeExpressionImplementation(string name) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("remove a data provider expression implementation");
        return exists remove extra_expression_implementations{name};
    }

    # process-wide registry getter (qore#8245)
    #! Returns the extra expression implementations: the module's and those of registerExpressionImplementation()
    /** @return the implementations, a hash of expression names to hashes with the keys \c exp and \c impl, or
        @ref nothing "NOTHING" if none is registered or if the calling code is sandboxed or acts for sandboxed code,
        which does not get the host's code (see @ref sandbox_process_wide_registries); getExtraExpressionInfo() gives
        the descriptions of the expressions to any code

        @since DataProvider 3.24
    */
    static *hash<auto> getExtraExpressionImplementations() [dom=PROCESS_CONTROL] {
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            return;
        }
        if (extra_expression_implementations) {
            return extra_expression_implementations;
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the descriptions of the extra expressions (see getExtraExpressionImplementations())
    /** @return a hash of expression names to their descriptions; the code of the implementations is not given, and
        the type objects of the descriptions are those of the implementations, as dp_get_all_expression_info() gives
        them

        @since DataProvider 3.24
    */
    static hash<string, hash<DataProviderExpressionInfo>> getExtraExpressionInfo() {
        hash<string, hash<DataProviderExpressionInfo>> rv = {};
        foreach hash<auto> i in (extra_expression_implementations.pairIterator()) {
            rv{i.key} = i.value."exp";
        }
        return rv;
    }

    #! Applies key access to a value (used by DP_FUNC_KEY expression operator)
    /** @param value the value to access (must be a hash, or a list to map over)
        @param key_list the keys to access

        @return for a single key, the value; for multiple keys, a hash subset

        @since DataProvider 3.3
    */
    static auto applyKeyAccessorImpl(auto value, list<string> key_list) {
        # Handle list values by mapping key accessor over each element
        # Use push to preserve nesting (avoid flattening nested lists)
        if (value.typeCode() == NT_LIST) {
            list<auto> result = ();
            foreach auto elem in (value) {
                push result, applyKeyAccessorImpl(elem, key_list);
            }
            return result;
        }
        if (value.typeCode() != NT_HASH && value.typeCode() != NT_OBJECT) {
            throw "INVALID-OPERATION", sprintf("key accessor applied to non-hash value of type %y",
                value.fullType());
        }
        if (key_list.size() == 1) {
            # Single key: return value directly
            return value{key_list[0]};
        }
        # Multiple keys: return hash subset
        hash<auto> result = {};
        foreach string key in (key_list) {
            if (value.hasKey(key)) {
                result{key} = value{key};
            }
        }
        return result;
    }

    #! Evaluates the given expression with the generic internal implementation and returns the result
    /** @param rec the record hash to evaluate against
        @param exp the expression to evaluate.  Its levels are not counted, as this method is called for each record:
        an expression that code makes itself, or reads from a saved form, must be prepared
        (@ref prepareExpression()) or verified (@ref verifyGenericExpression()) before, which checks them (see
        @ref dpql_levels)
        @param template_context optional context hash passed through to template callbacks

        @return the result of the expression

        @throw any error that evaluating the expression raises, with its own description; a result that the
        expression's return type does not accept raises the type's error with
        <tt>error in return value type &quot;&lt;type&gt;&quot; for &quot;&lt;expression&gt;&quot; expression: </tt>
        before its description

        @since DataProvider 2.3
        @since DataProvider 3.11 an error that evaluating the expression raises is not described as an error in the
        return value type
    */
    static auto evalGenericExpression(hash<auto> rec, hash<DataProviderExpression> exp,
            *hash<auto> template_context) {
        return AbstractDataProvider::getExpressionResult(AbstractDataProvider::getExpressionImplementation(exp), rec,
            exp, template_context);
    }

    #! Calls the implementation of an expression and returns its result with the type of the expression
    private static auto getExpressionResult(hash<auto> expinfo, hash<auto> rec, hash<DataProviderExpression> exp,
            *hash<auto> template_context) {
        # in a condition, a function or an operator without a value that it needs has no result
        if (template_context{DpConditionKey}
            && (expinfo.value_args || expinfo.has_source || expinfo.option_args || expinfo.ternary)) {
            *hash<auto> fields;
            *list<auto> args = dp_eval_value_args(expinfo, rec, exp, template_context, \fields);
            if (!exists args) {
                return;
            }
            if (fields) {
                rec = dp_add_fields(rec, fields);
            }
            exp = <DataProviderExpression>{"exp": exp.exp, "args": args};
        }
        # an error that evaluating the expression raises keeps its own description; only a result that the return
        # type does not accept is an error in the return value type
        auto rv = expinfo.custom ? (dp_eval_replaced(expinfo, rec, exp, template_context) ?? False)
            : expinfo.impl(rec, exp, template_context);
        try {
            return expinfo.exp.return_type.acceptsValue(rv);
        } catch (hash<ExceptionInfo> ex) {
            rethrow ex.err, dp_result_type_error(expinfo.exp, ex.desc), ex.arg;
        }
    }

    #! Returns the implementation of an expression; one of the application comes before the module's own
    private static hash<auto> getExpressionImplementation(hash<DataProviderExpression> exp) {
        # Check the application registry first; custom expressions override built-in ones
        *hash<auto> expinfo;
        # a name that is not valid in its encoding is no operator; looking it up would raise
        # ENCODING-CONVERSION-ERROR for a UTF-16 string with a lone surrogate
        if (exp.exp.typeCode() != NT_STRING || exp.exp.isEncodingValid()) {
            if (*hash<auto> custom_map = get_app_registry("dp-custom-expressions")) {
                expinfo = custom_map{exp.exp};
                if (expinfo) {
                    return AbstractDataProvider::getCustomImplementation(exp.exp, expinfo);
                }
            }
            if (!expinfo) {
                expinfo = AbstractDataProvider::GenericExpressionImplementations{exp.exp}
                    ?? AbstractDataProvider::GenericExpressionImplementations{OperatorAliasMap{exp.exp}};
            }
            # Check module-conditional extra expressions (YAML/JSON/XML)
            if (!expinfo && extra_expression_implementations) {
                expinfo = extra_expression_implementations{exp.exp}
                    ?? extra_expression_implementations{OperatorAliasMap{exp.exp}};
            }
        }
        if (!expinfo) {
            throw "INVALID-OPERATION", sprintf("operator %s is unknown; supported "
                "operators: %y", DataProvider::AbstractDataProvider::getErrorName(exp.exp), keys GenericExpressionImplementations
                    + (extra_expression_implementations ? keys extra_expression_implementations : ()));
        }
        return expinfo;
    }

    #! Returns an implementation of the application with the rules of this module for missing values
    /** They apply to an operator of this module that the application replaces, by its name or an alias, and to one
        whose definition it registers under a name of its own, as long as this takes the same number of arguments and
        says nothing about unknown results itself.
    */
    private static hash<auto> getCustomImplementation(string name, hash<auto> custom) {
        *string alias = OperatorAliasMap{name};
        *hash<auto> own = AbstractDataProvider::GenericExpressionImplementations{name}
            ?? AbstractDataProvider::GenericExpressionImplementations{alias}
            ?? extra_expression_implementations{name} ?? extra_expression_implementations{alias};
        *hash<auto> defined = AbstractDataProvider::GenericExpressionImplementations{custom."exp".name};
        # under another name, only with as many arguments as the definition of this module has
        bool same_args = own || defined."exp".args.size() == custom."exp".args.size();
        hash<auto> impl = same_args && (own ?? defined).stands_for_argument
            ? custom + {"stands_for_argument": True, "registered": True}
            : custom;
        if (own) {
            return dp_replace_implementation(own, impl, False);
        }
        # an operator with a source can take its arguments in another order under another name
        return defined && !defined.has_source && !custom.condition && !custom.hasKey("value_args")
            && same_args
            ? dp_replace_implementation(defined, impl, True)
            : impl;
    }

    #! Evaluates an expression that is a part of a condition; this is internal to the module
    /** @param rec the record hash to evaluate against
        @param exp the expression
        @param tc the evaluation context, with @ref DpConditionKey

        @return the value of the expression; for one that is a condition, see evalGenericCondition()
    */
    static auto evalExpressionInCondition(hash<auto> rec, hash<DataProviderExpression> exp, hash<auto> tc) {
        # a comparison is a condition, without any other step unless the application replaces it
        if (exp.exp.typeCode() == NT_STRING && exp.exp.isEncodingValid() && PlainComparisonOps{exp.exp}
            && !get_app_registry("dp-custom-expressions"){exp.exp}) {
            return AbstractDataProvider::evalConditionPart(rec, exp, tc);
        }
        hash<auto> expinfo = AbstractDataProvider::getExpressionImplementation(exp);
        # "value" and "template" stand for their argument: they are a condition only if that is an expression
        return exists expinfo.condition
            && (!expinfo.stands_for_argument || exp.args[0] instanceof hash<DataProviderExpression>)
            ? AbstractDataProvider::evalConditionPart(rec, exp, tc)
            : AbstractDataProvider::getExpressionResult(expinfo, rec, exp, tc);
    }

    #! Evaluates a condition on a record; the result is unknown where a missing value decides, as in SQL
    /** @param rec the record hash to evaluate against
        @param cond the condition: an expression, a field reference, a template reference or a value.  Its
        levels are not counted, as this method is called for each record:
        an expression that code makes itself, or reads from a saved form, must be prepared
        (@ref prepareExpression()) or verified (@ref verifyGenericExpression()) before, which checks them (see
        @ref dpql_levels)
        @param template_context optional context hash passed through to template callbacks

        @return @ref True or @ref False, or @ref nothing "NOTHING" if the result is unknown; only @ref True means that
        the record fits the condition

        A value is missing if it is @ref nothing or @ref null, or if the record does not have the field; an empty
        string, \c 0 and @ref False are values.
        - a comparison with a missing value is unknown, also of two missing values
        - "no value" that is written in the condition for \c == or \c != (<tt>\@n == null</tt>) asks if the other value
          is missing, so its result is never unknown; a template reference without a value does the same
        - \c === and \c !== have the rules of \c == and \c != and compare the type as well: @ref nothing and @ref null
          have different types, so <tt>\@n == null</tt> is the form that finds both
        - \c ! of unknown is unknown
        - \c && evaluates its arguments from left to right until one is false; if none is false and one is unknown, the
          result is unknown
        - \c || evaluates its arguments from left to right until one is true; if none is true and one is unknown, the
          result is unknown
        - \c +, \c -, \c * and \c / with a missing operand have no value in a condition, also for text and dates
        - a function or an accessor without a value that it needs has no value in a condition, instead of an error;
          this applies to the functions of this module, not to those of registerExpressionImplementation().  An
          operator on the elements of a list, such as \c any, still raises its error if "no value" is written in the
          condition for the list
        - each argument is evaluated at most once, and an error that it raises is not changed

        An unknown argument does not end the evaluation of \c && and \c ||, as an argument after it can decide the
        result.

        evalGenericExpression() and @ref AbstractDataProviderRecordIterator::matchGeneric() "matchGeneric()" return
        @ref False for an unknown condition; evalGenericExpression() raises \c INVALID-OPERATION for a field that the
        record does not have.  An expression that is registered with the key \c condition (see
        registerExpressionImplementation()) is evaluated with that code; without it, the value of the expression is
        taken, and only a missing value is unknown.

        An application can register its own code for an operator of this module.  In a condition, the rules above
        apply to it as well: \c !, \c && and \c || are always evaluated by this module, and the other
        operators that give a condition get their arguments as values that are already evaluated.  The registered
        code is not called if a missing value is involved or if the value of a range is less than its lower bound.
        See registerExpressionImplementation() for the code of such an operator.

        @throw INVALID-OPERATION an operator is not known, or \a cond or a part of it is a hash that is not one of the
        types above, such as a where hash, or a list with elements; this applies to the argument of the operators
        \c value and \c template too, also if an application has registered its own code for them, by these names or
        with their definition under another name

        @note The result must be compared with @ref True or tested with \c exists before it is negated: @ref nothing is
        false for the operators of %Qore, so <tt>!evalGenericCondition(...)</tt> takes unknown for false.

        @since %DataProvider 3.79
    */
    static *bool evalGenericCondition(hash<auto> rec, auto cond, *hash<auto> template_context) {
        return AbstractDataProvider::evalConditionPart(rec, cond,
            (template_context ?? {}) + {DpConditionKey: DpConditionRecord});
    }

    #! Returns the value of an operand of a condition, as evalGenericCondition() takes it
    /** For code that compares the operands of a condition itself, such as a data provider that reads the values of its
        records as other types.

        @param rec the record hash to evaluate against
        @param val the operand: a field reference, a template reference, an expression or a value.  Its
        levels are not counted, as this method is called for each record:
        an expression that code makes itself, or reads from a saved form, must be prepared
        (@ref prepareExpression()) or verified (@ref verifyGenericExpression()) before, which checks them (see
        @ref dpql_levels)
        @param template_context optional context hash passed through to template callbacks

        @return the value; @ref nothing "NOTHING" or @ref null is a missing value.  A field that the record does not
        have is missing, a calculation or a function without a value that it needs has no value, and a condition that
        is unknown gives @ref nothing "NOTHING"

        @throw INVALID-OPERATION an operator is not known

        @since %DataProvider 3.79
    */
    static auto evalGenericConditionOperand(hash<auto> rec, auto val, *hash<auto> template_context) {
        return dp_eval_in_condition(rec, val, (template_context ?? {}) + {DpConditionKey: DpConditionRecord});
    }

    #! Evaluates a condition or a part of one; this is internal to the module
    /** @param rec the record hash to evaluate against
        @param cond the condition
        @param tc the evaluation context, which says if the record can be without a key that the condition has

        @return see evalGenericCondition()
    */
    static *bool evalConditionPart(hash<auto> rec, auto cond, *hash<auto> tc) {
        # most conditions compare a field with a constant or with another field: they need no other step, unless the
        # application replaces the operator
        if (cond instanceof hash<DataProviderExpression> && cond.args.size() == 2
            && cond.exp.typeCode() == NT_STRING && cond.exp.isEncodingValid()) {
            *string op = PlainComparisonOps{cond.exp};
            if (op) {
                auto arg0 = cond.args[0];
                auto arg1 = cond.args[1];
                if ((arg0.typeCode() != NT_HASH || arg0 instanceof hash<DataProviderFieldReference>)
                    && (arg1.typeCode() != NT_HASH || arg1 instanceof hash<DataProviderFieldReference>)
                    && !get_app_registry("dp-custom-expressions"){cond.exp}) {
                    return AbstractDataProvider::evalPlainComparison(op, rec, arg0, arg1, tc);
                }
            }
        }
        if (!tc{DpConditionKey}) {
            tc = dp_condition_context(tc);
        }
        if (!(cond instanceof hash<DataProviderExpression>)) {
            dp_check_condition(cond);
        } else {
            hash<auto> expinfo = AbstractDataProvider::getExpressionImplementation(cond);
            # "value" and "template" stand for their argument: what is not a condition is refused in them as well, also
            # before the code that an application has registered for them is called
            if (expinfo.stands_for_argument) {
                dp_check_condition(cond.args[0]);
            }
            if (expinfo.condition) {
                return expinfo.custom ? dp_cond_replaced(expinfo, rec, cond, tc) : expinfo.condition(rec, cond, tc);
            }
            # a condition that is given as a value stays a condition; the registered code gets any other value
            if (expinfo.stands_for_argument && cond.args.size() == 1
                && (cond.args[0] instanceof hash<DataProviderExpression> || !expinfo.registered)) {
                return AbstractDataProvider::evalConditionPart(rec, cond.args[0], tc);
            }
        }
        auto rv = AbstractDataProvider::evalGenericExpressionValue(rec, cond, tc);
        if (dp_is_missing(rv)) {
            return;
        }
        return rv ? True : False;
    }

    #! Evaluates a comparison whose operands are fields or constants as a condition
    /** The result is the one of dp_cond_eq() and dp_cond_order(), which evaluate every other comparison.

        @param op one of the operators in PlainComparisonOps
        @param rec the record
        @param arg0 the first operand: a field reference, or a value that is not a hash
        @param arg1 the second operand, as \a arg0
        @param tc the evaluation context

        @return see evalGenericCondition()
    */
    private static *bool evalPlainComparison(string op, hash<auto> rec, auto arg0, auto arg1, *hash<auto> tc) {
        auto a = arg0.typeCode() == NT_HASH ? AbstractDataProvider::evalGenericExpressionValue(rec, arg0, tc) : arg0;
        auto b = arg1.typeCode() == NT_HASH ? AbstractDataProvider::evalGenericExpressionValue(rec, arg1, tc) : arg1;
        if (!exists a || !exists b || a === NULL || b === NULL) {
            switch (op) {
                # "no value" that is written asks if the other value is missing
                case DP_SEARCH_OP_EQ: return dp_eq3(a, b, dp_is_missing(arg0) || dp_is_missing(arg1));
                case DP_SEARCH_OP_NE: return dp_not3(dp_eq3(a, b, dp_is_missing(arg0) || dp_is_missing(arg1)));
            }
            return;
        }
        if (tc{DpTextNumbersKey}) {
            a = dp_known_number(a, b, tc);
            b = dp_known_number(b, a, tc);
        }
        switch (op) {
            case DP_SEARCH_OP_EQ: return dp_eq(a, b);
            case DP_SEARCH_OP_NE: return !dp_eq(a, b);
            case DP_SEARCH_OP_LT: return dp_lt(a, b);
            case DP_SEARCH_OP_LE: return dp_le(a, b);
            case DP_SEARCH_OP_GT: return dp_gt(a, b);
        }
        return dp_ge(a, b);
    }

    #! Evaluates "and" and "or": the first argument with the deciding result ends the evaluation, not an unknown one
    /** @param decides the result that decides: @ref False for "and", @ref True for "or"
    */
    private static *bool evalLogic(bool decides, hash<auto> rec, hash<DataProviderExpression> exp,
            *hash<auto> template_context) {
        bool unknown;
        foreach auto arg in (exp.args) {
            *bool rv = AbstractDataProvider::evalConditionPart(rec, arg, template_context);
            if (!exists rv) {
                unknown = True;
            } else if (rv == decides) {
                return decides;
            }
        }
        return unknown ? NOTHING : !decides;
    }

    #! Splits an expression tree into pushdownable and client-side parts
    /** Walks the expression and decides per node whether it can be pushed down to
        the underlying provider (whose expression map is given by @a expmap) or
        must be evaluated client-side. An entry is considered pushdownable when
        @a expmap (or @ref OperatorAliasMap) yields a hash whose @c "code" key is
        non-NOTHING; entries with a present metadata @c "exp" but no @c "code"
        signal "no native push-down" and the predicate is split off for
        client-side evaluation by the framework.

        AND-conjuncts at the top level are split independently so that the
        pushdownable conjuncts go into the SQL where clause and only the
        non-pushdownable conjuncts are applied as a row filter.

        With @a field_reference, the field references are given to the provider by the names it uses: the closure
        returns the field reference that the provider reads for a field reference of the expression, or @ref nothing
        if the provider cannot name the field (for example a field path of more than one key for a database table),
        in which case the expression that has it is evaluated client-side.  The pushdown part has the field
        references the closure returns.

        Each part is an expression: a field reference or a value that is the only conjunct of a part is kept in an
        \c "and" expression of one argument, so that a part is never read as a provider's own where hash.
        A value is never left out: a missing value is in the pushdown part, as no record fits it, and a list stays one
        argument, which a provider refuses if it cannot evaluate it as a condition.

        @par Example:
        @code{.py}
# a database table can name a column only by a field path of one key; any other field is read client-side
hash<auto> split = AbstractDataProvider::splitPushdownableExpression(
    DataProvider::parseDpqlExpression('@status == "open" && @customer.region == "EU"'), table.getExpressionMap(),
    *hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> ref) {
        list<string> path = AbstractDataProvider::getFieldPath(ref.field);
        return path.size() == 1 ? <DataProviderFieldReference>{"field": path[0]} : NOTHING;
    });
# split.pushdown: @status == "open"; split.client: @customer.region == "EU"
        @endcode

        @param cond the where-clause expression to split (or NOTHING)
        @param expmap the data provider's expression map
        @param field_reference an optional closure taking a field reference of the expression and returning the field
        reference the provider reads, or @ref nothing if the field cannot be pushed down
        @return a hash with two keys:
        - @c pushdown: the expression that can be pushed down (or NOTHING)
        - @c client: the expression to evaluate client-side (or NOTHING)

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.4
        @since DataProvider 3.11 the \c field_reference parameter
    */
    static hash<auto> splitPushdownableExpression(*hash<DataProviderExpression> cond,
            hash<auto> expmap,
            *code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        if (!cond) {
            return {"pushdown": NOTHING, "client": NOTHING};
        }
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", cond);
        return AbstractDataProvider::splitPushdownableExpressionIntern(cond, expmap, field_reference);
    }

    #! Splits an expression whose levels have been checked
    private static hash<auto> splitPushdownableExpressionIntern(hash<DataProviderExpression> cond, hash<auto> expmap,
            *code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        if (cond.exp == DP_OP_AND) {
            list<auto> push_args = ();
            list<auto> client_args = ();
            foreach auto arg in (cond.args) {
                hash<auto> sub_split;
                if (arg instanceof hash<DataProviderExpression>) {
                    sub_split = AbstractDataProvider::splitPushdownableExpressionIntern(
                        cast<hash<DataProviderExpression>>(arg), expmap, field_reference);
                } else if (field_reference && arg instanceof hash<DataProviderFieldReference>) {
                    # a field reference alone, as a boolean condition
                    *hash<DataProviderFieldReference> provider_ref = field_reference(arg);
                    sub_split = exists provider_ref
                        ? {"pushdown": provider_ref, "client": NOTHING}
                        : {"pushdown": NOTHING, "client": arg};
                } else {
                    # a value (e.g. literal True) is given to the provider as it is written, also a list, which stays
                    # one condition, and a missing value: the other conditions alone would find more records
                    push push_args, arg;
                    continue;
                }
                if (exists sub_split.pushdown) {
                    push push_args, sub_split.pushdown;
                }
                if (exists sub_split.client) {
                    push client_args, sub_split.client;
                }
            }
            return {
                "pushdown": AbstractDataProvider::getConjunction(push_args),
                "client": AbstractDataProvider::getConjunction(client_args),
            };
        }
        if (AbstractDataProvider::expressionPushdownableIntern(cond, expmap, field_reference)) {
            return {
                "pushdown": field_reference
                    ? AbstractDataProvider::translateFieldReferencesIntern(cond, field_reference)
                    : cond,
                "client": NOTHING,
            };
        }
        return {"pushdown": NOTHING, "client": cond};
    }

    #! Returns @ref True if the expression and all its sub-expressions can be pushed
    #! down to a provider with the given expression map.
    /** An expression is pushdownable when its operator resolves in the map (directly
        or via @ref OperatorAliasMap) to an entry with a non-NOTHING @c "code" field,
        and every sub-expression argument is also pushdownable.  With @a field_reference, each field reference
        argument must be one that the provider can name (see @ref splitPushdownableExpression()).

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.4
        @since DataProvider 3.11 the \c field_reference parameter
    */
    static bool expressionPushdownable(hash<DataProviderExpression> cond, hash<auto> expmap,
            *code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", cond);
        return AbstractDataProvider::expressionPushdownableIntern(cond, expmap, field_reference);
    }

    #! Returns @ref True if an expression whose levels have been checked can be pushed down
    private static bool expressionPushdownableIntern(hash<DataProviderExpression> cond, hash<auto> expmap,
            *code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        *hash<auto> entry = expmap{cond.exp} ?? expmap{OperatorAliasMap{cond.exp}};
        if (!entry || !exists entry.code) {
            return False;
        }
        foreach auto arg in (cond.args) {
            if (arg instanceof hash<DataProviderExpression>) {
                if (!AbstractDataProvider::expressionPushdownableIntern(
                        cast<hash<DataProviderExpression>>(arg), expmap, field_reference)) {
                    return False;
                }
            } else if (field_reference && arg instanceof hash<DataProviderFieldReference>
                    && !exists field_reference(arg)) {
                return False;
            }
        }
        return True;
    }

    #! Returns an expression with its field references replaced by those a closure returns
    /** The field references in the arguments of the expression and of its sub-expressions are replaced; any other
        argument is kept

        @par Example:
        @code{.py}
# a query language that reads a nested field as keys joined with "/"
hash<DataProviderExpression> exp = AbstractDataProvider::translateFieldReferences(
    DataProvider::parseDpqlExpression('@customer.name == "Acme"'),
    hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> ref) {
        return <DataProviderFieldReference>{"field": join("/", AbstractDataProvider::getFieldPath(ref.field))};
    });
# exp: @"customer/name" == "Acme"
        @endcode

        @param cond the expression
        @param field_reference a closure taking a field reference and returning the field reference to use; it may
        throw an exception if the field cannot be used

        @return the expression with the field references replaced

        @throw FIELD-REFERENCE-ERROR the closure returned no field reference
        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.11
    */
    static hash<DataProviderExpression> translateFieldReferences(hash<DataProviderExpression> cond,
            code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", cond);
        return AbstractDataProvider::translateFieldReferencesIntern(cond, field_reference);
    }

    #! Returns an expression whose levels have been checked with its field references replaced
    private static hash<DataProviderExpression> translateFieldReferencesIntern(hash<DataProviderExpression> cond,
            code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        hash<DataProviderExpression> rv = cond;
        rv.args = map AbstractDataProvider::translateFieldReferenceArg($1, field_reference), cond.args;
        return rv;
    }

    #! Returns the conjunction of conditions as an expression, or @ref nothing if there are none
    /** A single condition that is an expression is returned as it is; any other single condition (a field reference
        or a value) is kept in an \c "and" expression of one argument, so that the result is always an expression
    */
    private static *hash<DataProviderExpression> getConjunction(list<auto> conds) {
        if (!conds) {
            return;
        }
        if (conds.size() == 1 && conds[0] instanceof hash<DataProviderExpression>) {
            return cast<hash<DataProviderExpression>>(conds[0]);
        }
        return <DataProviderExpression>{"exp": DP_OP_AND, "args": conds};
    }

    #! Returns an argument of an expression with its field references replaced
    private static auto translateFieldReferenceArg(auto arg,
            code<*hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> field_reference) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            *hash<DataProviderFieldReference> rv = field_reference(arg);
            if (!rv) {
                throw "FIELD-REFERENCE-ERROR", sprintf("no field reference was given for the field \"%s\"",
                    arg.field);
            }
            return rv;
        }
        if (arg instanceof hash<DataProviderExpression>) {
            return AbstractDataProvider::translateFieldReferencesIntern(cast<hash<DataProviderExpression>>(arg),
                field_reference);
        }
        return arg;
    }

    #! Returns the interactions of an option with other options
    /** @param option_info the option info as a @ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo",
        an @ref DataProvider::ActionOptionInfo "ActionOptionInfo", or a plain hash from the data provider index

        @return the option's interactions from its \c metadata (see @ref OptionInteractionsKey), or an empty list

        @since %DataProvider 3.9
    */
    static list<hash<DataProviderOptionInteraction>> getOptionInteractions(*hash<auto> option_info) {
        return map cast<hash<DataProviderOptionInteraction>>($1), option_info.metadata{OptionInteractionsKey}
            ?? ();
    }

    #! Returns the arguments of an expression that must be written as literals and do not follow the rules
    /** For a caller that holds an expression before its templates are expanded, such as a user interface: each
        argument that must be written as a literal (see @ref DataProviderArgInfo::literal) must be known before the
        expression is expanded.

        The name is resolved to its definition:
        - when \a expressions is given (also when it is empty), in \a expressions only, with
          @ref OperatorAliasMap for an alias that it does not have; a name that it does not have has no issues
        - otherwise as when the expression is validated and evaluated: in the custom expressions of the application
          (\c dp-custom-expressions) by its name, then in the built-in expressions, with @ref OperatorAliasMap for
          an alias

        The rules of the built-in expressions apply to their built-in definitions, also to an unchanged copy of one
        under another name (the definitions are compared as they are in the process, with their type objects; a
        definition converted from the form of a provider index is not the built-in one): the format string of
        @ref DP_FUNC_FORMAT "format" and the type name of @ref DP_FUNC_IS_TYPE "is_type" are string literals, the
        format string has no field width or precision above 1024 and takes as many values as are given, and the type
        name is one of the type names.  Any other definition has the rules of its arguments marked
        @ref DataProviderArgInfo::literal "literal": known before expansion (a field reference, a template reference
        or an expression is refused), not a literal of another type than string where the type of the argument's
        signature is a string type that does not accept it, valid in its encoding if a string, and one of the
        @ref DataProviderArgInfo::allowed_values "allowed values" unless the argument accepts others.  An argument
        that is not marked literal has no new rules.  The messages of the rules of a definition name the expression
        as \a name gives it; those of the built-in rules name the built-in expression.  An allowed value is compared
        strictly (with @ref logical_absolute_equality_operator "===").

        When \a expressions is given and does not have the name, there are no issues; the DPQL parser and serializer
        given the same expressions apply the rules of the built-in expressions to a name that they do not have, so
        a caller that uses them with a map that lacks @ref DP_FUNC_FORMAT "format" or @ref DP_FUNC_IS_TYPE "is_type"
        should check those names without the map.

        @param name the name of the expression
        @param args the arguments as they are written, before any template is expanded; an argument that is a list
        is one argument
        @param dynamic one flag for each argument, in the same order: @ref True if the argument is not known before
        the expression is expanded (text with a template reference in it, a reference or a value computed later);
        a field reference, a template reference (@ref DataProviderTemplateReference) or an expression in an argument
        that must be a literal is refused also when its flag is @ref False
        @param expressions the expressions where the name is looked up, if not the application's and the built-in
        ones

        @return the issues, at most one for each argument, in the order of the arguments, or an empty list if the
        arguments follow the rules or the name is not known; an issue with the number of arguments (position -1) is
        the only issue returned

        @throw DATA-PROVIDER-EXPRESSION-ERROR \a dynamic does not have one flag for each argument; nothing is checked
        @throw RUNTIME-TYPE-ERROR the definition of a custom expression of the application is not a
        @ref DataProviderExpressionInfo hash; it is refused in the same way when it is validated

        @since DataProvider 3.18
    */
    static list<hash<DataProviderArgIssue>> getLiteralArgIssues(string name, list<auto> args, list<bool> dynamic,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        if (dynamic.size() != args.size()) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("AbstractDataProvider::getLiteralArgIssues(): %d dynamic "
                "flag%s given for %d argument%s; one flag is needed for each argument", dynamic.size(),
                dynamic.size() == 1 ? "" : "s", args.size(), args.size() == 1 ? "" : "s");
        }
        if (AbstractDataProvider::isEncodingInvalid(name)) {
            return ();
        }
        *string alias = OperatorAliasMap{name};
        *hash<DataProviderExpressionInfo> info;
        if (exists expressions) {
            info = expressions{name} ?? (alias ? expressions{alias} : NOTHING);
        } else {
            # the definition that is validated and evaluated: see verifyGenericExpressionNode()
            *hash<auto> impl;
            if (*hash<auto> custom_map = get_app_registry("dp-custom-expressions")) {
                impl = custom_map{name};
            }
            if (!impl) {
                impl = AbstractDataProvider::GenericExpressionImplementations{name}
                    ?? AbstractDataProvider::GenericExpressionImplementations{alias};
            }
            if (!impl && extra_expression_implementations) {
                impl = extra_expression_implementations{name} ?? extra_expression_implementations{alias};
            }
            info = impl.exp;
        }
        if (!info) {
            return ();
        }
        return dp_literal_arg_issues(name, info, args, dynamic);
    }

    #! Pre-processes an expression tree for repeated evaluation
    /** Walks the expression tree and pre-computes field reference paths so that
        @ref evalGenericExpressionValue() does not need to run regex operations on every call.

        Call this once after deserializing an expression (e.g. in a processor constructor) and store the
        result for use in hot loops.

        Each expression in the tree must be known for generic evaluation and have an accepted number of arguments,
        as with @ref AbstractDataProvider::verifyGenericExpression(); the types of the arguments are not verified
        here, so that an expression that was saved before argument types were verified can still be evaluated.

        @param exp the expression to prepare
        @return a new expression with pre-computed field paths

        @throw DATA-PROVIDER-EXPRESSION-ERROR an expression in the tree is unknown or has too few or too many
        arguments, or the expression has more than @ref DpqlMaxExpressionLevels levels

        @since DataProvider 3.3
        @since DataProvider 3.9 the expressions in the tree are verified
        @since %DataProvider 3.51 the levels are checked
    */
    static hash<DataProviderExpression> prepareExpression(hash<DataProviderExpression> exp) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", exp);
        return AbstractDataProvider::prepareExpressionIntern(exp);
    }

    #! Prepares an expression whose levels have been checked
    private static hash<DataProviderExpression> prepareExpressionIntern(hash<DataProviderExpression> exp) {
        # each nested expression is verified when it is prepared
        AbstractDataProvider::verifyGenericExpressionNode(exp);
        return <DataProviderExpression>{
            "exp": exp.exp,
            "args": map AbstractDataProvider::prepareExpressionArgIntern($1), exp.args,
        };
    }

    #! Returns the parts of a field path: the keys it reads, in order
    /** The parts of a field path (the \c field of a @ref DataProviderFieldReference) are separated by dots.  In a
        part, <tt>\\.</tt> is a dot and <tt>\\\\</tt> a backslash; any other backslash is itself.  So
        <tt>a\\.b</tt> is the key <tt>a.b</tt>, <tt>a\\\\.b</tt> the keys <tt>a\\</tt> and \c b, and
        <tt>p\\q</tt> the key <tt>p\\q</tt>.  @ref escapeFieldPathKey() escapes a key so that this reads it back
        exactly: for any keys, joining their escaped forms with \c "." gives a path whose parts are the keys.

        The empty path has no parts; an empty part is kept (<tt>a.</tt> is <tt>(&quot;a&quot;</tt>, "")).

        @param field the field path, such as \c "order.id" or \c "create.order-id"

        @return the keys of the path: <tt>(&quot;order&quot;</tt>, "id") and <tt>(&quot;create&quot;</tt>, "order-id") for these, and <tt>(&quot;a.b&quot;,)</tt>
        for <tt>a\\.b</tt>

        @since DataProvider 3.11
    */
    static list<string> getFieldPath(string field) {
        if (field == "") {
            return ();
        }
        list<string> rv;
        if (field.find("\\") < 0) {
            rv = field.split(".");
            # split() drops an empty last part
            if (field.substr(-1) == ".") {
                push rv, "";
            }
            return rv;
        }
        string part = "";
        bool escaped = False;
        foreach string ch in (field.iterator()) {
            if (escaped) {
                escaped = False;
                # \. is a dot and \\ a backslash; any other backslash is itself
                if (ch == "." || ch == "\\") {
                    part += ch;
                } else {
                    part += "\\" + ch;
                }
            } else if (ch == "\\") {
                escaped = True;
            } else if (ch == ".") {
                push rv, part;
                part = "";
            } else {
                part += ch;
            }
        }
        if (escaped) {
            part += "\\";
        }
        push rv, part;
        return rv;
    }

    #! Returns a key as one part of a field path: its dots and backslashes are escaped
    /** A dot in a field path separates its parts, so a key with a dot is escaped to be one part of a path: the key
        <tt>Unit.Price</tt> is <tt>Unit\\.Price</tt>; a backslash is escaped as <tt>\\\\</tt>, so that a key ending
        with a backslash is not read as an escaped dot.  Join the escaped keys with \c "." to make a path of several
        keys: <tt>order.Unit\\.Price</tt> is the key <tt>Unit.Price</tt> of the key \c order; @ref getFieldPath()
        gives the keys back exactly.  Use this for a field path that is a plain value, such as a field option of a
        processor; for a DPQL field reference to one key, use
        @ref DataProvider::DpqlSerializer::fieldReferenceForKey() "DpqlSerializer::fieldReferenceForKey()"

        @param key the key

        @return the key as one part of a field path

        @par Example:
        @code{.py}
# "order.Unit\.Price"
string path = "order." + AbstractDataProvider::escapeFieldPathKey("Unit.Price");
        @endcode

        @since DataProvider 3.11
    */
    static string escapeFieldPathKey(string key) {
        return replace(replace(key, "\\", "\\\\"), ".", "\\.");
    }

    #! Returns the keys of a field path joined with the separator of a query language, or @ref nothing
    /** A query language that writes a nested field with a separator (\c "." in SOQL, ServiceNow, Qdrant and most REST
        query languages, \c "/" in OData) writes the path of a field reference with it: \c order.id is \c order.id, or
        \c order/id in OData, and the escaped key <tt>p\\\\q</tt> is <tt>p\\q</tt>.  A key that has the separator
        (<tt>Unit\\.Price</tt>, the key \c Unit.Price) cannot be written in such a language, so @ref nothing is
        returned; the escaped text of the path is never a name in the language.

        @param field the field path
        @param separator the separator of the nested fields in the query language
        @param field_path the keys of the path, if already read (the \c field_path of a
        @ref DataProviderFieldReference)

        @return the keys joined with the separator, or @ref nothing if a key has the separator

        @par Example:
        @code{.py}
*string name = AbstractDataProvider::getFieldPathName(ref.field, ".", ref.field_path);
        @endcode

        @since DataProvider 3.11
    */
    static *string getFieldPathName(string field, string separator = ".", *list<string> field_path) {
        list<string> path = field_path ?? AbstractDataProvider::getFieldPath(field);
        foreach string key in (path) {
            if (key.find(separator) >= 0) {
                return;
            }
        }
        return path.join(separator);
    }

    #! Returns the effective number of records to fetch from a remote API before local filtering
    /** @param where_cond the search condition that will be evaluated locally by @ref DefaultRecordIterator, or
        @ref nothing if no local filtering is needed
        @param search_options the search options hash (may contain \c limit and numeric \c offset)

        @return \c 0 if \c search_options.limit is \c 0 (no records should be fetched and no remote request made);
        @ref nothing if \a where_cond is non-empty (so the fetch is not truncated before local filtering) or if
        \c search_options.limit is not set or negative; or \c offset + \c limit (or \c limit when \c offset is not
        a positive integer) when no local condition is present and \c search_options.limit is positive

        @since %DataProvider 3.36
    */
    static *int getFetchLimit(*hash<auto> where_cond, *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return 0;
        }
        if (where_cond) {
            return NOTHING;
        }
        if (exists search_options.limit && search_options.limit > 0) {
            return search_options.offset.typeCode() == NT_INT && search_options.offset > 0
                ? search_options.offset + search_options.limit
                : search_options.limit;
        }
        return NOTHING;
    }

    #! Returns the number of matching records needed before local pagination can stop fetching pages
    /** @param search_options the search options hash (may contain \c limit and numeric \c offset)

        @return \c 0 if \c search_options.limit is \c 0, \c offset + \c limit (or \c limit when \c offset is not
        a positive integer) when \c search_options.limit is positive, or @ref nothing otherwise

        @since %DataProvider 3.36
    */
    static *int getTargetRecordCount(*hash<auto> search_options) {
        if (!exists search_options.limit) {
            return NOTHING;
        }
        if (search_options.limit == 0) {
            return 0;
        }
        if (search_options.limit > 0) {
            return search_options.offset.typeCode() == NT_INT && search_options.offset > 0
                ? search_options.offset + search_options.limit
                : search_options.limit;
        }
        return NOTHING;
    }

    #! Verifies that a paginated fetch loop is making forward progress and stays within page bounds
    /** Tracks every continuation token (cursor, next-link URL, or page identifier) in \a seen_tokens and throws
        \c PAGINATION-CYCLE-ERROR if a token repeats or \c PAGINATION-LIMIT-ERROR if \a page_count exceeds
        \a max_pages.

        @param seen_tokens reference to the set of previously seen continuation tokens
        @param token the continuation token for the next page
        @param page_count the 1-based page number about to be fetched
        @param max_pages maximum allowed pages before raising \c PAGINATION-LIMIT-ERROR

        @throw PAGINATION-CYCLE-ERROR the service repeated a previously seen continuation token
        @throw PAGINATION-LIMIT-ERROR pagination exceeded \a max_pages

        @since %DataProvider 3.36
    */
    static checkPaginationProgress(reference<hash<string, bool>> seen_tokens, string token, int page_count,
            int max_pages = 10000) {
        if (seen_tokens{token}) {
            throw "PAGINATION-CYCLE-ERROR", sprintf("pagination did not advance: repeated continuation token %y on "
                "page %d", token, page_count);
        }
        if (page_count > max_pages) {
            throw "PAGINATION-LIMIT-ERROR", sprintf("pagination exceeded maximum page count (%d)", max_pages);
        }
        seen_tokens{token} = True;
    }

    #! Counts how many records in \a records match \a where_cond using @ref DefaultRecordIterator
    /** Used by paginated fetch loops to stop fetching additional pages once enough matching records have been
        collected for \c offset + \c limit.

        @param records the page of records to evaluate
        @param where_cond the search condition, or @ref nothing to count all records
        @param record_type optional record type fields
        @param transform optional record transformation applied to each record before evaluating \a where_cond

        @return the number of matching records in \a records

        @since %DataProvider 3.36
    */
    static int countMatchingRecords(list<auto> records, *hash<auto> where_cond,
            *hash<string, AbstractDataField> record_type, *code<hash<auto>(hash<auto>)> transform) {
        if (!where_cond) {
            return records.size();
        }
        if (!records.size()) {
            return 0;
        }
        list<auto> eval_records = transform ? (map transform($1), records) : records;
        DefaultRecordIterator<hash<auto>> it(new ListHashIterator(eval_records), where_cond, NOTHING, record_type);
        int n = 0;
        while (it.next()) {
            ++n;
        }
        return n;
    }

    #! Returns @ref True if a field path is one key, read as it is written
    /** A field path with no dot and no backslash is the one key it is written as, so a record or a column block can
        be read by it directly.  Any other path is read with @ref getFieldPath(), as @ref getFieldValue() reads it:
        <tt>Unit\\.Price</tt> is the one key <tt>Unit.Price</tt>, <tt>p\\\\q</tt> the one key <tt>p\\q</tt>, and
        \c order.id the key \c id of the key \c order.

        @param field the field path

        @return @ref True if the path is one key, read as it is written; @ref False if it must be read with
        @ref getFieldPath()

        @par Example:
        @code{.py}
# a column block can be read by the field name directly
auto column = AbstractDataProvider::isPlainFieldPath(field) ? block{field} : NOTHING;
        @endcode

        @since DataProvider 3.11
    */
    static bool isPlainFieldPath(string field) {
        return field.find(".") < 0 && field.find("\\") < 0;
    }

    #! Returns the display name of a field path: its keys joined with dots, as they are written
    /** <tt>Unit\\.Price</tt> is \c Unit.Price and \c order.id is \c order.id.  This is the display name that
        @ref AbstractDataProviderType::getFieldNamesAsAllowedValues() gives a field, and the name that a processor
        gives a field in its output when the field is not renamed.  Two paths can have the same display name, such as
        \c order.id (the key \c id of \c order) and <tt>order\\.id</tt> (the key \c order.id).

        @param field_path the field path

        @return the keys of the path joined with dots, as they are written

        @par Example:
        @code{.py}
# "Unit.Price"
string name = AbstractDataProvider::getFieldPathDisplayName("Unit\\.Price");
        @endcode

        @since DataProvider 3.11
    */
    static string getFieldPathDisplayName(string field_path) {
        return AbstractDataProvider::isPlainFieldPath(field_path)
            ? field_path
            : AbstractDataProvider::getFieldPath(field_path).join(".");
    }

    #! Checks that the field paths given in a field option of a processor have no wildcard
    /** A field option names one field by its path (@ref getFieldPath()).  The DPQL wildcards <tt>[*]</tt> and
        <tt>{*}</tt>, which take every element of a list or every value of a hash in an expression, are not part of a
        field path: a path with one would be read as a key with <tt>[*]</tt> or \c {*} in its name, so it is refused.

        @param err the exception code to throw
        @param option the name of the option
        @param field_paths the field paths given in the option

        @throw err a field path has a wildcard; the message names the option and the field

        @par Example:
        @code{.py}
AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "fields", fields);
        @endcode

        @since DataProvider 3.11
    */
    static checkFieldPathOption(string err, string option, softlist<string> field_paths) {
        foreach string field_path in (field_paths) {
            foreach string wildcard in ("[*]", "{*}") {
                if (field_path.find(wildcard) >= 0) {
                    # the path is given as it is written
                    throw err, sprintf("option \"%s\": the field \"%s\" has the wildcard %s; a field option names "
                        "one field by its path, and wildcards are not supported", option, field_path, wildcard);
                }
            }
        }
    }

    #! Pre-processes a single expression argument for repeated evaluation
    /** @param arg the argument to prepare (field reference, sub-expression, or literal)
        @return the prepared argument with pre-computed paths where applicable

        @throw DATA-PROVIDER-EXPRESSION-ERROR see @ref prepareExpression()

        @since DataProvider 3.3
        @since %DataProvider 3.51 the levels are checked
    */
    static auto prepareExpressionArg(auto arg) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", arg);
        return AbstractDataProvider::prepareExpressionArgIntern(arg);
    }

    #! Prepares an argument whose levels have been checked
    private static auto prepareExpressionArgIntern(auto arg) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            return <DataProviderFieldReference>{
                "field": arg.field,
                "field_path": AbstractDataProvider::getFieldPath(arg.field),
            };
        }
        if (arg instanceof hash<DataProviderExpression>) {
            return AbstractDataProvider::prepareExpressionIntern(arg);
        }
        return arg;
    }

    #! Set callbacks for dynamic URI resolution to allow for variable URI path elements to be resolved at runtime
    /** @param value_needs_resolution signature <tt>bool sub (string value) { ... }</tt>; this callback will be used
        to check if a URI path needs dynamic resolution
        @param resolve_value signature <tt>auto sub (auto value) { ... }</tt>; if \c value_needs_resolution returns
        @ref True on a URI path, then this callback will be called at runtime for each request to resolve the URI path
        to the final path

        @return False if this call was ignored because callbacks are locked, True if the call was successful

        @note after this call, callbacks cannot be changed
    */
    static bool setDynamicValueCallbacks(code value_needs_resolution, code resolve_value) [dom=PROCESS_CONTROL] {
        # process-wide callbacks run on the threads of every caller, of other tenants and of trusted code
        AbstractDataProvider::checkNotRestricted("set the dynamic value callbacks",
            (value_needs_resolution, resolve_value));
        if (!AbstractDataProvider::checkCallbacks()) {
            return value_needs_resolution == cb_value_needs_resolution && resolve_value == cb_resolve_value;
        }
        cb_value_needs_resolution = value_needs_resolution;
        cb_resolve_value = resolve_value;
        return True;
    }

    #! Sets callbacks for template reference resolution
    /** @param expand resolves a template reference to its value
        @param resolve_type optional; returns the expected type for a template reference
        @param list_contexts optional; returns available template contexts for completion
        @param list_values optional; returns available template values for a context for completion

        @return @ref True if callbacks were successfully set (first call) or if the same callbacks are being
        re-registered; @ref False if different callbacks are already locked

        @note
        - After this call, template callbacks are locked and cannot be changed (except via @ref clearTemplateCallbacks)
        - When locked, re-registration with the same callbacks returns @ref True; with different callbacks returns
          @ref False. The comparison uses Qore's \c == operator on closures, which performs identity comparison
          (same closure reference), not semantic equality
        - This method is designed to be called once at startup before any concurrent access; the static callback
          variables are not protected by a lock, following the same pattern as @ref setDynamicValueCallbacks().
          Concurrent modification after initialization is not supported

        @since DataProvider 3.3
    */
    static bool setTemplateCallbacks(
            code<auto(string, string, *hash<auto>)> expand,
            *code<*AbstractDataProviderType(string, string, *hash<auto>)> resolve_type,
            *code<auto(*hash<auto>)> list_contexts,
            *code<auto(string, string, *hash<auto>)> list_values) [dom=PROCESS_CONTROL] {
        # process-wide callbacks run on the threads of every caller, of other tenants and of trusted code
        AbstractDataProvider::checkNotRestricted("set the template callbacks",
            (expand, resolve_type, list_contexts, list_values));
        if (template_callbacks_locked) {
            return expand == cb_expand_template && resolve_type == cb_resolve_template_type
                && list_contexts == cb_list_template_contexts && list_values == cb_list_template_values;
        }
        template_callbacks_locked = True;
        cb_expand_template = expand;
        cb_resolve_template_type = resolve_type;
        cb_list_template_contexts = list_contexts;
        cb_list_template_values = list_values;
        return True;
    }

    #! Clears all template callbacks and resets the lock
    /** This method is primarily for testing purposes.

        @since DataProvider 3.3
    */
    static clearTemplateCallbacks() [dom=PROCESS_CONTROL] {
        AbstractDataProvider::checkNotRestricted("clear the template callbacks", NOTHING);
        template_callbacks_locked = False;
        delete cb_expand_template;
        delete cb_resolve_template_type;
        delete cb_list_template_contexts;
        delete cb_list_template_values;
    }

    #! Returns the list of available template contexts, if a callback is registered
    /** @param template_context optional context data for filtering (e.g., sandboxed, interface_type)
        @return a list of template context info hashes, or NOTHING if no callback is registered

        @since DataProvider 3.3
    */
    static *list<hash<auto>> getTemplateContexts(*hash<auto> template_context) {
        if (!cb_list_template_contexts) {
            return NOTHING;
        }
        return call_function_args(cb_list_template_contexts, (template_context,));
    }

    #! Returns the list of available template values for a context, if a callback is registered
    /** @param ctx the template context name
        @param prefix the value prefix to filter by
        @param template_context optional context data for filtering (e.g., sandboxed, interface_type)
        @return a list of template value info hashes, or NOTHING if no callback is registered

        @since DataProvider 3.3
    */
    static *list<hash<auto>> getTemplateValues(string ctx, string prefix,
            *hash<auto> template_context) {
        if (!cb_list_template_values) {
            return NOTHING;
        }
        return call_function_args(cb_list_template_values, (ctx, prefix, template_context));
    }

    #! Resolves the type of a template reference using the registered callback
    /** @param ctx the template context name (e.g., "env", "timestamp")
        @param value the template value path (e.g., "HOME", "timegm")
        @param template_context optional context data for filtering (e.g., sandboxed, interface_type)
        @return the resolved type, or NOTHING if no callback is registered or the type cannot be determined

        @since DataProvider 3.3
    */
    static *AbstractDataProviderType resolveTemplateType(string ctx, string value,
            *hash<auto> template_context) {
        if (!cb_resolve_template_type) {
            return NOTHING;
        }
        return call_function_args(cb_resolve_template_type, (ctx, value, template_context));
    }

    #! processes an expression in a certain context
    /** Each argument of the expression and of every nested expression is verified against the type of its
        argument position, and the expression against \a expected_type, by the type that the expression type rules
        give (@ref ExpressionTypes::getType(), the rules of DPQL validation): a nested expression, a field
        reference (with the type of the field in \a fields, if known), a template reference and a literal value;
        see @ref AbstractDataProvider::isArgTypeCompatible() for the rules.  An argument whose type is only known
        when it is evaluated is not verified.  A nested
        expression that the provider does not have is verified for generic evaluation, as it can be evaluated on the
        client by providers that support client-side filtering.

        @param role the role of the operation being performed
        @param expmap the map of supported expressions for this data provider
        @param caps the logic capabilities supported by the data provider for the current operation
        @param expected_type the type the expression should be compatible with
        @param exp the expression to process
        @param fields the fields of the record that the expression is evaluated on, if known, to verify the types of
        field references; the fields in an argument that is evaluated for each item of a list
        (see @ref DpqlParser::isItemScopedArg()) are those of the item, and their types are not verified

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has an error; argument mismatch, type error, more than
        @ref DpqlMaxExpressionLevels levels, etc

        @since DataProvider 3.9 the nested expressions and field references in the arguments are verified against
        the type of their argument position, and the \a fields parameter was added; the types are those of the
        expression type rules (@ref DataProvider::ExpressionTypes "ExpressionTypes"), so
        literal values and template references are verified too
    */
    static verifyExpression(int role, *hash<string, hash<DataProviderExpressionInfo>> expmap, int caps,
            AbstractDataProviderType expected_type, hash<DataProviderExpression> exp,
            *hash<string, AbstractDataField> fields) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", exp);
        hash<DataProviderExpressionInfo> expinfo = AbstractDataProvider::verifyExpressionTree(role, expmap, caps, exp,
            fields);
        AbstractDataProvider::checkExpressionType(expected_type,
            CheckedExpressionTypes::getType(exp, fields, expmap) ?? expinfo.return_type, expinfo.name);
    }

    #! Verifies a search condition that is an expression of the application, as a nested one is verified
    private static verifyRegisteredCondition(hash<DataProviderExpression> exp) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", exp);
        *hash<DataProviderExpressionInfo> expinfo = AbstractDataProvider::verifyGenericExpressionTree(exp);
        # an expression that is registered without a definition says nothing about its role or type
        if (!expinfo) {
            return;
        }
        if (!(expinfo.role & ER_Search)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y is invalid in role %y", exp.exp,
                RoleCodeMap{ER_Search});
        }
        AbstractDataProvider::checkExpressionType(AbstractDataProviderTypeMap."bool",
            CheckedExpressionTypes::getType(exp) ?? expinfo.return_type, expinfo.name);
    }

    #! Returns True if an expression is not in the given map, but is registered for generic evaluation
    private static bool isRegisteredExpression(string name,
            *hash<string, hash<DataProviderExpressionInfo>> expmap) {
        # a name that is not valid in its encoding cannot be looked up
        if (AbstractDataProvider::isEncodingInvalid(name)) {
            return False;
        }
        *string alias = OperatorAliasMap{name};
        if (expmap{name} || (alias && expmap{alias})) {
            return False;
        }
        return get_app_registry("dp-custom-expressions"){name} || extra_expression_implementations{name}
            || (alias && extra_expression_implementations{alias}) ? True : False;
    }

    #! Raises an exception if a value of the given type cannot be used where the expected type is needed
    private static checkExpressionType(AbstractDataProviderType expected_type, AbstractDataProviderType type,
            string name) {
        if (!AbstractDataProvider::isArgTypeCompatible(expected_type, type)) {
            # the message is a sentence of its own here
            string msg = AbstractDataProvider::getTypeMismatchMessage(expected_type, type,
                sprintf("expression %y", name));
            throw "DATA-PROVIDER-EXPRESSION-ERROR", msg[0].upr() + msg.substr(1);
        }
    }

    #! Verifies an expression and its nested expressions with an expression map and returns its definition
    private static hash<DataProviderExpressionInfo> verifyExpressionTree(int role,
            *hash<string, hash<DataProviderExpressionInfo>> expmap, int caps, hash<DataProviderExpression> exp,
            *hash<string, AbstractDataField> fields) {
        hash<DataProviderExpressionInfo> expinfo = AbstractDataProvider::getExpression(role, exp.exp, expmap);
        AbstractDataProvider::verifyExpressionArgs(role, expinfo, caps, exp);
        # arguments that must be written as literals (DataProvider 3.18)
        if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(exp.exp, expinfo, exp.args)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", issue.msg;
        }
        # verify the nested expressions in the arguments as well; a nested expression that the provider does not
        # have can be evaluated on the client for providers that support client-side filtering, so it must be known
        # for generic evaluation instead
        foreach auto arg in (exp.args) {
            *AbstractDataProviderType arg_type;
            string arg_desc;
            # the fields of an argument that is evaluated for each item of a list are not those of the record
            *hash<string, AbstractDataField> arg_fields = DpqlParser::isItemScopedArg(exp, $#) ? NOTHING : fields;
            if (arg instanceof hash<DataProviderExpression>) {
                hash<DataProviderExpression> nested = cast<hash<DataProviderExpression>>(arg);
                {
                    on_error rethrow $1.err, sprintf("%s (in an argument of expression %y)", $1.desc, exp.exp);
                    if (!AbstractDataProvider::isEncodingInvalid(nested.exp)
                        && (expmap{nested.exp} || expmap{OperatorAliasMap{nested.exp}})) {
                        AbstractDataProvider::verifyExpressionTree(role, expmap, caps, nested, arg_fields);
                    } else {
                        AbstractDataProvider::verifyGenericExpressionTree(nested, arg_fields);
                    }
                }
                arg_desc = sprintf("expression %y", nested.exp);
            } else {
                if (arg_fields && exp.exp != DP_OP_EXISTS && arg instanceof hash<DataProviderFieldReference>) {
                    if (*string err = AbstractDataProvider::getFieldReferencePathProblem(
                            cast<hash<DataProviderFieldReference>>(arg), arg_fields)) {
                        throw "DATA-PROVIDER-EXPRESSION-ERROR", err;
                    }
                }
                arg_desc = AbstractDataProvider::describeExpressionArg(arg);
            }
            # the type of the argument by the expression type rules, the same as in DPQL validation
            arg_type = CheckedExpressionTypes::getType(arg, arg_fields, expmap);
            if (arg_type) {
                AbstractDataProvider::checkArgType(expinfo, $#, arg_type, arg_desc);
            }
        }
        return expinfo;
    }

    #! Describes an argument of an expression that is not an expression, for an error message
    private static string describeExpressionArg(auto arg) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            return sprintf("field %s", AbstractDataProvider::getErrorName(arg.field));
        }
        if (arg instanceof hash<DataProviderTemplateReference>) {
            # a string that is not valid in its encoding cannot be written (it raised ENCODING-CONVERSION-ERROR for
            # UTF-16, whatever the outcome of the verification), qore#9006; only strings are checked: this runs for
            # every argument of every verified expression
            if (AbstractDataProvider::isEncodingInvalid(arg.tmpl_context)
                || AbstractDataProvider::isEncodingInvalid(arg.tmpl_value)) {
                return "a template value that is not valid in its encoding";
            }
            return sprintf("template value \"$%s:%s\"", arg.tmpl_context, arg.tmpl_value);
        }
        # written with "%y" and the text is checked, which does not walk the value in Qore code
        return AbstractDataProvider::getErrorValueDesc("value", arg);
    }

    #! Returns True if a value of the given type can be used as a condition
    /** A condition is evaluated by its truthiness, so a value of any type converts to a boolean value; however a
        string or a date as a condition is almost always an error, as with <tt>\@status && \@id > 1</tt>, so a
        string or a date type (including types that also accept @ref nothing and soft types) cannot be used as a
        condition and must be compared explicitly instead (ex: <tt>\@status == &quot;open&quot;</tt> or
        <tt>\@x != &quot;&quot;</tt>).

        All other types can be used as a condition: \c bool, \c int, \c float, \c number, \c list, \c hash,
        \c binary, a type that also accepts @ref nothing, and a type that can be any type (\c auto or \c any).

        @param type the type to check

        @return @ref True if a value of the given type can be used as a condition

        @since DataProvider 3.9
    */
    static bool isConditionType(AbstractDataProviderType type) {
        if (!type.hasType()) {
            return True;
        }
        string base = type.getBaseTypeName();
        return base != "string" && base != "date";
    }

    #! Returns True if an argument position of the given type accepts a value of the given type
    /** An argument position of type \c bool (or \c *bool or \c softbool) is a condition and accepts any type that
        @ref AbstractDataProvider::isConditionType() accepts; any other argument position accepts types that it is
        @ref AbstractDataProviderType::isAssignableFrom() "assignable from".  A type that can be any type (\c auto or
        \c any) is accepted by and accepts every type.

        The same rules are used to verify expressions and for DPQL argument type warnings (\c DPQL-W004).

        @param slot_type the type of the argument position
        @param arg_type the type of the value given for the argument (ex: the return type of a nested expression or
        the type of a field reference)

        @return @ref True if the argument position accepts a value of the given type

        @since DataProvider 3.9
    */
    static bool isArgTypeCompatible(AbstractDataProviderType slot_type, AbstractDataProviderType arg_type) {
        if (!slot_type.hasType() || !arg_type.hasType()) {
            return True;
        }
        if (slot_type.getBaseTypeName() == "bool") {
            return AbstractDataProvider::isConditionType(arg_type);
        }
        return slot_type.isAssignableFrom(arg_type);
    }

    #! Returns the type of a field reference from the fields of a record, if known
    /** @param ref the field reference; a dotted field name refers to a field of a field (ex: \c customer.name)
        @param fields the fields of the record

        @return the type of the field, or @ref nothing if \a fields is not given or does not have the field

        @since DataProvider 3.9
    */
    static *AbstractDataProviderType getFieldReferenceType(hash<DataProviderFieldReference> ref,
            *hash<string, AbstractDataField> fields) {
        if (!fields) {
            return;
        }
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        *AbstractDataField field = fields{path[0]};
        if (!field) {
            return;
        }
        AbstractDataProviderType type = field.getType();
        foreach string name in (path[1..]) {
            *AbstractDataProviderType field_type = type.getFieldType(name);
            if (!field_type) {
                return;
            }
            type = field_type;
        }
        return type;
    }

    #! Validates nested segments of a field reference path against the known fields of a record
    /** If the first segment is present in \a fields and the path has further segments, walks each nested segment as
        long as the type of the current level is known and closed (a @ref hashdecl or a @ref HashDataType that declares
        fields and has no @ref HashDataType::getDefaultOtherFieldType() "default other field type").  List types on the
        way (including nested lists, soft lists, and or-nothing lists) are unwrapped through their element type.  If
        the first segment is not in \a fields, or as soon as a level allows unlisted fields, is \c auto or \c any, or
        has no known fields, validation stops and nothing is refused.

        @param ref the field reference (uses \c field_path if present, otherwise splits \c field with
        @ref getFieldPath(), which handles escaped dots such as <tt>outer.a\\.b</tt>)
        @param fields the top-level fields of the record; if @ref nothing or empty, nothing is refused

        @return an error description naming the path and level if a nested segment is unknown at a known closed level,
        or @ref nothing if the path is valid, the first segment is not listed, or it reaches an open or untyped level

        @since DataProvider 3.77
    */
    static *string getFieldReferencePathProblem(hash<DataProviderFieldReference> ref,
            *hash<string, AbstractDataField> fields) {
        if (!fields) {
            return;
        }
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        if (path.size() < 2) {
            return;
        }
        string first = path[0];
        *AbstractDataField field = fields{first};
        if (!field) {
            return;
        }
        AbstractDataProviderType type = field.getType();
        string level = replace(first, ".", "\\.");
        for (int i = 1; i < path.size(); ++i) {
            # unwrap list types (list<T>, *list<T>, softlist<T>, nested lists)
            while (type.isList()) {
                *AbstractDataProviderType elem = type.getElementType();
                if (!elem || elem == type) {
                    return;
                }
                type = elem;
            }
            if (!AbstractDataProvider::isClosedStructuredType(type)) {
                return;
            }
            string seg = path[i];
            *AbstractDataField next_field = type.getField(seg);
            if (!next_field) {
                return sprintf("Unknown field '%s' in '%s' (at level '%s')", seg, ref.field, level);
            }
            type = next_field.getType();
            level += "." + replace(seg, ".", "\\.");
        }
    }

    #! Returns @ref True if \a type has a known, closed set of fields
    private static bool isClosedStructuredType(AbstractDataProviderType type) {
        if (!type.hasType()) {
            return False;
        }
        if (type instanceof HashDataType && cast<HashDataType>(type).getDefaultOtherFieldType()) {
            return False;
        }
        *hash<string, AbstractDataField> fields = type.getFields();
        return boolean(fields);
    }

    #! Verifies the type of a value given for an argument of an expression
    /** @param expinfo the definition of the expression
        @param pos the position of the argument
        @param arg_type the type of the value given for the argument
        @param arg_desc a description of the argument for the error message

        @throw DATA-PROVIDER-EXPRESSION-ERROR the argument position does not accept a value of the given type
    */
    private static checkArgType(hash<DataProviderExpressionInfo> expinfo, int pos, AbstractDataProviderType arg_type,
            string arg_desc) {
        *hash<DataProviderSignatureTypeInfo> sig = expinfo.args[pos] ?? expinfo.args.last();
        # only arguments that can be any expression are checked here; values and field arguments are checked with
        # their type code
        if (!sig || sig.type_code != ST_Any) {
            return;
        }
        if (!AbstractDataProvider::isArgTypeCompatible(sig.type, arg_type)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("Value %d of %y: %s", pos + 1, expinfo.name,
                AbstractDataProvider::getTypeMismatchMessage(sig.type, arg_type, arg_desc));
        }
    }

    #! Returns the error message for a value of a type that an argument position or context does not accept
    private static string getTypeMismatchMessage(AbstractDataProviderType expected_type,
            AbstractDataProviderType arg_type, string arg_desc) {
        if (expected_type.hasType() && expected_type.getBaseTypeName() == "bool") {
            return sprintf("The condition %s evaluates to %y, but it must evaluate to true or false. Compare the "
                "value instead, for example @status == \"open\".", arg_desc, arg_type.getName());
        }
        return sprintf("%s gives %y, but %y is needed here.", arg_desc, arg_type.getName(),
            expected_type.getName());
    }

    #! Returns the number of arguments that a call to an expression must provide
    /** This is the expression's \c min_args if set; otherwise positional arguments can only be omitted from the
        end of the argument list, so it is the number of arguments up to the last one that is not optional.  An
        argument is optional when its signature type is a typed type that also accepts @ref nothing (ex:
        \c *string), or when its @ref DataProviderArgInfo "argument info" has a \c default_value.

        @param info the expression definition

        @return the number of arguments that a call to the expression must provide

        @since DataProvider 3.9
    */
    static int getRequiredArgCount(hash<DataProviderExpressionInfo> info) {
        if (exists info.min_args) {
            return info.min_args;
        }
        int min_required = info.args.size();
        while (min_required > 0) {
            hash<DataProviderSignatureTypeInfo> sig = info.args[min_required - 1];
            bool optional = (sig.type.hasType() && !sig.type.isMandatory())
                || exists info.arg_info[min_required - 1].default_value;
            if (!optional) {
                break;
            }
            --min_required;
        }
        return min_required;
    }

    #! Verifies an expression for generic (client-side) evaluation, including all nested expressions
    /** Each expression must be known for generic evaluation (a built-in expression, an expression of a loaded
        module, or a custom expression), and must be called with no fewer arguments than it requires
        (@ref AbstractDataProvider::getRequiredArgCount()) and no more than it accepts.

        Each nested expression and field reference in the arguments must also have a type that its argument
        position accepts: a nested expression by its return type and a field reference by the type of the field in
        \a fields, if known; see @ref AbstractDataProvider::isArgTypeCompatible() for the rules.

        @param exp the expression to verify
        @param fields the fields of the record that the expression is evaluated on, if known, to verify the types of
        field references; the fields in an argument that is evaluated for each item of a list
        (see @ref DpqlParser::isItemScopedArg()) are those of the item, and their types are not verified
        @param closed @ref True if a record can have no other fields than \a fields: an expression that reads another
        field from the record is then refused.  The type of a record is closed if it is a @ref HashDataType whose
        @ref HashDataType::getDefaultOtherFieldType() "getDefaultOtherFieldType()" returns @ref nothing

        An argument that the expression requires to be written as a literal must be one: the format string of
        @ref DataProvider::DP_FUNC_FORMAT "format", with as many values as it takes, and the type name of
        @ref DataProvider::DP_FUNC_IS_TYPE "is_type", which must be one of its type names.

        @throw DATA-PROVIDER-EXPRESSION-ERROR an expression is unknown, has too few or too many arguments, has an
        argument of a type that its argument position does not accept, or has an argument that must be written as a
        literal and is not, or is not valid; or the expression has more than @ref DpqlMaxExpressionLevels levels
        @throw INVALID-FIELD \a closed is @ref True and the expression reads a field that is not in \a fields

        @since DataProvider 3.9; DataProvider 3.18 arguments that must be written as literals; %DataProvider 3.51 the
        limit for the levels; %DataProvider 3.79 the \a closed parameter
    */
    static verifyGenericExpression(hash<DataProviderExpression> exp, *hash<string, AbstractDataField> fields,
            bool closed = False) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", exp);
        if (closed && fields && exists (*string field = AbstractDataProvider::getUnknownField(exp, fields))) {
            throw "INVALID-FIELD", sprintf("field %y is not a defined field; valid fields: %y", field, keys fields);
        }
        AbstractDataProvider::verifyGenericExpressionTree(exp, fields);
    }

    #! Returns the first field that an expression reads from the record and that is not one of the given fields
    /** Only the first key of a field reference is looked up; the fields of the items of a list or a hash, in the parts
        of an expression that are evaluated for each item, are not fields of the record.

        @param exp the expression
        @param fields the fields of the record
        @param accepted optional code that returns @ref True for a field path that is accepted although its first key is
        not one of \a fields

        @return the name of the first such field, or @ref nothing "NOTHING" if there is none

        @since %DataProvider 3.79
    */
    static *string getUnknownField(hash<DataProviderExpression> exp, hash<string, AbstractDataField> fields,
            *code<bool (list<string>)> accepted) {
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderFieldReference>) {
                list<string> path = arg.field_path ?? AbstractDataProvider::getFieldPath(arg.field);
                # an empty name has a path without a key
                string name = path[0] ?? "";
                if (!fields{name} && !DpqlParser::isItemScopedArg(exp, $#)
                    && !(accepted && path && accepted(path))) {
                    return name;
                }
            } else if (arg instanceof hash<DataProviderExpression> && !DpqlParser::isItemScopedArg(exp, $#)
                && exists (*string field = AbstractDataProvider::getUnknownField(
                    cast<hash<DataProviderExpression>>(arg), fields, accepted))) {
                return field;
            }
        }
    }

    #! Verifies an expression and its nested expressions for generic evaluation and returns its definition, if any
    private static *hash<DataProviderExpressionInfo> verifyGenericExpressionTree(hash<DataProviderExpression> exp,
            *hash<string, AbstractDataField> fields) {
        *hash<DataProviderExpressionInfo> info = AbstractDataProvider::verifyGenericExpressionNode(exp);
        foreach auto arg in (exp.args) {
            *AbstractDataProviderType arg_type;
            string arg_desc;
            # the fields of an argument that is evaluated for each item of a list are not those of the record
            *hash<string, AbstractDataField> arg_fields = DpqlParser::isItemScopedArg(exp, $#) ? NOTHING : fields;
            if (arg instanceof hash<DataProviderExpression>) {
                {
                    on_error rethrow $1.err, sprintf("%s (in an argument of expression %y)", $1.desc, exp.exp);
                    AbstractDataProvider::verifyGenericExpressionTree(cast<hash<DataProviderExpression>>(arg),
                        arg_fields);
                }
                arg_desc = sprintf("expression %y", arg.exp);
            } else {
                if (arg_fields && exp.exp != DP_OP_EXISTS && arg instanceof hash<DataProviderFieldReference>) {
                    if (*string err = AbstractDataProvider::getFieldReferencePathProblem(
                            cast<hash<DataProviderFieldReference>>(arg), arg_fields)) {
                        throw "DATA-PROVIDER-EXPRESSION-ERROR", err;
                    }
                }
                arg_desc = AbstractDataProvider::describeExpressionArg(arg);
            }
            # the type of the argument by the expression type rules, the same as in DPQL validation
            arg_type = CheckedExpressionTypes::getType(arg, arg_fields);
            # an expression without an argument signature is not checked
            if (arg_type && info.args) {
                AbstractDataProvider::checkArgType(info, $#, arg_type, arg_desc);
            }
        }
        return info;
    }

    #! Verifies one expression for generic evaluation, without its nested expressions, and returns its definition
    private static *hash<DataProviderExpressionInfo> verifyGenericExpressionNode(hash<DataProviderExpression> exp) {
        # a name that is not valid in its encoding is no expression, and cannot be looked up nor written (qore#9006)
        if (AbstractDataProvider::isEncodingInvalid(exp.exp)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %s is unknown",
                AbstractDataProvider::getErrorName(exp.exp));
        }
        *hash<auto> impl;
        if (*hash<auto> custom_map = get_app_registry("dp-custom-expressions")) {
            impl = custom_map{exp.exp};
        }
        if (!impl) {
            impl = AbstractDataProvider::GenericExpressionImplementations{exp.exp}
                ?? AbstractDataProvider::GenericExpressionImplementations{OperatorAliasMap{exp.exp}};
        }
        if (!impl && extra_expression_implementations) {
            impl = extra_expression_implementations{exp.exp}
                ?? extra_expression_implementations{OperatorAliasMap{exp.exp}};
        }
        if (!impl) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y is unknown", exp.exp);
        }
        *hash<DataProviderExpressionInfo> info = impl.exp;
        if (!info) {
            return;
        }
        # an expression without an argument signature is not checked, except for the arguments that its definition
        # marks literal
        if (!exists info.args) {
            if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(exp.exp, info, exp.args)) {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", issue.msg;
            }
            return info;
        }
        int actual = exp.args.lsize();
        int required = AbstractDataProvider::getRequiredArgCount(info);
        if (actual < required) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y requires %s%d argument%s; got %d",
                exp.exp, (info.varargs || required < info.args.size()) ? "at least " : "", required,
                required == 1 ? "" : "s", actual);
        }
        if (!info.varargs && actual > info.args.size()) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y accepts at most %d argument%s; got %d",
                exp.exp, info.args.size(), info.args.size() == 1 ? "" : "s", actual);
        }
        # arguments that must be written as literals, such as the format string of the built-in format expression
        # (DataProvider 3.18); an expression of the same name that an application defines has the rules of its
        # definition: its arguments marked literal
        if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(exp.exp, info, exp.args)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", issue.msg;
        }
        return info;
    }

    #! processes an expression in a certain context
    /** The arguments of the expression are verified with their type codes, and the return type of the expression
        must be @ref AbstractDataProviderType::isAssignableFrom() "assignable" to \a expected_type; nested
        expressions are not verified.

        @param role the role of the operation being performed
        @param expinfo the definition of the expression to evaluate
        @param caps the logic capabilities supported by the data provider for the current operation
        @param expected_type the type the expression should be compatible with
        @param exp the expression to process

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has an error; argument mismatch, type error, an
        argument that must be written as a literal and is not (as with
        @ref AbstractDataProvider::verifyGenericExpression()), etc

        @since DataProvider 3.18 arguments that must be written as literals are verified
    */
    static verifyExpression(int role, hash<DataProviderExpressionInfo> expinfo, int caps,
            AbstractDataProviderType expected_type, hash<DataProviderExpression> exp) {
        AbstractDataProvider::verifyExpressionArgs(role, expinfo, caps, exp);
        # arguments that must be written as literals, such as the format string of the built-in format expression
        # (DataProvider 3.18); an expression of the same name that a data provider defines has the rules of its
        # definition: its arguments marked literal
        if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(exp.exp, expinfo, exp.args)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", issue.msg;
        }
        if (!expected_type.isAssignableFrom(expinfo.return_type)) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("The expression %y gives %y, but %y is needed here.",
                expinfo.name, expinfo.return_type.getName(), expected_type.getName());
        }
    }

    #! Verifies the number of arguments of an expression and the arguments with their type codes
    private static verifyExpressionArgs(int role, hash<DataProviderExpressionInfo> expinfo, int caps,
            hash<DataProviderExpression> exp) {
        if (exp.args.lsize() > expinfo.args.size() && !expinfo.varargs) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("Value provided for expression %y has too many values "
                "(%d); only max %d are accepted (%s)", expinfo.name, exp.args.lsize(), expinfo.args.size(),
                AbstractDataProvider::getErrorValue(exp.args));
        }
        map AbstractDataProvider::verifyExpressionArgValue(role, caps, expinfo, exp.args, $#), expinfo.args;
        if (exp.args.lsize() > expinfo.args.size()) {
            # process the rest of the arguments
            map AbstractDataProvider::verifyExpressionArgValue(role, caps, expinfo, exp.args, expinfo.args.size() + $#),
                xrange(exp.args.lsize() - expinfo.args.size());
        }
    }

    #! processes an expression in a certain context
    /** @param role the role of the operation being performed
        @param caps the logic capabilities supported by the data provider for the current operation
        @param expinfo the expression being processed
        @param values the values / arguments for the expression
        @param pos the position in the argument list
    */
    static verifyExpressionArgValue(int role, int caps, hash<DataProviderExpressionInfo> expinfo,
            softlist<auto> values, int pos) {
        hash<DataProviderSignatureTypeInfo> arginfo = expinfo.args[pos] ?? expinfo.args.last();
        if (arginfo.type_code == ST_Any) {
            return;
        }
        auto val = values[pos];
        bool is_exp = val instanceof hash<DataProviderExpression>;
        bool is_ref = is_exp ? False : val instanceof hash<DataProviderFieldReference>;
        bool is_tmpl = !is_exp && !is_ref && val instanceof hash<DataProviderTemplateReference>;

        switch (arginfo.type_code) {
            case ST_Any:
                return;
            case ST_Value:
                if (is_exp || is_ref || is_tmpl) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("Value %d of %y must be a value; it is %y",
                        pos + 1, expinfo.name,
                        is_exp ? "nested expression" : (is_ref ? "field reference" : "template reference"));
                }
                if (!arginfo.type.isAssignableFrom(Priv::get_value_type(val))) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("argument %d expects type %y; got %y instead",
                        pos + 1, arginfo.type.getName(), val.fullType());
                }
                return;
            case ST_Field:
                if (!is_ref) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("Value %d of %y must be a field of the records; "
                        "it is %y", pos + 1, expinfo.name,
                        is_exp ? "nested expression" : (is_tmpl ? "template reference" : "value"));
                }
                return;
        }
    }

    #! Checks if callbacks have already been set or locked
    private static bool checkCallbacks() {
        if (callbacks_locked) {
            return False;
        }
        return callbacks_locked = True;
    }

    #! validates create options
    /** @throw CREATE-OPTION-ERROR invalid or unsupported create option
    */
    private *hash<auto> validateCreateOptions(*hash<auto> create_options) {
        return checkOptions("CREATE-OPTION-ERROR", getCreateOptions(), create_options);
    }

    #! validates upsert options
    /** @throw UPSERT-OPTION-ERROR invalid or unsupported upsert option
    */
    private *hash<auto> validateUpsertOptions(*hash<auto> upsert_options) {
        return checkOptions("UPSERT-OPTION-ERROR", getUpsertOptions(), upsert_options);
    }

    #! validates search options
    /** @throw SEARCH-OPTION-ERROR invalid or unsupported search option
    */
    private *hash<auto> validateSearchOptions(*hash<auto> search_options) {
        return checkOptions("SEARCH-OPTION-ERROR", getSearchOptions(), search_options);
    }

    # A provider may treat zero as unlimited. Keep the empty result and requires_result handling local (#10203).
    private:internal AbstractDataProviderRecordIterator emptySearch(hash<auto> search_options) {
        return new DefaultRecordIterator<hash<auto>>(new ListIterator<hash<auto>>(()), NOTHING, search_options);
    }

    #! validates request options
    /** @throw REQUEST-OPTION-ERROR invalid or unsupported request option
    */
    private *hash<auto> validateRequestOptions(*hash<auto> request_options) {
        return checkOptions("REQUEST-OPTION-ERROR", getRequestOptions(), request_options);
    }

    #! validates child create options
    /** @throw CHILD-CREATE-OPTION-ERROR invalid or unsupported child create option

        @since DataProvider 2.0
    */
    private *hash<auto> validateChildCreateOptions(*hash<auto> child_create_options) {
        return checkOptions("CHILD-CREATE-OPTION-ERROR", getChildCreateOptions(), child_create_options);
    }

    #! validates child delete options
    /** @throw CHILD-DELETE-OPTION-ERROR invalid or unsupported child delete option

        @since DataProvider 2.0
    */
    private *hash<auto> validateChildDeleteOptions(*hash<auto> child_delete_options) {
        return checkOptions("CHILD-DELETE-OPTION-ERROR", getChildDeleteOptions(), child_delete_options);
    }

    #! validates field add options
    /** @throw FIELD-ADD-OPTION-ERROR invalid or unsupported field add option

        @since DataProvider 2.0
    */
    private *hash<auto> validateFieldAddOptions(*hash<auto> field_add_options) {
        return checkOptions("FIELD-ADD-OPTION-ERROR", getFieldAddOptions(), field_add_options);
    }

    #! validates field update options
    /** @throw FIELD-UPDATE-OPTION-ERROR invalid or unsupported field update option

        @since DataProvider 2.0
    */
    private *hash<auto> validateFieldUpdateOptions(*hash<auto> field_update_options) {
        return checkOptions("FIELD-UPDATE-OPTION-ERROR", getFieldUpdateOptions(), field_update_options);
    }

    #! validates field delete options
    /** @throw FIELD-DELETE-OPTION-ERROR invalid or unsupported field delete option

        @since DataProvider 2.0
    */
    private *hash<auto> validateFieldDeleteOptions(*hash<auto> field_delete_options) {
        return checkOptions("FIELD-DELETE-OPTION-ERROR", getFieldDeleteOptions(), field_delete_options);
    }

    #! validates send message options
    /** @throw SEND-MESSAGE-OPTION-ERROR invalid or unsupported send message option

        @since DataProvider 2.5
    */
    private *hash<auto> validateSendMessageOptions(*hash<auto> send_message_options) {
        return checkOptions("SEND-MESSAGE-OPTION-ERROR", getSendMessageOptions(), send_message_options);
    }

    #! Processes options passed to the constructor
    private processConstructorOptions(*hash<string, hash<DataProviderOptionInfo>> option_desc, *hash<auto> options,
            *string required_options) {
        self += checkOptions("CONSTRUCTOR-OPTION-ERROR", option_desc, options, required_options);
    }

    #! Returns True if an option value, or the option's type, is a hash, list or object, which can hold credentials
    /** @param type the option's type; @ref nothing if the option has no type
        @param value the option value

        @return @ref True if the value is not given in an error of an option that is not sensitive
    */
    private static bool mayHoldCredentials(*AbstractDataProviderType type, auto value) {
        switch (value.typeCode()) {
            case NT_HASH:
            case NT_LIST:
            case NT_OBJECT:
                return True;
        }
        if (!type) {
            return False;
        }
        string base = type.getBaseTypeName();
        return exists type.getFields() || base == "hash" || base == "list" || base == "object";
    }

    #! Returns a value for an error message: \a what and the value, or a description of a value that cannot be written
    /** A string that is not valid in its encoding cannot be written as text: writing it with \c "%y" raises
        \c ENCODING-CONVERSION-ERROR (ex: UTF-16 with a lone surrogate) or gives its invalid bytes (ex: invalid UTF-8),
        so an error that gives a refused value describes such a value, or a value that holds such a string, without it
        (qore#9006)

        @param what what the value is in the message (ex: \c "value", \c "string"), written before the value
        @param value the value

        @return \a what and the value written with \c "%y" (ex: <tt>value "x"</tt>), or, if the value is or holds a
        string that is not valid in its encoding, <tt>"a string that is not valid in its encoding"</tt>, or for example
        <tt>"a list that holds a string that is not valid in its encoding"</tt>

        @since DataProvider 3.14
    */
    static string getErrorValueDesc(string what, auto value) {
        *string text = AbstractDataProvider::getValueText(value);
        # the text "0" is false in a condition
        if (exists text) {
            return sprintf("%s %s", what, text);
        }
        return AbstractDataProvider::getInvalidValueDesc(value);
    }

    #! Returns a value for an error message, as \c "%y" writes it, or a description of a value that cannot be written
    /** Like getErrorValueDesc() without the word before the value, for a message that has its own

        @param value the value

        @return the value written with \c "%y" (ex: <tt>"x"</tt>), or, if the value is or holds a string that is not
        valid in its encoding, <tt>a string that is not valid in its encoding</tt>, or for example <tt>a list that
        holds a string that is not valid in its encoding</tt>

        @since DataProvider 3.14
    */
    static string getErrorValue(auto value) {
        return AbstractDataProvider::getValueText(value) ?? AbstractDataProvider::getInvalidValueDesc(value);
    }

    #! Returns the description of a value that cannot be written as valid text
    private static string getInvalidValueDesc(auto value) {
        return value.typeCode() == NT_STRING
            ? "a string that is not valid in its encoding"
            : sprintf("%s %s that holds a string that is not valid in its encoding",
                value.typeCode() == NT_OBJECT ? "an" : "a", value.type());
    }

    #! Returns @ref True if the value is a string that is not valid in its encoding
    /** Such a string cannot be compared with a string of another encoding, which raises
        \c ENCODING-CONVERSION-ERROR, nor written as text (see getErrorValueDesc())

        @param value the value to check

        @return @ref True if the value is a string that is not valid in its encoding

        @since DataProvider 3.14
    */
    static bool isEncodingInvalid(auto value) {
        return value.typeCode() == NT_STRING && !value.isEncodingValid();
    }

    #! Returns @ref True if a value is equal to an allowed value
    /** The comparison is \c "==" for a value that can be compared, and a value that cannot be compared is none of
        the allowed values: comparing a list or a hash that holds a UTF-16 string with a lone surrogate with an
        allowed list or hash raises \c ENCODING-CONVERSION-ERROR (qore#9006).  The comparison is not preceded by a
        check of the value, which would walk a large list in Qore code for every comparison.

        The policy of the errors about such a value: it is described without its text (see getErrorValueDesc()), as
        an option value can be a credential; the sanitizer of the C++ library, which escapes the invalid bytes and cuts
        the text for a log, does not apply.  Invalid UTF-8 does not raise when it is compared with a string in the same
        encoding, so a value that holds invalid UTF-8 equal byte for byte to an allowed value in UTF-8 is that
        allowed value.  Compared with a string in another encoding, a bare invalid string is not equal to it
        without raising, but inside a list or a hash the comparison raises \c ENCODING-CONVERSION-ERROR, which makes
        it not allowed as well.

        @param value the value to compare
        @param allowed the allowed value

        @return @ref True if the value is equal to the allowed value

        @since DataProvider 3.14
    */
    static bool isAllowedValue(auto value, auto allowed) {
        try {
            return value == allowed;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "ENCODING-CONVERSION-ERROR") {
                rethrow;
            }
        }
        return False;
    }

    #! Returns a name (an option key, a connection name) as written in an error message
    /** A name is written with \c "%y", which does not write a name that is not valid in its encoding (qore#9006): a
        UTF-16 name raises \c ENCODING-CONVERSION-ERROR, and the bytes of an invalid UTF-8 name make the message not
        valid text.  Such a name is described instead, without quotes, so that it does not read as a name

        @param name the name

        @return the name written with \c "%y" (ex: <tt>"x"</tt>), or <tt>a name that is not valid in its
        encoding</tt> if it is not valid in its encoding

        @since DataProvider 3.14
    */
    static string getErrorName(string name) {
        return name.isEncodingValid() ? sprintf("%y", name) : "a name that is not valid in its encoding";
    }

    #! Returns the sensitive options, and the sensitive entries of options, in the option values of a data provider
    /** For a caller that stores, logs or shows option values of a data provider or an action.  The judgement is that
        of @ref SensitiveOptionEntries::get().

        @param options the declarations of the options: name -> declaration
        (@ref DataProvider::DataProviderOptionInfo "DataProviderOptionInfo",
        @ref DataProvider::ActionOptionInfo "ActionOptionInfo" or their forms from the data provider index)
        @param values the values of the options
        @param for_display if @ref True, only the entries that the rules take for credentials are named, for a caller
        that shows the others; if not, every entry is named that is not known to be harmless
        @param url the parsed URL of a connection used with the options, if any (see @ref Qore::parse_url()): its user
        name and password are searched for in the entries like the values of the sensitive options
        @param other_values other hashes with values of the same options, if any, such as the ones that the options
        had before: those of the sensitive options are searched for in the entries too

        @return a hash with an entry for each option with a sensitive value; @ref nothing if there are none

        @see @ref dataprovider_sensitive_entries

        @since %DataProvider 3.67
    */
    static *hash<string, hash<SensitiveValueInfo>> getSensitiveEntries(*hash<auto> options, *hash<auto> values,
            *bool for_display, *hash<auto> url, *list<*hash<auto>> other_values) {
        return SensitiveOptionEntries::get(options, values, for_display, url, other_values);
    }

    #! Returns a list of names as written in an error message
    /** @param names the names

        @return the names written as getErrorName() writes each, in the form of a list written with \c "%y" (ex:
        <tt>["a", "b"]</tt>)

        @since DataProvider 3.14
    */
    static string getErrorNames(list<string> names) {
        return "[" + (names ? (foldl $1 + ", " + $2, (map AbstractDataProvider::getErrorName($1), names)) : "") + "]";
    }

    #! Returns the value written with \c "%y", or @ref nothing if it cannot be written as valid text
    /** A value that holds a string that is not valid in its encoding, in a list, a hash or an object, is written with
        \c "%y" with that string in it (invalid UTF-8 gives text that is not valid, UTF-16 raises
        \c ENCODING-CONVERSION-ERROR), so the value is written and its text is checked
    */
    private static *string getValueText(auto value) {
        try {
            string text = sprintf("%y", value);
            if (text.isEncodingValid()) {
                return text;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "ENCODING-CONVERSION-ERROR") {
                rethrow;
            }
        }
    }

    #! Returns the path of the field of a hash type that refuses its value, or @ref nothing
    /** Called only after the type has refused the value, to name the field in an error without giving the value,
        which can hold credentials

        @param type the type that refused the value
        @param value the value refused

        @return the names of the fields, from the outermost, of the field that refuses its value; @ref nothing if the
        value is not a hash, the type has no fields, or no field refuses its value
    */
    private static *list<string> getRefusedFieldPath(AbstractDataProviderType type, auto value) {
        if (value.typeCode() != NT_HASH) {
            return;
        }
        *hash<string, AbstractDataField> fields = type.getFields();
        foreach hash<auto> i in (fields.pairIterator()) {
            AbstractDataField field = i.value;
            try {
                field.acceptsValue(value{i.key});
            } catch (hash<ExceptionInfo> ex) {
                return (i.key,) + (AbstractDataProvider::getRefusedFieldPath(field.getType(), value{i.key}) ?? ());
            }
        }
    }

    #! Verifies options according to the option
    /**
        @param err The error code in case of any errors; this is the exception code (\c err) that will be raised
        @param option_desc Description of the options
        @param uoptions the options provided
        @param required_options If provided, it indicates that there are multiple possibilities for the set of
        required options; the format of this string is the required option names separated by commas (\c ",");
        multiple possibilities must be separated by pipe chars (<tt>|</tt>); ex: client_id,client_secret,tenant|token;
        if this option is passed, then the \c required attribute of options is ignored

        @return All options after processing

        @note The error code passed as \c err is thrown if any errors are detected
    */
    *hash<auto> checkOptions(string err, *hash<string, hash<DataProviderOptionInfo>> option_desc,
            *hash<auto> uoptions, *string required_options) {
        # to ensure that the return value has type "hash<auto>"
        hash<auto> options += uoptions;
        if (!option_desc && options) {
            error(err, "invalid options: %s; no options are supported",
                AbstractDataProvider::getErrorNames(keys options));
        }
        if (*list<string> invalid_keys = keys (options - (keys option_desc))) {
            error(err, "invalid options: %s; supported options: %y", AbstractDataProvider::getErrorNames(invalid_keys),
                keys option_desc);
        }
        # check types and required keys
        foreach hash<auto> i in (option_desc.pairIterator()) {
            # NOTE: treat the case when the key is present and the value is missing as if the key were not there
            bool present = exists options{i.key};
            if (!present) {
                if (exists i.value.default_value) {
                    options{i.key} = i.value.default_value;
                    continue;
                } else if (!required_options && i.value.required) {
                    error(err, "missing required option %y%s", i.key,
                        i.value.desc ? sprintf(" (%s)", i.value.desc) : "");
                }
                continue;
            }
            # process value
            bool accepted;
            string type_error;
            foreach AbstractDataProviderType type in (i.value.type) {
                try {
                    options{i.key} = type.acceptsValue(options{i.key});
                    accepted = True;
                    break;
                } catch (hash<ExceptionInfo> ex) {
                    # a type that is not part of this module may still refuse a value with RUNTIME-TYPE-ERROR
                    if (ex.err == "TYPE-VALUE-ERROR" || ex.err == "RUNTIME-TYPE-ERROR") {
                        # the value, and the type's own error, which describes the value too, are given only for an
                        # option that is not marked sensitive and whose value or type is not a hash, list or object,
                        # which can hold credentials (ex: headers); the field of a hash that refused its value is
                        # named instead
                        string detail = "";
                        if (!i.value.sensitive) {
                            if (i.value.sensitive_entries
                                    || AbstractDataProvider::mayHoldCredentials(type, options{i.key})
                                    # also another type of the option than the one that refused the value
                                    || SensitiveOptionEntries::hasSensitiveType(i.value)) {
                                *list<string> path = AbstractDataProvider::getRefusedFieldPath(type, options{i.key});
                                if (path) {
                                    detail = sprintf(": field %y refused its value", path.join("."));
                                }
                            } else {
                                # the type's error also gives the value, so it is not given with a value that cannot
                                # be written as text (qore#9006)
                                *string text = AbstractDataProvider::getValueText(options{i.key});
                                # the text "0" is false in a condition
                                if (exists text) {
                                    detail = sprintf(" (value %s): %s: %s", text, ex.err, ex.desc);
                                } else {
                                    detail = sprintf(" (%s): %s", AbstractDataProvider::getErrorValueDesc("value",
                                        options{i.key}), ex.err);
                                }
                            }
                        }
                        type_error = sprintf("option %y of type %y cannot be assigned a value of type %y%s",
                            i.key, type.getName(), options{i.key}.type(), detail);
                        continue;
                    }
                    rethrow;
                }
            }
            if (!accepted) {
                if (type_error) {
                    error("OPTION-VALUE-ERROR", "%s", type_error);
                }
                error("OPTION-VALUE-ERROR", "no type information available for option %y", i.key);
            }
            # check allowed values
            if (i.value.allowed_values && !i.value.allowed_values_creatable) {
                bool allowed = False;
                # a value that cannot be compared with an allowed value is none of them (qore#9006); the connection
                # schemes (ConnectionSchemeCache) compare the same way
                foreach auto v in (i.value.allowed_values) {
                    if (AbstractDataProvider::isAllowedValue(options{i.key}, v.value)) {
                        allowed = True;
                        break;
                    }
                }
                if (!allowed) {
                    # the value of a sensitive option, or a value that can hold credentials, is never given
                    error("OPTION-VALUE-ERROR", "option %y does not accept %s; possible values: %y",
                        i.key, (i.value.sensitive || i.value.sensitive_entries
                                || AbstractDataProvider::mayHoldCredentials(NOTHING, options{i.key})
                                || SensitiveOptionEntries::hasSensitiveType(i.value))
                            ? "the value given"
                            : AbstractDataProvider::getErrorValueDesc("value", options{i.key}),
                        (map $1.value, i.value.allowed_values));
                }
            }
            if (i.value.element_allowed_values && !i.value.element_allowed_values_creatable) {
                foreach auto opt in (options{i.key}) {
                    bool allowed = False;
                    foreach auto v in (i.value.element_allowed_values) {
                        if (AbstractDataProvider::isAllowedValue(opt, v.value)) {
                            allowed = True;
                            break;
                        }
                    }
                    if (!allowed) {
                        # the value of a sensitive option, or a value that can hold credentials, is never given; a
                        # value that cannot be written as text is described without anything of it
                        error("OPTION-VALUE-ERROR", "Option %y does not accept %s; possible element values: %y",
                            i.key, (i.value.sensitive || i.value.sensitive_entries
                                    || (AbstractDataProvider::mayHoldCredentials(NOTHING, opt)
                                        && exists AbstractDataProvider::getValueText(opt))
                                    || SensitiveOptionEntries::hasSensitiveType(i.value))
                                ? "an element value given"
                                : AbstractDataProvider::getErrorValueDesc("element value", opt),
                            (map $1.value, i.value.element_allowed_values));
                    }
                }
            }
        }
        # verify required options if "required_options" is set
        if (required_options) {
            verifyRequiredOptions(err, options, required_options);
        }
        return options;
    }

    #! Verifies options in case multiple combinations of options are supported
    /**
        @param err The error code in case of any errors; this is the exception code (\c err) that will be raised
        @param options The options provided
        @param required_options The format of this string is the required option names separated by commas (\c ",");
        multiple possibilities must be separated by pipe chars (<tt>|</tt>); ex: client_id,client_secret,tenant|token

        @note The error code passed as \c err is thrown if any errors are detected
    */
    private verifyRequiredOptions(string err, *hash<auto> options, string required_options) {
        list<string> req_list = required_options.split("|");
        bool ok;
        list<string> missing;
        foreach string req in (req_list) {
            list<string> req_opt = req.split(",");
            # check which options are missing
            *hash<auto> have = options{req_opt};
            if (have.size() == req_opt.size()) {
                ok = True;
                break;
            }
            if (req_list.size() == 1) {
                missing = keys ((map {$1: True}, req_opt) - keys have);
            }
        }
        if (!ok) {
            # only the names of the options provided: their values can be credentials
            if (missing) {
                throw err, sprintf("missing required options %y; options provided: %y", missing, keys options);
            } else {
                throw err, sprintf("missing required options %s; options provided: %y",
                    (foldl $1 + " OR " + $2, (map sprintf("%y", $1), req_list)), keys options);
            }
        }
    }

    #! processes search parameter expressions
    /** @param exp the expression to process
        @param search_options the search options after processing by validateSearchOptions()

        @return the processed expression

        @throw INVALID-FIELD the record type of the data provider is known and the expression reads a field that it does
        not have (see searchAcceptsForeignPath())
    */
    *hash<DataProviderExpression> processSearchParameters(*hash<DataProviderExpression> exp,
            *hash<auto> search_options) {
        if (!exp) {
            return exp;
        }
        checkSearchExpressions();
        hash<DataProviderInfo> info = getInfo();
        if (evaluatesSearchConditions() && AbstractDataProvider::isRegisteredExpression(exp.exp, info.expressions)) {
            AbstractDataProvider::verifyRegisteredCondition(exp);
        } else {
            verifyExpression(ER_Search, info.expressions, info.search_logic_capabilities,
                AbstractDataProviderTypeMap."bool", exp);
        }
        # a field that no record has is refused before anything is read, as for a where hash
        *hash<string, AbstractDataField> rec = getRecordTypeImpl(search_options);
        if (rec && exists (*string field = AbstractDataProvider::getUnknownField(exp, rec,
            bool sub (list<string> path) { return searchAcceptsForeignPath(path); }))) {
            error("INVALID-FIELD", "field %y is not a defined field; valid fields: %y", field, keys rec);
        }
        return exp;
    }

    #! processes search or set values to convert types if necessary
    /** @param h the hash of field values to process
        @param search_options the search options after processing by validateSearchOptions()
        @param condition @ref True if \a h is a search condition: a number that the type of its field would change,
        such as an arbitrary-precision number with more digits than a float has, or a number with a fraction for an
        integer field, stays as it is given, as with an operator such as @ref DataProvider::dp_op_eq() "dp_op_eq()";
        the converted value would select other records

        @return processed field values, all non-hash values of \a h are processed with the field's type to ensure
        that the values are valid for the comparison or set operation; for set operations (\a condition is @ref False),
        a key with @ref nothing is validated without substituting the field's default value; hash values are assumed to
        be provider-specific comparison or set operations and should be processed by the provider-specific method
    */
    private *hash<auto> processFieldValues(*hash<auto> h, *hash<auto> search_options, bool condition = False) {
        if (!h) {
            return h;
        }
        *hash<string, AbstractDataField> rec = getRecordTypeImpl(search_options);
        hash<auto> rv;
        foreach hash<auto> i in (h.pairIterator()) {
            if (!rec{i.key}) {
                list<string> f = AbstractDataProvider::getFieldPath(i.key);
                if (rec && !rec{f[0]} && !searchAcceptsForeignField(f[0])) {
                    error("INVALID-FIELD", "field %y is not a defined field; valid fields: %y", f[0], keys rec);
                }
                rv{i.key} = i.value;
                continue;
            }
            # we assume a hash is a provider-specific search option
            if (i.value.typeCode() == NT_HASH) {
                rv{i.key} = i.value;
                continue;
            }
            if (!rec) {
                rv{i.key} = i.value;
                continue;
            }
            if (condition) {
                auto val = rec{i.key}.acceptsValue(i.value);
                rv{i.key} = AbstractDataProvider::getConditionValue(rec{i.key}, i.value, val);
            } else {
                rv{i.key} = rec{i.key}.acceptsValueWithoutDefault(i.value);
            }
        }
        return rv;
    }

    #! Returns the value of a field in a search condition after its conversion to the type of the field
    /** @param field the field
        @param value the value given
        @param converted the value converted by the type of the field

        @return the converted value, or the number given if the conversion has changed it

        @see @ref DataProvider::DataProvider::getUnroundedValue() "DataProvider::getUnroundedValue()"

        @since DataProvider 3.44
    */
    static auto getConditionValue(AbstractDataField field, auto value, auto converted) {
        # the text of a number in another format, such as "1.234,5", is read only by the type
        if (value.typeCode() == NT_STRING && field.getType().getOptions()."number.format") {
            return converted;
        }
        return DataProvider::getUnroundedValue(value, converted);
    }

    #! Returns a search expression for an update or delete condition after checking its values
    /** The values are checked with checkMutationCondition() as they are given; the condition is then processed by
        getSearchExpression(), as for a search, so that a provider that overrides that method processes the conditions
        of updates and deletes too

        @param where_cond the condition of the update or delete
        @param search_options the search options after processing by validateSearchOptions()

        @return the result of getSearchExpression()

        @throw FIELD-VALUE-ERROR an empty or blank string is given for a field that does not take text
    */
    private *hash<auto> getMutationSearchExpression(*hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            checkMutationOperator(where_cond.exp);
            # the expression is verified first
            *hash<auto> rv = getSearchExpression(where_cond, search_options);
            checkMutationExpression(cast<hash<DataProviderExpression>>(where_cond), search_options);
            return rv;
        }
        if (where_cond) {
            checkMutationCondition(where_cond, search_options);
        }
        return getSearchExpression(where_cond, search_options);
    }

    #! Processes the expression of an update or delete with processSearchParameters() and checks its values
    /** @param exp the condition of the update or delete
        @param search_options the search options after processing by validateSearchOptions()

        @return the result of processSearchParameters()

        @throw FIELD-VALUE-ERROR a field that does not take text is compared with an empty or blank string
    */
    private *hash<DataProviderExpression> getMutationSearchParameters(*hash<DataProviderExpression> exp,
            *hash<auto> search_options) {
        if (exp) {
            checkMutationOperator(exp.exp);
        }
        *hash<DataProviderExpression> rv = processSearchParameters(exp, search_options);
        if (exp) {
            checkMutationExpression(exp, search_options);
        }
        return rv;
    }

    #! Refuses an update or delete whose whole condition is an expression that the provider does not list
    /** A search accepts it from a provider that evaluates conditions itself (see evaluatesSearchConditions())
    */
    private checkMutationOperator(string name) {
        if (evaluatesSearchConditions()) {
            AbstractDataProvider::getExpression(ER_Search, name, getInfo().expressions);
        }
    }

    #! Rejects comparisons of non-text fields with empty or blank strings in the expression of an update or delete
    /** Comparisons are checked at any level of the expression.  Only a field that is compared itself is checked, not the
        result of another expression with the field

        @param exp the condition of the update or delete
        @param search_options the search options after processing by validateSearchOptions()

        @throw FIELD-VALUE-ERROR a field that does not take text is compared with an empty or blank string
    */
    private checkMutationExpression(hash<DataProviderExpression> exp, *hash<auto> search_options) {
        # check empty regex patterns even when the provider describes no record type (qore#10161)
        *hash<string, AbstractDataField> rec = getInfo().has_record ? getRecordTypeImpl(search_options) : NOTHING;
        AbstractDataProvider::checkMutationExpressionValues(rec ?? {}, exp);
    }

    #! Checks the comparisons in an expression and in its arguments
    /** An argument that is evaluated for each item of a source (see DpqlParser::isItemScopedArg()) is checked with the
        fields of the items if the source is a list or hash field whose type describes them, otherwise it is not checked

        @param rec the record type
        @param exp the condition of an update or delete
        @param check_exp called with each expression that is evaluated on the record, to check operators that this
        module does not know

        @throw FIELD-VALUE-ERROR a field that does not take text is compared with an empty or blank string
        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more levels or places than allowed (@ref dpql_levels,
        @ref dpql_places) (since %DataProvider 3.71)

        @since DataProvider 3.46
    */
    static checkMutationExpressionValues(hash<string, AbstractDataField> rec, hash<DataProviderExpression> exp,
            *code check_exp) {
        # the methods below call themselves for each level
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", exp);
        AbstractDataProvider::checkMutationExpressionValuesIntern(rec, exp, check_exp);
    }

    #! Checks the comparisons in an expression whose levels have been checked, and in its arguments
    private static checkMutationExpressionValuesIntern(hash<string, AbstractDataField> rec,
            hash<DataProviderExpression> exp, *code check_exp) {
        exp.exp = AbstractDataProvider::getOperatorName(exp.exp);
        list<auto> args = (map AbstractDataProvider::getConditionArg($1), exp.args) ?? ();
        # the first argument that is evaluated on the record is the source of the items
        list<auto> record_args = map $1, args, !DpqlParser::isItemScopedArg(exp, $#);
        *hash<string, AbstractDataField> item_rec = record_args.size() < args.size()
            ? AbstractDataProvider::getItemFields(rec, record_args[0])
            : NOTHING;
        foreach auto arg in (args) {
            if (!DpqlParser::isItemScopedArg(exp, $#)) {
                AbstractDataProvider::checkMutationExpressionArg(rec, arg, check_exp);
            } else if (item_rec) {
                AbstractDataProvider::checkMutationExpressionArg(item_rec, arg);
            }
        }
        if (check_exp) {
            check_exp(exp);
        }
        if ((exp.exp == DP_SEARCH_OP_REGEX || exp.exp == DP_OP_REGEX_MATCH || exp.exp == DP_OP_REGEX_NMATCH)
                && args.size() >= 2) {
            auto pat = args[1];
            if (pat.typeCode() == NT_STRING && !pat.val()) {
                string fname = args[0] instanceof hash<DataProviderFieldReference> ? args[0].field : "<expression>";
                throw "WHERE-ERROR", sprintf("field %y: operator %y needs a pattern that is not empty", fname,
                    exp.exp);
            }
        }
        if (!args || !AbstractDataProvider::isComparisonOperator(exp.exp)) {
            return;
        }
        # the first argument is compared with each of the others; only fields and values are checked, a hash is the
        # result of another expression or a reference that is resolved later
        bool in_list = exp.exp == DP_SEARCH_OP_IN || exp.exp == DP_OP_NOT_IN || exp.exp == "not in";
        list<auto> others = args[1..];
        list<auto> refs;
        list<auto> values;
        if (args[0] instanceof hash<DataProviderFieldReference>) {
            refs = (args[0],);
            values = map $1, others, $1.typeCode() != NT_HASH;
            if (in_list) {
                # the values can be given as one list
                values = map $1.typeCode() == NT_LIST ? $1 : ($1,), values;
            }
        } else if (args[0].typeCode() != NT_HASH) {
            refs = map $1, others, $1 instanceof hash<DataProviderFieldReference>;
            # the field can be a list with the value, which is one value also if it is a list
            values = in_list ? ((args[0],),) : (args[0],);
        } else {
            return;
        }
        foreach hash<auto> ref in (refs) {
            if (*AbstractDataField field = AbstractDataProvider::findConditionField(rec, ref)) {
                map AbstractDataProvider::checkMutationConditionValue(ref.field, field, $1), values;
            }
        }
    }

    #! Returns the fields of the items of a source, or @ref nothing if they are not described
    private static *hash<string, AbstractDataField> getItemFields(hash<string, AbstractDataField> rec, auto source) {
        if (!(source instanceof hash<DataProviderFieldReference>)) {
            return;
        }
        *AbstractDataField field = AbstractDataProvider::findConditionField(rec, source);
        *AbstractDataProviderType source_type = field ? field.getType() : NOTHING;
        *AbstractDataProviderType type = source_type ? source_type.getElementType() : NOTHING;
        if (!type) {
            return;
        }
        if (source_type.getBaseTypeCode() == NT_HASH && !source_type.getFields()) {
            # an item of a hash has the fields "key" and "value" (see dp_stream_hash_record()); only the type of the
            # value is known
            return {"value": new QoreDataField("value", "the value of the item", type)};
        }
        if (source_type.getBaseTypeCode() != NT_LIST) {
            return;
        }
        if (*hash<string, AbstractDataField> fields = type.getFields()) {
            return fields;
        }
        # an item that is not a hash is the field "value" (see dp_stream_list_record()), whatever its type is; if the
        # item can be a hash, which is the case for a hash without described members, a type that takes any value and a
        # union of different base types, then "value" can also be one of its members and is not known
        int base = type.getBaseTypeCode();
        return base == NT_HASH || base == NT_ALL
            ? NOTHING
            : {"value": new QoreDataField("value", "the item", type)};
    }

    #! Checks the expressions and conditions in an argument of an expression or in a value of a hash condition
    private static checkMutationExpressionArg(hash<string, AbstractDataField> rec, auto arg, *code check_exp) {
        switch (arg.typeCode()) {
            case NT_LIST:
                map AbstractDataProvider::checkMutationExpressionArg(rec, $1, check_exp), arg;
                break;

            case NT_HASH:
                if (arg instanceof hash<DataProviderExpression>) {
                    AbstractDataProvider::checkMutationExpressionValuesIntern(rec,
                        cast<hash<DataProviderExpression>>(arg), check_exp);
                } else if (arg.hasKey("op") && AbstractDataProvider::isOperatorHash(arg)) {
                    # an "or" operator of a provider can have a list of hash conditions, as soql_wop_or() returns
                    if (AbstractDataProvider::getOperatorName(arg.op) == DP_OP_OR && arg."arg".typeCode() == NT_LIST) {
                        map AbstractDataProvider::checkMutationOrElement(rec, $1, check_exp), arg."arg";
                    } else {
                        AbstractDataProvider::checkMutationExpressionArg(rec, arg."arg", check_exp);
                    }
                }
        }
    }

    #! Checks an element of the list of an "or" operator, whose arguments are read once
    private static checkMutationOrElement(hash<string, AbstractDataField> rec, auto elem, *code check_exp) {
        if (elem.typeCode() == NT_HASH && !(elem instanceof hash<DataProviderExpression>)) {
            # an operator is also a hash with the keys "op" and "arg", which can be fields of the record
            AbstractDataProvider::checkMutationConditionIntern(rec, elem,
                elem.hasKey("op") && AbstractDataProvider::isOperatorHash(elem));
        }
        AbstractDataProvider::checkMutationExpressionArg(rec, elem, check_exp);
    }

    #! Returns an argument of a condition with the argument of each "value" expression, which only returns it, instead
    private static auto getConditionArg(auto arg) {
        if (arg instanceof hash<DataProviderExpression> && arg.exp == DP_EXPR_VALUE && arg.args.size() == 1) {
            return AbstractDataProvider::getConditionArg(arg.args[0]);
        }
        return arg.typeCode() == NT_LIST ? ((map AbstractDataProvider::getConditionArg($1), arg) ?? ()) : arg;
    }

    #! Returns the field that a field reference names, or @ref nothing if the record type does not describe it
    private static *AbstractDataField findConditionField(hash<string, AbstractDataField> rec, hash<auto> ref) {
        *hash<string, AbstractDataField> fields = rec;
        *AbstractDataField rv;
        foreach string key in (ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field)) {
            rv = fields{key};
            if (!rv) {
                return;
            }
            fields = rv.getType().getFields();
        }
        return rv;
    }

    #! Rejects empty or blank string values for non-text fields in the hash condition of an update or delete
    /** The values of comparison operators are checked too, see checkMutationConditionValue(), and so are the conditions
        and expressions that an operator takes as arguments.  Keys that name no field of the record type, and the other
        arguments of other operators, are not checked here; they are processed by getSearchExpression()

        The base type of the field decides whether it takes text: a union takes text if one of its alternatives does,
        and so does a type that takes any value

        @param where_cond the condition of the update or delete, which is not a data provider expression
        @param search_options the search options after processing by validateSearchOptions()

        @throw FIELD-VALUE-ERROR an empty or blank string is given for a field that does not take text
        @throw DATA-PROVIDER-EXPRESSION-ERROR the condition has more levels or places than an expression can have
        (@ref dpql_levels, @ref dpql_places) (since %DataProvider 3.71)
    */
    private checkMutationCondition(hash<auto> where_cond, *hash<auto> search_options) {
        # the methods below call themselves for each level
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", where_cond);
        # Read the record type unconditionally (even if has_record is False, a provider may describe its fields),
        # and still run operator and empty-regex checks when no record type is described (qore#10161)
        *hash<string, AbstractDataField> rec = getRecordTypeImpl(search_options);
        AbstractDataProvider::checkMutationConditionIntern(rec ?? {}, where_cond);
    }

    #! Checks a hash condition or a hash condition in an operator
    /** @param rec the record type
        @param where_cond the hash condition
        @param is_op @ref True if the hash is also an operator; the caller then checks its argument
    */
    private static checkMutationConditionIntern(hash<string, AbstractDataField> rec, hash<auto> where_cond,
            bool is_op = False) {
        foreach hash<auto> i in (where_cond.pairIterator()) {
            *AbstractDataField field = rec{i.key};
            if (!field && rec) {
                # a key can be the path of a nested field, with a unique prefix or suffix (ex: "1:a", "a.b:1")
                string path = i.key;
                path =~ s/^[0-9]+://;
                path =~ s/:.*//;
                field = AbstractDataProvider::findConditionField(rec, {"field": path});
            }
            AbstractDataProvider::checkMutationConditionValue(i.key, field,
                AbstractDataProvider::getConditionArg(i.value));
            # the arguments of an operator can be conditions or expressions with fields of their own
            if (!is_op || i.key != "arg") {
                AbstractDataProvider::checkMutationExpressionArg(rec, i.value);
            }
        }
    }

    #! Returns @ref True if a field of the given data provider type takes text at the given list nesting depth
    /** The base type of the type decides, not the native types that the type accepts without a conversion
        (AbstractDataProviderType::getDirectTypeHash()): a numeric database column can accept text there so that the
        database converts it, and a text type that processes its values does not accept text there.  A union takes
        text if one of its alternatives does; a type without a base type takes any value, so text too.  A list type
        takes what its elements take, and any value in the list if it has no element type; a soft list type takes a
        single value as the only element of a list
    */
    private static bool typeAcceptsText(AbstractDataProviderType type, int list_depth = 0) {
        if (type instanceof QoreUnionDataType) {
            foreach AbstractDataProviderType alt in (cast<QoreUnionDataType>(type).getUnionTypes()) {
                if (AbstractDataProvider::typeAcceptsText(alt, list_depth)) {
                    return True;
                }
            }
            return False;
        }
        if (list_depth > 0) {
            *AbstractDataProviderType elem_type = type.getElementType();
            if (elem_type) {
                return AbstractDataProvider::typeAcceptsText(elem_type, list_depth - 1);
            }
        }
        int base = type.getBaseTypeCode();
        if (base == NT_LIST) {
            if (list_depth > 0) {
                return True;
            }
            if (type.getValueType().getName() !~ /^\*?softlist/) {
                return False;
            }
            *AbstractDataProviderType elem_type = type.getElementType();
            return !elem_type || AbstractDataProvider::typeAcceptsText(elem_type);
        }
        # for a scalar type given a list of values (e.g. {"id": ("", 99)}), the scalar type itself decides
        return base == NT_STRING || base == NT_ALL;
    }

    #! Rejects empty or blank string values for non-text fields in update and delete conditions
    /** The values of the comparison operators, including \c "between" and \c "in", also in a \c "not" operator, are
        checked like a value given without an operator; the values of an operator with more than one value are checked
        like a list.  Other operators, such as those for patterns and those that compare columns, and other hash values
        are not checked
    */
    static checkMutationConditionValue(string field_name, *AbstractDataField field, auto value) {
        if (value.typeCode() == NT_HASH) {
            # a typed hash without the member cannot be read with the "." operator
            if (!value.hasKey("op") || value.op.typeCode() != NT_STRING) {
                return;
            }
            if (!value.hasKey("arg")) {
                if (AbstractDataProvider::isKnownOperator(value.op)
                        && !(field && field.getType().getFields(){"op"})) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field_name, value.op);
                }
                return;
            }
            string canon_op = AbstractDataProvider::getOperatorName(value.op);
            if (canon_op == DP_SEARCH_OP_REGEX || canon_op == DP_OP_REGEX_MATCH || canon_op == DP_OP_REGEX_NMATCH) {
                auto pat = value.arg.typeCode() == NT_LIST ? value.arg[0] : value.arg;
                if (pat.typeCode() == NT_STRING && !pat.val()) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs a pattern that is not empty",
                        field_name, value.op);
                }
                return;
            }
            if (canon_op == DP_SEARCH_OP_NOT) {
                if (value.arg.typeCode() != NT_HASH || !value.arg.hasKey("op")
                        || value.arg.op.typeCode() != NT_STRING
                        || AbstractDataProviderRecordIterator::isTemplateReferenceValue(value.arg)) {
                    throw "WHERE-ERROR", sprintf("field %y: the argument of operator %y must be another operator; "
                        "got type %y", field_name, value.op, value.arg.type());
                }
                if (!value.arg.hasKey("arg")) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field_name, value.arg.op);
                }
            }
            # an operator whose argument is an operator is applied to the result of that one, which is given the field
            # (see getOperatorExpressionIntern())
            if ((value.arg.typeCode() == NT_HASH && value.arg.hasKey("op"))
                || AbstractDataProvider::isComparisonOperator(value.op)) {
                AbstractDataProvider::checkMutationConditionValue(field_name, field,
                    AbstractDataProvider::getConditionArg(value.arg));
            }
            return;
        }
        if (!field) {
            return;
        }
        AbstractDataProviderType type = field.getType();
        if (value.typeCode() == NT_LIST) {
            AbstractDataProvider::checkMutationConditionListValues(field_name, type, value, 1);
            return;
        }
        if (value.typeCode() == NT_STRING && !trim(value).val() && !AbstractDataProvider::typeAcceptsText(type)) {
            throw "FIELD-VALUE-ERROR", sprintf("missing value for field %y in condition: empty or blank text is not "
                "valid for non-text type %y", field_name, type.getName());
        }
    }

    #! Returns @ref True if the operator compares values; the operators for patterns do not
    /** An operator that is added to the generic expressions is classified in EmptyConditionNumberTypes.qtest
    */
    private static bool isComparisonOperator(string op) {
        switch (AbstractDataProvider::getOperatorName(op)) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_BETWEEN:
            case DP_SEARCH_OP_IN:
            case DP_OP_RANGE:
            case DP_OP_NOT_IN:
            # the name in SalesforceRestDataProvider and ServiceNowRestDataProvider
            case "not in":
            case DP_OP_ABSOLUTE_EQ:
            case DP_OP_ABSOLUTE_NE:
                return True;
        }
        return False;
    }

    #! Returns the name of an operator for an alias, otherwise the given name
    private static string getOperatorName(string op) {
        # a name that is not valid in its encoding is no operator and cannot be looked up
        return AbstractDataProvider::isEncodingInvalid(op) ? op : (OperatorAliasMap{op} ?? op);
    }

    #! Recursively checks list values in an update or delete condition for empty or blank strings on non-text types
    private static checkMutationConditionListValues(string field_name, AbstractDataProviderType type,
            list<auto> values, int list_depth) {
        foreach auto elem in (values) {
            if (elem.typeCode() == NT_LIST) {
                AbstractDataProvider::checkMutationConditionListValues(field_name, type, elem, list_depth + 1);
            } else if (elem.typeCode() == NT_STRING && !trim(elem).val()
                    && !AbstractDataProvider::typeAcceptsText(type, list_depth)) {
                throw "FIELD-VALUE-ERROR", sprintf("missing value for field %y in condition: empty or blank text is "
                    "not valid for non-text type %y", field_name, type.getName());
            }
        }
    }

    #! Returns True if the provider evaluates the whole condition of a search itself, with the generic expressions
    /** A search then also accepts an expression of the application (see registerExpressionImplementation()) as the
        whole condition, as it does for an expression in an argument.  Otherwise the whole condition must be one of the
        expressions in the provider's info, and that is always so for updates and deletes.

        Data providers that give the condition to @ref DataProvider::DefaultRecordIterator "DefaultRecordIterator" or
        @ref DataProvider::AbstractDataProviderRecordIterator::matchGeneric() "matchGeneric()", and none of it to
        another system, can reimplement this method to return @ref True.

        @since %DataProvider 3.79
    */
    private bool evaluatesSearchConditions() {
        return False;
    }

    #! Allows data providers to accept foreign or virtual field names
    bool searchAcceptsForeignField(string field) {
        return False;
    }

    #! Allows data providers to accept field paths in search expressions whose first key is not in the record type
    /** @param path the keys of the field path

        @return the result of searchAcceptsForeignField() for the first key; a data provider whose service reads a path
        of more than one key as a field of a related object returns @ref True for it

        @since %DataProvider 3.79
    */
    bool searchAcceptsForeignPath(list<string> path) {
        return searchAcceptsForeignField(path[0]);
    }

    #! Returns the description of the record type, if any
    /** @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type or @ref NOTHING if the data provider does not support a record type
    */
    *hash<string, AbstractDataField> getRecordType(*hash<auto> search_options) {
        if (!hasRecord()) {
            return;
        }
        return getRecordTypeImpl(recordRequiresSearchOptions() ? validateSearchOptions(search_options) : NOTHING);
    }

    #! Returns the description of the record type for creating records, if any
    /** @param create_options the create options; will be processed by validateCreateOptions()

        @return the record type for creating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.0
    */
    *hash<string, AbstractDataField> getCreateRecordType(*hash<auto> create_options) {
        if (!hasRecord()) {
            return;
        }
        return getCreateRecordTypeImpl(validateCreateOptions(create_options));
    }

    #! Returns the description of the record type for updating records, if any
    /** @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type for updating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.0
    */
    *hash<string, AbstractDataField> getUpdateRecordType(*hash<auto> search_options) {
        if (!hasRecord()) {
            return;
        }
        return getUpdateRecordTypeImpl(recordRequiresSearchOptions() ? validateSearchOptions(search_options) :
            NOTHING);
    }

    #! Returns the description of the record type with soft types, if any
    *hash<string, AbstractDataField> getSoftRecordType(*hash<auto> search_options) {
        # hold one conversion scope for the whole record, so that a type shared by more than one field is
        # converted once; see AbstractDataProviderType::getSoftTypeShared()
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        return map {
            $1.key: $1.value.getSoftType()
        }, getRecordType(search_options).pairIterator();
    }

    #! Returns the description of the record type with "or nothing" types, if any
    *hash<string, AbstractDataField> getOrNothingRecordType(*hash<auto> search_options) {
        return map {
            $1.key: $1.value.getOrNothingType()
        }, getRecordType(search_options).pairIterator();
    }

    #! Returns the description of the record type in the context of the given options
    /** @param options action options that may influence the record type
        @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type or @ref NOTHING if the data provider does not support a record type

        @since DataProvider 3.3
    */
    *hash<string, AbstractDataField> getRecordTypeWithOptions(*hash<auto> options, *hash<auto> search_options) {
        if (!hasRecord()) {
            return;
        }
        if (recordRequiresSearchOptions()) {
            search_options = validateSearchOptions(search_options);
        } else {
            remove search_options;
        }
        return getRecordTypeWithOptionsImpl(options, search_options);
    }

    #! Returns the description of the record type for creating records in the context of the given options
    /** @param options action options that may influence the record type
        @param create_options the create options; will be processed by validateCreateOptions()

        @return the record type for creating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.3
    */
    *hash<string, AbstractDataField> getCreateRecordTypeWithOptions(*hash<auto> options, *hash<auto> create_options) {
        if (!hasRecord()) {
            return;
        }
        create_options = validateCreateOptions(create_options);
        return getCreateRecordTypeWithOptionsImpl(options, create_options);
    }

    #! Returns the description of the record type for updating records in the context of the given options
    /** @param options action options that may influence the record type
        @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type for updating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.3
    */
    *hash<string, AbstractDataField> getUpdateRecordTypeWithOptions(*hash<auto> options, *hash<auto> search_options) {
        if (!hasRecord()) {
            return;
        }
        if (recordRequiresSearchOptions()) {
            search_options = validateSearchOptions(search_options);
        } else {
            remove search_options;
        }
        return getUpdateRecordTypeWithOptionsImpl(options, search_options);
    }

    #! Returns the description of the record type with soft types, if any
    *hash<string, AbstractDataField> getSoftRecordTypeWithOptions(*hash<auto> options, *hash<auto> search_options) {
        # hold one conversion scope for the whole record, so that a type shared by more than one field is
        # converted once; see AbstractDataProviderType::getSoftTypeShared()
        AbstractDataProviderType::softTypeScopeEnter();
        on_exit AbstractDataProviderType::softTypeScopeExit();
        return map {
            $1.key: $1.value.getSoftType()
        }, getRecordTypeWithOptions(options, search_options).pairIterator();
    }

    #! Returns the description of the record type with "or nothing" types, if any
    *hash<string, AbstractDataField> getOrNothingRecordTypeWithOptions(*hash<auto> options,
            *hash<auto> search_options) {
        return map {
            $1.key: $1.value.getOrNothingType()
        }, getRecordTypeWithOptions(options, search_options).pairIterator();
    }

    #! Returns options that can be used for searching
    /** @return a hash of options that can be used for searching; keys are search option names, values describe the
        search option; if @ref nothing is returned, then the provider does not support any search options
    */
    *hash<string, hash<DataProviderOptionInfo>> getSearchOptions() {
        return getStaticInfoImpl().search_options;
    }

    #! Returns options that can be used for creating records
    /** @return a hash of options that can be used for creating records; keys are option names, values describe the
        option; if @ref nothing is returned, then the provider does not support any creation options
    */
    *hash<string, hash<DataProviderOptionInfo>> getCreateOptions() {
        return getStaticInfoImpl().create_options;
    }

    #! Returns options that can be used for upserting records
    /** @return a hash of options that can be used for upserting records; keys are option names, values describe the
        option; if @ref nothing is returned, then the provider does not support any upsert options
    */
    *hash<string, hash<DataProviderOptionInfo>> getUpsertOptions() {
        return getStaticInfoImpl().upsert_options;
    }

    #! Returns options that can be used for requests
    /** @return a hash of options that can be used for requests; keys are request option names, values describe the
        request option; if @ref nothing is returned, then the provider does not support any request options
    */
    *hash<string, hash<DataProviderOptionInfo>> getRequestOptions() {
        return getStaticInfoImpl().request_options;
    }

    #! Returns options that can be used for creating child data providers
    /** @return a hash of options that can be used for creating child data providers; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any child creation
        options

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getChildCreateOptions() {
        return getStaticInfoImpl().child_create_options;
    }

    #! Returns options that can be used for deleting child data providers
    /** @return a hash of options that can be used for delete child data providers; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any child deletion
        options

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getChildDeleteOptions() {
        return getStaticInfoImpl().child_delete_options;
    }

    #! Returns options that can be used for adding new fields to the data provider
    /** @return a hash of options that can be used for adding new fields; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any add field
        options

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getFieldAddOptions() {
        return getStaticInfoImpl().add_field_options;
    }

    #! Returns options that can be used for updating fields of the data provider
    /** @return a hash of options that can be used for updating fields; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any update field
        options

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getFieldUpdateOptions() {
        return getStaticInfoImpl().update_field_options;
    }

    #! Returns options that can be used for deleting fields from the data provider
    /** @return a hash of options that can be used for deleting fields; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any delete field
        options

        @since DataProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getFieldDeleteOptions() {
        return getStaticInfoImpl().delete_field_options;
    }

    #! Returns options that can be used for sending messages from the data provider
    /** @return a hash of options that can be used for sending messages; keys are option names, values
        describe the option; if @ref nothing is returned, then the provider does not support any message send
        options

        @since DataProvider 2.5
    */
    *hash<string, hash<DataProviderOptionInfo>> getSendMessageOptions() {
        return getStaticInfoImpl().send_message_options;
    }

    #! Returns a code describing how the data provider supports sending messages
    /** @since DataProvider 2.5
    */
    string getMessageSupport() {
        return getStaticInfoImpl().supports_messages;
    }

    #! Returns @ref True if the data provider supports reading
    /**
    */
    bool supportsRead() {
        return getStaticInfoImpl().supports_read;
    }

    #! Returns @ref True if the data provider supports native bulk reading
    /**
    */
    bool supportsBulkRead() {
        return getStaticInfoImpl().supports_bulk_read;
    }

    #! Returns the native bulk read shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    list<DataProviderShape> getBulkReadShapes() {
        return getBulkReadShapesImpl();
    }

    #! Returns @ref True if the data provider can return the given native bulk read shape
    /** @since DataProvider 3.5
    */
    bool supportsBulkReadShape(DataProviderShape shape) {
        return getBulkReadShapes().contains(shape);
    }

    #! Returns @ref True if the data provider supports the record creation API
    /**
    */
    bool supportsCreate() {
        return getStaticInfoImpl().supports_create;
    }

    #! Returns @ref True if the data provider supports the record update API
    /**
    */
    bool supportsUpdate() {
        return getStaticInfoImpl().supports_update;
    }

    #! Returns @ref True if the data provider supports the record upsert API
    /**
    */
    bool supportsUpsert() {
        return getStaticInfoImpl().supports_upsert;
    }

    #! Returns @ref True if the data provider supports the record deletion API
    /**
    */
    bool supportsDelete() {
        return getStaticInfoImpl().supports_delete;
    }

    #! Returns @ref True if the data provider supports the record search API natively
    /**
    */
    bool supportsNativeSearch() {
        return getStaticInfoImpl().supports_native_search;
    }

    #! Returns True if the data provider supports bulk creation output
    /**
    */
    bool supportsBulkCreate() {
        return getStaticInfoImpl().supports_bulk_create;
    }

    #! Returns the native bulk create input shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    list<DataProviderShape> getBulkCreateShapes() {
        return getBulkCreateShapesImpl();
    }

    #! Returns @ref True if the data provider can consume the given native bulk create shape
    /** @since DataProvider 3.5
    */
    bool supportsBulkCreateShape(DataProviderShape shape) {
        return getBulkCreateShapes().contains(shape);
    }

    #! Returns True if the data provider supports bulk upserts
    /**
    */
    bool supportsBulkUpsert() {
        return getStaticInfoImpl().supports_bulk_upsert;
    }

    #! Returns the native bulk upsert input shapes supported by the data provider
    /** @since DataProvider 3.5
    */
    list<DataProviderShape> getBulkUpsertShapes() {
        return getBulkUpsertShapesImpl();
    }

    #! Returns @ref True if the data provider can consume the given native bulk upsert shape
    /** @since DataProvider 3.5
    */
    bool supportsBulkUpsertShape(DataProviderShape shape) {
        return getBulkUpsertShapes().contains(shape);
    }

    #! Returns True if the data provider supports requests
    /**
    */
    bool supportsRequest() {
        return getStaticInfoImpl().supports_request;
    }

    #! Returns True if the data provider requires search options to retrieve the record type
    /**
    */
    bool recordRequiresSearchOptions() {
        return getStaticInfoImpl().record_requires_search_options;
    }

    #! Returns @ref True if the data provider has a record type
    /** @return @ref True if the data provider has a record type
    */
    bool hasRecord() {
        return getStaticInfoImpl().has_record;
    }

    #! Returns True if the data provider supports creating new child data providers
    /** @since DataProvider 2.0
    */
    bool supportsCreateChild() {
        return getStaticInfoImpl().supports_child_create;
    }

    #! Returns True if the data provider supports creating deleting child data providers
    /** @since DataProvider 2.0
    */
    bool supportsDeleteChild() {
        return getStaticInfoImpl().supports_child_delete;
    }

    #! Returns True if the data provider supports creating adding new fields
    /** @since DataProvider 2.0
    */
    bool supportsAddField() {
        return getStaticInfoImpl().supports_add_field;
    }

    #! Returns True if the data provider supports updating existing fields
    /** @since DataProvider 2.0
    */
    bool supportsUpdateField() {
        return getStaticInfoImpl().supports_update_field;
    }

    #! Returns True if the data provider supports deleting existing fields
    /** @since DataProvider 2.0
    */
    bool supportsDeleteField() {
        return getStaticInfoImpl().supports_delete_field;
    }

    #! Returns True if the data provider supports a schema
    /** @since DataProvider 2.2
    */
    bool supportsSchema() {
        return getStaticInfoImpl().supports_schema;
    }

    #! Returns True if the data provider supports advanced search expressions
    /** @since DataProvider 2.2
    */
    bool supportsSearchExpressions() {
        return getStaticInfoImpl().supports_search_expressions;
    }

    #! Returns True if the data provider supports the observer pattern / event API
    /** @since DataProvider 2.5
    */
    bool supportsObservable() {
        return getStaticInfoImpl().supports_observable;
    }

    #! Returns True if the data provider supports sending messages
    /** @since DataProvider 2.5
    */
    bool supportsMessages() {
        return getStaticInfoImpl().supports_messages != MSG_None;
    }

    #! Returns the schema type for this data provider or @ref nothing if no schema type is supported
    /** @since DataProvider 2.2
    */
    *object getSchemaType() {
        return getStaticInfoImpl().schema_type;
    }

    #! Returns True if the data provider supports children
    /** @since DataProvider 3.0
    */
    bool supportsChildren() {
        return getStaticInfoImpl().supports_children;
    }

    #! Returns True if the data provider's children are all of the same class and all support the same options
    /** @since DataProvider 3.0
    */
    bool childrenIdentical() {
        return getStaticInfoImpl().children_identical;
    }

    #! Registers a child data provider if the data provider supports children and is extensible
    /** @param name the child's name
        @param generator code to generate the child; prototype: sub (string name, AbstractConnection conn) {}
        @param owner a name for the owner of the registration, which deregisterChild() needs to remove the child

        @throw UNSUPPORTED-ERROR this exception is thrown by default, to support adding children, override this method

        @since DataProvider 3.0
    */
    static registerChild(string name, code generator, *string owner) [dom=PROCESS_CONTROL] {
        throw "UNSUPPORTED-ERROR", "This data provider does not support dynamically adding child providers";
    }

    #! Removes a child data provider registered with registerChild(), if the data provider is extensible
    /** @param name the child's name
        @param owner the owner given to registerChild()

        @return @ref True if the child was removed, @ref False if no child is registered under this name for this
        owner

        @throw UNSUPPORTED-ERROR this exception is thrown by default; data providers that support adding children
        override this method
    */
    static bool deregisterChild(string name, string owner) [dom=PROCESS_CONTROL] {
        throw "UNSUPPORTED-ERROR", "This data provider does not support dynamically adding child providers";
    }

    #! thrown an exception
    private error(string err, string fmt, ...) {
        string desc_name;
        # the getName() method cannot be run in the constructor before the object has been created and the name set
        try {
            desc_name = sprintf("%y (%y)", getName(), self.className());
        } catch (hash<ExceptionInfo> ex) {
            # this block intentionally left blank
        }
        if (!desc_name) {
            desc_name = sprintf("class %y", self.className());
        }
        throw err, sprintf("data provider %s: %s", desc_name, vsprintf(fmt, argv));
    }

    #! Returns the first record matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @note This default method returns immediately as soon as the first matching record is found
    */
    private *hash<auto> searchFirstRecordImpl(hash<auto> where_cond,
            *hash<auto> search_options) {
        # scans the whole data set to find a single record
        AbstractDataProviderRecordIterator i = searchRecordsImpl(where_cond, search_options);
        if (i.next()) {
            return i.getValue();
        }
    }

    #! Returns a single record matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @throw MULTIPLE-RECORDS-ERROR multiple records found

        @note This default methods searches the entire data set for a matching record
    */
    private *hash<auto> searchSingleRecordImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        # scans the whole data set to find a single record
        *list<*hash<auto>> records = map $1, searchRecordsImpl(where_cond, search_options);
        if (records.lsize() > 1) {
            error("MULTIPLE-RECORDS-ERROR", "%d records found for search: %y", records.size(), where_cond);
        }
        return records[0];
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any

        This base class method returns @ref nothing
    */
    private *list<string> getChildProviderNamesImpl() {
        # intentionally empty
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        # intentionally empty
    }

    #! Returns the REST client object backing this provider, for the framework-injected generic API call action
    /** The default implementation auto-discovers the underlying REST client via reflection. Two
        conventions are recognized:

        1. <b>Direct REST client member</b> (the qore qlib convention): walks the class hierarchy of
           @c self for a member named @ref GenericApiCallRestMemberName "\"rest\"" whose value is an
           object responding to @c restDoRequest() (the abstract REST API on
           @ref RestClient::AbstractRestClient "AbstractRestClient"). Returns that value directly.

        2. <b>Connection member</b> (the module-v8 convention): if no direct @c rest member is found,
           walks for a member named @ref GenericApiCallConnectionMemberName "\"conn\"" that exposes
           @c getAsync(bool) or @c get(bool); the framework calls @c getAsync(False) to obtain the underlying
           asynchronous client without establishing a network connection, and returns it if it responds to
           @c restDoRequest(); @c get(False) is only used if the connection does not support async I/O
           (\c CONNECTION-ASYNC-UNSUPPORTED) or its async client does not respond to @c restDoRequest()

        Together these conventions cover every REST-based data provider in qore qlib and in
        module-v8's TypeScript app framework with no per-provider overrides. The duck-typed
        @c restDoRequest() check keeps the @c DataProvider module free of any direct dependency on
        a specific REST transport.

        Providers can override this method to:
        - return @ref NOTHING explicitly to opt out of the framework-injected generic API call action
        - return a differently-named member when neither convention is followed
        - return a wrapped or transformed client

        @return the underlying REST client object, or @ref NOTHING if no compatible REST client can be
        discovered on this provider

        @note
        - Reflection failures are swallowed and treated as "no rest client" — providers that genuinely
          lack a REST client (DB, file, queue, etc.) get @ref NOTHING with no error.  Only an error that ends the
          calling code is raised: the thread was cancelled, the %Program was stopped, or a limit was reached.
        - This method is also called for restricted code that the host lent the provider to; the value that it returns
          is used for the generic API call child only and is not given to that code

        @since DataProvider 3.5
    */
    private *object getRestClientForGenericCallImpl() {
        # 1. Try the direct REST client member (qore qlib convention)
        try {
            *object val = getGenericApiCallMember(GenericApiCallRestMemberName);
            if (val && val.hasCallableMethod("restDoRequest")) {
                return val;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                rethrow;
            }
            # ignore; fall through to the connection-member fallback
        }

        # 2. Fallback: try the connection-member convention (module-v8 TypeScript apps store an
        # AbstractConnection in "conn" rather than the REST client directly). Resolve the
        # underlying client without connecting so we don't establish a network connection just
        # to inspect the type; the async client is preferred, and the sync client is only used by
        # connections without one
        try {
            *object conn = getGenericApiCallMember(GenericApiCallConnectionMemberName);
            if (conn) {
                if (conn.hasCallableMethod("getAsync")) {
                    try {
                        object client = conn.getAsync(False);
                        if (client.hasCallableMethod("restDoRequest")) {
                            return client;
                        }
                    } catch (hash<ExceptionInfo> ex) {
                        if (ex.err != "CONNECTION-ASYNC-UNSUPPORTED") {
                            rethrow;
                        }
                    }
                }
                if (conn.hasCallableMethod("get")) {
                    object client = conn.get(False);
                    if (exists client && client.hasCallableMethod("restDoRequest")) {
                        return client;
                    }
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                rethrow;
            }
            # silent fall-through; reflection or connection issues just mean "no rest client discovered"
        }
        return NOTHING;
    }

    #! Returns the object in the given member of this provider, or @ref nothing if there is none
    /** Code that owns this provider reads the member by reflection.  Restricted code that the host lent the provider to
        may not do that, also not trusted code that acts for it, so the member of an object of the host is read with a
        capability that only reads the two members that hold a REST client or a connection.  Everything that is done
        with the value is done for the caller, under its sandbox.

        @param name @ref GenericApiCallRestMemberName or @ref GenericApiCallConnectionMemberName

        @return the object in the member; its caller does not give it to restricted code

        @since DataProvider 3.60
    */
    private:internal *object getGenericApiCallMember(string name) {
        if (SandboxManager::isObjectOwnedByCaller(self)) {
            return AbstractDataProvider::readGenericApiCallMember(self, name);
        }
        # not for an object that a sandbox made, or whose class is a tenant's: only the host lends its objects.  The
        # last check is a second barrier: reflection already refuses the class of a sandboxed Program to the capability
        if (!read_host_member || SandboxManager::isGovernedObject(self)
            || SandboxManager::isFromSandboxedProgram(self)) {
            return;
        }
        return read_host_member(self, name);
    }

    #! Reads the object in the given member of the given provider by reflection
    private:internal static *object readGenericApiCallMember(AbstractDataProvider dp, string name) {
        if (name != GenericApiCallRestMemberName && name != GenericApiCallConnectionMemberName) {
            throw "DATA-PROVIDER-MEMBER-ERROR", sprintf("member %y does not hold a REST client", name);
        }
        *AbstractClassMember m = Class::getClass(dp).getMember(name);
        if (!m) {
            return;
        }
        auto val = m.getValue(dp);
        return val.typeCode() == NT_OBJECT ? val : NOTHING;
    }

    #! Creates the capability that reads a member of a provider of the host
    /** The method is called by name, so that the module can be loaded by any %Program, as for the capability of the
        catalog worker (see DataProviderActionCatalog).

        @return the capability, or @ref nothing if the module is loaded by code that may not create it; restricted code
        then does not get the generic API call child of a provider that is lent to it
    */
    private:internal static *code<*object(AbstractDataProvider, string)> initHostMemberReader() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \AbstractDataProvider::readGenericApiCallMember());
        } catch (hash<ExceptionInfo> ex) {
            # only the rights of the loading code are a reason to go on without the capability
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Returns @ref True if this provider may expose the framework-injected generic API call child
    /** The default implementation returns @ref True, so every REST-capable provider tree exposes the
        @ref GenericApiCallChildName "__call__" child at its root.

        Providers belonging to an app that sets
        @ref DataProvider::DataProviderAppInfo::disable_generic_api_call "disable_generic_api_call" must
        override this method to return @ref False, so that the runtime provider tree and the action
        catalog agree; a provider has no way to look up its own app, so the opt-out has to be declared on
        both sides. Overriding this method rather than
        @ref getRestClientForGenericCallImpl() keeps @ref getRestClientForGenericCall() truthful for
        other callers.

        @return @ref True if this provider may expose the framework-injected generic API call child

        @see hasGenericApiCallChild()

        @since DataProvider 3.5
    */
    private bool hasGenericApiCallChildImpl() {
        return True;
    }

    #! Returns connection info if the data provider supports connections, otherwise returns @ref NOTHING
    /** @return connection info if the data provider supports connections, otherwise returns @ref NOTHING

        @since DataProvider 3.0
    */
    private *hash<DataProviderConnectionInfo> getConnectionInfoImpl() {
        # intentionally empty
    }

    #! Generates example data for the given fields
    /** @param fields the fields to generate data for

        @return example data for the given fields

        @since DataProvider 3.0
    */
    private hash<auto> generateExampleData(hash<string, AbstractDataField> fields) {
        return map {$1.key: $1.value.getExampleValue()}, fields.pairIterator();
    }

    #! Returns the description of the record type, if any
    /** @param search_options any search options
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Returns the description of the record type for updates, if any
    /** @param search_options any search options
    */
    private *hash<string, AbstractDataField> getUpdateRecordTypeImpl(*hash<auto> search_options) {
        return getRecordTypeImpl(search_options);
    }

    #! Returns the description of the record type for creating records, if any
    /** @param create_options the create options
    */
    private *hash<string, AbstractDataField> getCreateRecordTypeImpl(*hash<auto> create_options) {
        return getRecordTypeImpl();
    }

    #! Returns the description of the record type in the context of the given options
    /** @param options action options that may influence the record type
        @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type or @ref NOTHING if the data provider does not support a record type

        @since DataProvider 3.3
    */
    private *hash<string, AbstractDataField> getRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> search_options) {
        return getRecordTypeImpl(search_options);
    }

    #! Returns the description of the record type for creating records in the context of the given options
    /** @param options action options that may influence the record type
        @param create_options the create options; will be processed by validateCreateOptions()

        @return the record type for creating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.3
    */
    private *hash<string, AbstractDataField> getCreateRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> create_options) {
        return getCreateRecordTypeImpl(create_options);
    }

    #! Returns the description of the record type for updating records in the context of the given options
    /** @param options action options that may influence the record type
        @param search_options to be included and processed by validateSearchOptions() if
        \a recordRequiresSearchOptions() is @ref True for this provider, otherwise any value provided in this argument
        is ignored

        @return the record type for updating records or @ref NOTHING if the data provider does not support a record
        type

        @since DataProvider 3.3
    */
    private *hash<string, AbstractDataField> getUpdateRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> search_options) {
        return getUpdateRecordTypeImpl(search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param block_size the number of records in a read block; must be a positive number
        @param where_cond the search criteria; after processing by processSearchParameters()
        @param search_options the search options after processing by validateSearchOptions()

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading
    */
    private AbstractDataProviderBulkRecordInterface searchRecordsBulkImpl(int block_size = 1000,
            *hash<auto> where_cond, *hash<auto> search_options) {
        return new DefaultBulkRecordInterface(block_size, searchRecordsImpl(where_cond, search_options),
            search_options.requires_result, search_options.max_records, search_options.limit);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria; after processing by processSearchParameters()
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Returns an iterator for zero or more records matching the search options according to an API request
    /** @param req the request to serialize and make according to the request type
        @param where_cond the search criteria; after processing by processSearchParameters()
        @param search_options the search options after processing by validateSearchOptions()

        This will execute the request and perform a default search on any record(s) returned

        @see searchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator requestSearchRecordsImpl(auto req, *hash<auto> where_cond,
            *hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Creates the given record in the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        throwUnimplementedException();
    }

    #! Creates the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are field names and values are either
        lists of field values or a single value that applies to all records
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)
    */
    private *hash<auto> createRecordsBulkImpl(hash<auto> recs, *hash<auto> create_options) {
        throwUnimplementedException();
    }

    #! Creates records from any shaped bulk block
    /** The default implementation converts the input to hash-of-lists compatibility format. Providers that list
        @ref DataProviderShape::BufferColumns "BufferColumns" or
        @ref DataProviderShape::DataFrameBlock "DataFrameBlock" in \c bulk_create_shapes should override this method to consume those shapes directly.

        @since DataProvider 3.5
    */
    private *hash<auto> createRecordsShapeImpl(auto recs, DataProviderShape shape, *hash<auto> create_options) {
        return createRecordsBulkIntern(shapedRecordsToHashOfLists(recs, shape), create_options);
    }

    #! Upserts the given record to the data provider
    /** @param rec a hash representing a single input record
        @param upsert_options the create options after processing by validateUpsertOptions()

        @return see UpsertResultInserted and related constants for possible values
    */
    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        throwUnimplementedException();
    }

    #! Upserts the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are field names and values are either
        lists of field values or a single value that applies to all records to be upserted
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see UpsertResultInserted and related constants
        for possible values
    */
    private *list<string> upsertRecordsBulkImpl(hash<auto> recs, *hash<auto> upsert_options) {
        throwUnimplementedException();
    }

    #! Upserts records from any shaped bulk block
    /** The default implementation converts the input to hash-of-lists compatibility format. Providers that list
        @ref DataProviderShape::BufferColumns "BufferColumns" or
        @ref DataProviderShape::DataFrameBlock "DataFrameBlock" in \c bulk_upsert_shapes should override this method to consume those shapes directly.

        @since DataProvider 3.5
    */
    private *list<string> upsertRecordsShapeImpl(auto recs, DataProviderShape shape, *hash<auto> upsert_options) {
        return upsertRecordsBulkIntern(shapedRecordsToHashOfLists(recs, shape), upsert_options);
    }

    #! Updates a single record matching the search options
    /** @param set the hash of field data to set
        @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private bool updateSingleRecordImpl(hash<auto> set, hash<auto> where_cond,
            *hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record(s) to be updated
        @param search_options the update options after processing by validateSearchOptions()

        @return the number of records updated
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond,
            *hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the delete options after processing by validateSearchOptions()

        @return the number of records deleted
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        throwUnimplementedException();
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        throwUnimplementedException();
    }

    #! Creates a new child data provider and returns it after adding as a child
    /** @param name the name of the new child data provider
        @param fields the fields for the new child data provider
        @param child_create_options the options for creating the new child data provider

        @return the new child data provider

        @since DataProvider 2.0
    */
    private AbstractDataProvider createChildProviderImpl(string name, hash<string, AbstractDataField> fields,
            *hash<auto> child_create_options) {
        throwUnimplementedException();
    }

    #! Deletes a child data provider
    /** @param name the name of the new child data provider
        @param child_delete_options the options for deleting a child data provider

        @since DataProvider 2.0
    */
    private deleteChildProviderImpl(string name, *hash<auto> child_delete_options) {
        throwUnimplementedException();
    }

    #! Creates a new field
    /**
        @param field the field to add
        @param field_add_options the options for adding the new field

        @since DataProvider 2.0
    */
    private addFieldImpl(AbstractDataField field, *hash<auto> field_add_options) {
        throwUnimplementedException();
    }

    #! Updates an existing field
    /** @param name the name of the current field to update
        @param field the new definition of the field
        @param field_update_options the options for adding the new field

        @since DataProvider 2.0
    */
    private updateFieldImpl(string name, AbstractDataField field, *hash<auto> field_update_options) {
        throwUnimplementedException();
    }

    #! Deletes an existing field
    /** @param name the name of the field to delete
        @param field_delete_options the options for deleting the new field

        @since DataProvider 2.0
    */
    private deleteFieldImpl(string name, *hash<auto> field_delete_options) {
        throwUnimplementedException();
    }

    #! Sends a message from message-capable data providers
    /**
        @param message_id the message ID to send; must correspond to a valid message ID
        @param msg the message to send
        @param send_message_options the options for sending the message

        @since DataProvider 2.5
    */
    private sendMessageImpl(string message_id, auto msg, *hash<auto> send_message_options) {
        throwUnimplementedException();
    }

    #! Returns the schema object supporting this data provider
    /** @return the schema object supporting this data provider

        @since DataProvider 2.2
    */
    private object getSchemaObjectImpl() {
        throwUnimplementedException();
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider

        @note only called if the provider supports the request / response API
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        throwUnimplementedException();
    }

    #! Returns the description of a successful request message with call data, if any
    /** @param req sample request data that can be used to determine the final type

        @return the request type for this provider according to any call data passed

        @note
        - Only called if the provider supports the request / response API
        - This API is meant to provide information about request data types that can depend on the call data

        @since DataProvider 3.0
    */
    private *AbstractDataProviderType getRequestTypeWithDataImpl(auto req) {
        # the default is to return the standard request data and verify the request data against it
        *AbstractDataProviderType rv = getRequestTypeImpl();
        if (rv && exists req) {
            try {
                rv.acceptsValue(req);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "MISSING-VALUE-ERROR") {
                    rethrow;
                }
            }
        }
        return rv;
    }

    #! Returns the description of a successful request message in the context of the given option data
    /** @param options action option data for the data provider

        @return the request type for this provider in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @note This API is meant to provide information about request data types that can depend on the option data

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getRequestTypeWithOptionsImpl(*hash<auto> options) {
        return getRequestTypeImpl();
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message

        @note only called if the provider supports the request / response API
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        throwUnimplementedException();
    }

    #! Returns the description of a successful response message with call data, if any
    /** @param req sample request data that can be used to determine the final type

        @return the response type for this provider according to any call data passed

        @note
        - Only called if the provider supports the request / response API
        - This API is meant to provide information about response data types that can depend on the call data

        @since DataProvider 3.0
    */
    private *AbstractDataProviderType getResponseTypeWithDataImpl(auto req) {
        # the default is to return the standard response data and verify the request data against it
        return getResponseTypeImpl();
    }

    #! Returns the description of a successful response message in the context of the given option data
    /** @param options action option data for the data provider

        @return the response type for this provider in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request / response API

        @note This API is meant to provide information about response data types that can depend on the call data

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getResponseTypeWithOptionsImpl(*hash<auto> options) {
        return getResponseTypeImpl();
    }

    #! Returns a hash of error responses, if any
    /** @return a hash of error responses, if any, keyed by response code or string

        @note only called if the provider supports the request / response API
    */
    private *hash<string, AbstractDataProviderType> getErrorResponseTypesImpl() {
        throwUnimplementedException();
    }

    #! Returns a hash of error responses, if any, in the context of the given option data
    /** @return a hash of error responses, if any, keyed by response code or string, in the context of the given
        option data

        @note only called if the provider supports the request / response API
    */
    private *hash<string, AbstractDataProviderType> getErrorResponseTypesWithOptionsImpl(*hash<auto> options) {
        return getErrorResponseTypesImpl();
    }

    #! Returns the type for the given error code
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return the type for the given error code

        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known
    */
    private AbstractDataProviderType getErrorResponseTypeImpl(string error_code) {
        # note: this should be reimplemented with a more efficient implementation if creating the error type hash on
        # demand is expensive
        *hash<string, AbstractDataProviderType> err_map = getErrorResponseTypesImpl();
        *AbstractDataProviderType type = err_map{error_code};
        if (!type) {
            throw "UNKNOWN-ERROR-RESPONSE", sprintf("error code %y is unknown; known error codes: %y", error_code,
                keys err_map);
        }
        return type;
    }

    #! Returns the type for the given error code in the context of the given option data
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @param options option data that can be used to determine the final type
        @return the type for the given error code in the context of the given option data

        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known

        @since DataProvider 3.3
    */
    private AbstractDataProviderType getErrorResponseTypeWithOptionsImpl(string error_code, *hash<auto> options) {
        *hash<string, AbstractDataProviderType> err_map = getErrorResponseTypesWithOptionsImpl(options);
        *AbstractDataProviderType type = err_map{error_code};
        if (!type) {
            throw "UNKNOWN-ERROR-RESPONSE", sprintf("error code %y is unknown; known error codes: %y", error_code,
                keys err_map);
        }
        return type;
    }

    #! Returns the type of an observable event, if any
    /** @param event_id the event ID of the event

        @return the observable event type for this provider

        @note only called if the provider supports the observer pattern / event API

        @throw INVALID-EVENT the event is not supported by this data provider

        @since DataProvider 2.5
    */
    private hash<DataProviderMessageInfo> getEventInfoImpl(string event_id) {
        *hash<string, hash<DataProviderMessageInfo>> h = getEventTypes();
        if (!h{event_id}) {
            throw "INVALID-EVENT", sprintf("provider %y (type %y) does not support event %y; supported events: %y",
                getName(), self.className(), event_id, keys h);
        };
        return h{event_id};
    }

    #! Returns the description of an observable event, if any with option data, if any
    /** @param event_id the event ID of the event
        @param options example option data that can be used to determine the final type

        @return the event type for this provider according to any call data passed

        @throw INVALID-EVENT the event_id is not valid

        @note This API is meant to provide information about event data types that can depend on option data

        @since DataProvider 3.0
    */
    private hash<DataProviderMessageInfo> getEventInfoWithOptionsImpl(string event_id, *hash<auto> options) {
        return getEventInfoImpl(event_id);
    }

    #! Returns a hash of all supported event types
    /** @return a hash of all supported event types

        @note only called if the provider supports the observer pattern / event API

        @since DataProvider 2.5
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesImpl() {
        throwUnimplementedException();
    }

    #! Returns a hash of all supported event types in the context of the given options
    /** @param options option data that can be used to determine the final type

        @return a hash of all supported event types in the context of the given options

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API

        @since DataProvider 3.3
    */
    private hash<string, hash<DataProviderMessageInfo>> getEventTypesWithOptionsImpl(*hash<auto> options) {
        return getEventTypesImpl();
    }

    #! Returns the type of an outbound message, if any
    /** @param message_id the ID of the message

        @return the message type for this provider

        @throw INVALID-MESSAGE the message is not supported by this data provider

        @since DataProvider 2.5
    */
    private hash<DataProviderMessageInfo> getMessageInfoImpl(string message_id) {
        *hash<string, hash<DataProviderMessageInfo>> h = getMessageTypes();
        if (!h{message_id}) {
            throw "INVALID-MESSAGE", sprintf("provider %y (type %y) does not support message %y; supported "
                "messages: %y", getName(), self.className(), message_id, keys h);
        };
        return h{message_id};
    }

    #! Returns a hash of all supported outbound messages
    /** @return a hash of all supported outbound messages

        @throw INVALID-OPERATION the data provider does not support sending messages

        @since DataProvider 2.5
    */
    private hash<string, hash<DataProviderMessageInfo>> getMessageTypesImpl() {
        throwUnimplementedException();
    }

    #! Returns a hash of all supported outbound messages with options
    /** @param options any action options that can affect the message types returned

        @return a hash of all supported outbound messages

        @throw INVALID-OPERATION the data provider does not support sending messages

        @since DataProvider 3.3
    */
    private hash<string, hash<DataProviderMessageInfo>> getMessageTypesWithOptionsImpl(*hash<auto> options) {
        return getMessageTypesImpl();
    }

    #! Throws an \c INVALID-OPERATION exception
    /** @throw INVALID-OPERATION this exception is thrown unconditionally by this method
    */
    private throwUnimplementedException() {
        # should never be called
        throw "UNIMPLEMENTED", sprintf("Data provider %y of class %y has an error; the operation is not supported; "
            "this indicates a bug in the implementation of the data provider; please report this bug to the author "
            "of the data provider",
            getName(), self.className());
    }

    #! Returns example data for a request message
    /** @return example data for a request message

        @since DataProvider 3.0
    */
    private auto getExampleRequestDataImpl() {
        return getRequestTypeImpl().getExampleValue();
    }

    #! Returns example data for a request message in the context of the given option data
    /** @param options action option data for the request

        @return example data for a request message in the context of the given option data

        @since DataProvider 3.3
    */
    private auto getExampleRequestDataWithOptionsImpl(*hash<auto> options) {
        return getExampleRequestDataImpl();
    }

    #! Returns example data for a successful request message
    /** @return example data for a successful request message

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.0
    */
    private auto getExampleResponseDataImpl() {
        *AbstractDataProviderType t = getResponseTypeImpl();
        return t ? t.getExampleValue() : NOTHING;
    }

    #! Returns example data for a successful request message in the context of the given option data
    /** @param options action option data for the request

        @return example data for a successful request message in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API

        @since DataProvider 3.3
    */
    private auto getExampleResponseDataWithOptionsImpl(*hash<auto> options) {
        return getExampleResponseDataImpl();
    }

    #! Returns example data for the error message with the given error code
    /** @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return example data for the error message with the given error code

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known

        @since DataProvider 3.0
    */
    private auto getExampleErrorResponseDataImpl(string error_code) {
        *AbstractDataProviderType t = getErrorResponseTypeImpl(error_code);
        return t ? t.getExampleValue() : NOTHING;
    }

    #! Returns example data for the error message with the given error code in the context of the given option data
    /** @param options action option data for the request
        @param error_code the error code for the response; must be a known error code, or an \c UNKNOWN-ERROR-RESPONSE
        exception is thrown
        @return example data for the error message with the given error code in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the request API
        @throw UNKNOWN-ERROR-RESPONSE the error response given is not known

        @since DataProvider 3.3
    */
    private auto getExampleErrorResponseDataWithOptionsImpl(string error_code, *hash<auto> options) {
        return getExampleErrorResponseDataImpl(error_code);
    }

    #! Returns example data for the given observable event
    /** @param event_id the event ID of the event

        @return example data for the given observable event

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.0
    */
    private auto getExampleEventDataImpl(string event_id) {
        *AbstractDataProviderType t = getEventInfoImpl(event_id).type;
        return t ? t.getExampleValue() : NOTHING;
    }

    #! Returns example data for the given observable event in the context of the given option data
    /** @param event_id the event ID of the event
        @param options action option data

        @return example data for the given observable event in the context of the given option data

        @throw INVALID-OPERATION the data provider does not support the observer pattern / event API
        @throw INVALID-EVENT the event_id is not valid

        @since DataProvider 3.3
    */
    private auto getExampleEventDataWithOptionsImpl(string event_id, *hash<auto> options) {
        return getExampleEventDataImpl(event_id);
    }

    #! Returns example data for the record type
    /** @return example data for the record type

        @since DataProvider 3.0
    */
    private hash<auto> getExampleRecordDataImpl() {
        try {
            # an empty table has no first record; the generated data below is
            # its example.  (Returning the missing record here violated the
            # return type outside this try block, so the fallback was never
            # reached and simulating a write to an empty table failed.)
            # the example record is requested once, without retries (see DataProviderRetryUtil::runWithoutRetries())
            *hash<auto> first = DataProviderRetryUtil::runWithoutRetries(*hash<auto> sub () {
                return searchFirstRecord({});
            });
            if (first) {
                return first;
            }
        } catch (hash<ExceptionInfo> ex) {
            # searchFirstRecord() is unsupported or failed (e.g. a provider
            # without a record search implementation); log and fall back to
            # generated example data from the record type.  This must NOT
            # throw: error() raises an exception, which would make the
            # fallback below unreachable and break callers that rely on
            # example data always being available (e.g. design-time Qog/FSM
            # simulation of exec-search states).
            LoggerWrapper::debug("Failed to retrieve example row; returning generated data: %s",
                log_get_masked_exception_string(ex));
        }
        *hash<string, AbstractDataField> rec = getRecordTypeImpl();
        return rec ? generateExampleData(rec) : {};
    }

    #! Returns example data for the record type in the context of the given option data
    /** @param options action option data

        @return example data for the record type in the context of the given option data

        @since DataProvider 3.3
    */
    private hash<auto> getExampleRecordDataWithOptionsImpl(*hash<auto> options) {
        return getExampleRecordDataImpl();
    }

    #! Completes the create operations made with this data provider
    /** @return the output generated from the created records, if any

        @see finishCreate()

        @since %DataProvider 3.9
    */
    private auto finishCreateImpl() {
    }

    #! Returns simulated response data for a request without side effects
    /** @param app stable data-provider application name used in recorder entries
        @param action data-provider action name
        @param input input record passed to the action
        @param recorder simulation recorder owned by the caller

        @return simulated response data

        @since DataProvider 3.4
    */
    private auto simulateRequestImpl(string app, string action, auto input, AbstractSimulationRecorder recorder) {
        if (*hash<DataProviderActionInfo> action_info = DataProviderActionCatalog::getAppAction(app, action)) {
            # a create-output action returns the data generated from the records, not the records
            if (action_info.output_data_type == DPAD_CREATE_OUTPUT && supportsCreate()) {
                recorder.record(app, action, input, "example");
                # output types are resolved when the action is returned
                return action_info.output_type ? action_info.output_type.getExampleValue() : NOTHING;
            }
            return simulateRequestForActionCode(app, action, input, recorder, action_info.action_code);
        }

        return simulateRequestFromCapabilities(app, action, input, recorder);
    }

    private auto simulateRequestForActionCode(string app, string action, auto input, AbstractSimulationRecorder recorder,
            int action_code) {
        switch (action_code) {
            case DPAT_API:
                if (supportsRequest()) {
                    recorder.record(app, action, input, "example");
                    if (exists (auto rv = getExampleResponseData())) {
                        return rv;
                    }
                    return NULL;
                }
                break;

            case DPAT_CREATE:
                if (supportsCreate()) {
                    recorder.record(app, action, input, "example");
                    return getExampleRecordData();
                }
                break;

            case DPAT_UPSERT:
                if (supportsUpsert()) {
                    recorder.record(app, action, input, "example");
                    return UpsertResultInserted;
                }
                break;

            case DPAT_UPDATE:
                if (supportsUpdate()) {
                    recorder.record(app, action, input, "example");
                    return 1;
                }
                break;

            case DPAT_DELETE:
                if (supportsDelete()) {
                    recorder.record(app, action, input, "example");
                    return 1;
                }
                break;

            case DPAT_FIND:
                if (supportsRead()) {
                    recorder.record(app, action, input, "example");
                    return (getExampleRecordData(),);
                }
                break;

            case DPAT_FIND_SINGLE:
                if (supportsRead()) {
                    recorder.record(app, action, input, "example");
                    return getExampleRecordData();
                }
                break;
        }

        return simulateUnsupportedRequest(app, action, input, recorder);
    }

    private auto simulateRequestFromCapabilities(string app, string action, auto input,
            AbstractSimulationRecorder recorder) {
        if (supportsRequest()) {
            recorder.record(app, action, input, "example");
            if (exists (auto rv = getExampleResponseData())) {
                return rv;
            }
            return NULL;
        }
        if (supportsCreate()) {
            recorder.record(app, action, input, "example");
            return getExampleRecordData();
        }
        if (supportsUpsert()) {
            recorder.record(app, action, input, "example");
            return UpsertResultInserted;
        }
        if (supportsUpdate() || supportsDelete()) {
            recorder.record(app, action, input, "example");
            return 1;
        }
        if (supportsRead()) {
            recorder.record(app, action, input, "example");
            return getExampleRecordData();
        }

        return simulateUnsupportedRequest(app, action, input, recorder);
    }

    private auto simulateUnsupportedRequest(string app, string action, auto input, AbstractSimulationRecorder recorder) {
        recorder.record(app, action, input, "unsupported");
        throw "DRY-RUN-NOT-SUPPORTED", sprintf("data provider %y of class %y cannot simulate action %y",
            getName(), self.className(), action);
    }

    #! Returns volatile input paths for simulated action signature hashing
    /** @param app stable data-provider application name
        @param action data-provider action name

        @return volatile input paths that callers should remove before hashing

        @since DataProvider 3.4
    */
    private softlist<string> getSimulationVolatileFieldsImpl(string app, string action) {
        return ();
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data

        @since DataProvider 3.0
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        # intentionally empty
    }

    #! Returns element reference data of the given kind if available
    /** @param type the unique type name of the element reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed element values for list types for this data

        @since DataProvider 3.0
    */
    private *list<hash<AllowedValueInfo>> getElementReferenceDataImpl(string type, *hash<auto> action_opts) {
        # intentionally empty
    }

    #! Returns a reference data value of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return the value of the reference data

        @since DataProvider 3.0
    */
    private auto getReferenceDataValueImpl(string type, *hash<auto> action_opts) {
        # intentionally empty
    }

    #! Returns @ref True if the current thread is in a transaction
    /** @return @ref True if the current thread is in a transaction
    */
    private bool currentThreadInTransactionImpl() {
        throwUnimplementedException();
    }

    #! Returns the data provider name
    abstract string getName();

    #! Returns data provider static info
    private abstract hash<DataProviderInfo> getStaticInfoImpl();

    #! Returns the provider's native bulk read shapes
    /** @since DataProvider 3.5
    */
    private list<DataProviderShape> getBulkReadShapesImpl() {
        return getStaticInfoImpl().bulk_read_shapes ?? (DataProviderShape::HashOfLists,);
    }

    #! Returns the provider's native bulk create input shapes
    /** @since DataProvider 3.5
    */
    private list<DataProviderShape> getBulkCreateShapesImpl() {
        return getStaticInfoImpl().bulk_create_shapes ?? (DataProviderShape::HashOfLists,);
    }

    #! Returns the provider's native bulk upsert input shapes
    /** @since DataProvider 3.5
    */
    private list<DataProviderShape> getBulkUpsertShapesImpl() {
        return getStaticInfoImpl().bulk_upsert_shapes ?? (DataProviderShape::HashOfLists,);
    }

    #! Sets the debug info collector for this data provider
    /** @param collector the debug collector to use, or @ref nothing to disable debug collection

        When a debug collector is set, the data provider will call the collector's
        @ref AbstractDebugInfoCollector::collect method
        with technical debug information about operations (HTTP requests, WebSocket messages, etc.).

        @par Example:
        @code{.py}
BufferedDebugInfoCollector collector();
provider.setDebugCollector(collector);

# Make requests - debug info is collected
auto response = provider.doRequest(request);

# Retrieve collected debug info
list<hash<DataProviderDebugInfo>> info = collector.getAll();
        @endcode

        The collector gets the information about the operations of every user of the provider, so code that is
        sandboxed, or that acts for sandboxed code, sets it only for a provider that its sandbox created.

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider; a
        provider that a factory makes for sandboxed code is created by library code

        @since DataProvider 3.3
    */
    setDebugCollector(*AbstractDebugInfoCollector collector) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the debug collector of");
        debug_collector = collector;
    }

    #! Returns the current debug info collector, if any
    /** @return the current debug collector, or @ref nothing if none is set

        @since DataProvider 3.3
    */
    *AbstractDebugInfoCollector getDebugCollector() {
        return debug_collector;
    }

    #! Collects debug info if a collector is registered
    /** @param info the debug information to collect

        Subclasses should call this method to report debug information when performing operations.
        If no collector is registered, this method does nothing.

        @since DataProvider 3.3
    */
    private collectDebugInfo(hash<DataProviderDebugInfo> info) {
        if (debug_collector) {
            debug_collector.collect(info);
        }
    }

    #! Returns @ref True if debug collection is enabled
    /** @return @ref True if a debug collector is registered and has not been deleted

        @since DataProvider 3.3
    */
    bool debugCollectionEnabled() {
        # the same check as in collectDebugInfo(): True for an object without members, False for a deleted object
        return debug_collector ? True : False;
    }

    #! Returns @ref True if the data provider supports being used as a pipeline processor
    /** @return @ref True if the data provider supports pipeline processor capabilities

        @since %DataProvider 3.3
    */
    bool supportsPipelineProcessor() {
        return getStaticInfoImpl().supports_pipeline_processor;
    }

    #! Returns the input type for the pipeline processor, if any
    /** @return the input type for the pipeline processor; NOTHING means any type is accepted

        @note only called if the provider supports the pipeline processor API

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getPipelineProcessorInputTypeImpl() {
    }

    #! Returns the input type for the pipeline processor in the context of the given option data
    /** @param options action option data for the data provider

        @return the input type for the pipeline processor in the context of the given option data;
        NOTHING means any type is accepted

        @note
        - Only called if the provider supports the pipeline processor API
        - This API is meant to provide information about input data types that can depend on the option data

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getPipelineProcessorInputTypeWithOptionsImpl(*hash<auto> options) {
        return getPipelineProcessorInputTypeImpl();
    }

    #! Returns the output type for the pipeline processor, if any
    /** @return the output type for the pipeline processor; NOTHING means any type is produced

        @note only called if the provider supports the pipeline processor API

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
    }

    #! Returns the output type for the pipeline processor in the context of the given option data
    /** @param options action option data for the data provider

        @return the output type for the pipeline processor in the context of the given option data;
        NOTHING means any type is produced

        @note
        - Only called if the provider supports the pipeline processor API
        - This API is meant to provide information about output data types that can depend on the option data

        @since DataProvider 3.3
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeWithOptionsImpl(*hash<auto> options) {
        return getPipelineProcessorOutputTypeImpl();
    }

    #! Returns the output type for the pipeline processor given the input type from the preceding state
    /** @param input_type the output type from the preceding pipeline state; NOTHING if unknown

        @return the computed output type, or NOTHING if the output type cannot be determined

        The default implementation returns NOTHING; override in subclasses where the output type
        depends on the input type (e.g., field selection, removal, or addition processors).

        @note only called if the provider supports the pipeline processor API

        @since %DataProvider 3.4
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeWithInputTypeImpl(
            *AbstractDataProviderType input_type) {
    }

    #! Overrides the processor API to throw by default
    /** Data providers do not support the pipeline processor API by default; subclasses must override this method
        to provide pipeline processor capabilities.

        @throws UNIMPLEMENTED thrown if the data provider does not implement pipeline processor capabilities

        @since %DataProvider 3.3
    */
    private *auto processRecordImpl(auto record) {
        throw "UNIMPLEMENTED", sprintf("%s does not implement pipeline processor capabilities",
            self.className());
    }

    #! Returns @ref True for the bulk API
    /** @since %DataProvider 3.3
    */
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns 0 (no processor capabilities) by default
    /** @since %DataProvider 3.3
    */
    private int getProcessorCapabilitiesImpl() {
        return 0;
    }

    #! Returns the value of a field in a record, supporting dot-notation for nested hash access
    /** @param record the record hash to read from
        @param field_path the field name or dot-notation path (e.g. \c "address.city"); a dot that is part of a key is
        escaped (<tt>Unit\\.Price</tt>), and so is a backslash (<tt>\\\\</tt>), as in a field reference
        (@ref getFieldPath())

        @return the field value, or @ref NOTHING if any intermediate is not a hash or the field is missing

        @since %DataProvider 3.4
        @since %DataProvider 3.11 an escaped dot is part of a key, and an escaped backslash is one backslash
    */
    static auto getFieldValue(hash<auto> record, string field_path) {
        # Strip hashdecl type to plain hash<auto> so that accessing unknown members returns
        # NOTHING instead of throwing INVALID-MEMBER
        hash<auto> rec = {} + record;
        if (AbstractDataProvider::isPlainFieldPath(field_path)) {
            return rec{field_path};
        }
        # traverse dot-notation path
        auto current = rec;
        list<string> parts = AbstractDataProvider::getFieldPath(field_path);
        foreach string part in (parts) {
            if (current.typeCode() != NT_HASH) {
                return;
            }
            current = current{part};
        }
        return current;
    }

    #! Returns a record with the value of a field set, creating the hashes on the field path that are missing
    /** The field path is read as @ref getFieldValue() reads it (@ref getFieldPath()): dots separate its keys, and a
        dot or a backslash that is part of a key is escaped (<tt>Unit\\.Price</tt>).  The record passed is not
        changed; the record returned has the value at the path, and each hash on the path is copied as a plain hash
        (<tt>hash<auto></tt>).

        @param record the record
        @param field_path the field name or dot-notation path (e.g. \c "address.city")
        @param value the value to set; an existing value at the path is replaced

        @return the record with the value set

        @throw FIELD-PATH-ERROR a value on the path before its last key is not a hash; the message gives the path to
        that value

        @par Example:
        @code{.py}
# {"order": {"id": 1, "Unit.Price": 2.5}}
hash<auto> rec = AbstractDataProvider::setFieldValue({"order": {"id": 1}}, "order.Unit\\.Price", 2.5);
        @endcode

        @see @ref removeFieldValue()

        @since %DataProvider 3.11
    */
    static hash<auto> setFieldValue(hash<auto> record, string field_path, auto value) {
        # Strip hashdecl type to plain hash<auto> so that any key can be set
        hash<auto> rec = {} + record;
        if (AbstractDataProvider::isPlainFieldPath(field_path)) {
            rec{field_path} = value;
            return rec;
        }
        return AbstractDataProvider::setFieldValueIntern(rec, AbstractDataProvider::getFieldPath(field_path), 0,
            value, field_path);
    }

    #! Returns a record without the value of a field
    /** The field path is read as @ref getFieldValue() reads it (@ref getFieldPath()): dots separate its keys, and a
        dot or a backslash that is part of a key is escaped (<tt>Unit\\.Price</tt>).  The record passed is not
        changed; the record returned does not have the last key of the path, and each hash on the path is copied as
        a plain hash (<tt>hash<auto></tt>).  A hash that the removal leaves empty is kept: removing \c address.city
        from <tt>{&quot;address&quot;: {&quot;city&quot;: &quot;Prague&quot;}}</tt> gives <tt>{&quot;address&quot;: {}}</tt>.

        When the record has no value at the path, because a key on the path is missing or a value on the path before
        its last key is not a hash (where @ref getFieldValue() gives @ref nothing), the record is returned as it is.

        @param record the record
        @param field_path the field name or dot-notation path (e.g. \c "address.city")

        @return the record without the value at the path

        @par Example:
        @code{.py}
# {"order": {"id": 1}}
hash<auto> rec = AbstractDataProvider::removeFieldValue({"order": {"id": 1, "Unit.Price": 2.5}},
    "order.Unit\\.Price");
        @endcode

        @since %DataProvider 3.11
    */
    static hash<auto> removeFieldValue(hash<auto> record, string field_path) {
        if (AbstractDataProvider::isPlainFieldPath(field_path)) {
            # Strip hashdecl type to plain hash<auto> so that any key can be removed
            return record.hasKey(field_path) ? ({} + record) - field_path : record;
        }
        return AbstractDataProvider::removeFieldValueIntern(record, AbstractDataProvider::getFieldPath(field_path), 0)
            ?? record;
    }

    #! Sets the value at the given key of a field path in a hash, and returns the hash
    private static hash<auto> setFieldValueIntern(hash<auto> h, list<string> path, int i, auto value,
            string field_path) {
        string key = path[i];
        if (i == path.size() - 1) {
            h{key} = value;
            return h;
        }
        auto child = h{key};
        if (!exists child) {
            child = {};
        } else if (child.typeCode() != NT_HASH) {
            # the paths are given as they are written: %y would double their backslashes
            throw "FIELD-PATH-ERROR", sprintf("cannot set field \"%s\": the value at \"%s\" is %s, not a hash",
                field_path, (map AbstractDataProvider::escapeFieldPathKey($1), path[0..i]).join("."), child.type());
        }
        h{key} = AbstractDataProvider::setFieldValueIntern({} + child, path, i + 1, value, field_path);
        return h;
    }

    #! Returns a copy of a hash without the value at the given key of a field path, or @ref nothing if it has none
    private static *hash<auto> removeFieldValueIntern(hash<auto> h, list<string> path, int i) {
        string key = path[i];
        if (!h.hasKey(key)) {
            return;
        }
        if (i == path.size() - 1) {
            return ({} + h) - key;
        }
        auto child = h{key};
        if (child.typeCode() != NT_HASH) {
            return;
        }
        *hash<auto> new_child = AbstractDataProvider::removeFieldValueIntern(child, path, i + 1);
        if (!exists new_child) {
            return;
        }
        hash<auto> rv = {} + h;
        rv{key} = new_child;
        return rv;
    }

    #! Returns the value given for a list option of fields, as it was given if it was a single string
    /** A list option (such as a \c softlist<string> option) makes a single string given for it a list of one string
        when the options are checked.  @ref parseFieldList() reads a single string as a comma-separated list of fields,
        and each element of a list as one field, so the string is passed as it was given.

        @param options the options as they were given
        @param copts the options as they were checked
        @param opt the name of the option

        @return the single string given for the option, or its checked value

        @par Example:
        @code{.py}
list<string> fields = AbstractDataProvider::parseFieldList(
    AbstractDataProvider::getFieldListOption(options, copts, "fields"));
        @endcode

        @since DataProvider 3.11
    */
    static auto getFieldListOption(*hash<auto> options, *hash<auto> copts, string opt) {
        auto given = options{opt};
        return given.typeCode() == NT_STRING ? given : copts{opt};
    }

    #! Parses a field list from either a comma-separated string or a list of strings
    /** Provides backward compatibility for the transition from string to softlist\<string\> field options: a single
        string is a comma-separated list of fields, each trimmed.  Each element of a list is one field, as it is
        given, so that a field whose name has a comma (\c "Price, USD") can be given; empty elements and elements that
        are not strings are skipped.

        @param fields a string with comma-separated field names or a list of strings

        @return a list of non-empty field name strings

        @since %DataProvider 3.4
        @since %DataProvider 3.11 the elements of a list are not split on commas or trimmed
    */
    static list<string> parseFieldList(auto fields) {
        list<string> result = ();
        if (fields.typeCode() == NT_LIST) {
            foreach auto elem in (fields) {
                # each element is one field, as it is given
                if (elem.typeCode() == NT_STRING && elem != "") {
                    push result, elem;
                }
            }
        } else if (fields.typeCode() == NT_STRING) {
            foreach string part in (fields.split(",")) {
                string trimmed = trim(part);
                if (trimmed.val()) {
                    push result, trimmed;
                }
            }
        }
        return result;
    }

    #! Masks a file-path password in an error message, returning \c "<masked>" if the message cannot be checked safely
    /** Shared by file-reading data providers (such as the NDJSON and YAML document read data providers) so that a
        path with userinfo password is masked in place only when the rest of the message does not repeat the password
        (qore#8827, qore#9022).

        The candidates are the text that the masking hid and its runs between \c ':', \c '@', \c '/', \c '?' and
        \c '#'.  Each candidate is looked for in the rest of the message and in each part of the rest of the path
        between those delimiters (such as a file name or a user name that repeats the password; a run whose normalized
        form is a single letter or digit is not looked for there, as nearly every path holds one; the whole hidden text
        is also looked for in the whole rest of the path, as a delimiter can split it there, and in the masked message
        outside the masked text, where the end of the path and the text after it can join), both as it is (in
        lower case) and in a normalized form (one percent-decoding pass, accents removed, lower case, ASCII letters and
        digits only), which is also looked for in the normalized form of each part without the decoding, as the
        decoding of a part can consume the start of a password that follows a \c '%' in it (as in \c "%41xyzW" for
        the password \c "41xyzW").

        @note Defence-in-depth limits: the normalized form applies a single percent-decoding pass and an ASCII-alnum
        @ref Qore::zzz8stringzzz9::unaccent() "unaccent()" form without NFKC full-width folding, and candidates are
        compared whole rather than as arbitrary substrings; double percent-encoding, full-width equivalents, or partial
        repeats in non-path text (including a part of a password between percent-encoded delimiters) are not matched.

        @param desc the original error message
        @param path the file path whose password (if any) must be masked

        @return the message as given if the path holds no password, the message with the path masked where it gives
        it as is, or \c "<masked>" if the message gives the path in another form (for example with a NUL character
        escaped), as the password cannot be found in it then, if the path is masked whole (as get_masked_url() masks a
        path that the URL parser refuses), or if the rest of the message or the rest of the path may repeat the
        password or cannot be decoded
    */
    private:hierarchy static string maskPathError(string desc, string path) {
        string utf8;
        try {
            utf8 = convert_encoding(path, "UTF-8");
        } catch () {
            # a path that is not valid in its encoding cannot be checked
            return "<masked>";
        }
        string masked = get_masked_url(utf8);
        if (masked == utf8) {
            return desc;
        }
        string text;
        try {
            text = convert_encoding(desc, "UTF-8");
        } catch () {
            return "<masked>";
        }
        # the message must give the path as is, so that the password is found in it
        if (text.find(utf8) < 0) {
            return "<masked>";
        }
        # a path that is masked whole, as one that the URL parser refuses (ex: one with an ambiguous authority),
        # has no password that can be found in the rest of the message: the message is masked whole
        if (masked == "<masked>") {
            return "<masked>";
        }
        # ... and no other text that holds the password (a fail-safe): the text that the masking of the path hides,
        # between the parts that the path and the masked path have in common at their start and their end
        int len = min(utf8.length(), masked.length());
        int pre = 0;
        while (pre < len && utf8[pre] == masked[pre]) {
            ++pre;
        }
        int suf = 0;
        while (suf < (len - pre) && utf8[utf8.length() - suf - 1] == masked[masked.length() - suf - 1]) {
            ++suf;
        }
        string hidden = utf8.substr(pre, utf8.length() - pre - suf);
        # the message is not checked with get_masked_url(), as it is no URL: any text that the URL parser refuses,
        # such as a message with the path's '/' before its ':' and its '@' (an ambiguous authority) or with a ':'
        # that is not followed by a port, is "<masked>" for it (qore#8827)
        # the rest of the path is checked as well, as another part of it (such as the user name or a file name) can
        # give the password: each of its parts between the delimiters of the hidden text's runs, without the text
        # that masking replaced, and the whole rest for the whole hidden text, which a delimiter can split there
        string rest = utf8.substr(0, pre) + "/" + utf8.substr(utf8.length() - suf);
        *list<*string> path_parts = (rest =~ x/([^:@\/?#]+)/g);
        if (hidden.empty() || AbstractDataProvider::messageGivesSecret(text.split(utf8), hidden)
            || (path_parts && AbstractDataProvider::messageGivesSecret(path_parts, hidden, 2))
            || AbstractDataProvider::messageGivesSecret((rest,), hidden, MAXINT)) {
            return "<masked>";
        }
        string result = replace(text, utf8, masked);
        # the masked message must not give the whole hidden text where a part of the path and the text that the
        # message gives right before or after the path join
        if (AbstractDataProvider::messageGivesSecret(result.split("<masked>"), hidden, MAXINT)) {
            return "<masked>";
        }
        return result;
    }

    #! Returns @ref True if a part of the message or of the rest of the path may give the hidden password
    /** The candidates are the hidden text and each run of it between the delimiters \c ':', \c '@', \c '/',
        \c '?' and \c '#' (the parser can read a longer span than the password, such as up to a later \c '@').
        Each candidate is looked for in each message part in lower case as it is, and its normalized form (single
        percent-decoding, accent removal, lower case, ASCII letters and digits only) in the normalized form of each
        part, with and without the percent-decoding and decoded from the character after each \c '%' in it: the
        decoding of a part can consume the start of a candidate that follows a \c '%' in it, so the normalized
        comparison alone does not find it.  A candidate without such
        letters or digits cannot be compared and fails closed to @ref True; any decoding error (such as an invalid
        percent sequence) also fails closed to @ref True.

        @param parts the parts of the message outside the occurrences of the path, or the parts of the rest of the path
        between the delimiters
        @param hidden the text that the masking of the path hid; not empty
        @param min_run the length that the compare form of a run of the hidden text (not the whole hidden text)
        must have at least to be looked for; the parts of the rest of the path are checked with 2, as nearly every
        path holds a single letter or digit, and the whole rest with \c MAXINT, for the whole
        hidden text only

        @return @ref True if a part may give the password or if it cannot be checked
    */
    private:internal static bool messageGivesSecret(list<string> parts, string hidden, int min_run = 0) {
        try {
            list<string> cands = (hidden,);
            *list<*string> hidden_runs = (hidden =~ x/([^:@\/?#]+)/g);
            if (hidden_runs) {
                cands += hidden_runs;
            }
            # each part in lower case as it is, in its compare form, and in its compare form without the decoding,
            # as the decoding of a part can consume the start of a candidate that follows a '%' in it
            list<hash<auto>> forms = map ("lwr": $1.lwr(), "cmp": AbstractDataProvider::getCompareForm($1),
                "raw": AbstractDataProvider::getCompareForm($1, False),
                "shifted": AbstractDataProvider::getShiftedCompareForms($1)), parts;
            foreach string c in (cands) {
                if (c.empty()) {
                    continue;
                }
                string cmp = AbstractDataProvider::getCompareForm(c);
                if (cmp.empty()) {
                    return True;
                }
                if ($# && cmp.length() < min_run) {
                    continue;
                }
                string lwr = c.lwr();
                foreach hash<auto> f in (forms) {
                    if (f.lwr.find(lwr) >= 0 || f.cmp.find(cmp) >= 0 || f.raw.find(cmp) >= 0) {
                        return True;
                    }
                    if (f.shifted && (select f.shifted, $1.find(cmp) >= 0)) {
                        return True;
                    }
                }
            }
            return False;
        } catch () {
            # a text that cannot be decoded or compared is taken to give the password
            return True;
        }
    }

    #! Returns the compare forms of a text decoded from the character after each \c '%' in it, as the decoding of
    #! the whole text can consume the start of a password that follows a \c '%' and decode the rest of it
    private:internal static list<string> getShiftedCompareForms(string str) {
        list<string> rv = ();
        int i = -1;
        while ((i = str.find("%", i + 1)) >= 0 && (i + 1) < str.length()) {
            string tail = str.substr(i + 1);
            try {
                rv += AbstractDataProvider::getCompareForm(tail);
            } catch () {
                # a shift into an encoded multi-byte character cannot be decoded: compared without the decoding
                rv += AbstractDataProvider::getCompareForm(tail, False);
            }
        }
        return rv;
    }

    #! Returns the form of a text in which messageGivesSecret() compares it: percent-decoded (unless @p decode is
    #! @ref False), without accents, in lower case and with only ASCII letters and digits
    private:internal static string getCompareForm(string str, bool decode = True) {
        string rv = (decode ? decode_url(str) : str).unaccent().lwr();
        rv =~ s/[^a-z0-9]//g;
        return rv;
    }
}
}
